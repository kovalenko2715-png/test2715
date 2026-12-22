#!/usr/bin/env python3
"""Every DLL a shipped Windows binary imports is part of Windows or ships beside it.

    python3 -I tools/ci/check-windows-imports.py <directory>

Reads the import and delay-import tables of each .exe and .dll in the directory (not its
subdirectories: the loader only looks beside the executable) and fails, naming the binary and the
DLL, when an import is neither one of WINDOWS_DLLS nor a file in the directory. A missing DLL stops
the process before main (0xc0000135), and a runner with Visual Studio has the Visual C++ runtime
installed, so a launch check there cannot see it.
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path

# DLLs every supported Windows (10 1903 and later) has in System32. Not the Visual C++ runtime
# (msvcp140*, vcruntime140*, concrt140), which only a redistributable or Visual Studio installs.
# vulkan-1.dll comes with the GPU driver: a game imports it only on the Vulkan backend.
WINDOWS_DLLS = frozenset("""
advapi32 avrt bcrypt cfgmgr32 comctl32 comdlg32 crypt32 d2d1 d3d11 d3d12 d3dcompiler_47 dbghelp dwmapi
dwrite dxgi gdi32 glu32 hid imm32 iphlpapi kernel32 mf mfplat mfreadwrite mswsock ncrypt ntdll ole32
oleaut32 opengl32 propsys psapi secur32 setupapi shcore shell32 shlwapi ucrtbase user32 userenv uxtheme
version vulkan-1 winhttp wininet winmm ws2_32 xinput1_4 xinput9_1_0
""".split())


def is_windows_dll(name: str) -> bool:
    lower = name.lower()
    # the Universal CRT's and Windows' API sets (api-ms-win-crt-*: the UCRT, part of Windows 10)
    if lower.startswith(("api-ms-win-", "ext-ms-win-")):
        return True
    return lower.removesuffix(".dll") in WINDOWS_DLLS


def imported_dlls(data: bytes) -> list[str]:
    """The DLL names of a PE file's import and delay-import tables, in table order."""
    if data[:2] != b"MZ":
        raise ValueError("not a PE file (no MZ header)")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not a PE file (no PE signature)")
    sections, optional_size = struct.unpack_from("<H12xH", data, pe + 6)
    optional = pe + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    if magic not in (0x10B, 0x20B):
        raise ValueError(f"unknown optional header magic {magic:#x}")
    directories = optional + (112 if magic == 0x20B else 96)
    count = struct.unpack_from("<I", data, directories - 4)[0]
    table = optional + optional_size
    spans = [struct.unpack_from("<8xIIII", data, table + 40 * i) for i in range(sections)]

    def offset(rva: int) -> int:
        for virtual_size, address, raw_size, raw in spans:
            if address <= rva < address + max(virtual_size, raw_size):
                return raw + rva - address
        raise ValueError(f"RVA {rva:#x} is in no section")

    def name_at(rva: int) -> str:
        start = offset(rva)
        return data[start:data.index(b"\0", start)].decode("ascii")

    def directory(index: int) -> int:
        return struct.unpack_from("<I", data, directories + 8 * index)[0] if index < count else 0

    names = []
    # IMAGE_IMPORT_DESCRIPTOR: 20 bytes, the name's RVA at 12; a zeroed one ends the table
    if rva := directory(1):
        at = offset(rva)
        while any(data[at:at + 20]):
            names.append(name_at(struct.unpack_from("<I", data, at + 12)[0]))
            at += 20
    # IMAGE_DELAYLOAD_DESCRIPTOR: 32 bytes, the name's RVA at 4; a zero name ends the table
    if rva := directory(13):
        at = offset(rva)
        while name := struct.unpack_from("<I", data, at + 4)[0]:
            names.append(name_at(name))
            at += 32
    return names


def check(directory: Path) -> list[str]:
    shipped = {p.name.lower() for p in directory.iterdir() if p.is_file()}
    binaries = sorted(p for p in directory.iterdir() if p.is_file() and p.suffix.lower() in (".exe", ".dll"))
    if not binaries:
        return [f"{directory}: no .exe or .dll to check"]
    problems = []
    for binary in binaries:
        try:
            names = imported_dlls(binary.read_bytes())
        except (ValueError, struct.error) as error:
            problems.append(f"{binary.name}: {error}")
            continue
        for name in names:
            if not is_windows_dll(name) and name.lower() not in shipped:
                problems.append(f"{binary.name} imports {name}, which Windows does not include and {directory} "
                                f"does not ship: without it the program does not start (0xc0000135)")
    return problems


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    directory = Path(sys.argv[1])
    if not directory.is_dir():
        print(f"check-windows-imports: no directory {directory}", file=sys.stderr)
        return 2
    problems = check(directory)
    for problem in problems:
        print(f"check-windows-imports: {problem}", file=sys.stderr)
    if problems:
        return 1
    print(f"check-windows-imports: every import of the binaries in {directory} is Windows' or ships there")
    return 0


if __name__ == "__main__":
    sys.exit(main())
