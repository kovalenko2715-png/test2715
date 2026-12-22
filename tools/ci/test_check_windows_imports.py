#!/usr/bin/env python3
"""Unit tests of tools/ci/check-windows-imports.py (python3 -I tools/ci/test_check_windows_imports.py).

Each test writes small PE32+ files, built here, with the import and delay-import tables given.
"""

from __future__ import annotations

import importlib.util
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("check_windows_imports", HERE / "check-windows-imports.py")
check_windows_imports = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = check_windows_imports
spec.loader.exec_module(check_windows_imports)

SECTION_RVA = 0x1000
SECTION_RAW = 0x200


def pe(imports: list[str], delay: list[str] = ()) -> bytes:
    """A PE32+ image whose one section holds both tables and the names they point at."""
    body = bytearray()
    names_at = 20 * (len(imports) + 1) + 32 * (len(delay) + 1)
    names = bytearray()
    rvas = []
    for name in [*imports, *delay]:
        rvas.append(SECTION_RVA + names_at + len(names))
        names += name.encode("ascii") + b"\0"
    for i in range(len(imports)):
        body += struct.pack("<IIIII", 0, 0, 0, rvas[i], 0)
    body += bytes(20)
    for i in range(len(delay)):
        body += struct.pack("<IIIIIIII", 1, rvas[len(imports) + i], 0, 0, 0, 0, 0, 0)
    body += bytes(32)
    body += names
    delay_rva = SECTION_RVA + 20 * (len(imports) + 1)

    optional = bytearray(240)
    struct.pack_into("<H", optional, 0, 0x20B)
    struct.pack_into("<I", optional, 108, 16)
    if imports:
        struct.pack_into("<II", optional, 112 + 8 * 1, SECTION_RVA, 20 * (len(imports) + 1))
    if delay:
        struct.pack_into("<II", optional, 112 + 8 * 13, delay_rva, 32 * (len(delay) + 1))
    section = struct.pack("<8sIIII16x", b".idata", len(body), SECTION_RVA, len(body), SECTION_RAW)

    head = bytearray(b"MZ" + bytes(0x3A) + struct.pack("<I", 0x40))
    head += b"PE\0\0" + struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, len(optional), 0x22) + optional + section
    return bytes(head.ljust(SECTION_RAW, b"\0") + body)


class CheckWindowsImportsTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory(prefix="check-windows-imports-test-")
        self.dir = Path(self.tmp.name)

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def write(self, name: str, imports: list[str], delay: list[str] = ()) -> None:
        (self.dir / name).write_bytes(pe(imports, delay))

    def test_reads_both_tables(self) -> None:
        image = pe(["KERNEL32.dll", "jasperengine.dll"], ["dbghelp.dll"])
        self.assertEqual(check_windows_imports.imported_dlls(image), ["KERNEL32.dll", "jasperengine.dll", "dbghelp.dll"])

    def test_vc_runtime_not_shipped_fails(self) -> None:
        # the nightly editor zip: the engine DLL ships, the Visual C++ runtime does not
        self.write("jasperengine-editor.exe", ["KERNEL32.dll", "MSVCP140.dll", "jasperengine.dll",
                                               "api-ms-win-crt-runtime-l1-1-0.dll"])
        self.write("jasperengine.dll", ["KERNEL32.dll", "VCRUNTIME140_1.dll"])
        problems = check_windows_imports.check(self.dir)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("jasperengine-editor.exe imports MSVCP140.dll", problems[0])
        self.assertIn("jasperengine.dll imports VCRUNTIME140_1.dll", problems[1])

    def test_app_local_runtime_passes(self) -> None:
        self.write("jasperengine-editor.exe", ["KERNEL32.dll", "MSVCP140.dll", "VCRUNTIME140.dll", "jasperengine.dll"])
        self.write("jasperengine.dll", ["KERNEL32.dll", "VCRUNTIME140.dll"])
        self.write("msvcp140.dll", ["KERNEL32.dll", "vcruntime140.dll", "api-ms-win-crt-heap-l1-1-0.dll"])
        self.write("vcruntime140.dll", ["KERNEL32.dll", "api-ms-win-crt-runtime-l1-1-0.dll"])
        self.assertEqual(check_windows_imports.check(self.dir), [])

    def test_delay_load_counts(self) -> None:
        self.write("game.exe", ["KERNEL32.dll"], ["steam_api64.dll"])
        problems = check_windows_imports.check(self.dir)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("game.exe imports steam_api64.dll", problems[0])

    def test_not_a_pe_and_empty_directory(self) -> None:
        self.assertEqual(len(check_windows_imports.check(self.dir)), 1)
        (self.dir / "broken.dll").write_bytes(b"not a binary")
        self.assertIn("no MZ header", check_windows_imports.check(self.dir)[0])


if __name__ == "__main__":
    unittest.main()
