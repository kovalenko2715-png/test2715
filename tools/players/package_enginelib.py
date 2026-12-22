#!/usr/bin/env python3
"""Packages a player tree's engine libraries into an engine library archive
(docs/specs/S102-prebuilt-engine-library.md R1, D3; Android's extras: S103 R4, R8).

    python3 tools/players/package_enginelib.py --platform linux --arch x64 --backend glcore \\
        --flavour release [--variant lite3d] --build build/players-build/linux-x64-glcore-release \\
        --out build/enginelibs [--zip DIR]

The tree is a player's CMake tree (JASPERENGINE_PLAYER=ON, which writes enginelib/ beside its
objects: the fingerprint, the per-game units, every static library the engine links). An archive
is a directory named by its id, the player's id (<platform>-<arch>-<backend>-<flavour>[-<variant>]),
except that Android has one per ABI (arch arm64, armv7, x64):

    enginelib-info.json     schema 1 (D3): id, engineVersion, gitSha, flavour, variant, modules,
                            backend, buildType, cxxStandard, toolchain, lto, fingerprint,
                            perGameUnits, files {path: {sha256, size}}; and platform, arch, abi,
                            cmakeCache, debugInfo, prefab, configurations
    lib/                    the engine library without the per-game units (R6) and every vendored
                            library it links, as lib<target>.a (<target>.lib on Windows), without
                            debug information; fingerprint.txt (R7) and compiler.txt, which a
                            game's configure (-DJASPERENGINE_PREBUILT_ENGINE=<archive>) reads.
                            iOS: JasperEngine.xcframework (device and simulator), the libraries merged
    lib-mt/                 web: the pthreads build (--build-mt), in the same shape
    licenses/               CORTAO-LICENSE.txt for the renderer's embedded lookup table
    android/prefab/         GameActivity's and Swappy's static libraries and headers (S103 R4)
    android/stub/           a minimal libjasperengine-android.so (S103 R8's template build)

--zip DIR writes jasperengine-enginelib-<id>-<version>.zip there, and (but on Windows, R1) the
libraries before stripping as jasperengine-enginelib-<id>-<version>-symbols.zip. Packaging fails
when the archive holds a per-game unit, when a Windows object holds .debug$S (build that tree with
-DJASPERENGINE_SPLIT_SYMBOLS=OFF: D5's second compile) or /GL code, or when the zip passes R14's
150 MB (--size-budget-mb) or an asset AC2's 1.5 GB. --check ZIP runs those checks on a made archive.
--dry-run prints the tool commands instead of running them (Windows and Apple, on any host).
Standard library only.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import package_player  # noqa: E402  (the shared id, version and variant helpers)

SCHEMA_VERSION = 1
SIZE_BUDGET_MB = 150
ASSET_LIMIT = 1536 * 1024 * 1024
ANDROID_ARCH = {"arm64-v8a": "arm64", "armeabi-v7a": "armv7", "x86_64": "x64"}
GRADLE = REPO / "engine/workspaces/androidstudio/app/build.gradle"
PREFAB_PACKAGES = {
    "game-activity::game-activity_static": ("game-activity", "game-activity_static", "androidx.games:games-activity"),
    "games-frame-pacing::swappy_static": ("games-frame-pacing", "swappy_static", "androidx.games:games-frame-pacing"),
}


class PackagingError(SystemExit):
    pass


def fail(message: str) -> None:
    raise PackagingError(f"package_enginelib: {message}")


# ---- archive, COFF and Mach-O reading --------------------------------------------------------------

def ar_member_spans(data: bytes) -> list[tuple[str, int, int]]:
    """(name, start, end) of every object member's bytes in a GNU, BSD or MSVC ar archive; symbol
    tables and long-name tables left out. A Mach-O universal archive: see fat_slices."""
    if not data.startswith(b"!<arch>\n"):
        if data.startswith(b"!<thin>\n"):
            fail("a thin archive holds no objects: build without thin archives")
        fail("not an ar archive")
    members = []
    long_names = b""
    offset = 8
    while offset + 60 <= len(data):
        header = data[offset:offset + 60]
        if header[58:60] != b"`\n":
            fail(f"bad ar member header at {offset}")
        raw_name = header[:16].decode("latin-1").rstrip(" ")
        size = int(header[48:58].decode("ascii").strip() or "0")
        body_start = offset + 60
        start, end = body_start, body_start + size
        name = raw_name
        if raw_name.startswith("#1/"):
            # BSD: the name follows the header, inside the member's size
            length = int(raw_name[3:])
            name = data[start:start + length].split(b"\0", 1)[0].decode("utf-8", "replace")
            start += length
        elif raw_name == "//":
            long_names = data[start:end]
            name = None
        elif raw_name in ("/", "/SYM64/", "/SYM64") or raw_name.startswith("__.SYMDEF"):
            name = None
        elif raw_name.startswith("/") and raw_name[1:].isdigit():
            first = int(raw_name[1:])
            last = long_names.find(b"\n", first)
            entry = long_names[first:last if last >= 0 else len(long_names)]
            # GNU ends a long name with "/", MSVC with a NUL
            name = entry.split(b"\0", 1)[0].decode("utf-8", "replace").rstrip("/")
        elif raw_name.endswith("/"):
            name = raw_name[:-1]
        if name is not None:
            members.append((name, start, end))
        offset = body_start + size + (size & 1)
    return members


def ar_members(data: bytes) -> list[tuple[str, bytes]]:
    """(name, bytes) of every object member of an ar archive (ar_member_spans)."""
    return [(name, data[start:end]) for name, start, end in ar_member_spans(data)]


def fat_slices(data: bytes) -> list[tuple[int, bytes]]:
    """(cputype, bytes) of each slice of a Mach-O universal file, or [] when it is not one."""
    if len(data) < 8:
        return []
    magic = struct.unpack(">I", data[:4])[0]
    if magic not in (0xCAFEBABE, 0xCAFEBABF):
        return []
    count = struct.unpack(">I", data[4:8])[0]
    wide = magic == 0xCAFEBABF
    entry = 32 if wide else 20
    slices = []
    for index in range(count):
        at = 8 + index * entry
        if wide:
            cputype, _, offset, size = struct.unpack(">iiQQ", data[at:at + 24])
        else:
            cputype, _, offset, size = struct.unpack(">iiII", data[at:at + 16])
        slices.append((cputype, data[offset:offset + size]))
    return slices


def library_slices(path: Path) -> list[list[str]]:
    """The object member names of a static library: one list, or one per slice of a universal one."""
    data = path.read_bytes()
    slices = fat_slices(data)
    if slices:
        return [[name for name, _ in ar_members(sliced)] for _, sliced in slices]
    return [[name for name, _ in ar_members(data)]]


def library_members(path: Path) -> list[str]:
    """Every object member name of a static library, every slice of a universal one."""
    return [name for names in library_slices(path) for name in names]


def per_game_members(path: Path, per_game: list[str]) -> list[str]:
    """The member names of the per-game units' objects in the engine library: exactly one per unit
    (in each slice of a universal library), else the packaging fails (R6)."""
    chosen = []
    for names in library_slices(path):
        found = match_per_game(names, per_game)
        missing = [unit for unit, members in found.items() if not members]
        if missing:
            fail(f"the engine library {path} has no object of the per-game units {', '.join(missing)} (R6)")
        ambiguous = {unit: members for unit, members in found.items() if len(members) > 1}
        if ambiguous:
            fail(f"the engine library {path} has more than one member named as a per-game unit's object: {ambiguous}; "
                 "rename the source so its object name is unique in the library (R6)")
        for unit in per_game:
            if found[unit][0] not in chosen:
                chosen.append(found[unit][0])
    return chosen


BIGOBJ_CLASS = bytes.fromhex("c7a1bad1eebaa94baf20faf66aa4dcb8")


def coff_sections(data: bytes) -> tuple[list[tuple[str, bytes]], str]:
    """((section name, raw data)..., kind) of a COFF object: kind is coff, bigobj, import, or
    anonymous (an object of another kind: /GL's LTCG code among them)."""
    if len(data) >= 4 and data[:2] == b"\0\0" and data[2:4] == b"\xff\xff":
        version = struct.unpack("<H", data[4:6])[0]
        if version == 0:
            return [], "import"
        if len(data) >= 56 and data[12:28] == BIGOBJ_CLASS:
            count, symbols_at, symbol_count = struct.unpack("<III", data[44:56])
            header = 56
            section_size = 40
        else:
            return [], "anonymous"
        kind = "bigobj"
    else:
        if len(data) < 20:
            return [], "anonymous"
        count = struct.unpack("<H", data[2:4])[0]
        symbols_at, symbol_count = struct.unpack("<II", data[8:16])
        optional = struct.unpack("<H", data[16:18])[0]
        header = 20 + optional
        section_size = 40
        kind = "coff"
    strings_at = symbols_at + symbol_count * (20 if kind == "bigobj" else 18)
    sections = []
    for index in range(count):
        at = header + index * section_size
        raw = data[at:at + 8]
        name = raw.split(b"\0", 1)[0].decode("latin-1")
        if name.startswith("/") and name[1:].isdigit() and strings_at:
            start = strings_at + int(name[1:])
            end = data.find(b"\0", start)
            name = data[start:end].decode("latin-1")
        raw_size, raw_at = struct.unpack("<II", data[at + 16:at + 24])
        sections.append((name, data[raw_at:raw_at + raw_size] if raw_at else b""))
    return sections, kind


# CodeView (.debug$S) subsections and symbol records: an MSVC object compiled without /Z7 still has a
# .debug$S, holding only S_OBJNAME and S_COMPILE3 (the object's name and the compiler's flags)
DEBUG_S_SYMBOLS, DEBUG_S_LINES, DEBUG_S_INLINEELINES = 0xF1, 0xF2, 0xF6
HEADER_SYMBOLS = {0x1101, 0x1116, 0x113C, 0x114C, 0x1136, 0x1137}  # S_OBJNAME, S_COMPILE2/3, S_BUILDINFO, sections


def codeview_debug_records(section: bytes) -> list[str]:
    """What in a .debug$S section is debug information: line tables, inlinee lines, and symbol
    records other than the header every object carries (procedures, locals, types' UDTs)."""
    found = []
    if len(section) < 4 or struct.unpack("<I", section[:4])[0] != 4:
        return found
    at = 4
    while at + 8 <= len(section):
        kind, length = struct.unpack("<II", section[at:at + 8])
        body = section[at + 8:at + 8 + length]
        kind &= 0x7FFFFFFF
        if kind == DEBUG_S_LINES:
            found.append("line tables")
        elif kind == DEBUG_S_INLINEELINES:
            found.append("inlinee lines")
        elif kind == DEBUG_S_SYMBOLS:
            record = 0
            while record + 4 <= len(body):
                size, symbol = struct.unpack("<HH", body[record:record + 4])
                if symbol not in HEADER_SYMBOLS:
                    found.append(f"symbol record 0x{symbol:04x}")
                    break
                record += 2 + size
        at += 8 + length
        at += (-at) & 3
    return found


def windows_violations(path: Path) -> list[str]:
    """The members of a Windows static library with debug information (.debug$S, .debug$T) or
    /GL code: what a Windows archive must not hold (R1, D2)."""
    problems = []
    for name, body in ar_members(path.read_bytes()):
        sections, kind = coff_sections(body)
        if kind == "anonymous":
            problems.append(f"{path.name}({name}): an anonymous object (/GL link-time code is not binary-compatible across MSVC versions)")
        debug = sorted({section for section, _ in sections if section in (".debug$T", ".debug$P", ".debug$H")})
        for section, raw in sections:
            if section == ".debug$S":
                debug += [f".debug$S {what}" for what in sorted(set(codeview_debug_records(raw)))]
        if debug:
            problems.append(f"{path.name}({name}): {', '.join(debug)}")
    return problems


def is_bitcode(data: bytes) -> bool:
    return data[:4] == b"BC\xc0\xde" or data[:4] == b"\xde\xc0\x17\x0b"


# ---- the per-game units (R6) --------------------------------------------------------------------------

def per_game_member_names(source: str) -> set[str]:
    """The member names a per-game source's object may have in a library."""
    path = Path(source)
    return {path.name + ".o", path.name + ".obj", path.stem + ".o", path.stem + ".obj"}


def match_per_game(members: list[str], per_game: list[str]) -> dict[str, list[str]]:
    """{per-game source: the members that are its object} (member names may carry a path: lib.exe
    records CMakeFiles\\jasperengine.dir\\core\\pool\\ShaderPool.cpp.obj)."""
    found: dict[str, list[str]] = {}
    for source in per_game:
        names = per_game_member_names(source)
        found[source] = [member for member in members if re.split(r"[\\/]", member)[-1] in names]
    return found


def per_game_left(library: Path, per_game: list[str]) -> list[str]:
    """The per-game units a library still holds (R6, AC2's check)."""
    left = []
    for source, members in match_per_game(library_members(library), per_game).items():
        if members:
            left.append(f"{source} ({', '.join(sorted(set(members)))})")
    return left


# ---- running the tools --------------------------------------------------------------------------------

class Runner:
    def __init__(self, dry_run: bool):
        self.dry_run = dry_run
        self.commands: list[list[str]] = []

    def __call__(self, command: list[str], cwd: Path | None = None) -> None:
        self.commands.append([str(part) for part in command])
        if self.dry_run:
            print("would run: " + " ".join(_quote(str(part)) for part in command))
            return
        result = subprocess.run([str(part) for part in command], cwd=cwd, capture_output=True, text=True)
        if result.returncode != 0:
            fail(f"{' '.join(map(str, command))} failed ({result.returncode}):\n{result.stdout}{result.stderr}")

    def output(self, command: list[str]) -> str:
        if self.dry_run:
            return ""
        return subprocess.run([str(part) for part in command], check=True, capture_output=True, text=True).stdout


def _quote(part: str) -> str:
    return part if re.fullmatch(r"[\w@%+=:,./\\-]+", part) else "'" + part.replace("'", "'\\''") + "'"


def remove_members(platform: str, library: Path, members: list[str], tools: dict, run: Runner) -> None:
    """Takes members out of a static library with its platform's archiver."""
    if not members:
        return
    if platform == "windows":
        command = [tools["ar"], "/NOLOGO"] + [f"/REMOVE:{member}" for member in members] + [f"/OUT:{library}", str(library)]
        run(command)
        return
    if platform in ("macos", "ios"):
        slices = fat_slices(library.read_bytes()) if library.exists() else []
        if slices or (run.dry_run and platform == "macos"):
            archs = tools.get("archs") or []
            if not run.dry_run:
                archs = run.output([tools["lipo"], "-archs", str(library)]).split()
            thin = []
            for arch in archs:
                part = library.with_name(f"{library.stem}.{arch}{library.suffix}")
                run([tools["lipo"], str(library), "-thin", arch, "-output", str(part)])
                run([tools["ar"], "-d", str(part)] + members)
                run([tools["ranlib"], str(part)])
                thin.append(str(part))
            run([tools["lipo"], "-create"] + thin + ["-output", str(library)])
            for part in thin:
                if not run.dry_run:
                    Path(part).unlink()
            return
        run([tools["ar"], "-d", str(library)] + members)
        run([tools["ranlib"], str(library)])
        return
    run([tools["ar"], "d", str(library)] + members)
    run([tools["ranlib"] or tools["ar"], str(library)] if tools["ranlib"] else [tools["ar"], "s", str(library)])


# ---- ELF address-significance tables ---------------------------------------------------------------------

SHT_SYMTAB, SHT_SYMTAB_SHNDX, SHT_LLVM_ADDRSIG = 2, 18, 0x6FFF4C03


def elf_sections(obj: bytes) -> list[dict] | None:
    """The sections of a little-endian ELF object (name, type, offset, size, link, linkAt: where its
    sh_link is), or None when it is not one."""
    if len(obj) < 52 or obj[:4] != b"\x7fELF" or obj[5] != 1 or obj[4] not in (1, 2):
        return None
    wide = obj[4] == 2
    try:
        if wide:
            shoff, = struct.unpack_from("<Q", obj, 0x28)
            shentsize, shnum, shstrndx = struct.unpack_from("<HHH", obj, 0x3A)
        else:
            shoff, = struct.unpack_from("<I", obj, 0x20)
            shentsize, shnum, shstrndx = struct.unpack_from("<HHH", obj, 0x2E)
        if not shoff:
            return None

        def header(index: int) -> dict:
            at = shoff + index * shentsize
            name, kind = struct.unpack_from("<II", obj, at)
            if wide:
                offset, size = struct.unpack_from("<QQ", obj, at + 24)
                link, = struct.unpack_from("<I", obj, at + 40)
                return {"nameAt": name, "type": kind, "offset": offset, "size": size, "link": link, "linkAt": at + 40}
            offset, size, link = struct.unpack_from("<III", obj, at + 16)
            return {"nameAt": name, "type": kind, "offset": offset, "size": size, "link": link, "linkAt": at + 24}

        first = header(0)
        if shnum == 0:
            shnum = first["size"]           # over 0xff00 sections: the count is section 0's sh_size
        if shstrndx == 0xFFFF:
            shstrndx = first["link"]
        sections = [header(i) for i in range(shnum)]
        names = sections[shstrndx]
        for section in sections:
            start = names["offset"] + section["nameAt"]
            section["name"] = obj[start:obj.index(b"\0", start)]
        return sections
    except (struct.error, IndexError, ValueError):
        return None


def elf_symbol_keys(obj: bytes, sections: list[dict]) -> tuple[int, list[tuple]] | None:
    """(the symbol table's section index, a key per symbol: name, info, other, section name, value, size)."""
    tables = [i for i, s in enumerate(sections) if s["type"] == SHT_SYMTAB]
    if not tables:
        return None
    index = tables[0]
    table, strings = sections[index], sections[sections[index]["link"]]
    extended = next((s for s in sections if s["type"] == SHT_SYMTAB_SHNDX and s["link"] == index), None)
    wide = obj[4] == 2
    size = 24 if wide else 16
    keys = []
    for n in range(table["size"] // size):
        at = table["offset"] + n * size
        if wide:
            name, info, other, shndx, value, length = struct.unpack_from("<IBBHQQ", obj, at)
        else:
            name, value, length, info, other, shndx = struct.unpack_from("<IIIBBH", obj, at)
        if shndx == 0xFFFF and extended is not None:
            shndx, = struct.unpack_from("<I", obj, extended["offset"] + 4 * n)
        where = sections[shndx]["name"] if 0 < shndx < len(sections) and not 0xFF00 <= shndx <= 0xFFFF else shndx
        start = strings["offset"] + name
        keys.append((obj[start:obj.index(b"\0", start)], info, other, where, value, length))
    return index, keys


def uleb128_entries(data: bytes) -> list[tuple[int, int]]:
    """(value, bytes it took) of each ULEB128 in data."""
    entries, value, shift, length = [], 0, 0, 0
    for byte in data:
        value |= (byte & 0x7F) << shift
        shift += 7
        length += 1
        if not byte & 0x80:
            entries.append((value, length))
            value, shift, length = 0, 0, 0
    if length:
        fail("a truncated ULEB128 in .llvm_addrsig")
    return entries


def uleb128_padded(value: int, length: int) -> bytes:
    """value as a ULEB128 of exactly `length` bytes (continuation bytes of zero bits pad it)."""
    out = bytearray()
    for n in range(length):
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if n < length - 1 else 0))
    if value:
        fail(f"a symbol index does not fit the {length} byte(s) of its .llvm_addrsig entry")
    return bytes(out)


def restore_addrsig(before: bytes, library: Path) -> tuple[int, int]:
    """objcopy --strip-debug drops the debug sections' symbols, so it renumbers an object's symbol table;
    .llvm_addrsig, a list of symbol indices, would then name the wrong symbols, so objcopy (GNU's and
    LLVM's) leaves it with sh_link 0, and lld's --icf=safe ignores it ("conservatively ignores
    SHT_LLVM_ADDRSIG"): it folds nothing of that object, and a game linked against the archive is larger
    than one compiled from the same engine (S102 AC6). Each table is renumbered to the stripped symbol
    table, in place (an index only gets smaller, and a ULEB128 pads to its old length), and linked to it
    again. Returns (tables relinked, tables found)."""
    after = bytearray(library.read_bytes())
    old, new = ar_member_spans(before), ar_member_spans(bytes(after))
    if [name for name, _, _ in old] != [name for name, _, _ in new]:
        fail(f"{library.name}: the strip changed the archive's members")
    relinked = found = 0
    for (name, old_start, old_end), (_, new_start, new_end) in zip(old, new):
        original, stripped = before[old_start:old_end], bytes(after[new_start:new_end])
        old_sections, new_sections = elf_sections(original), elf_sections(stripped)
        if old_sections is None or new_sections is None:
            continue
        old_table = next((s for s in old_sections if s["type"] == SHT_LLVM_ADDRSIG), None)
        new_table = next((s for s in new_sections if s["type"] == SHT_LLVM_ADDRSIG), None)
        if old_table is None or new_table is None or not old_table["link"]:
            continue
        found += 1
        old_symbols, new_symbols = elf_symbol_keys(original, old_sections), elf_symbol_keys(stripped, new_sections)
        if old_symbols is None or new_symbols is None:
            fail(f"{library.name}({name}): .llvm_addrsig without a symbol table")
        index_of: dict[tuple, int] = {}
        for index, key in enumerate(new_symbols[1]):
            index_of.setdefault(key, index)   # (two symbols alike are one address: either index will do)
        content = bytearray()
        for value, length in uleb128_entries(original[old_table["offset"]:old_table["offset"] + old_table["size"]]):
            key = old_symbols[1][value] if value < len(old_symbols[1]) else None
            if key not in index_of:
                fail(f"{library.name}({name}): the address-significant symbol {key[0].decode() if key else value} is gone after the strip")
            content += uleb128_padded(index_of[key], length)
        if len(content) != new_table["size"]:
            fail(f"{library.name}({name}): .llvm_addrsig changed size in the strip")
        after[new_start + new_table["offset"]:new_start + new_table["offset"] + len(content)] = content
        after[new_start + new_table["linkAt"]:new_start + new_table["linkAt"] + 4] = struct.pack("<I", new_symbols[0])
        relinked += 1
    library.write_bytes(bytes(after))
    return relinked, found


def strip_debug(platform: str, library: Path, tools: dict, run: Runner) -> str:
    """Strips a library's debug information; returns what the archive keeps (debugInfo)."""
    if platform == "windows":
        return "none"  # compiled without /Z7 (checked: windows_violations)
    if platform in ("macos", "ios"):
        run([tools["strip"], "-S", str(library)])
        return "none"
    if platform == "web":
        return "names"  # wasm objects of a release tree carry no DWARF (--profiling-funcs at the link)
    members = ar_members(library.read_bytes()) if library.exists() else []
    if any(is_bitcode(body) for _, body in members):
        # ThinLTO bitcode (Android): its debug information is metadata no strip removes; CI's trees
        # compile line tables only (JASPERENGINE_DEBUG_INFO=lines)
        return "line-tables (bitcode)"
    before = library.read_bytes() if library.is_file() and not run.dry_run else None
    run([tools["objcopy"], "--strip-debug", str(library)])
    if before is not None:
        relinked, found = restore_addrsig(before, library)
        if found:
            print(f"package_enginelib: {library.name}: {relinked} of {found} address-significance tables relinked after the strip")
    return "none"


# ---- packaging ----------------------------------------------------------------------------------------

def sha256(path: Path) -> str:
    return package_player.sha256(path)


def read_manifest(tree: Path, config: str | None = None) -> dict:
    """What a player tree's configure wrote for its archive (engine/cmake/JasperEngineLibrary.cmake)."""
    directory = tree / "enginelib"
    if not (directory / "fingerprint.txt").is_file():
        fail(f"no {directory}/fingerprint.txt: configure the tree with JASPERENGINE_PLAYER=ON (or JASPERENGINE_ENGINELIB_MANIFEST=ON)")
    lists = sorted(directory.glob("libraries-*.txt"))
    if config:
        lists = [path for path in lists if path.name == f"libraries-{config}.txt"]
    elif len(lists) > 1:
        lists = [path for path in lists if path.name == "libraries-Release.txt"] or lists
    if not lists:
        fail(f"no {directory}/libraries-<config>.txt: generate the tree first")
    build = json.loads((directory / "build.json").read_text(encoding="utf-8"))
    platform_name = effective_platform_name(build)
    libraries = []
    for line in lists[0].read_text(encoding="utf-8").splitlines():
        if line.strip():
            target, path = line.split("\t", 1)
            for variable in ("${EFFECTIVE_PLATFORM_NAME}", "$(EFFECTIVE_PLATFORM_NAME)"):
                path = path.replace(variable, platform_name)
            libraries.append((target, Path(path)))
    if not libraries or libraries[0][0] != "jasperengine":
        fail(f"{lists[0]} does not start with the engine library")
    per_game = [line for line in (directory / "per-game.txt").read_text(encoding="utf-8").splitlines() if line.strip()]
    # the platform main and launcher sources: the game executable's own, never in a library (R6)
    game_units = []
    if (directory / "game-units.txt").is_file():
        game_units = [line for line in (directory / "game-units.txt").read_text(encoding="utf-8").splitlines() if line.strip()]
    prefab = []
    if (directory / "android-prefab.txt").is_file():
        for line in (directory / "android-prefab.txt").read_text(encoding="utf-8").splitlines():
            if line.strip():
                target, location, includes, links = (line.split("\t") + ["", "", ""])[:4]
                prefab.append({"target": target, "location": location, "includes": [p for p in includes.split(",") if p],
                               "links": [p for p in links.split(",") if p]})
    return {"dir": directory, "libraries": libraries, "build": build, "perGame": per_game, "gameUnits": game_units, "prefab": prefab,
            "fingerprint": (directory / "fingerprint.sha256").read_text(encoding="utf-8").strip()}


def effective_platform_name(build: dict) -> str:
    """What Xcode puts for ${EFFECTIVE_PLATFORM_NAME}, which the Xcode generator's library paths keep
    (Release${EFFECTIVE_PLATFORM_NAME}/libsokol.a): -iphoneos, -iphonesimulator; nothing for macOS."""
    sdk = Path(build.get("osxSysroot") or "").name.lower()
    sdk = re.sub(r"[0-9.]*\.sdk$", "", sdk)
    return f"-{sdk}" if sdk and sdk != "macosx" else ""


def library_name(platform: str, target: str) -> str:
    return f"{target}.lib" if platform == "windows" else f"lib{target}.a"


def tools_of(build: dict, overrides: dict, platform: str) -> dict:
    tools = {"ar": build.get("ar") or "ar", "ranlib": build.get("ranlib") or "", "objcopy": build.get("objcopy") or "objcopy",
             "strip": build.get("strip") or "strip", "lipo": "lipo", "libtool": "libtool", "xcodebuild": "xcodebuild",
             "cc": build.get("cCompiler") or "cc"}
    if platform in ("macos", "ios"):
        tools["archs"] = [arch for arch in (build.get("osxArchitectures") or "").split(";") if arch]
    tools.update(overrides)
    return tools


def stage_libraries(args, manifest: dict, target_dir: Path, tools: dict, run: Runner, symbols_dir: Path | None) -> tuple[list[str], str]:
    """Copies a tree's libraries into target_dir, the per-game units out of the engine's, stripped;
    returns (the library files, debugInfo)."""
    target_dir.mkdir(parents=True, exist_ok=True)
    names = []
    debug_info = "none"
    for target, source in manifest["libraries"]:
        if not source.is_file() and not args.dry_run:
            fail(f"no {source}: build the tree's libraries first (cmake --build <tree> --target jasperengine-enginelib)")
        name = library_name(args.platform, target)
        destination = target_dir / name
        if source.is_file():
            shutil.copy2(source, destination)
        names.append(name)
        if target == "jasperengine":
            if destination.is_file():
                members = per_game_members(destination, manifest["perGame"])
            else:
                members = sorted({re.sub(r"\.(cpp|mm|c)$", "", Path(unit).name) + ".cpp.o" for unit in manifest["perGame"]})
            remove_members(args.platform, destination, members, tools, run)
        if symbols_dir is not None and destination.is_file():
            symbols_dir.mkdir(parents=True, exist_ok=True)
            shutil.copy2(destination, symbols_dir / name)
        if args.platform == "ios":
            continue  # merged and stripped per SDK below
        debug_info = strip_debug(args.platform, destination, tools, run)
    for name in ("fingerprint.txt", "compiler.txt"):
        shutil.copy2(manifest["dir"] / name, target_dir / name)
    return names, debug_info


def gradle_version(coordinate: str) -> str:
    text = GRADLE.read_text(encoding="utf-8") if GRADLE.is_file() else ""
    found = re.search(re.escape(coordinate) + r":([0-9][^'\"\s]*)", text)
    return found.group(1) if found else ""


def stage_android(args, manifest: dict, runtime: Path, tools: dict, run: Runner) -> dict:
    """GameActivity's and Swappy's static libraries and headers (S103 R4), and the stub library of
    S103 R8's template build; returns enginelib-info.json's prefab record."""
    record = {}
    for entry in manifest["prefab"]:
        if entry["target"] not in PREFAB_PACKAGES:
            continue
        package, library, coordinate = PREFAB_PACKAGES[entry["target"]]
        root = runtime / "android/prefab" / package
        source = Path(entry["location"])
        if not source.is_file() and not args.dry_run:
            fail(f"no {source} ({entry['target']}): the tree's prefab package is gone")
        (root / "lib").mkdir(parents=True, exist_ok=True)
        if source.is_file():
            shutil.copy2(source, root / "lib" / f"lib{library}.a")
        for include in entry["includes"]:
            if Path(include).is_dir():
                shutil.copytree(include, root / "include", dirs_exist_ok=True)
        (root / "include").mkdir(parents=True, exist_ok=True)
        (root / "links.txt").write_text("".join(f"{link}\n" for link in entry["links"]), encoding="utf-8")
        record[package] = {"coordinate": coordinate, "version": gradle_version(coordinate),
                           "sha256": sha256(root / "lib" / f"lib{library}.a") if (root / "lib" / f"lib{library}.a").is_file() else ""}
    missing = [PREFAB_PACKAGES[target][0] for target in PREFAB_PACKAGES if PREFAB_PACKAGES[target][0] not in record]
    if missing:
        fail(f"the Android tree found no {', '.join(missing)} (enginelib/android-prefab.txt; S103 R4)")
    # a valid shared library of the right ABI with nothing in it: the template's jniLibs stand-in
    stub = runtime / "android/stub/libjasperengine-android.so"
    stub.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        empty = Path(temp) / "stub.c"
        empty.write_text("/* S103 R8: the template build's stand-in for the game's library */\n", encoding="utf-8")
        target = manifest["build"].get("cCompilerTarget")
        command = [tools["cc"]] + ([f"--target={target}"] if target else []) + [
            "-shared", "-nostdlib", "-Wl,-soname,libjasperengine-android.so", "-Wl,-z,max-page-size=16384", "-o", str(stub), str(empty)]
        run(command)
    return record


def stage_ios(args, device: dict, simulator: dict, runtime: Path, tools: dict, run: Runner, symbols: Path | None) -> str:
    """Both SDKs' libraries merged per SDK and stripped, as lib/JasperEngine.xcframework."""
    lib = runtime / "lib"
    merged = []
    for sdk, manifest in (("iphoneos", device), ("iphonesimulator", simulator)):
        staging = runtime / f".ios-{sdk}"
        names, _ = stage_libraries(args, manifest, staging, tools, run, symbols / sdk if symbols else None)
        output = staging / "libJasperEngine.a"
        run([tools["libtool"], "-static", "-o", str(output)] + [str(staging / name) for name in names])
        run([tools["strip"], "-S", str(output)])
        merged.append(output)
        lib.mkdir(parents=True, exist_ok=True)
        shutil.copy2(manifest["dir"] / "fingerprint.txt", lib / ("fingerprint.txt" if sdk == "iphoneos" else "fingerprint-simulator.txt"))
    
        if sdk == "iphoneos":
            shutil.copy2(manifest["dir"] / "compiler.txt", lib / "compiler.txt")
    run([tools["xcodebuild"], "-create-xcframework"] + sum((["-library", str(path)] for path in merged), []) +
        ["-output", str(lib / "JasperEngine.xcframework")])
    if not args.dry_run:
        for sdk in ("iphoneos", "iphonesimulator"):
            shutil.rmtree(runtime / f".ios-{sdk}", ignore_errors=True)
    return "none"


def toolchain_record(platform: str, build: dict, xcode: str) -> dict:
    """D3's toolchain: what built the archive and what the user's build may use (R8)."""
    compiler = build.get("compilerVersion", "")
    record = {"kind": "", "version": compiler, "linkerMin": compiler}
    if platform == "windows":
        minor = (compiler.split(".") + ["0", "0"])[1]
        record.update(kind="msvc", linkerMin=f"14.{minor}")
        if build.get("msvcToolset"):
            record["toolset"] = build["msvcToolset"]
    elif platform in ("macos", "ios"):
        record.update(kind="appleclang", deploymentTarget=build.get("osxDeploymentTarget", ""))
        if xcode:
            record["xcode"] = xcode
    elif platform == "android":
        record.update(kind="ndk", ndk=build.get("ndkRevision", ""))
    elif platform == "web":
        record.update(kind="emsdk", emsdk=build.get("emsdkVersion", ""))
    elif build.get("linuxToolchain"):
        record.update(kind="linux-clang", toolchainRevision=build["linuxToolchain"], glibcFloor="2.35")
    else:
        record.update(kind=build.get("compilerId", "").lower() or "system")
    return record


def archive_id(args) -> str:
    variant = package_player.variant_of(args.variant)
    arch = args.arch
    if args.platform == "android":
        if args.abi not in ANDROID_ARCH:
            fail(f"--abi is one of {', '.join(ANDROID_ARCH)} for android")
        arch = ANDROID_ARCH[args.abi]
    return f"{args.platform}-{arch}-{args.backend}-{args.flavour}" + (f"-{variant['suffix']}" if variant["suffix"] else "")


def write_zip(source: Path, archive: Path, skip_top: tuple[str, ...] = ()) -> None:
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zipped:
        for path in sorted(source.rglob("*")):
            relative = path.relative_to(source)
            if path.is_symlink() or path.is_dir() or relative.parts[0] in skip_top:
                continue
            entry = zipfile.ZipInfo.from_file(path, relative.as_posix())
            entry.compress_type = zipfile.ZIP_DEFLATED
            with path.open("rb") as stream:
                zipped.writestr(entry, stream.read())


def check_runtime(runtime: Path, platform: str, info: dict) -> list[str]:
    """AC2's checks of an archive's contents: no per-game unit (R6), no Windows debug information
    or /GL code (R1, D2), every file's sha256 as recorded."""
    problems = []
    per_game = info.get("perGameUnits", [])
    libraries = sorted(runtime.glob("lib*/*"))
    if platform == "ios":
        libraries = sorted(runtime.glob("lib/JasperEngine.xcframework/*/libJasperEngine.a"))
    for library in libraries:
        if library.suffix not in (".a", ".lib") or not library.is_file():
            continue
        if library.name in (library_name(platform, "jasperengine"), "libJasperEngine.a"):
            left = per_game_left(library, per_game)
            if left:
                problems.append(f"{library.relative_to(runtime)} holds per-game units (R6): {'; '.join(left)}")
        if platform == "windows":
            problems += windows_violations(library)
    for relative, record in info.get("files", {}).items():
        path = runtime / relative
        if not path.is_file():
            problems.append(f"{relative} is listed but missing")
        elif sha256(path) != record["sha256"] or path.stat().st_size != record["size"]:
            problems.append(f"{relative} differs from its recorded sha256")
    return problems


def check_sizes(archives: list[Path], budget_mb: float) -> list[str]:
    problems = []
    for archive in archives:
        size = archive.stat().st_size
        if not archive.name.endswith("-symbols.zip") and size > budget_mb * 1024 * 1024:
            problems.append(f"{archive.name} is {size / 1048576:.1f} MB zipped, over R14's {budget_mb:g} MB")
        if size > ASSET_LIMIT:
            problems.append(f"{archive.name} is {size / 1048576:.1f} MB, over AC2's 1.5 GB per asset")
    return problems


def package(args) -> Path:
    variant = package_player.variant_of(args.variant)
    if variant["suffix"] and args.flavour != "release":
        fail(f"--variant {args.variant}: a development archive is always the full one")
    archive = archive_id(args)
    out = Path(args.out)
    runtime = out / archive
    temp = out / f".{archive}.packaging"
    shutil.rmtree(temp, ignore_errors=True)
    temp.mkdir(parents=True)
    run = Runner(args.dry_run)
    overrides = dict(item.split("=", 1) for item in args.tool)
    keep_symbols = args.platform != "windows"
    symbols = temp / "symbols" if keep_symbols else None
    try:
        manifest = read_manifest(Path(args.build))
        build = manifest["build"]
        tools = tools_of(build, overrides, args.platform)
        configurations = {}
        prefab = {}
        if args.platform == "ios":
            if not args.build_sim:
                fail("--build-sim (the iphonesimulator tree) is required for ios")
            debug_info = stage_ios(args, manifest, read_manifest(Path(args.build_sim)), temp, tools, run, symbols)
        else:
            _, debug_info = stage_libraries(args, manifest, temp / "lib", tools, run, symbols / "lib" if symbols else None)
            if args.platform == "web" and args.build_mt:
                mt = read_manifest(Path(args.build_mt))
                stage_libraries(args, mt, temp / "lib-mt", tools_of(mt["build"], overrides, "web"), run,
                                symbols / "lib-mt" if symbols else None)
                configurations["mt"] = {"lib": "lib-mt", "fingerprint": mt["fingerprint"], "cmake": ["-DEMSCRIPTEN_THREAD_SUPPORT=ON"]}
            if args.platform == "android":
                prefab = stage_android(args, manifest, temp, tools, run)
        engine_version = args.engine_version or package_player.engine_version()
        lto = {"kind": build.get("lto") or "none"}
        if build.get("ltoFat") in ("ON", "1", "TRUE"):
            lto["fat"] = True
        info = {
            "schemaVersion": SCHEMA_VERSION,
            "id": archive,
            "platform": args.platform,
            "arch": archive.split("-")[1],
            "engineVersion": engine_version,
            "gitSha": package_player.git_sha(),
            "flavour": args.flavour,
            "variant": variant["name"],
            "modules": list(variant["modules"]),
            "backend": args.backend,
            "buildType": build.get("buildType", ""),
            "cxxStandard": int(build.get("cxxStandard") or 20),
            "toolchain": toolchain_record(args.platform, build, args.xcode_version or xcode_version(run, args.platform)),
            "lto": lto,
            "fingerprint": manifest["fingerprint"],
            "perGameUnits": manifest["perGame"] + [unit for unit in manifest["gameUnits"] if unit not in manifest["perGame"]],
            "debugInfo": debug_info,
            "cmakeCache": build.get("cmakeCache", {}),
        }
        if args.platform == "android":
            info["abi"] = args.abi
            info["prefab"] = prefab
        if configurations:
            info["configurations"] = configurations
        # Both copies of the renderer (stripped and unstripped) include the mask table.
        package_player.copy_file(package_player.CORTAO_LICENSE, temp / "licenses" / package_player.CORTAO_LICENSE_NAME)
        if symbols:
            package_player.copy_file(package_player.CORTAO_LICENSE, symbols / "licenses" / package_player.CORTAO_LICENSE_NAME)
        files = {}
        for path in sorted(temp.rglob("*")):
            relative = path.relative_to(temp)
            if path.is_file() and not path.is_symlink() and relative.parts[0] != "symbols":
                files[relative.as_posix()] = {"sha256": sha256(path), "size": path.stat().st_size}
        info["files"] = files
        (temp / "enginelib-info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
        if not args.dry_run:
            problems = check_runtime(temp, args.platform, info)
            if problems:
                fail("the archive breaks AC2:\n  " + "\n  ".join(problems))
        shutil.rmtree(runtime, ignore_errors=True)
        os.replace(temp, runtime)
    finally:
        shutil.rmtree(temp, ignore_errors=True)
    print(f"enginelib: {runtime}")
    if args.zip and not args.dry_run:
        zip_dir = Path(args.zip)
        zip_dir.mkdir(parents=True, exist_ok=True)
        made = [zip_dir / f"jasperengine-enginelib-{archive}-{info['engineVersion']}.zip"]
        write_zip(runtime, made[0], skip_top=("symbols",))
        print(f"archive: {made[0]} sha256 {sha256(made[0])} size {made[0].stat().st_size}")
        if (runtime / "symbols").is_dir():
            made.append(zip_dir / f"jasperengine-enginelib-{archive}-{info['engineVersion']}-symbols.zip")
            write_zip(runtime / "symbols", made[1])
            print(f"symbols: {made[1]} size {made[1].stat().st_size}")
        problems = check_sizes(made, args.size_budget_mb)
        if problems:
            fail("\n  ".join(problems))
    return runtime


def xcode_version(run: Runner, platform: str) -> str:
    if platform not in ("macos", "ios") or run.dry_run or shutil.which("xcodebuild") is None:
        return ""
    first = run.output(["xcodebuild", "-version"]).splitlines()
    return first[0].replace("Xcode", "").strip() if first else ""


def check_archive(zip_path: Path, budget_mb: float) -> int:
    """--check: AC2's checks of a made archive."""
    with tempfile.TemporaryDirectory() as temp:
        with zipfile.ZipFile(zip_path) as zipped:
            for name in zipped.namelist():
                if name.startswith("/") or ".." in Path(name).parts:
                    fail(f"{zip_path.name}: unsafe entry {name}")
            zipped.extractall(temp)
        info = json.loads((Path(temp) / "enginelib-info.json").read_text(encoding="utf-8"))
        if info.get("schemaVersion") != SCHEMA_VERSION:
            fail(f"{zip_path.name}: schemaVersion {info.get('schemaVersion')} (this script writes {SCHEMA_VERSION})")
        problems = check_runtime(Path(temp), info["platform"], info) + check_sizes([zip_path], budget_mb)
    for problem in problems:
        print(f"FAIL {problem}")
    if not problems:
        print(f"ok   {zip_path.name}: no per-game unit, {'no debug information, ' if info['platform'] == 'windows' else ''}"
              f"{zip_path.stat().st_size / 1048576:.1f} MB")
    return 1 if problems else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--platform", choices=["windows", "linux", "macos", "android", "ios", "web"])
    parser.add_argument("--arch")
    parser.add_argument("--abi", help="android: the ABI of the tree (arm64-v8a, armeabi-v7a, x86_64)")
    parser.add_argument("--backend")
    parser.add_argument("--flavour", choices=["release", "development"])
    parser.add_argument("--variant", default="full", help="the release variant the tree was built for (engine/player/variants.json)")
    parser.add_argument("--build", help="the player's CMake tree (ios: the iphoneos one; web: the single-thread one)")
    parser.add_argument("--build-mt", help="web: the pthreads player's tree")
    parser.add_argument("--build-sim", help="ios: the iphonesimulator player's tree")
    parser.add_argument("--out", help="the directory the archive goes into (<out>/<id>/)")
    parser.add_argument("--zip", help="also write the archive's zips into this directory")
    parser.add_argument("--engine-version", help="default: JASPERENGINE_EDITOR_VERSION, JASPERENGINE_VERSION, else git describe")
    parser.add_argument("--xcode-version", help="macos, ios: the Xcode that built the tree (default: xcodebuild -version)")
    parser.add_argument("--tool", action="append", default=[], metavar="NAME=PATH",
                        help="override a tool: ar, ranlib, objcopy, strip, lipo, libtool, xcodebuild, cc")
    parser.add_argument("--size-budget-mb", type=float, default=SIZE_BUDGET_MB, help="R14's budget of a zipped archive")
    parser.add_argument("--dry-run", action="store_true", help="print the tool commands instead of running them")
    parser.add_argument("--check", metavar="ZIP", help="run AC2's checks on a made archive and exit")
    args = parser.parse_args(argv)
    if args.check:
        return check_archive(Path(args.check), args.size_budget_mb)
    for required in ("platform", "arch", "backend", "flavour", "build", "out"):
        if getattr(args, required) is None:
            parser.error(f"--{required.replace('_', '-')} is required")
    package(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
