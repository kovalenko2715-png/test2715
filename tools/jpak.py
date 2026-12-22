#!/usr/bin/env python3
"""Inspects and unpacks a .jpak content pack (docs/specs/S30-shipping.md D6) or a version 2 bundle
pack (a .jbundle, engine/core/bundle/BundlePack.h), for tests and people:

    python3 tools/jpak.py list content.jpak            # size, offset, path of every entry (v2: unpacked
                                                       # size, stored size, method, offset, path)
    python3 tools/jpak.py verify content.jpak          # every entry's hash against the index
    python3 tools/jpak.py extract content.jpak DIR     # the files, as the pack's paths say

Version 1 (little-endian): "JPAK\\0\\0\\0\\0", u32 version (1), u32 count, u64 index bytes; then per
entry u32 path length, the UTF-8 path, u64 offset, u64 size, u64 fnv1a64 of the bytes; then the
blobs, each at a 16-byte aligned offset.

Version 2: a 72-byte header (magic, u32 version 2, u32 flags: 1 encrypted, 2 signed; u32 envelope
bytes, u32 index method, u64 index offset, u64 index stored bytes, u64 index unpacked bytes, 24-byte
index nonce), the clear envelope (u64 build stamp, 16-byte key id, u16-prefixed name, platform and
shader language), the blobs, the index ("JPAKIDX\\0", u32 count, per entry u16 path length, path,
u64 offset, u64 stored size, u64 unpacked size, u8 method 0 stored / 1 Zstandard, 24-byte nonce,
SHA-256 of the stored bytes) and, when signed, an 80-byte signature trailer. An encrypted pack is
reported by its envelope only: its paths and files are not readable without the key. Extracting a
Zstandard entry needs the `zstandard` module; listing and verifying need the standard library only.

Paths are relative, '/'-separated, without '..' (an entry that would escape DIR is refused). Exit 1
on a damaged pack.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path, PurePosixPath

MAGIC = b"JPAK\0\0\0\0"
HEADER = 24
V2_HEADER = 72
V2_INDEX_CHECK = b"JPAKIDX\0"
V2_TRAILER = 80
FLAG_ENCRYPTED = 1
FLAG_SIGNED = 2
METHODS = {0: "stored", 1: "zstd"}


class PackError(Exception):
    pass


class Entry:
    def __init__(self, path: str, offset: int, size: int, unpacked: int, method: int, digest: int | bytes):
        self.path = path
        self.offset = offset
        self.size = size
        self.unpacked = unpacked
        self.method = method
        self.digest = digest

    def matches(self, blob: bytes) -> bool:
        if isinstance(self.digest, bytes):
            return hashlib.sha256(blob).digest() == self.digest
        return fnv1a64(blob) == self.digest


def fnv1a64(data: bytes) -> int:
    value = 0xCBF29CE484222325
    for byte in data:
        value ^= byte
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def check_path(path: str) -> None:
    parts = PurePosixPath(path).parts
    if not path or path.startswith("/") or "\\" in path or ".." in parts or "." in parts:
        raise PackError(f"{path!r}: not a legal pack path")


def read_v1(data: bytes) -> list[Entry]:
    if len(data) < HEADER:
        raise PackError("too small to be a .jpak")
    _, count, index_bytes = struct.unpack_from("<IIQ", data, 8)
    if HEADER + index_bytes > len(data):
        raise PackError("the index runs past the end of the file")
    entries = []
    at = HEADER
    for _ in range(count):
        if at + 4 > HEADER + index_bytes:
            raise PackError("the index is shorter than its count")
        (length,) = struct.unpack_from("<I", data, at)
        at += 4
        path = data[at:at + length].decode("utf-8")
        at += length
        offset, size, digest = struct.unpack_from("<QQQ", data, at)
        at += 24
        if offset % 16 or offset + size > len(data) or offset < HEADER + index_bytes:
            raise PackError(f"{path}: its bytes are outside the file or not 16-byte aligned")
        check_path(path)
        entries.append(Entry(path, offset, size, size, 0, digest))
    return entries


def read_text(data: bytes, at: int) -> tuple[str, int]:
    (length,) = struct.unpack_from("<H", data, at)
    at += 2
    if at + length > len(data):
        raise PackError("the envelope runs past its end")
    return data[at:at + length].decode("utf-8"), at + length


def read_v2(data: bytes) -> list[Entry] | str:
    """The entries of a clear pack, or the line that describes an encrypted one."""
    if len(data) < V2_HEADER:
        raise PackError("too small to be a bundle pack")
    flags, envelope_bytes, index_method, index_offset, index_stored, index_unpacked = struct.unpack_from("<IIIQQQ", data, 12)
    if flags & ~(FLAG_ENCRYPTED | FLAG_SIGNED):
        raise PackError("flags this tool does not know (a newer pack)")
    envelope = data[V2_HEADER:V2_HEADER + envelope_bytes]
    if len(envelope) != envelope_bytes or envelope_bytes < 24:
        raise PackError("the envelope runs past the end of the file")
    (stamp,) = struct.unpack_from("<Q", envelope, 0)
    name, at = read_text(envelope, 24)
    platform, at = read_text(envelope, at)
    shader_language, at = read_text(envelope, at)
    trailer = V2_TRAILER if flags & FLAG_SIGNED else 0
    if index_offset + index_stored + trailer != len(data):
        raise PackError("the index or the signature is not where the header says (a truncated pack?)")
    if flags & FLAG_ENCRYPTED:
        return f"encrypted pack: {name or '(content pack)'}, stamp {stamp}, {platform}"
    if index_method != 0:
        raise PackError("a clear pack with a compressed index (not written by this engine's editor)")
    index = data[index_offset:index_offset + index_stored]
    if index[:8] != V2_INDEX_CHECK or len(index) - 8 != index_unpacked:
        raise PackError("damaged index")
    (count,) = struct.unpack_from("<I", index, 8)
    at = 12
    entries = []
    for _ in range(count):
        if at + 2 > len(index):
            raise PackError("the index is shorter than its count")
        (length,) = struct.unpack_from("<H", index, at)
        at += 2
        path = index[at:at + length].decode("utf-8")
        at += length
        if at + 81 > len(index):
            raise PackError("the index is shorter than its count")
        offset, stored, unpacked, method = struct.unpack_from("<QQQB", index, at)
        at += 25 + 24
        digest = index[at:at + 32]
        at += 32
        if method not in METHODS or offset % 16 or offset + stored > index_offset:
            raise PackError(f"{path}: its bytes are outside the blobs or its method is unknown")
        check_path(path)
        entries.append(Entry(path, offset, stored, unpacked, method, digest))
    return entries


def read_pack(data: bytes) -> list[Entry] | str:
    if len(data) < 12 or data[:8] != MAGIC:
        raise PackError("not a .jpak (bad magic)")
    (version,) = struct.unpack_from("<I", data, 8)
    if version == 1:
        return read_v1(data)
    if version == 2:
        return read_v2(data)
    raise PackError(f"version {version}, this tool reads 1 and 2")


def unpack(entry: Entry, blob: bytes) -> bytes:
    if entry.method == 0:
        return blob
    try:
        import zstandard
    except ImportError:
        raise PackError(f"{entry.path} is compressed with Zstandard: install the zstandard module "
                        "(pip install zstandard) to extract it") from None
    out = zstandard.ZstdDecompressor().decompress(blob, max_output_size=entry.unpacked)
    if len(out) != entry.unpacked:
        raise PackError(f"{entry.path}: does not decompress to its recorded size")
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=["list", "verify", "extract"])
    parser.add_argument("pack", type=Path)
    parser.add_argument("dest", type=Path, nargs="?")
    args = parser.parse_args()
    data = args.pack.read_bytes()
    try:
        entries = read_pack(data)
        if isinstance(entries, str):
            print(entries)
            if args.action != "list":
                raise PackError("an encrypted pack cannot be verified or extracted without its key")
            return 0
        if args.action == "list":
            for entry in entries:
                if isinstance(entry.digest, int):
                    print(f"{entry.size:12d}  {entry.offset:12d}  {entry.path}")
                else:
                    print(f"{entry.unpacked:12d}  {entry.size:12d}  {METHODS[entry.method]:6s}  {entry.offset:12d}  {entry.path}")
            print(f"{len(entries)} entries")
        elif args.action == "verify":
            bad = [entry.path for entry in entries if not entry.matches(data[entry.offset:entry.offset + entry.size])]
            for path in bad:
                print(f"damaged: {path}", file=sys.stderr)
            if bad:
                return 1
            print(f"ok: {len(entries)} entries")
        else:
            if args.dest is None:
                parser.error("extract needs DIR")
            root = args.dest.resolve()
            for entry in entries:
                blob = data[entry.offset:entry.offset + entry.size]
                if not entry.matches(blob):
                    raise PackError(f"{entry.path}: its bytes do not match the index")
                target = (root / entry.path).resolve()
                if root not in target.parents:
                    raise PackError(f"{entry.path}: escapes {root}")
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(unpack(entry, blob))
            print(f"extracted {len(entries)} entries into {root}")
    except (PackError, struct.error, UnicodeDecodeError) as error:
        print(f"jpak: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
