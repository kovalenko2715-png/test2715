"""Tests of tools/jpak.py (python3 -I tools/test_jpak.py): version 1 packs still list, a clear
version 2 pack lists, verifies and extracts, an encrypted one lists nothing but its envelope. The
packs are written here by the layout of engine/core/bundle/BundlePack.h. No build tree."""

import hashlib
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

JPAK = Path(__file__).resolve().parent / "jpak.py"


def align16(value: int) -> int:
    return (value + 15) // 16 * 16


def text(value: str) -> bytes:
    raw = value.encode("utf-8")
    return struct.pack("<H", len(raw)) + raw


def pack_v2(files: list[tuple[str, bytes, int, int]], encrypted: bool = False, signed: bool = False) -> bytes:
    """files: (path, stored bytes, unpacked size, method), in path order."""
    envelope = struct.pack("<Q", 1765400000) + (b"\x5a" * 16 if encrypted else b"\0" * 16)
    envelope += text("level2") + text("linux") + text("glsl410")
    at = 72 + len(envelope)
    offsets = []
    for _, stored, _, _ in files:
        at = align16(at)
        offsets.append(at)
        at += len(stored)
    index_offset = align16(at)
    plain = struct.pack("<I", len(files))
    for (path, stored, unpacked, method), offset in zip(files, offsets):
        plain += text(path) + struct.pack("<QQQB", offset, len(stored), unpacked, method) + b"\0" * 24
        plain += hashlib.sha256(stored).digest()
    index = b"JPAKIDX\0" + plain
    if encrypted:
        index = bytes(b ^ 0x5C for b in index)
    flags = (1 if encrypted else 0) | (2 if signed else 0)
    header = b"JPAK\0\0\0\0" + struct.pack("<IIIIQQQ", 2, flags, len(envelope), 0, index_offset, len(index), len(plain))
    out = bytearray(header + b"\0" * 24 + envelope)
    for (_, stored, _, _), offset in zip(files, offsets):
        out += b"\0" * (offset - len(out)) + stored
    out += b"\0" * (index_offset - len(out)) + index
    if signed:
        out += b"JSIG" + struct.pack("<I", 1) + bytes(range(8)) + b"\x11" * 64
    return bytes(out)


def pack_v1(files: list[tuple[str, bytes]]) -> bytes:
    index_bytes = sum(4 + len(path) + 24 for path, _ in files)
    at = 24 + index_bytes
    index = b""
    offsets = []
    for path, data in files:
        at = align16(at)
        offsets.append(at)
        value = 0xCBF29CE484222325
        for byte in data:
            value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
        index += struct.pack("<I", len(path)) + path.encode() + struct.pack("<QQQ", at, len(data), value)
        at += len(data)
    out = bytearray(b"JPAK\0\0\0\0" + struct.pack("<IIQ", 1, len(files), index_bytes) + index)
    for (_, data), offset in zip(files, offsets):
        out += b"\0" * (offset - len(out)) + data
    return bytes(out)


def run(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, "-I", str(JPAK), *args], capture_output=True, text=True, timeout=60)


class JPakToolTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)

    def tearDown(self):
        self.dir.cleanup()

    def write(self, name: str, data: bytes) -> str:
        path = self.root / name
        path.write_bytes(data)
        return str(path)

    def test_version_1_still_lists_and_extracts(self):
        pack = self.write("content.jpak", pack_v1([("assets/a.txt", b"hello"), ("game.json", b"{}")]))
        listed = run("list", pack)
        self.assertEqual(listed.returncode, 0, listed.stderr)
        self.assertIn("assets/a.txt", listed.stdout)
        self.assertIn("2 entries", listed.stdout)
        self.assertEqual(run("extract", pack, str(self.root / "out")).returncode, 0)
        self.assertEqual((self.root / "out" / "assets" / "a.txt").read_bytes(), b"hello")

    def test_clear_version_2_lists_verifies_and_extracts(self):
        files = [("assets/a.png", b"\x89PNG" + bytes(range(60)), 64, 0),
                 ("lua/main.lua", b"(not real zstd)", 500, 1),
                 ("scenes/1.jscn", b"", 0, 0)]
        pack = self.write("level2.jbundle", pack_v2(files, signed=True))
        listed = run("list", pack)
        self.assertEqual(listed.returncode, 0, listed.stderr)
        for path, _, _, _ in files:
            self.assertIn(path, listed.stdout)
        self.assertIn("zstd", listed.stdout)
        self.assertIn("3 entries", listed.stdout)
        verified = run("verify", pack)
        self.assertEqual(verified.returncode, 0, verified.stderr)

        stored_only = self.write("stored.jbundle", pack_v2([files[0], files[2]]))
        self.assertEqual(run("extract", stored_only, str(self.root / "out")).returncode, 0)
        self.assertEqual((self.root / "out" / "assets" / "a.png").read_bytes(), files[0][1])

        # a compressed entry needs the zstandard module, and says so when it is missing
        try:
            import zstandard  # noqa: F401
        except ImportError:
            extracted = run("extract", pack, str(self.root / "out2"))
            self.assertEqual(extracted.returncode, 1)
            self.assertIn("zstandard", extracted.stderr)

    def test_damaged_version_2_fails(self):
        data = bytearray(pack_v2([("a.txt", b"alpha" * 10, 50, 0)]))
        data[data.index(b"alpha") + 2] ^= 1
        verified = run("verify", self.write("damaged.jbundle", bytes(data)))
        self.assertEqual(verified.returncode, 1)
        self.assertIn("damaged: a.txt", verified.stderr)
        cut = run("list", self.write("cut.jbundle", pack_v2([("a.txt", b"a", 1, 0)], signed=True)[:-1]))
        self.assertEqual(cut.returncode, 1)
        self.assertIn("truncated", cut.stderr)

    def test_encrypted_pack_lists_nothing(self):
        pack = self.write("secret.jbundle", pack_v2([("lua/secret.lua", b"\x01\x02\x03", 3, 0)], encrypted=True, signed=True))
        listed = run("list", pack)
        self.assertEqual(listed.returncode, 0, listed.stderr)
        self.assertEqual(listed.stdout.strip(), "encrypted pack: level2, stamp 1765400000, linux")
        self.assertNotIn("secret", listed.stdout)
        extracted = run("extract", pack, str(self.root / "out"))
        self.assertEqual(extracted.returncode, 1)
        self.assertFalse((self.root / "out").exists())


if __name__ == "__main__":
    unittest.main()
