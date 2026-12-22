#!/usr/bin/env python3
"""Release binaries have no symbols (docs/specs/content-bundles.md R60).

Fails when a release binary has a symbol table (ELF .symtab, a COFF symbol table, Mach-O local
symbols), debug information (DWARF sections, stabs, COFF or embedded CodeView debug entries; a PDB
reference and .gnu_debuglink are fine), or exports what its platform's loader does not need
(engine/platform/release-exports.txt, the list the editor's check embeds: editor/export/BinarySymbols.cpp
applies the same rules to every build it makes). Reads ELF (32/64, either byte order), PE/COFF and
Mach-O (universal ones slice by slice) itself, so it checks any platform's binaries on any host.

    python3 -I tools/ci/check_stripped.py PATH...    # files, directories, .zip player archives, .apk/.aab
    python3 -I tools/ci/check_stripped.py --self-test

A directory or archive is searched for binaries (by their magic); split symbols (symbols/, .debug,
.dSYM, .pdb, .dbg, *-symbols.zip) are not shipped and are left out, and so is a Development player
runtime (player-info.json "flavour": "development", R62). Exit 1 when a binary fails, or when nothing
was checked (a path without a release binary is not a pass); 2 on bad arguments.
"""

from __future__ import annotations

import io
import json
import re
import struct
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXPORTS = ROOT / "engine/platform/release-exports.txt"
ANDROID_EXPORTS_MAP = ROOT / "engine/platform/android/exports.map"
FIXTURES = ROOT / "editor/tests/fixtures/binary-symbols"
PLATFORMS = ("linux", "android", "windows", "apple")
# a table no real binary comes near: a corrupt count cannot make the check run for hours
MAX_ENTRIES = 1 << 24
SPLIT_SYMBOLS = (".debug", ".pdb", ".dbg")


class Malformed(Exception):
    pass


def parse_exports(text: str) -> list[tuple[str, str, str]]:
    """release-exports.txt: (platform, binary, symbol) per line; ValueError names a bad line."""
    entries = []
    for number, line in enumerate(text.splitlines(), 1):
        words = line.split("#", 1)[0].split()
        if not words:
            continue
        if len(words) != 3:
            raise ValueError(f"line {number}: needs <platform> <binary> <symbol>")
        if words[0] not in PLATFORMS:
            raise ValueError(f"line {number}: the platform is linux, android, windows or apple (got {words[0]})")
        entries.append((words[0], words[1], words[2]))
    return entries


class Reader:
    """Bounds-checked reads: past the end raises Malformed, which check() reports."""

    def __init__(self, data: bytes, little: bool = True):
        self.data, self.little = data, little

    def need(self, at: int, size: int, what: str) -> None:
        if at < 0 or size < 0 or at + size > len(self.data):
            raise Malformed(f"{what} lies past the end of the file")

    def _unpack(self, fmt: str, at: int) -> int:
        size = struct.calcsize(fmt)
        self.need(at, size, "a header field")
        return struct.unpack_from(("<" if self.little else ">") + fmt, self.data, at)[0]

    def u8(self, at: int) -> int:
        return self._unpack("B", at)

    def u16(self, at: int) -> int:
        return self._unpack("H", at)

    def u32(self, at: int) -> int:
        return self._unpack("I", at)

    def u64(self, at: int) -> int:
        return self._unpack("Q", at)

    def name(self, at: int, limit: int) -> str:
        limit = min(limit, len(self.data))
        if at >= limit:
            raise Malformed("a name lies outside its string table")
        end = self.data.find(b"\0", at, limit)
        return self.data[at:limit if end < 0 else end].decode("utf-8", "replace")

    def fixed_name(self, at: int, size: int) -> str:
        self.need(at, size, "a name")
        return self.data[at:at + size].split(b"\0", 1)[0].decode("utf-8", "replace")


def is_debug_section(name: str) -> bool:
    return name.startswith((".debug", ".zdebug", ".stab")) or name in (".gdb_index", ".gnu_debugdata")


def read_elf(b: Reader, report: dict) -> None:
    report.update(format="ELF", platform="linux")
    elf_class, encoding = b.u8(4), b.u8(5)
    if elf_class not in (1, 2) or encoding not in (1, 2):
        raise Malformed("an unknown ELF class or byte order")
    is64 = elf_class == 2
    e = Reader(b.data, encoding == 1)
    e.need(0, 64 if is64 else 52, "the ELF header")
    elf_type, machine = e.u16(16), e.u16(18)
    phoff = e.u64(32) if is64 else e.u32(28)
    shoff = e.u64(40) if is64 else e.u32(32)
    phentsize, phnum = e.u16(54 if is64 else 42), e.u16(56 if is64 else 44)
    shentsize = e.u16(58 if is64 else 46)
    shnum, shstrndx = e.u16(60 if is64 else 48), e.u16(62 if is64 else 50)

    interpreter = False
    if phnum:
        if phentsize < (56 if is64 else 32):
            raise Malformed("program headers smaller than the format's")
        for i in range(phnum):
            ph = phoff + i * phentsize
            e.need(ph, phentsize, "a program header")
            if e.u32(ph) != 3:  # PT_INTERP
                continue
            interpreter = True
            offset = e.u64(ph + 8) if is64 else e.u32(ph + 4)
            size = e.u64(ph + 32) if is64 else e.u32(ph + 16)
            e.need(offset, size, "the interpreter path")
            if "/system/bin/linker" in e.name(offset, offset + size):
                report["platform"] = "android"
    report["executable"] = elf_type == 2 or (elf_type == 3 and interpreter)

    if shoff == 0:
        raise Malformed("no section headers (the check reads them)")
    if shentsize < (64 if is64 else 40):
        raise Malformed("section headers smaller than the format's")
    e.need(shoff, shentsize, "the section headers")
    if shnum == 0:
        shnum = e.u64(shoff + 32) if is64 else e.u32(shoff + 20)
    if shstrndx == 0xFFFF:
        shstrndx = e.u32(shoff + (40 if is64 else 24))
    if shnum > 0xFFFFFF:
        raise Malformed("an impossible section count")
    e.need(shoff, shnum * shentsize, "the section headers")
    sections = []
    for i in range(shnum):
        sh = shoff + i * shentsize
        sections.append({
            "name": e.u32(sh), "type": e.u32(sh + 4),
            "offset": e.u64(sh + 24) if is64 else e.u32(sh + 16),
            "size": e.u64(sh + 32) if is64 else e.u32(sh + 20),
            "link": e.u32(sh + (40 if is64 else 24)),
            "entsize": e.u64(sh + 56) if is64 else e.u32(sh + 36),
        })
    if shstrndx >= len(sections):
        raise Malformed("no section name table")
    names = sections[shstrndx]
    e.need(names["offset"], names["size"], "the section name table")
    for s in sections:
        if s["type"] == 0:
            continue
        name = e.name(names["offset"] + s["name"], names["offset"] + names["size"])
        if s["type"] == 2:  # SHT_SYMTAB
            report["has_symbol_table"] = True
        if is_debug_section(name):
            report["debug_sections"].append(name)
        if name == ".note.android.ident":
            report["platform"] = "android"

    copy_type = {62: 5, 3: 5, 183: 1024, 40: 20}.get(machine, 0)
    for index, symbols in enumerate(sections):
        if symbols["type"] != 11:  # SHT_DYNSYM
            continue
        entry = 24 if is64 else 16
        if symbols["entsize"] != entry:
            raise Malformed(".dynsym entries of the wrong size")
        if symbols["link"] >= len(sections):
            raise Malformed(".dynsym names no string table")
        strings = sections[symbols["link"]]
        e.need(symbols["offset"], symbols["size"], ".dynsym")
        e.need(strings["offset"], strings["size"], ".dynstr")
        count = symbols["size"] // entry
        if count > MAX_ENTRIES:
            raise Malformed("an impossible .dynsym size")
        # the targets of copy relocations: a library's data the loader copies into the executable
        copied = set()
        for relocations in sections:
            if relocations["type"] not in (4, 9) or relocations["link"] != index or not copy_type:
                continue
            size = (24 if is64 else 12) if relocations["type"] == 4 else (16 if is64 else 8)
            e.need(relocations["offset"], relocations["size"], "a relocation table")
            if relocations["size"] // size > MAX_ENTRIES:
                raise Malformed("an impossible relocation table size")
            for r in range(relocations["size"] // size):
                at = relocations["offset"] + r * size
                info = e.u64(at + 8) if is64 else e.u32(at + 4)
                kind, symbol = (info & 0xFFFFFFFF, info >> 32) if is64 else (info & 0xFF, info >> 8)
                if kind == copy_type:
                    copied.add(symbol)
        for i in range(1, count):
            at = symbols["offset"] + i * entry
            name_offset = e.u32(at)
            info, other = e.u8(at + (4 if is64 else 12)), e.u8(at + (5 if is64 else 13))
            section_index = e.u16(at + (6 if is64 else 14))
            binding, visibility = info >> 4, other & 3
            if section_index == 0 or binding not in (1, 2, 10) or visibility in (1, 2) or i in copied:
                continue
            report["exported_symbols"].append(e.name(strings["offset"] + name_offset, strings["offset"] + strings["size"]))


def read_pe(b: Reader, report: dict) -> None:
    report.update(format="PE", platform="windows")
    pe = b.u32(0x3C)
    b.need(pe, 24, "the PE header")
    if b.data[pe:pe + 4] != b"PE\0\0":
        raise Malformed("no PE signature")
    coff = pe + 4
    section_count = b.u16(coff + 2)
    symbol_table, symbol_count = b.u32(coff + 8), b.u32(coff + 12)
    optional_size, characteristics = b.u16(coff + 16), b.u16(coff + 18)
    report["executable"] = not characteristics & 0x2000  # IMAGE_FILE_DLL
    if symbol_table and symbol_count:
        report["has_symbol_table"] = True
    optional = coff + 20
    magic = b.u16(optional)
    if magic not in (0x10B, 0x20B):
        raise Malformed("an unknown optional header")
    plus = magic == 0x20B
    directory_count = b.u32(optional + (108 if plus else 92))
    directories = optional + (112 if plus else 96)
    sections = []
    for i in range(section_count):
        at = optional + optional_size + i * 40
        name = b.fixed_name(at, 8)
        if len(name) > 1 and name[0] == "/" and symbol_table:
            strings = symbol_table + symbol_count * 18
            digits = re.match(r"\d*", name[1:]).group(0)
            offset = int(digits) if digits else 0
            strings_size = b.u32(strings)
            if offset < strings_size:
                name = b.name(strings + offset, strings + strings_size)
        if is_debug_section(name):
            report["debug_sections"].append(name)
        sections.append((b.u32(at + 8), b.u32(at + 12), b.u32(at + 16), b.u32(at + 20)))

    def offset_of(rva: int) -> int:
        for virtual_size, virtual_address, raw_size, raw_offset in sections:
            if virtual_address <= rva < virtual_address + max(virtual_size, raw_size):
                return raw_offset + rva - virtual_address
        raise Malformed("an address outside every section")

    def directory(index: int) -> tuple[int, int]:
        if index >= directory_count:
            return 0, 0
        return b.u32(directories + index * 8), b.u32(directories + index * 8 + 4)

    rva, size = directory(0)
    if rva and size:
        at = offset_of(rva)
        base, function_count, name_count = b.u32(at + 16), b.u32(at + 20), b.u32(at + 24)
        if function_count > MAX_ENTRIES or name_count > MAX_ENTRIES:
            raise Malformed("an impossible export count")
        named = set()
        if name_count:
            names_at, ordinals_at = offset_of(b.u32(at + 32)), offset_of(b.u32(at + 36))
            for i in range(name_count):
                report["exported_symbols"].append(b.name(offset_of(b.u32(names_at + i * 4)), len(b.data)))
                named.add(b.u16(ordinals_at + i * 2))
        if function_count:
            functions_at = offset_of(b.u32(at + 28))
            for i in range(function_count):
                if i not in named and b.u32(functions_at + i * 4):
                    report["exported_symbols"].append(f"#{base + i}")

    rva, size = directory(6)
    if rva and size:
        at = offset_of(rva)
        if size // 28 > MAX_ENTRIES:
            raise Malformed("an impossible debug directory size")
        for i in range(size // 28):
            entry = at + i * 28
            kind, data_size, data_offset = b.u32(entry + 12), b.u32(entry + 16), b.u32(entry + 24)
            if kind == 1:
                report["debug_sections"].append("debug directory: COFF symbols")
            elif kind == 2:
                b.need(data_offset, max(data_size, 4), "a CodeView record")
                signature = b.data[data_offset:data_offset + 4].decode("latin-1")
                if signature not in ("RSDS", "NB10"):
                    report["debug_sections"].append(f"debug directory: embedded CodeView ({signature})")


def read_mach_slice(whole: Reader, base: int, slice_size: int, report: dict) -> None:
    whole.need(base, slice_size, "a Mach-O slice")
    data = whole.data[base:base + slice_size]
    magic = Reader(data).u32(0)
    if magic == 0xFEEDFACE:
        little, is64 = True, False
    elif magic == 0xFEEDFACF:
        little, is64 = True, True
    elif magic == 0xCEFAEDFE:
        little, is64 = False, False
    elif magic == 0xCFFAEDFE:
        little, is64 = False, True
    else:
        raise Malformed("a slice that is not a Mach-O image")
    m = Reader(data, little)
    report["executable"] = m.u32(12) == 2  # MH_EXECUTE
    command_count = m.u32(16)
    if command_count > 65536:
        raise Malformed("an impossible load command count")
    at = 32 if is64 else 28
    symtab = None
    for _ in range(command_count):
        command, size = m.u32(at), m.u32(at + 4)
        if size < 8:
            raise Malformed("a load command smaller than its header")
        m.need(at, size, "a load command")
        if command == 0x2:  # LC_SYMTAB
            symtab = (m.u32(at + 8), m.u32(at + 12), m.u32(at + 16), m.u32(at + 20))
        elif command in (0x1, 0x19):  # LC_SEGMENT, LC_SEGMENT_64
            segment64 = command == 0x19
            segment = m.fixed_name(at + 8, 16)
            section_count = m.u32(at + (64 if segment64 else 48))
            section_size = 80 if segment64 else 68
            first = at + (72 if segment64 else 56)
            if first + section_count * section_size > at + size:
                raise Malformed("sections past their segment command")
            for s in range(section_count):
                section = m.fixed_name(first + s * section_size, 16)
                if segment == "__DWARF" or section.startswith("__debug_"):
                    report["debug_sections"].append(f"{segment},{section}")
        at += size
    if symtab is None:
        return
    symbol_offset, symbol_count, string_offset, string_size = symtab
    entry = 16 if is64 else 12
    if symbol_count > MAX_ENTRIES:
        raise Malformed("an impossible symbol count")
    m.need(symbol_offset, symbol_count * entry, "the symbol table")
    m.need(string_offset, string_size, "the string table")
    locals_, stabs = 0, 0
    for i in range(symbol_count):
        symbol = symbol_offset + i * entry
        name_offset, kind = m.u32(symbol), m.u8(symbol + 4)

        def name() -> str:
            return m.name(string_offset + name_offset, string_offset + string_size) if name_offset < string_size else ""

        if kind & 0xE0:  # N_STAB: debugger entries (ld64 leaves this one marker in a stripped image)
            if name() != "radr://5614542":
                stabs += 1
            continue
        if not kind & 0x01:  # not N_EXT: a local
            locals_ += 1
            continue
        if kind & 0x0E and not kind & 0x10:  # defined, and not a private extern
            report["exported_symbols"].append(name())
    if locals_:
        report["has_symbol_table"] = True
    if stabs:
        report["debug_sections"].append(f"stabs ({stabs} entries)")


def read_mach_o(b: Reader, report: dict) -> None:
    report.update(format="Mach-O", platform="apple")
    big = Reader(b.data, False)
    magic = big.u32(0)
    if magic not in (0xCAFEBABE, 0xCAFEBABF):
        read_mach_slice(b, 0, len(b.data), report)
        return
    fat64 = magic == 0xCAFEBABF
    count = big.u32(4)
    if count == 0 or count > 32:
        raise Malformed("a corrupt universal binary header")
    executable = False
    for i in range(count):
        entry = 8 + i * (32 if fat64 else 20)
        offset = big.u64(entry + 8) if fat64 else big.u32(entry + 8)
        size = big.u64(entry + 16) if fat64 else big.u32(entry + 12)
        read_mach_slice(b, offset, size, report)
        executable = executable or report["executable"]
    report["executable"] = executable
    report["exported_symbols"] = sorted(set(report["exported_symbols"]))
    report["debug_sections"] = sorted(set(report["debug_sections"]))


def binary_kind(data: bytes) -> str:
    if data[:4] == b"\x7fELF":
        return "elf"
    if len(data) >= 0x40 and data[:2] == b"MZ":
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        return "pe" if pe <= len(data) - 4 and data[pe:pe + 4] == b"PE\0\0" else ""
    if len(data) < 4:
        return ""
    word = struct.unpack_from("<I", data)[0]
    # (0xCAFEBABE is also a Java class file: one with a plausible slice count only)
    if word in (0xBEBAFECA, 0xBFBAFECA):
        return "mach-o" if len(data) >= 8 and data[4:7] == b"\0\0\0" and data[7] <= 32 else ""
    if word in (0xFEEDFACE, 0xFEEDFACF, 0xCEFAEDFE, 0xCFFAEDFE):
        return "mach-o"
    return ""


def joined(items: list[str], shown: int) -> str:
    text = ", ".join(items[:shown])
    return text + (f" and {len(items) - shown} more" if len(items) > shown else "")


def symbol_matches(pattern: str, symbol: str) -> bool:
    return symbol.startswith(pattern[:-1]) if pattern.endswith("*") else pattern == symbol


def check(data: bytes, file_name: str, exports: list[tuple[str, str, str]]) -> dict:
    """The report of one binary: what editor/export/BinarySymbols.cpp's checkReleaseBinary gives."""
    report = {"format": "", "platform": "", "executable": False, "has_symbol_table": False, "debug_sections": [],
              "exported_symbols": [], "unexpected_exports": [], "problems": []}
    reader = Reader(data)
    try:
        kind = binary_kind(data)
        if kind == "elf":
            read_elf(reader, report)
        elif kind == "pe":
            read_pe(reader, report)
        elif kind == "mach-o":
            read_mach_o(reader, report)
        else:
            report["problems"].append("not an ELF, PE or Mach-O binary")
            return report
    except Malformed as malformed:
        what = f"{report['format']} headers" if report["format"] else "headers"
        report["problems"].append(f"cannot read its {what}: {malformed}")
        return report
    if report["has_symbol_table"]:
        report["problems"].append({"ELF": "has a symbol table (.symtab)", "PE": "has a COFF symbol table"}.get(
            report["format"], "has local symbols in its symbol table"))
    if report["debug_sections"]:
        report["problems"].append(f"has debug information ({joined(report['debug_sections'], 6)})")
    # the platform's list: an executable's lines, or the lines naming this library; a library the
    # list does not name is not the engine's (an SDK's), whose exports are its own
    name = Path(file_name).name
    governed = report["executable"] or any(p == report["platform"] and binary == name for p, binary, _ in exports)
    if governed:
        for symbol in report["exported_symbols"]:
            if not any(p == report["platform"] and (binary == name or (report["executable"] and binary == "executable"))
                       and symbol_matches(pattern, symbol) for p, binary, pattern in exports):
                report["unexpected_exports"].append(symbol)
    unexpected = report["unexpected_exports"]
    if unexpected:
        report["problems"].append(f"exports {len(unexpected)} symbol{'' if len(unexpected) == 1 else 's'} its loader does not "
                                  f"need ({joined(unexpected, 5)})")
    return report


# ------------------------------------------------------------------------------------------ inputs

def development_runtime(info_text: str) -> bool:
    try:
        return json.loads(info_text).get("flavour") == "development"
    except ValueError:
        return False


def split_symbols(parts: tuple[str, ...]) -> bool:
    """A path inside split symbols, which never ship: symbols/, a .dSYM, a .debug/.pdb/.dbg file."""
    return "symbols" in parts[:-1] or any(part.endswith(".dSYM") for part in parts[:-1]) or parts[-1].endswith(SPLIT_SYMBOLS)


class Run:
    def __init__(self, exports: list[tuple[str, str, str]]):
        self.exports, self.checked, self.failed, self.skipped = exports, 0, 0, []

    def one(self, data: bytes, label: str, file_name: str) -> None:
        report = check(data, file_name, self.exports)
        self.checked += 1
        if report["problems"]:
            self.failed += 1
            print(f"FAIL {label}: " + "; ".join(report["problems"]))
        else:
            exports = len(report["exported_symbols"])
            print(f"ok   {label} ({report['format']} {report['platform']} {'executable' if report['executable'] else 'library'}, "
                  f"{exports} export{'' if exports == 1 else 's'})")

    def archive(self, opened: zipfile.ZipFile, label: str) -> None:
        names = opened.namelist()
        if "player-info.json" in names and development_runtime(opened.read("player-info.json").decode("utf-8", "replace")):
            self.skipped.append(f"{label} (a Development player, R62)")
            return
        for name in names:
            if name.endswith("/") or split_symbols(tuple(name.split("/"))):
                continue
            with opened.open(name) as member:
                head = member.read(4096)
                if not binary_kind(head):
                    continue
                self.one(head + member.read(), f"{label}!{name}", name)

    def path(self, path: Path) -> None:
        if path.is_dir():
            info = path / "player-info.json"
            if info.is_file() and development_runtime(info.read_text(encoding="utf-8", errors="replace")):
                self.skipped.append(f"{path} (a Development player, R62)")
                return
            # (a directory of runtimes: build/players)
            development = [info.parent for info in path.rglob("player-info.json")
                           if development_runtime(info.read_text(encoding="utf-8", errors="replace"))]
            self.skipped += [f"{runtime} (a Development player, R62)" for runtime in development]
            for item in sorted(path.rglob("*")):
                relative = item.relative_to(path).parts
                if item.is_symlink() or not item.is_file() or split_symbols(relative) or any(item.is_relative_to(d) for d in development):
                    continue
                if item.suffix in (".zip", ".apk", ".aab"):
                    self.path(item)
                    continue
                with item.open("rb") as stream:
                    head = stream.read(4096)
                if binary_kind(head):
                    self.one(item.read_bytes(), str(item), item.name)
        elif path.suffix in (".zip", ".apk", ".aab"):
            if path.name.endswith("-symbols.zip"):
                self.skipped.append(f"{path} (split symbols)")
                return
            with zipfile.ZipFile(path) as opened:
                self.archive(opened, str(path))
        else:
            self.one(path.read_bytes(), str(path), path.name)


# --------------------------------------------------------------------------------------- self-test

def expectations() -> list[list[str]]:
    """editor/tests/fixtures/binary-symbols/expected.txt, which BinarySymbolsTest reads too."""
    rows = []
    for line in (FIXTURES / "expected.txt").read_text(encoding="utf-8").splitlines():
        words = line.split("#", 1)[0].split()
        if words:
            rows.append(words)
    return rows


def verdict(report: dict) -> list[str]:
    """The expectation words of a report: clean, or symtab, debug, exports:<name>..., malformed."""
    if any(p.startswith(("cannot read", "not an ELF")) for p in report["problems"]):
        return ["malformed"]
    words = (["symtab"] if report["has_symbol_table"] else []) + (["debug"] if report["debug_sections"] else [])
    words += [f"exports:{symbol}" for symbol in report["unexpected_exports"]]
    return words or ["clean"]


def matches(got: list[str], want: list[str]) -> bool:
    """expected.txt's findings: clean and malformed alone; symtab and debug exactly; each exports:<symbol>
    among the unexpected exports, which are there exactly when one is expected."""
    if want in (["clean"], ["malformed"]) or got in (["clean"], ["malformed"]):
        return got == want
    def exported(words: list[str]) -> set[str]:
        return {w for w in words if w.startswith("exports:")}

    return set(got) - exported(got) == set(want) - exported(want) and exported(want) <= exported(got) and \
        bool(exported(want)) == bool(exported(got))


def self_test() -> int:
    failures = []
    exports = parse_exports(EXPORTS.read_text(encoding="utf-8"))

    # the android lines are what the release link's version script keeps
    script = ANDROID_EXPORTS_MAP.read_text(encoding="utf-8")
    script = re.sub(r"/\*.*?\*/", "", script, flags=re.S)
    globals_ = re.search(r"global:(.*?)local:", script, re.S)
    kept = sorted(w.strip() for w in globals_.group(1).split(";") if w.strip()) if globals_ else []
    listed = sorted(symbol for platform, binary, symbol in exports if platform == "android" and binary == "libjasperengine-android.so")
    if kept != listed:
        failures.append(f"{EXPORTS.relative_to(ROOT)} lists {listed} for libjasperengine-android.so, "
                        f"{ANDROID_EXPORTS_MAP.relative_to(ROOT)} keeps {kept}")
    for bad in ("linux executable", "mars executable x", "linux executable a b"):
        try:
            parse_exports(bad)
            failures.append(f"the list parser took {bad!r}")
        except ValueError:
            pass

    # every fixture as expected.txt says, through the same rows the C++ test reads
    rows = expectations()
    for row in rows:
        file, checked_as, form, platform, role, *expected = row
        data = (FIXTURES / file).read_bytes()
        report = check(data, checked_as, exports)
        got = verdict(report)
        want = sorted(expected)
        if want != ["malformed"] and (report["format"], report["platform"], "executable" if report["executable"] else "library") != (form, platform, role):
            failures.append(f"{file}: read as {report['format']} {report['platform']} "
                            f"{'executable' if report['executable'] else 'library'}, expected {form} {platform} {role}")
        if not matches(got, want):
            failures.append(f"{file} as {checked_as}: {' '.join(sorted(got))}, expected {' '.join(want)} ({report['problems']})")

    # truncated and corrupted copies of every fixture: a report, never an exception
    for row in rows:
        data = (FIXTURES / row[0]).read_bytes()
        for cut in sorted({0, 1, 3, 4, 16, 52, 63, 64, 100, len(data) // 3, len(data) // 2, len(data) - 1}):
            if 0 <= cut < len(data):
                try:
                    report = check(data[:cut], row[1], exports)
                except Exception as error:  # noqa: BLE001 (any escape is the failure)
                    failures.append(f"{row[0]} cut at {cut}: {type(error).__name__}: {error}")
                    continue
                if not report["problems"] and verdict(check(data, row[1], exports)) != ["clean"]:
                    failures.append(f"{row[0]} cut at {cut}: no problem reported")
        for at in range(0, min(len(data), 512), 7):
            corrupted = bytearray(data)
            corrupted[at] ^= 0xFF
            try:
                check(bytes(corrupted), row[1], exports)
            except Exception as error:  # noqa: BLE001
                failures.append(f"{row[0]} with byte {at} flipped: {type(error).__name__}: {error}")

    # archives: a release player zip is searched (its symbols/ left out), a Development one skipped,
    # an APK's libraries read
    clean = next(r for r in rows if r[-1] == "clean" and r[3] == "android")
    dirty = next(r for r in rows if "symtab" in r[5:])
    for flavour, member, want_checked, want_failed in (("release", clean, 1, 0), ("release", dirty, 1, 1), ("development", dirty, 0, 0)):
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as zipped:
            zipped.writestr("player-info.json", json.dumps({"flavour": flavour}))
            zipped.writestr(f"android/lib/arm64-v8a/{member[1]}", (FIXTURES / member[0]).read_bytes())
            zipped.writestr("symbols/lib/arm64-v8a/unstripped.so", (FIXTURES / dirty[0]).read_bytes())
            zipped.writestr("licenses/x-LICENSE", "text")
        run = Run(exports)
        with zipfile.ZipFile(io.BytesIO(buffer.getvalue())) as opened:
            run.archive(opened, f"{flavour}.zip")
        if (run.checked, run.failed) != (want_checked, want_failed):
            failures.append(f"a {flavour} player archive with {member[0]}: {run.checked} checked, {run.failed} failed, "
                            f"expected {want_checked} and {want_failed}")

    for failure in failures:
        print(f"self-test: {failure}")
    print(f"self-test: {len(rows)} fixtures, {'FAILED' if failures else 'passed'}")
    return 1 if failures else 0


def main(argv: list[str]) -> int:
    if argv[1:2] == ["--self-test"]:
        return self_test()
    if len(argv) < 2 or any(arg.startswith("-") for arg in argv[1:]):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    try:
        exports = parse_exports(EXPORTS.read_text(encoding="utf-8"))
    except ValueError as error:
        print(f"{EXPORTS}: {error}", file=sys.stderr)
        return 2
    run = Run(exports)
    for arg in argv[1:]:
        path = Path(arg)
        if not path.exists():
            print(f"check_stripped: no {path}", file=sys.stderr)
            return 2
        run.path(path)
    for skipped in run.skipped:
        print(f"skip {skipped}")
    print(f"check_stripped: {run.checked} binaries checked, {run.failed} failed, {len(run.skipped)} skipped")
    if run.checked == 0:
        print("check_stripped: no release binary under the paths given (nothing checked is not a pass)")
        return 1
    return 1 if run.failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
