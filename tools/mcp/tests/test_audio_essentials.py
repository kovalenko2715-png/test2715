"""S36 AC7: the 40 essentials, embedded in the editor. `essentials:` references in analyze_audio and
import_files, the `.meta` an import writes, Import Sound Essentials and the embedder's refusal of a
corrupted byte.

Oracles: hashlib over the committed files and the imported bytes, the manifest's `measured` block
(libsndfile and pyloudnorm, an independent decoder), PyYAML over the metas."""

from __future__ import annotations

import hashlib
import json
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

import yaml

from harness import Editor

CI = True
EDITOR = {"create": True}
TIMEOUT = 900

REPO = Path(__file__).resolve().parents[3]
ESSENTIALS = REPO / "editor/resources/sound-library/essentials"
EMBED = REPO / "tools/sound-library/embed_essentials.py"


def manifest() -> dict:
    return json.loads((ESSENTIALS / "manifest.json").read_text())


async def test_pack_and_manifest_v2():
    m = manifest()
    assert (m["format"], m["version"]) == ("jasperengine-sound-essentials", 2)
    assert len(m["clips"]) == 40
    total = 0
    for clip in m["clips"]:
        data = (ESSENTIALS / clip["path"]).read_bytes()
        total += len(data)
        assert hashlib.sha256(data).hexdigest() == clip["sha256"], clip["id"]
        assert clip["meta"]["provenance"]["builtin"] == {"set": "essentials", "id": clip["id"], "sha256": clip["sha256"]}
        assert clip["meta"]["import"]["audioImporter"]["type"] == clip["type"]
        assert "import" not in clip, "v2 holds the fades in meta"
    assert total == 423628, total
    faded = [c for c in m["clips"] if {"fade_in_ms", "fade_out_ms"} & set(c["meta"]["import"]["audioImporter"])]
    assert len(faded) == 13, [c["id"] for c in faded]


async def test_analysis_agrees_with_the_manifest(ed: Editor):
    m = {c["id"]: c for c in manifest()["clips"]}
    items = []
    for offset in (0, 24):
        r = await ed.call("analyze_audio", paths=[f"essentials:{i}" for i in list(sorted(m))[offset:offset + 24]], image="none")
        ed.check(not r["errors"], f"errors: {r['errors']}")
        items += r["items"]
    star = await ed.call("analyze_audio", paths=["essentials:*"], image="none")
    ed.check_eq(len(star["items"]), 40, "essentials:* expands")
    ed.check_eq(len(items), 40, "40 items")
    for item in items:
        clip = m[item["path"][len("essentials:"):]]
        measured = clip["measured"]
        ed.check_eq(item["kind"], clip["kind"], f"{clip['id']}: the manifest's kind")
        ed.check_eq(item["licence"]["id"], "CC0-1.0", f"{clip['id']}: the licence")
        ed.check(abs(item["format"]["frames"] - measured["frames"]) <= 64, f"{clip['id']} frames")
        ed.check(abs(item["source"]["peak"]["sample_dbfs"] - measured["sample_peak_dbfs"]) <= 0.3 if "source" in item
                 else abs(item["peak"]["sample_dbfs"] - measured["sample_peak_dbfs"]) <= 0.3, f"{clip['id']} sample peak within 0.3 dB")
        momentary = (item["source"] if "source" in item else item)["loudness"]["momentary_max"]
        ed.check(momentary is None or abs(momentary - measured["momentary_max_lufs"]) <= 0.3, f"{clip['id']} momentary max within 0.3 LU: {momentary}")
        head = (item["source"] if "source" in item else item)["silence"]["head_ms"]
        ed.check(abs(head - measured["head_ms"]) <= 1.0 + 1.0, f"{clip['id']} head silence within tolerance: {head} vs {measured['head_ms']}")


async def test_import_files_writes_bytes_and_meta(ed: Editor):
    m = {c["id"]: c for c in manifest()["clips"]}
    r = await ed.call("import_files", sources=["essentials:footstep/*"], to_dir="assets/sfx")
    names = [i for i in m if i.startswith("footstep/")]
    ed.check_eq(len(r["imported"]), len(names), "the group")
    guids = set()
    for name in names:
        path = ed.project / "assets/sfx" / (name + ".ogg")
        ed.check_eq(hashlib.sha256(path.read_bytes()).hexdigest(), m[name]["sha256"], f"{name}: the bytes")
        meta = yaml.safe_load(Path(str(path) + ".meta").read_text())
        ed.check(len(meta["guid"]) == 32, f"{name}: a minted GUID")
        guids.add(meta["guid"])
        ed.check_eq(meta["provenance"], m[name]["meta"]["provenance"], f"{name}: the provenance")
        ed.check_eq(meta["import"], m[name]["meta"]["import"], f"{name}: the importer")
    ed.check_eq(len(guids), len(names), "each its own GUID")
    # a second import of the same bytes is skipped; another destination mints its own
    again = await ed.call("import_files", sources=["essentials:footstep/*"], to_dir="assets/sfx")
    ed.check_eq((len(again["imported"]), len(again["skipped"])), (0, len(names)), "identical files are skipped")
    # different bytes are refused unless overwrite
    target = ed.project / "assets/sfx" / (names[0] + ".ogg")
    target.write_bytes(b"OggS" + b"x" * 64)
    text = await ed.call("import_files", sources=[f"essentials:{names[0]}"], to_dir="assets/sfx", expect_error=True)
    ed.check("overwrite" in text, f"a different file names the fix: {text}")
    forced = await ed.call("import_files", sources=[f"essentials:{names[0]}"], to_dir="assets/sfx", overwrite=True)
    ed.check_eq(len(forced["imported"]), 1, "overwrite")
    ed.check_eq(hashlib.sha256(target.read_bytes()).hexdigest(), m[names[0]]["sha256"], "the bytes are back")
    # one undo removes what one call wrote
    fresh = await ed.call("import_files", sources=["essentials:ui/*"], to_dir="assets/ui_sfx")
    await ed.call("undo", scope="project")
    ed.check(not (ed.project / fresh["imported"][0]).exists(), "undo removes the files")
    ed.check(not Path(str(ed.project / fresh["imported"][0]) + ".meta").exists(), "and their metas")
    await ed.call("redo", scope="project")
    ed.check((ed.project / fresh["imported"][0]).exists(), "redo")
    # #606: a to_dir named after the clips' group takes them directly (red before: assets/sfx/door/door/)
    doors = sorted(f"assets/sfx/door/{i.split('/')[1]}.ogg" for i in m if i.startswith("door/"))
    door = await ed.call("import_files", sources=["essentials:door/*"], to_dir="assets/sfx/door/")
    ed.check_eq(sorted(door["imported"]), doors, "no second group folder")
    ed.check(all((ed.project / path).is_file() for path in doors), f"the files are there: {doors}")


def png_bytes(width: int, height: int, seed: int) -> bytes:
    """A valid RGB PNG of noise (incompressible: about width x height x 3 bytes), the bytes an MP3
    decoder's frame search must skip."""
    rnd = random.Random(seed)
    raw = b"".join(b"\0" + rnd.randbytes(width * 3) for _ in range(height))

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def synchsafe(size: int) -> bytes:
    return bytes([(size >> 21) & 0x7F, (size >> 14) & 0x7F, (size >> 7) & 0x7F, size & 0x7F])


def with_cover(mp3: bytes, png: bytes, version: int) -> bytes:
    """The MP3's frames (its own ID3v2 tag dropped) behind one ID3v2.3 or v2.4 tag holding one APIC
    frame, a front cover PNG (v2.4 sizes the frame synchsafe, v2.3 plain)."""
    if mp3[:3] == b"ID3":
        mp3 = mp3[10 + int.from_bytes(synchsafe_decode(mp3[6:10]), "big") + (10 if mp3[5] & 0x10 else 0):]
    body = b"\0" + b"image/png\0" + b"\x03" + b"\0" + png
    frame = b"APIC" + (synchsafe(len(body)) if version == 4 else struct.pack(">I", len(body))) + b"\0\0" + body
    return b"ID3" + bytes([version, 0, 0]) + synchsafe(len(frame)) + frame + mp3


def synchsafe_decode(four: bytes) -> bytes:
    value = (four[0] << 21) | (four[1] << 14) | (four[2] << 7) | four[3]
    return value.to_bytes(4, "big")


async def test_import_files_keeps_local_sounds_as_audio(ed: Editor):
    """#969: local .ogg (Vorbis), .mp3 and .flac files, and an MP3 with an embedded cover picture,
    are copied as audio assets, as a copy plus sync_files does; red before: the video importer took
    them and wrote .webm files."""
    audio = REPO / "engine/tests/core/fixtures/audio"
    with tempfile.TemporaryDirectory() as tmp:
        sweep = (audio / "sweep.mp3").read_bytes()
        # shaped as the Dou port's Confetti.mp3: ID3v2.4 and a PNG cover of about 300 KB (the tag
        # spans many of a stream's 16 KB reads); and a small ID3v2.3 one
        cover = Path(tmp) / "cover.mp3"
        cover.write_bytes(with_cover(sweep, png_bytes(320, 320, 969), 4))
        small = Path(tmp) / "small_cover.mp3"
        small.write_bytes(with_cover(sweep, png_bytes(96, 96, 970), 3))
        sources = [REPO / "tools/fixtures/audio-ogg/spaceEngineLow_000.ogg", audio / "sweep.mp3", audio / "sweep.flac", cover, small]
        r = await ed.call("import_files", sources=[str(s) for s in sources], to_dir="assets/audio", timeout=600)
        ed.check("videos" not in r, f"no video import: {r}")
        expected = [f"assets/audio/{s.name}" for s in sources]
        ed.check_eq(sorted(r["imported"]), sorted(expected), "imported as they are")
        ed.check_eq(sorted(r["imported_guids"]), sorted(expected), "each an asset with a GUID")
        # the same cover MP3 copied by hand, then sync_files: the path the reporter's workaround takes
        manual = ed.project / "assets/manual"
        manual.mkdir(parents=True)
        shutil.copyfile(cover, manual / "cover.mp3")
        await ed.call("sync_files", paths=["assets/manual/cover.mp3"])
        for source, rel in zip(sources, expected):
            ed.check_eq((ed.project / rel).read_bytes(), source.read_bytes(), f"{rel}: the bytes")
    for folder in (ed.project / "assets/audio", manual):
        ed.check_eq(sorted(p.name for p in folder.iterdir() if p.suffix not in (".ogg", ".mp3", ".flac", ".meta")), [],
                    f"{folder.name}: nothing converted or extracted")
    infos = {}
    for rel in expected + ["assets/manual/cover.mp3"]:
        info = await ed.call("get_asset_info", path=rel)
        ed.check_eq(info["type"], "audio", rel)
        infos[rel] = info.get("audio") or {}
        ed.check_eq(infos[rel].get("codec"), Path(rel).suffix[1:], f"{rel}: decoded as audio: {info}")
    # the cover is skipped, not decoded: the same frames as the MP3 without it, both ways in
    plain = infos["assets/audio/sweep.mp3"]
    for rel in ("assets/audio/cover.mp3", "assets/audio/small_cover.mp3", "assets/manual/cover.mp3"):
        ed.check_eq((infos[rel].get("frames"), infos[rel].get("sample_rate"), infos[rel].get("channels")),
                    (plain.get("frames"), plain.get("sample_rate"), plain.get("channels")), f"{rel}: the sweep's length and layout")


async def test_import_sound_essentials_command(ed: Editor):
    await ed.call("run_command", id="assets.importSoundEssentials")
    folder = ed.project / "sounds/essentials"  # a new project's assets folder is the project's
    # a menu command runs on the editor's next turn: wait for the files, not for time
    for _ in range(300):
        if len(list(folder.rglob("*.ogg"))) == 40:
            break
        await ed.call("editor_status")
    ed.check_eq(len(list(folder.rglob("*.ogg"))), 40, "40 clips")
    ed.check_eq(len(list(folder.rglob("*.ogg.meta"))), 40, "40 metas")
    # again: skipped
    first = folder / "ui/tick.ogg"
    first.write_bytes(first.read_bytes() + b"\0")
    await ed.call("run_command", id="assets.importSoundEssentials")
    await ed.call("editor_status")
    ed.check(first.read_bytes().endswith(b"\0"), "a different file is left alone")
    await ed.call("undo", scope="project")
    ed.check_eq(len(list(folder.rglob("*.ogg"))), 0, "one undo removes the 40")


def run_embed(root: Path, out: Path) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, "-I", str(EMBED), str(root), str(out)], capture_output=True, text=True)


async def test_embedder_refuses_a_corrupted_byte():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / "essentials"
        shutil.copytree(ESSENTIALS, root)
        out = Path(tmp) / "sound_essentials.h"
        r = run_embed(root, out)
        assert r.returncode == 0, r.stderr
        assert out.stat().st_size > 400000
        clip = root / manifest()["clips"][0]["path"]
        data = bytearray(clip.read_bytes())
        data[100] ^= 0xFF
        clip.write_bytes(bytes(data))
        r = run_embed(root, out)
        assert r.returncode == 1 and "SHA-256" in r.stderr, r.stderr
