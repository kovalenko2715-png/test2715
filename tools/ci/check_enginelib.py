#!/usr/bin/env python3
"""What the release's checks of the engine library archives add to their packager's (docs/specs/S102-prebuilt-
engine-library.md AC2, R2, R6, R8, AC5, §9), run by the players-* jobs and the prebuilt-enginelib-linux lane after
`tools/players/package_enginelib.py --check` (R14's size, the archive's own per-game list, Windows' debug information
and /GL code, every file's sha256):

    python3 tools/ci/check_enginelib.py <archive dir or zip>... [--android-abis "arm64-v8a armeabi-v7a x86_64"]
                                        [--no-coverage] [--json out.json]

Fails (exit 1) when:
- a broken R6 list goes unseen by the packager's own check, which reads the same list: an archive's perGameUnits
  lacks a unit every list must name (PER_GAME_PINNED: the shader pool and variant compiler, which include the
  game's shaders; the platform main), or its engine library holds an object of one;
- an archive's enginelib-info.json is missing, not schema 1, or names another id than its file;
- the toolchain it records is not its platform's pin (R8, AC5: MSVC 14.44, Xcode 26.1.1 for macOS and 27.0 for iOS, NDK r28c, emsdk 6.0.10,
  the pinned Linux Clang with the glibc 2.35 floor);
- any asset of the directories (players and symbols too) is over 1.5 GB (§9; GitHub's limit is 2 GB);
- (R2) a release player archive of the directories has no engine library archive of its id (Android: one per ABI
  of --android-abis), unless --no-coverage.

Reads GNU, BSD and MSVC `ar` archives and Mach-O universal ones itself, so it runs on any job's host. Prints each
archive's libraries and per-game units (the sizes of section M). Standard library only.
"""

from __future__ import annotations

import argparse
import json
import re
import struct
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

ASSET_LIMIT = 1536 * 1024 * 1024    # §9, AC2 (package_enginelib.py's ASSET_LIMIT)
SCHEMA = 1
REPO = Path(__file__).resolve().parents[2]
# an archive id (<platform>-<arch>-<backend>-<flavour>[-<variant>], R1) then the version, which may hold anything
# git describe gives: the variants' suffixes (engine/player/variants.json) and Android's ABIs keep them apart
VARIANTS = [v["suffix"] for v in json.loads((REPO / "engine/player/variants.json").read_text())["variants"] if v["suffix"]]
# (the longest first: lite2d-bundles is lite2d and more, and the version that follows may start with anything)
ID = rf"[a-z]+-[a-z0-9_]+-[a-z0-9]+-(?:release|development)(?:-(?:{'|'.join(map(re.escape, sorted(VARIANTS, key=len, reverse=True)))}))?"
NAME = re.compile(rf"^jasperengine-enginelib-(?P<id>{ID})-(?P<version>[0-9A-Za-z._+-]+?)(?P<symbols>-symbols)?\.zip$")
PLAYER = re.compile(rf"^jasperengine-player-(?P<id>{ID})-(?P<version>[0-9A-Za-z._+-]+?)(?P<symbols>-symbols)?\.zip$")
# the per-game units every R6 list must name, by stem (R6: the shader pool and the variant compiler include the
# game's generated shader headers; the platform main and launcher sources): in the engine library they would
# hold another game's shaders and settings
PER_GAME_PINNED = ("ShaderPool", "ShaderVariantCompiler")
PER_GAME_MAINS = {"linux": ("main",), "windows": ("main",), "web": ("main",), "android": ("AndroidMain",)}
ENGINE_LIBRARY = re.compile(r"(^|/)(lib)?jasperengine[^/]*\.(a|lib)$", re.I)
# an Android archive's arch by its ABI (package_enginelib.py ANDROID_ARCH)
ANDROID_ARCH = {"arm64-v8a": "arm64", "armeabi-v7a": "armv7", "x86_64": "x64", "x86": "x86"}
LIBRARY = re.compile(r"\.(a|lib)$")
OBJECT = re.compile(r"\.(o|obj)$")
SOURCE_EXT = re.compile(r"\.(c|cc|cpp|cxx|m|mm)$")
# R8's pins, by platform: (toolchain key, what it must read; a prefix for MSVC's toolset)
PINS = {"windows": (("linkerMin", "14.44"),), "macos": (("xcode", "26.1.1"),), "ios": (("xcode", "27.0"),),
        "android": (("ndk", "28.2.13676358"),), "web": (("emsdk", "6.0.10"),),
        "linux": (("kind", "linux-clang"), ("glibcFloor", "2.35"))}
DEFAULT_ANDROID_ABIS = "arm64-v8a armeabi-v7a x86_64"


class Problems(list):
    def add(self, archive: str, text: str) -> None:
        self.append(f"{archive}: {text}")


# ------------------------------------------------------------------------------------------- ar and objects

def ar_members(data: bytes) -> list[tuple[str, bytes]]:
    """The (name, bytes) of each object of a static library: GNU (`/`, `//` long names), BSD (`#1/<len>`) or
    MSVC (`/<offset>` names), or a Mach-O universal file of such archives (each slice's members). The symbol
    tables (`/`, `__.SYMDEF...`) and long-name tables are left out."""
    if data[:4] in (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
        wide = data[:4] == b"\xca\xfe\xba\xbf"
        count = struct.unpack(">I", data[4:8])[0]
        members = []
        entry = 32 if wide else 20
        for i in range(count):
            raw = data[8 + i * entry:8 + (i + 1) * entry]
            offset, size = struct.unpack(">QQ", raw[8:24]) if wide else struct.unpack(">II", raw[8:16])
            members += ar_members(data[offset:offset + size])
        return members
    if not data.startswith(b"!<arch>\n"):
        raise ValueError("not an ar archive")
    pos, longnames, members = 8, b"", []
    while pos + 60 <= len(data):
        header = data[pos:pos + 60]
        if header[58:60] != b"`\n":
            raise ValueError(f"a bad member header at {pos}")
        name = header[:16].decode("latin-1").rstrip()
        size = int(header[48:58].decode("latin-1").strip() or 0)
        body = data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if name.startswith("#1/"):
            n = int(name[3:])
            name, body = body[:n].rstrip(b"\0").decode("utf-8", "replace"), body[n:]
            if name.startswith("__.SYMDEF"):
                continue
        elif name == "//":
            longnames = body
            continue
        elif name in ("/", "/SYM64/") or name.startswith("__.SYMDEF"):
            continue
        elif re.fullmatch(r"/\d+", name):
            start = int(name[1:])
            end = min([i for i in (longnames.find(b"/\n", start), longnames.find(b"\0", start), longnames.find(b"\n", start)) if i >= 0]
                      or [len(longnames)])
            name = longnames[start:end].decode("utf-8", "replace")
        elif name.endswith("/"):
            name = name[:-1]
        members.append((name, body))
    return members


def stem(member: str) -> str:
    """ShaderPool of engine\\CMakeFiles\\jasperengine.dir\\core\\pool\\ShaderPool.cpp.obj, ShaderPool.o, ..."""
    base = member.replace("\\", "/").rsplit("/", 1)[-1]
    return SOURCE_EXT.sub("", OBJECT.sub("", base))


# ------------------------------------------------------------------------------------------- one archive

def check_archive(path: Path, problems: Problems, out: dict) -> None:
    m = NAME.match(path.name)
    name = path.name
    entry = {"archive": name, "bytes": path.stat().st_size}
    out["archives"].append(entry)
    try:
        zf = zipfile.ZipFile(path)
    except zipfile.BadZipFile as e:
        problems.add(name, f"not a zip ({e})")
        return
    with zf:
        names = [i.filename for i in zf.infolist() if not i.is_dir()]
        info_name = next((n for n in names if PurePosixPath(n).name == "enginelib-info.json" and len(PurePosixPath(n).parts) <= 2), None)
        if info_name is None:
            problems.add(name, "no enginelib-info.json")
            return
        root = str(PurePosixPath(info_name).parent)
        root = "" if root == "." else root + "/"
        try:
            info = json.loads(zf.read(info_name))
        except ValueError as e:
            problems.add(name, f"enginelib-info.json is not JSON ({e})")
            return
        if not isinstance(info, dict) or info.get("schemaVersion") != SCHEMA:
            problems.add(name, f"enginelib-info.json is not schema {SCHEMA}")
            return
        archive_id = str(info.get("id", ""))
        entry["id"] = archive_id
        if m and m.group("id") != archive_id:
            problems.add(name, f"its enginelib-info.json names {archive_id!r}, not {m.group('id')!r}")
        platform = archive_id.split("-", 1)[0]
        toolchain = info.get("toolchain") if isinstance(info.get("toolchain"), dict) else {}
        for key, want in PINS.get(platform, ()):
            got = str(toolchain.get(key, ""))
            if got != want:
                problems.add(name, f"built with toolchain {key} {got or '(none)'}, not R8's {want}")
        units = info.get("perGameUnits") if isinstance(info.get("perGameUnits"), list) else []
        unit_stems = {stem(str(u)) for u in units}
        pinned = (*PER_GAME_PINNED, *PER_GAME_MAINS.get(platform, ()))
        for unit in pinned:
            if unit not in unit_stems:
                problems.add(name, f"perGameUnits lacks {unit} (R6: every game compiles it with its own shaders and settings)")
        engines = [n for n in names if n.startswith(root + "lib") and LIBRARY.search(n) and ENGINE_LIBRARY.search(n)]
        if not engines:
            problems.add(name, "no engine library under lib/")
        entry["libraries"] = {}
        for rel in sorted(engines):
            with tempfile.TemporaryFile() as tmp:
                with zf.open(rel) as f:
                    for chunk in iter(lambda: f.read(1 << 20), b""):
                        tmp.write(chunk)
                tmp.seek(0)
                data = tmp.read()
            try:
                members = ar_members(data)
            except ValueError as e:
                problems.add(name, f"{rel}: {e}")
                continue
            entry["libraries"][rel[len(root):]] = {"bytes": len(data), "members": len(members)}
            for member, _body in members:
                if stem(member) in pinned:
                    problems.add(name, f"{rel[len(root):]} holds the per-game unit {member} (R6: the game compiles it)")
            del data
        entry["perGameUnits"] = sorted(str(u) for u in units)


def expected_ids(player_ids: list[str], android_abis: list[str]) -> list[str]:
    """R2: the engine library archive ids of the release player archives (Android: one per ABI)."""
    ids = []
    for pid in player_ids:
        parts = pid.split("-")
        if parts[0] == "android" and len(parts) > 1 and parts[1] == "universal":
            ids += ["-".join([parts[0], ANDROID_ARCH.get(abi, abi), *parts[2:]]) for abi in android_abis]
        else:
            ids.append(pid)
    return ids


def check(paths: list[Path], android_abis: list[str], coverage: bool) -> tuple[Problems, dict]:
    problems = Problems()
    out: dict = {"archives": [], "assets": []}
    files: list[Path] = []
    for p in paths:
        files += sorted(p.glob("*.zip")) if p.is_dir() else [p]
    for f in files:
        size = f.stat().st_size
        out["assets"].append({"asset": f.name, "bytes": size})
        if size > ASSET_LIMIT:
            problems.add(f.name, f"{size:,} bytes, over the {ASSET_LIMIT:,} any release asset may be (§9)")
    libs = [f for f in files if NAME.match(f.name) and not NAME.match(f.name).group("symbols")]
    if not libs:
        problems.add(" ".join(str(p) for p in paths), "no jasperengine-enginelib-*.zip")
    for f in libs:
        check_archive(f, problems, out)
    if coverage:
        players = [m.group("id") for m in map(PLAYER.match, (f.name for f in files)) if m and not m.group("symbols")]
        have = {e.get("id") for e in out["archives"]}
        for want in expected_ids(players, android_abis):
            if want not in have:
                problems.add(f"jasperengine-enginelib-{want}", "missing: a release player of this id has no engine library archive (R2)")
    return problems, out


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+", type=Path, help="archive directories or zips")
    ap.add_argument("--android-abis", default=DEFAULT_ANDROID_ABIS, help="the ABIs an Android player's archives cover")
    ap.add_argument("--no-coverage", action="store_true", help="do not require an archive per release player (R2)")
    ap.add_argument("--json", type=Path, help="write the sizes and verdicts here")
    args = ap.parse_args(argv)
    problems, out = check(args.paths, args.android_abis.split(), not args.no_coverage)
    for a in out["archives"]:
        libs = a.get("libraries", {})
        print(f"{a['archive']}: {a['bytes']:,} bytes zipped; " + ", ".join(
            f"{Path(rel).name} {v['bytes']:,} bytes, {v['members']} members" for rel, v in libs.items())
              + (f"; per-game units: {', '.join(a.get('perGameUnits', [])) or '(none)'}" if "perGameUnits" in a else ""))
    for p in problems:
        print(f"FAIL: {p}")
    out["problems"] = list(problems)
    if args.json:
        args.json.write_text(json.dumps(out, indent=1) + "\n")
    print(f"check_enginelib: {len(out['archives'])} archive(s), {len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
