#!/usr/bin/env python3
"""Tests of tools/players/package_enginelib.py (docs/specs/S102-prebuilt-engine-library.md R1, R6,
R14, D3, AC2): the archive readers on synthetic GNU, BSD, MSVC and universal libraries and COFF
objects, the per-game unit removal and its check, the Windows debug-information check, enginelib-
info.json, the ids, the size budget, and the Windows and Apple packaging as dry runs (what only CI
can run for real). The archivers are stand-ins (this file, run as a tool), so nothing here needs a
toolchain. Standard library only:

    python3 -I tools/players/test_package_enginelib.py
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import contextlib
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import package_enginelib as pe  # noqa: E402

PER_GAME = ["core/pool/ShaderPool.cpp", "core/shader/ShaderVariantCompiler.cpp", "core/player/ContentManifest.cpp"]


# ---- writers of synthetic libraries and objects --------------------------------------------------------

def _header(name: str, size: int) -> bytes:
    return f"{name:<16}{0:<12}{0:<6}{0:<6}{644:<8}{size:<10}`\n".encode("latin-1")


def write_ar(members: list[tuple[str, bytes]], style: str = "gnu") -> bytes:
    """An ar archive: gnu (name/ and a // table), msvc (two linker members, NUL-ended long names),
    bsd (#1/<length> names)."""
    out = bytearray(b"!<arch>\n")

    def add(name: str, body: bytes) -> None:
        out.extend(_header(name, len(body)))
        out.extend(body)
        if len(body) & 1:
            out.extend(b"\n")

    if style == "bsd":
        add("__.SYMDEF SORTED", b"\0" * 8)
        for name, body in members:
            encoded = name.encode()
            add(f"#1/{len(encoded)}", encoded + body)
        return bytes(out)
    if style == "msvc":
        add("/", b"\0" * 4)
        add("/", b"\0" * 8)
    table = bytearray()
    names = []
    for name, _ in members:
        if len(name) + 1 > 16 or "/" in name or "\\" in name:
            names.append(f"/{len(table)}")
            table.extend(name.encode() + (b"\0" if style == "msvc" else b"/\n"))
        else:
            names.append(name + "/")
    if style == "gnu":
        add("/", b"\0" * 4)
    if table:
        add("//", bytes(table))
    for (_, body), name in zip(members, names):
        add(name, body)
    return bytes(out)


def coff_object(sections: list[tuple[str, bytes]], bigobj: bool = False) -> bytes:
    """A COFF object with these sections (names of 8 bytes or less) and no symbols."""
    count = len(sections)
    if bigobj:
        header = struct.pack("<HHHHI", 0, 0xFFFF, 2, 0x8664, 0) + pe.BIGOBJ_CLASS + struct.pack("<IIIIIII", 0, 0, 0, 0, count, 0, 0)
    else:
        header = struct.pack("<HHIIIHH", 0x8664, count, 0, 0, 0, 0, 0)
    table_size = 40 * count
    data_at = len(header) + table_size
    table = bytearray()
    blobs = bytearray()
    for name, raw in sections:
        table.extend(name.encode().ljust(8, b"\0")[:8] + struct.pack("<IIIIIIHHI", 0, 0, len(raw), data_at + len(blobs) if raw else 0, 0, 0, 0, 0, 0))
        blobs.extend(raw)
    return header + bytes(table) + bytes(blobs)


def codeview(*subsections: tuple[int, bytes]) -> bytes:
    out = bytearray(struct.pack("<I", 4))
    for kind, body in subsections:
        out.extend(struct.pack("<II", kind, len(body)) + body)
        out.extend(b"\0" * ((-len(out)) & 3))
    return bytes(out)


def symbol(kind: int, payload: bytes = b"") -> bytes:
    return struct.pack("<HH", len(payload) + 2, kind) + payload


HEADER_ONLY = codeview((pe.DEBUG_S_SYMBOLS, symbol(0x1101, b"\0\0\0\0obj\0") + symbol(0x113C, b"\0" * 8)))
WITH_PROCEDURE = codeview((pe.DEBUG_S_SYMBOLS, symbol(0x1101, b"\0" * 8) + symbol(0x1110, b"\0" * 32)))
WITH_LINES = codeview((pe.DEBUG_S_SYMBOLS, symbol(0x1101, b"\0" * 8)), (pe.DEBUG_S_LINES, b"\0" * 12))


def clean_object() -> bytes:
    return coff_object([(".drectve", b"/DEFAULTLIB:LIBCMT "), (".debug$S", HEADER_ONLY), (".text$mn", b"\xc3")])


def fat(slices: list[tuple[int, bytes]]) -> bytes:
    out = bytearray(struct.pack(">II", 0xCAFEBABE, len(slices)))
    offset = 8 + 20 * len(slices)
    offset = (offset + 15) & ~15
    bodies = bytearray()
    for cputype, body in slices:
        out.extend(struct.pack(">iiIII", cputype, 0, offset + len(bodies), len(body), 4))
        bodies.extend(body)
        bodies.extend(b"\0" * ((-len(bodies)) & 15))
    out.extend(b"\0" * (offset - len(out)))
    return bytes(out + bodies)


# ---- the stand-in archivers (this file run as a tool) ---------------------------------------------------

def tool_main(argv: list[str]) -> int:
    """lib.exe and ar remove members. objcopy strips a marker from each synthetic object."""
    tool, args = Path(argv[0]).name, argv[1:]
    if tool == "lib":
        remove = [a[len("/REMOVE:"):] for a in args if a.startswith("/REMOVE:")]
        library = Path([a for a in args if a.startswith("/OUT:")][0][len("/OUT:"):])
        style = "msvc"
    elif tool == "ar" and args and args[0] == "d":
        library, remove, style = Path(args[1]), args[2:], "gnu"
    elif tool == "objcopy" and args and args[0] == "--strip-debug":
        library = Path(args[1])
        members = pe.ar_members(library.read_bytes())
        library.write_bytes(write_ar([(n, b.removesuffix(b".debug_info")) for n, b in members]))
        return 0
    else:
        return 0
    members = [(n, b) for n, b in pe.ar_members(library.read_bytes()) if n not in remove]
    library.write_bytes(write_ar(members, style))
    return 0


def install_tool(directory: Path, name: str) -> Path:
    path = directory / name
    path.write_text(f"#!/usr/bin/env python3\nimport sys\nsys.path.insert(0, {str(HERE)!r})\n"
                    f"import test_package_enginelib as t\nsys.exit(t.tool_main(sys.argv))\n", encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    if os.name == "nt":
        # Windows runs no shebang: a batch file starts the stand-in (argv[0] stays the script's name)
        launcher = directory / f"{name}.cmd"
        launcher.write_text(f'@"{sys.executable}" "{path}" %*\r\n', encoding="utf-8")
        return launcher
    return path


def make_tree(root: Path, platform: str, libraries: dict[str, bytes], build: dict | None = None) -> Path:
    """A player tree as engine/cmake/JasperEngineLibrary.cmake leaves it: enginelib/ and the libraries."""
    tree = root / "tree"
    manifest = tree / "enginelib"
    manifest.mkdir(parents=True)
    (manifest / "fingerprint.txt").write_text("toolchain X 1\nfile core/Engine.h 00\n", encoding="utf-8")
    (manifest / "fingerprint.sha256").write_text("ab" * 32 + "\n", encoding="utf-8")
    (manifest / "compiler.txt").write_text("MSVC 19.44.35211.0\n", encoding="utf-8")
    (manifest / "per-game.txt").write_text("\n".join(PER_GAME) + "\n", encoding="utf-8")
    (manifest / "game-units.txt").write_text(f"platform/{'win' if platform == 'windows' else platform}/main.cpp\n", encoding="utf-8")
    lines = []
    for target, data in libraries.items():
        path = tree / pe.library_name(platform, target)
        path.write_bytes(data)
        lines.append(f"{target}\t{path}")
    (manifest / "libraries-Release.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    info = {"compilerId": "MSVC", "compilerVersion": "19.44.35211.0", "buildType": "Release", "cxxStandard": "20",
            "msvcToolset": "143", "cmakeCache": {"JASPERENGINE_HTMLUI": "ON"}}
    info.update(build or {})
    (manifest / "build.json").write_text(json.dumps(info), encoding="utf-8")
    return tree


def windows_engine(debug: bytes | None = None) -> bytes:
    members = [(r"CMakeFiles\jasperengine.dir\core\Engine.cpp.obj", clean_object())]
    for source in PER_GAME:
        members.append((f"CMakeFiles\\jasperengine.dir\\{source.replace('/', chr(92))}.obj", clean_object()))
    if debug is not None:
        members.append((r"CMakeFiles\jasperengine.dir\core\Scene.cpp.obj", coff_object([(".debug$S", debug), (".text$mn", b"\xc3")])))
    return write_ar(members, "msvc")


def elf_object(debug: bool, addrsig: list[str], link: bool = True) -> bytes:
    """A little-endian ELF64 relocatable object with .text, .symtab (a section symbol, f and g) and
    .llvm_addrsig naming `addrsig`; debug=True adds .debug_info and its section symbol before f and g, as
    the compiler writes them, so stripping it renumbers f and g. link=False: sh_link 0, as objcopy leaves it."""
    names = [".text"] + ([".debug_info"] if debug else []) + [".strtab", ".symtab", ".llvm_addrsig", ".shstrtab"]
    index = {name: i + 1 for i, name in enumerate(names)}
    strtab = b"\0f\0g\0"
    symbols = [(0, 0, 0, 0)] + [(0, 3, 0, index[".text"])] + ([(0, 3, 0, index[".debug_info"])] if debug else []) + \
              [(1, 0x12, 0, index[".text"]), (3, 0x12, 4, index[".text"])]
    symtab = b"".join(struct.pack("<IBBHQQ", name, info, 0, shndx, value, 0) for name, info, value, shndx in symbols)
    numbers = {"f": len(symbols) - 2, "g": len(symbols) - 1}
    contents = {".text": b"\xc3" * 8, ".debug_info": b"\0" * 16, ".strtab": strtab, ".symtab": symtab,
                ".llvm_addrsig": bytes(numbers[n] for n in addrsig)}
    shstrtab = b"\0" + b"".join(n.encode() + b"\0" for n in names)
    contents[".shstrtab"] = shstrtab
    body, offsets = bytearray(b"\0" * 64), {}
    for name in names:
        offsets[name] = len(body)
        body += contents[name]
    shoff = len(body)
    kinds = {".text": 1, ".debug_info": 1, ".strtab": 3, ".symtab": 2, ".llvm_addrsig": pe.SHT_LLVM_ADDRSIG, ".shstrtab": 3}
    links = {".symtab": index[".strtab"], ".llvm_addrsig": index[".symtab"] if link else 0}
    body += b"\0" * 64
    for name in names:
        body += struct.pack("<IIQQQQIIQQ", shstrtab.index(name.encode() + b"\0"), kinds[name], 0, 0, offsets[name],
                            len(contents[name]), links.get(name, 0), 0, 1, 24 if name == ".symtab" else 0)
    header = b"\x7fELF\x02\x01\x01" + b"\0" * 9 + struct.pack("<HHIQQQIHHHHHH", 1, 62, 1, 0, 0, shoff, 0, 64, 0, 0, 64,
                                                                   len(names) + 1, index[".shstrtab"])
    body[:64] = header
    return bytes(body)


def run_quiet(function, *args):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        result = function(*args)
    return result, out.getvalue()


class ArchiveReaders(unittest.TestCase):
    def test_gnu_bsd_and_msvc_member_names(self):
        members = [("Engine.cpp.o", b"\x7fELF1"), ("ShaderVariantCompiler.cpp.o", b"\x7fELF22"), ("a.o", b"x")]
        for style in ("gnu", "bsd"):
            self.assertEqual(pe.ar_members(write_ar(members, style)), members, style)
        msvc = [(r"CMakeFiles\jasperengine.dir\core\pool\ShaderPool.cpp.obj", b"o1"), ("short.obj", b"o2")]
        self.assertEqual(pe.ar_members(write_ar(msvc, "msvc")), msvc)

    def test_universal_library_lists_every_slice(self):
        arm = write_ar([("ShaderPool.o", b"a"), ("Engine.o", b"b")], "bsd")
        x86 = write_ar([("ShaderPool.o", b"c")], "bsd")
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "libjasperengine.a"
            path.write_bytes(fat([(0x0100000C, arm), (0x01000007, x86)]))
            self.assertEqual(sorted(pe.library_members(path)), ["Engine.o", "ShaderPool.o", "ShaderPool.o"])
            self.assertEqual(pe.per_game_left(path, PER_GAME), ["core/pool/ShaderPool.cpp (ShaderPool.o)"])
            # one member per slice is one object, not an ambiguity (a universal library, as CMake makes it)
            both = [("ShaderPool.cpp.o", b"a"), ("ShaderVariantCompiler.cpp.o", b"b"), ("ContentManifest.cpp.o", b"c")]
            path.write_bytes(fat([(0x0100000C, write_ar(both, "bsd")), (0x01000007, write_ar(both, "bsd"))]))
            self.assertEqual(pe.per_game_members(path, PER_GAME), [n for n, _ in both])
            path.write_bytes(fat([(0x0100000C, write_ar(both + both[:1], "bsd")), (0x01000007, write_ar(both, "bsd"))]))
            with self.assertRaises(SystemExit):
                pe.per_game_members(path, PER_GAME)

    def test_not_an_archive_and_thin_archives_are_refused(self):
        with self.assertRaises(SystemExit):
            pe.ar_members(b"\x7fELF")
        with self.assertRaises(SystemExit):
            pe.ar_members(b"!<thin>\n")


class WindowsDebugInformation(unittest.TestCase):
    def check(self, objects: list[bytes]) -> list[str]:
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "jasperengine.lib"
            path.write_bytes(write_ar([(f"o{i}.obj", o) for i, o in enumerate(objects)], "msvc"))
            return pe.windows_violations(path)

    def test_an_object_without_z7_passes(self):
        # every MSVC object has a .debug$S with S_OBJNAME and S_COMPILE3 only
        self.assertEqual(self.check([clean_object(), coff_object([(".debug$S", HEADER_ONLY)], bigobj=True)]), [])

    def test_z7_objects_fail(self):
        for raw, what in ((WITH_LINES, "line tables"), (WITH_PROCEDURE, "symbol record 0x1110")):
            for bigobj in (False, True):
                problems = self.check([clean_object(), coff_object([(".debug$S", raw)], bigobj=bigobj)])
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(what, problems[0])
        self.assertIn(".debug$T", self.check([coff_object([(".debug$T", b"\x04\0\0\0")])])[0])

    def test_gl_code_fails_and_import_objects_pass(self):
        anonymous = struct.pack("<HHHH", 0, 0xFFFF, 1, 0x8664) + b"\x11" * 48
        imported = struct.pack("<HHHH", 0, 0xFFFF, 0, 0x8664) + b"\0" * 12
        problems = self.check([anonymous, imported])
        self.assertEqual(len(problems), 1)
        self.assertIn("/GL", problems[0])


class Ids(unittest.TestCase):
    def args(self, **values):
        base = dict(platform="linux", arch="x64", backend="glcore", flavour="release", variant="full", abi=None)
        base.update(values)
        return type("Args", (), base)()

    def test_player_ids_and_android_abis(self):
        self.assertEqual(pe.archive_id(self.args()), "linux-x64-glcore-release")
        variants = json.loads((pe.REPO / "engine/player/variants.json").read_text())["variants"]
        lite = next(v for v in variants if v["suffix"])
        self.assertEqual(pe.archive_id(self.args(variant=lite["name"])), f"linux-x64-glcore-release-{lite['suffix']}")
        self.assertEqual(pe.archive_id(self.args(platform="android", arch="x", backend="gles3", abi="arm64-v8a")),
                         "android-arm64-gles3-release")
        self.assertEqual(pe.archive_id(self.args(platform="android", backend="gles3", abi="armeabi-v7a")), "android-armv7-gles3-release")
        with self.assertRaises(SystemExit):
            pe.archive_id(self.args(platform="android", abi="mips"))

    def test_xcode_library_paths_name_their_sdk(self):
        self.assertEqual(pe.effective_platform_name({"osxSysroot": "iphoneos"}), "-iphoneos")
        self.assertEqual(pe.effective_platform_name({"osxSysroot": "/Applications/Xcode.app/x/iPhoneSimulator26.1.sdk"}), "-iphonesimulator")
        self.assertEqual(pe.effective_platform_name({"osxSysroot": "/x/MacOSX.sdk"}), "")
        self.assertEqual(pe.effective_platform_name({}), "")
        with tempfile.TemporaryDirectory() as temp:
            tree = make_tree(Path(temp), "ios", {"jasperengine": b""}, build={"osxSysroot": "iphoneos"})
            listed = tree / "enginelib/libraries-Release.txt"
            listed.write_text("jasperengine\t/t/Release${EFFECTIVE_PLATFORM_NAME}/libjasperengine.a\n", encoding="utf-8")
            self.assertEqual(pe.read_manifest(tree)["libraries"], [("jasperengine", Path("/t/Release-iphoneos/libjasperengine.a"))])

    def test_toolchain_records(self):
        windows = pe.toolchain_record("windows", {"compilerVersion": "19.44.35211.0", "msvcToolset": "143"}, "")
        self.assertEqual((windows["kind"], windows["linkerMin"], windows["toolset"]), ("msvc", "14.44", "143"))
        apple = pe.toolchain_record("macos", {"compilerVersion": "17.0.0.17000404", "osxDeploymentTarget": "12.0"}, "26.1.1")
        self.assertEqual((apple["kind"], apple["xcode"], apple["deploymentTarget"]), ("appleclang", "26.1.1", "12.0"))
        linux = pe.toolchain_record("linux", {"compilerVersion": "23.1.6", "linuxToolchain": "linux-x64-clang-23.1.6-r1"}, "")
        self.assertEqual((linux["kind"], linux["glibcFloor"], linux["toolchainRevision"]), ("linux-clang", "2.35", "linux-x64-clang-23.1.6-r1"))
        self.assertEqual(pe.toolchain_record("android", {"ndkRevision": "28.2.13676358"}, "")["ndk"], "28.2.13676358")
        self.assertEqual(pe.toolchain_record("web", {"emsdkVersion": "6.0.10"}, "")["emsdk"], "6.0.10")


class AddressSignificance(unittest.TestCase):
    """objcopy --strip-debug renumbers the symbols and leaves .llvm_addrsig unlinked (lld's --icf=safe then
    folds nothing): restore_addrsig renumbers the table to the stripped symbols and links it again (S102 AC6)."""

    def test_a_stripped_object_names_its_symbols_again(self):
        with tempfile.TemporaryDirectory() as d:
            library = Path(d) / "libjasperengine.a"
            before = write_ar([("A.cpp.o", elf_object(True, ["g", "f"])), ("B.cpp.o", elf_object(True, ["g"]))])
            library.write_bytes(write_ar([("A.cpp.o", elf_object(False, ["g", "f"], link=False)),
                                          ("B.cpp.o", elf_object(False, ["g"], link=False))]))
            stale = library.read_bytes()
            self.assertEqual(run_quiet(pe.restore_addrsig, before, library)[0], (2, 2))
            for (name, body), (_, expected) in zip(pe.ar_members(library.read_bytes()),
                                                   [("A", elf_object(False, ["g", "f"])), ("B", elf_object(False, ["g"]))]):
                self.assertEqual(body, expected, name)
            # what objcopy wrote named f and g by their old numbers, one past them, and was unlinked
            self.assertNotEqual(stale, library.read_bytes())

    def test_a_valid_table_and_objects_without_one_stay_as_they_are(self):
        with tempfile.TemporaryDirectory() as d:
            library = Path(d) / "libjasperengine.a"
            members = [("Engine.cpp.o", b"\x7fELF"), ("A.cpp.o", elf_object(False, ["f"]))]
            library.write_bytes(write_ar(members))
            self.assertEqual(run_quiet(pe.restore_addrsig, write_ar(members), library)[0], (1, 1))
            self.assertEqual(pe.ar_members(library.read_bytes()), members)


class Packaging(unittest.TestCase):
    def setUp(self):
        self.temp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.temp, ignore_errors=True)
        self.bin = self.temp / "bin"
        self.bin.mkdir()

    def package(self, *extra: str) -> Path:
        out = self.temp / "out"
        args = ["--out", str(out), "--engine-version", "v9.9.9", *extra]
        run_quiet(pe.main, args)
        return out

    def test_player_without_runtime_shaders_ships_cortao_licence(self):
        (self.bin / "jasperengine-player").write_bytes(b"player")
        symbols = self.temp / "symbols"
        symbols.mkdir()
        (symbols / "unstripped").write_bytes(b"library")
        args = argparse.Namespace(platform="linux", arch="x64", backend="glcore", flavour="release", variant="lite2d",
                                  build=self.bin, out=self.temp / "players", symbols=symbols, zip=self.temp / "zips",
                                  engine_version="v9.9.9")
        runtime, _ = run_quiet(pe.package_player.package, args)
        name = "licenses/CORTAO-LICENSE.txt"
        licence = (pe.REPO / "engine/shaderlib/LICENSE.CORTAO.txt").read_bytes()
        self.assertIn(name, (runtime / "THIRD-PARTY-NOTICES.txt").read_text(encoding="utf-8"))
        for suffix in ("", "-symbols"):
            with zipfile.ZipFile(args.zip / f"jasperengine-player-{runtime.name}-v9.9.9{suffix}.zip") as archive:
                self.assertEqual(archive.read(name), licence)

    def test_windows_archive_without_per_game_units_or_debug_information(self):
        lib = install_tool(self.bin, "lib")
        tree = make_tree(self.temp, "windows", {"jasperengine": windows_engine(), "lua": write_ar([("lapi.c.obj", clean_object())], "msvc")})
        out = self.package("--platform", "windows", "--arch", "x64", "--backend", "d3d11", "--flavour", "release",
                           "--build", str(tree), "--tool", f"ar={lib}", "--zip", str(self.temp / "zips"))
        runtime = out / "windows-x64-d3d11-release"
        library = (runtime / "lib/jasperengine.lib").read_bytes()
        self.assertEqual(pe.ar_members(library), [(r"CMakeFiles\jasperengine.dir\core\Engine.cpp.obj", clean_object())])
        self.assertTrue((runtime / "lib/lua.lib").is_file())
        self.assertTrue((runtime / "lib/fingerprint.txt").is_file())
        info = json.loads((runtime / "enginelib-info.json").read_text())
        self.assertEqual(info["schemaVersion"], 1)
        for key in ("id", "engineVersion", "gitSha", "flavour", "variant", "modules", "backend", "buildType", "cxxStandard",
                    "toolchain", "lto", "fingerprint", "perGameUnits", "files"):
            self.assertIn(key, info)
        self.assertEqual(info["toolchain"]["linkerMin"], "14.44")
        # the library's per-game units, then the game executable's own (R6: the platform main)
        self.assertEqual(info["perGameUnits"], PER_GAME + ["platform/win/main.cpp"])
        self.assertEqual(info["files"]["lib/jasperengine.lib"]["sha256"], hashlib.sha256(library).hexdigest())
        # no symbols archive on Windows (R1)
        zips = sorted(p.name for p in (self.temp / "zips").iterdir())
        self.assertEqual(zips, ["jasperengine-enginelib-windows-x64-d3d11-release-v9.9.9.zip"])
        status, output = run_quiet(pe.check_archive, self.temp / "zips" / zips[0], 150)
        self.assertEqual(status, 0, output)
        # and the release's own checks of it (tools/ci/check_enginelib.py), which read the same fields
        checked = subprocess.run([sys.executable, "-I", str(pe.REPO / "tools/ci/check_enginelib.py"), str(self.temp / "zips" / zips[0]),
                                  "--no-coverage"], capture_output=True, text=True)
        self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)

    def test_windows_z7_objects_fail_the_packaging(self):
        lib = install_tool(self.bin, "lib")
        tree = make_tree(self.temp, "windows", {"jasperengine": windows_engine(debug=WITH_LINES)})
        with self.assertRaises(SystemExit) as raised:
            self.package("--platform", "windows", "--arch", "x64", "--backend", "glcore", "--flavour", "release",
                         "--build", str(tree), "--tool", f"ar={lib}")
        self.assertIn("line tables", str(raised.exception))
        self.assertFalse((self.temp / "out/windows-x64-glcore-release").exists())

    def test_linux_archive_strips_and_keeps_symbols(self):
        ar = install_tool(self.bin, "ar")
        objcopy = install_tool(self.bin, "objcopy")
        # Reproducible, incompressible data for the zipped size check.
        engine = b"\x7fELF" + hashlib.shake_256(b"Engine.cpp").digest(4096)
        members = [("Engine.cpp.o", engine + b".debug_info"), ("ShaderPool.cpp.o", b"\x7fELF"), ("ShaderVariantCompiler.cpp.o", b"\x7fELF"),
                   ("ContentManifest.cpp.o", b"\x7fELF")]
        tree = make_tree(self.temp, "linux", {"jasperengine": write_ar(members)},
                         build={"compilerId": "Clang", "compilerVersion": "23.1.6", "linuxToolchain": "linux-x64-clang-23.1.6-r1",
                                "lto": "thin", "ltoFat": "ON"})
        out = self.package("--platform", "linux", "--arch", "x64", "--backend", "glcore", "--flavour", "release", "--build", str(tree),
                           "--tool", f"ar={ar}", "--tool", f"ranlib={ar}", "--tool", f"objcopy={objcopy}", "--zip", str(self.temp / "zips"))
        runtime = out / "linux-x64-glcore-release"
        self.assertEqual(pe.ar_members((runtime / "lib/libjasperengine.a").read_bytes()), [("Engine.cpp.o", engine)])
        info = json.loads((runtime / "enginelib-info.json").read_text())
        self.assertEqual(info["lto"], {"kind": "thin", "fat": True})
        self.assertEqual(info["toolchain"]["glibcFloor"], "2.35")
        self.assertNotIn("symbols/lib/libjasperengine.a", info["files"])
        with zipfile.ZipFile(self.temp / "zips/jasperengine-enginelib-linux-x64-glcore-release-v9.9.9-symbols.zip") as symbols:
            self.assertEqual(pe.ar_members(symbols.read("lib/libjasperengine.a")), members[:1])
        name = "licenses/CORTAO-LICENSE.txt"
        source = pe.REPO / "engine/shaderlib/LICENSE.CORTAO.txt"
        self.assertEqual(info["files"][name]["sha256"], hashlib.sha256(source.read_bytes()).hexdigest())
        for suffix in ("", "-symbols"):
            with zipfile.ZipFile(self.temp / f"zips/jasperengine-enginelib-linux-x64-glcore-release-v9.9.9{suffix}.zip") as archive:
                self.assertEqual(archive.read(name), source.read_bytes())
        made = self.temp / "zips/jasperengine-enginelib-linux-x64-glcore-release-v9.9.9.zip"
        self.assertEqual(run_quiet(pe.check_archive, made, 150)[0], 0)
        self.assertEqual(pe.check_sizes([made], 0.001), [f"{made.name} is {made.stat().st_size / 1048576:.1f} MB zipped, over R14's 0.001 MB"])
        # the red control: an archive whose engine library still holds a per-game unit
        tampered = self.temp / "tampered.zip"
        with zipfile.ZipFile(made) as source, zipfile.ZipFile(tampered, "w") as target:
            for item in source.infolist():
                data = source.read(item)
                if item.filename == "lib/libjasperengine.a":
                    data = write_ar(pe.ar_members(data) + [("ShaderPool.cpp.o", b"1")])
                target.writestr(item, data)
        status, output = run_quiet(pe.check_archive, tampered, 150)
        self.assertEqual(status, 1)
        self.assertIn("holds per-game units (R6): core/pool/ShaderPool.cpp", output)

    def test_a_missing_or_ambiguous_per_game_object_fails(self):
        ar = install_tool(self.bin, "ar")
        for members, message in (([("Engine.cpp.o", b"x")], "has no object of the per-game units"),
                                 ([("ShaderPool.cpp.o", b"x"), ("ShaderPool.cpp.o", b"y"), ("ShaderVariantCompiler.cpp.o", b"z"),
                                   ("ContentManifest.cpp.o", b"w")], "more than one member")):
            with self.subTest(message=message):
                shutil.rmtree(self.temp / "tree", ignore_errors=True)
                tree = make_tree(self.temp, "linux", {"jasperengine": write_ar(members)})
                with self.assertRaises(SystemExit) as raised:
                    self.package("--platform", "linux", "--arch", "x64", "--backend", "glcore", "--flavour", "release",
                                 "--build", str(tree), "--tool", f"ar={ar}")
                self.assertIn(message, str(raised.exception))

    def test_macos_dry_run_thins_each_slice(self):
        tree = make_tree(self.temp, "macos", {"jasperengine": b"", "lua": b""},
                         build={"compilerId": "AppleClang", "compilerVersion": "17.0.0", "osxArchitectures": "arm64;x86_64",
                                "osxDeploymentTarget": "12.0"})
        (tree / "libjasperengine.a").unlink()
        (tree / "liblua.a").unlink()
        output = run_quiet(pe.main, ["--out", str(self.temp / "out"), "--platform", "macos", "--arch", "universal", "--backend", "metal",
                                     "--flavour", "release", "--build", str(tree), "--dry-run", "--xcode-version", "26.1.1"])[1]
        for expected in ("lipo", "-thin arm64", "-thin x86_64", "-d ", "ShaderPool.cpp.o", "lipo -create", "strip -S"):
            self.assertIn(expected, output)
        info = json.loads((self.temp / "out/macos-universal-metal-release/enginelib-info.json").read_text())
        self.assertEqual(info["toolchain"]["xcode"], "26.1.1")

    def test_ios_dry_run_makes_one_xcframework(self):
        device = make_tree(self.temp / "device", "ios", {"jasperengine": b""}, build={"compilerId": "AppleClang", "osxArchitectures": "arm64"})
        simulator = make_tree(self.temp / "sim", "ios", {"jasperengine": b""},
                              build={"compilerId": "AppleClang", "osxArchitectures": "arm64;x86_64"})
        for tree in (device, simulator):
            (tree / "libjasperengine.a").unlink()
        output = run_quiet(pe.main, ["--out", str(self.temp / "out"), "--platform", "ios", "--arch", "arm64", "--backend", "metal",
                                     "--flavour", "release", "--build", str(device), "--build-sim", str(simulator), "--dry-run"])[1]
        self.assertEqual(output.count("libtool -static"), 2)
        self.assertIn("xcodebuild -create-xcframework -library", output)
        self.assertIn("JasperEngine.xcframework", output)
        lib = self.temp / "out/ios-arm64-metal-release/lib"
        self.assertTrue((lib / "fingerprint.txt").is_file() and (lib / "fingerprint-simulator.txt").is_file())


if __name__ == "__main__":
    if len(sys.argv) > 1 and Path(sys.argv[0]).name != Path(__file__).name:
        sys.exit(tool_main(sys.argv))
    unittest.main()
