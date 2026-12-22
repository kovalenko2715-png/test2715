#!/usr/bin/env python3
"""Engine library archives for a CI job (docs/specs/S102-prebuilt-engine-library.md R4, R17, AC3, AC8):

    python3 tools/ci/enginelib_fetch.py extract <zip>... --out <dir>
    python3 tools/ci/enginelib_fetch.py nightly --platform linux --out <dir> [--tag nightly-YYYYMMDD]

extract unpacks each jasperengine-enginelib-*.zip into <dir>/<id>/ (the id its enginelib-info.json names), the
layout JASPER_ENGINE_LIBS_DIR points the editor at, as JASPER_PLAYERS_DIR's for players: each file checked against
the archive's own sha256 list, no entry outside the archive, each archive written to a scratch directory and
renamed into place complete. nightly does it for the newest published nightly's archives of a platform (R17's
override: `gh release download` through tools/ci/retry.sh, each zip checked against the release's SHA256SUMS
first); GH_TOKEN and GITHUB_REPOSITORY as `gh` takes them. Exit 0 when every archive was unpacked, 1 when one
was refused or none was found, 2 on usage. Standard library, `gh` for nightly.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

HERE = Path(__file__).resolve().parent


class Refused(Exception):
    pass


def _info_entry(names: list[str]) -> str:
    found = [n for n in names if PurePosixPath(n).name == "enginelib-info.json" and len(PurePosixPath(n).parts) <= 2]
    if len(found) != 1:
        raise Refused(f"{len(found)} enginelib-info.json at its top (one expected)")
    return found[0]


def extract_one(archive: Path, out: Path) -> dict:
    with zipfile.ZipFile(archive) as zf:
        names = [i.filename for i in zf.infolist() if not i.is_dir()]
        for n in names:
            pure = PurePosixPath(n)
            if pure.is_absolute() or ".." in pure.parts or "\\" in n:
                raise Refused(f"the entry {n!r} leaves the archive")
        info_name = _info_entry(names)
        info = json.loads(zf.read(info_name))
        archive_id = str(info.get("id", "")) if isinstance(info, dict) else ""
        if not archive_id or "/" in archive_id or archive_id.startswith("."):
            raise Refused("its enginelib-info.json names no usable id")
        root = str(PurePosixPath(info_name).parent)
        root = "" if root == "." else root + "/"
        listed = info.get("files") if isinstance(info.get("files"), dict) else {}
        out.mkdir(parents=True, exist_ok=True)
        staging = Path(tempfile.mkdtemp(prefix=f".{archive_id}-", dir=out))
        try:
            for n in names:
                if not n.startswith(root):
                    raise Refused(f"{n} is outside its top folder {root}")
                rel = n[len(root):]
                target = staging / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                digest = hashlib.sha256()
                with zf.open(n) as src, target.open("wb") as dst:
                    for chunk in iter(lambda: src.read(1 << 20), b""):
                        digest.update(chunk)
                        dst.write(chunk)
                if rel != "enginelib-info.json":
                    want = listed.get(rel)
                    if not isinstance(want, dict) or want.get("sha256") != digest.hexdigest():
                        raise Refused(f"{rel} is not the file its enginelib-info.json lists")
            final = out / archive_id
            if final.exists():
                shutil.rmtree(final)
            os.replace(staging, final)
        except BaseException:
            shutil.rmtree(staging, ignore_errors=True)
            raise
    return info


def extract(archives: list[Path], out: Path) -> list[dict]:
    """Every archive unpacked into out/<id>/; Refused names the first one that was not."""
    infos = []
    for archive in archives:
        try:
            infos.append(extract_one(archive, out))
        except (Refused, zipfile.BadZipFile, ValueError, OSError) as e:
            raise Refused(f"{archive.name}: {e}") from e
    return infos


def macho_executable(path: Path) -> bool:
    """A Mach-O main executable (MH_EXECUTE), thin or universal (its first slice's): not a dSYM's DWARF companion or
    a dylib, which share the magic."""
    with path.open("rb") as f:
        head = f.read(8)
        if head[:4] == b"\xca\xfe\xba\xbe" and int.from_bytes(head[4:8], "big"):
            f.seek(8 + 8)   # fat_arch: cputype, cpusubtype, offset
            f.seek(int.from_bytes(f.read(4), "big"))
            head = f.read(8)
        if head[:4] not in (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe"):
            return False
        f.seek(f.tell() + 4)   # cpusubtype, then filetype
        return int.from_bytes(f.read(4), "little") == 2


def game_binary(game_out: Path, platform: str) -> Path:
    """The binary of a built game that AC6 compares: the executable (Linux, Windows), the app's or else the bare
    Mach-O executable `build` writes (macOS), the wasm (web), the game's library of the APK's first 64-bit ABI
    (Android, unpacked beside the output)."""
    files = [p for p in game_out.rglob("*") if p.is_file()]
    if platform == "macos":
        found = [p for p in files if p.parent.name == "MacOS" and p.parent.parent.name == "Contents"]
        found = found or [p for p in files if macho_executable(p)]
    elif platform == "web":
        found = [p for p in files if p.suffix == ".wasm"]
    elif platform == "windows":
        found = [p for p in files if p.suffix == ".exe"]
    elif platform == "android":
        apk = next(iter(sorted(p for p in files if p.suffix == ".apk")), None)
        if apk is None:
            raise FileNotFoundError(f"no APK under {game_out}")
        with zipfile.ZipFile(apk) as zf:
            libs = sorted(n for n in zf.namelist() if n.endswith("/libjasperengine-android.so"))
            pick = next((n for n in libs if "/arm64-v8a/" in n or "/x86_64/" in n), libs[0] if libs else None)
            if pick is None:
                raise FileNotFoundError(f"{apk.name} has no libjasperengine-android.so")
            target = game_out.parent / f"facts-{pick.replace('/', '-')}"
            target.write_bytes(zf.read(pick))
            return target
    else:
        found = [p for p in files if os.access(p, os.X_OK) and p.read_bytes()[:4] == b"\x7fELF" and p.suffix not in (".so", ".debug")]
    if not found:
        raise FileNotFoundError(f"no {platform} game binary under {game_out}")
    return max(found, key=lambda p: p.stat().st_size)


def sha256sums(path: Path) -> dict[str, str]:
    sums = {}
    for line in path.read_text().splitlines():
        parts = line.split()
        if len(parts) == 2:
            sums[parts[1].lstrip("*")] = parts[0]
    return sums


def nightly(platform: str, out: Path, tag: str | None) -> list[dict]:
    """The newest published nightly's archives of a platform, checked against its SHA256SUMS, unpacked."""
    if not tag:
        found = subprocess.run([str(HERE / "release.sh"), "newest-nightly"], capture_output=True, text=True, check=True).stdout.split()
        if not found:
            raise Refused("no published nightly release")
        tag = found[0]
    with tempfile.TemporaryDirectory(prefix="enginelib-") as tmp:
        repo = ["--repo", os.environ["GITHUB_REPOSITORY"]] if os.environ.get("GITHUB_REPOSITORY") else []
        subprocess.run([str(HERE / "retry.sh"), "gh", "release", "download", tag, *repo, "--dir", tmp,
                        "--pattern", f"jasperengine-enginelib-{platform}-*", "--pattern", "SHA256SUMS"], check=True)
        sums = sha256sums(Path(tmp) / "SHA256SUMS")
        zips = sorted(p for p in Path(tmp).glob("jasperengine-enginelib-*.zip") if not p.name.endswith("-symbols.zip"))
        if not zips:
            raise Refused(f"{tag} has no jasperengine-enginelib-{platform}-*.zip")
        for z in zips:
            digest = hashlib.sha256(z.read_bytes()).hexdigest()
            if sums.get(z.name) != digest:
                raise Refused(f"{z.name} is not {tag}'s SHA256SUMS entry")
        print(f"enginelib_fetch: {tag}: {len(zips)} archive(s) of {platform}, each its SHA256SUMS entry")
        return extract(zips, out)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    e = sub.add_parser("extract")
    e.add_argument("archives", nargs="+", type=Path)
    e.add_argument("--out", required=True, type=Path)
    n = sub.add_parser("nightly")
    n.add_argument("--platform", required=True)
    n.add_argument("--out", required=True, type=Path)
    n.add_argument("--tag", help="default: the newest published nightly")
    args = ap.parse_args(argv)
    try:
        infos = extract(args.archives, args.out) if args.command == "extract" else nightly(args.platform, args.out, args.tag)
    except (Refused, subprocess.CalledProcessError) as err:
        print(f"enginelib_fetch: refused: {err}", file=sys.stderr)
        return 1
    if not infos:
        print("enginelib_fetch: no archive", file=sys.stderr)
        return 1
    for info in infos:
        print(f"enginelib_fetch: {args.out / info['id']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
