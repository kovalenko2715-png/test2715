#!/usr/bin/env python3
"""A game linked against the engine library archives, per platform (docs/specs/S102-prebuilt-engine-library.md AC3,
AC6; S103 AC2 on Android), run by the prebuilt-enginelib-linux lane and the nightly's prebuilt-enginelib-<platform>
jobs:

    python3 tools/ci/enginelib_link.py --platform <linux|windows|macos|web|android|ios> --archives <dir>
        [--backend B] [--editor PATH] [--project tools/fixtures/cpp-cube] [--compare-local] [--no-run]
        [--players-dir D] [--out build/enginelib-link]
    python3 tools/ci/enginelib_link.py --platform android --archives <dir> --players-dir D --size-check [--engine-tree engine]

1. The archives of the platform (jasperengine-enginelib-<platform>-*.zip in --archives) are unpacked into
   <out>/engine-libs/<id>/ (tools/ci/enginelib_fetch.py), the editor's JASPER_ENGINE_LIBS_DIR.
2. AC3: the editor builds the C++-script fixture with `build --method compile --engine-library prebuilt` (iOS:
   exports its Xcode project, `build_project mode: source` with JASPER_ENGINE_LIBRARY=prebuilt, which xcodebuild
   builds: R9, the editor makes no iOS game with native code itself); it must say `engine_library: prebuilt <id>`
   (R12), and its build log (Ninja's, wherever the editor's compile tree is; Xcode's on iOS) must show only the
   game's units: no object of a library the archive ships, but the per-game units its enginelib-info.json lists
   (R6). The units it compiled are printed.
3. The game runs: headless with a screenshot (Linux under Xvfb, Windows, macOS), the browser gate (web), the
   emulator check (Android, tools/android-emulator-test.sh --relaunch --plain-start --task-relaunch launcher|stack|clear-task
   --shaders-shipped, --rotation-check on the prebuilt CppCube, --forbid E/JasperEngine and
   E/SwappyDisplayManager), the simulator to `Engine ready:` (iOS); --no-run skips it (the lane's build-only legs).
4. --compare-local (AC6): the same build with `--engine-library local` (the shared tree, which compiles the
   engine, every module of the archive's variant: Strip Engine Code off in its copy, so both games hold the same
   engine code; only the full variant can be compared so; without LTO when the archive is machine code) must say
   `engine_library: local (...)`, run to a frame within S30 AC5's bar of the prebuilt one (pngdiff --tolerance 8
   --max-fraction 0.002), export the same dynamic symbols, name the same linker (ELF .comment, PE linker version,
   Mach-O ld version, wasm producers) and have every section within 1 % (or 4 KiB) of the prebuilt build's.

5. --size-check (Android, the nightly's prebuilt-enginelib-android job): each full-variant archive linked engine-only (the
   player's own configuration against the archive, as a game's link takes it: ThinLTO on the game's units only), stripped,
   against the same commit's published full player of that ABI (the from-source ThinLTO build of that configuration).
   Their ratio must stay within tools/ci/enginelib-size-budget.json's recorded value plus its tolerance; a lower one is
   said, for the budget to be lowered (a ratchet). No editor and no game: --engine-tree is the commit's engine/.

Results and logs in <out>/<prebuilt|local>/. Exit 0 when every check passed, 1 on the first failure (said), 2 on
usage. The binary facts are read by this script itself (ELF, PE, Mach-O and its universal files, wasm), so the
comparison is the same on every host. Standard library only.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(REPO / "tools" / "mcp"))
import enginelib_fetch  # noqa: E402
import pngdiff  # noqa: E402

PLATFORMS = ("linux", "windows", "macos", "web", "android", "ios")
DEFAULT_BACKEND = {"linux": "glcore", "windows": "d3d11", "macos": "metal", "web": "gles3", "android": "gles3", "ios": "metal"}
SECTION_TOLERANCE = 0.01          # AC6: section sizes within 1 %,
SECTION_SLACK = 4096              # or a page apart: a small section (Mach-O __eh_frame, the few functions compact
                                  # unwind cannot describe) moves by whole entries with the codegen __text's 1 % allows
FRAME_TOLERANCE, FRAME_FRACTION = 8, 0.002   # S30 AC5's bar
EDITOR_NAMES = {"windows": "jasperengine-editor-cmd.exe"}


class Failure(Exception):
    pass


# ------------------------------------------------------------------------------------------- binary facts

def _cstr(data: bytes, offset: int) -> str:
    end = data.find(b"\0", offset)
    return data[offset:end if end >= 0 else len(data)].decode("utf-8", "replace")


def elf_facts(data: bytes) -> dict:
    """Sections (name: size, allocated or not), the dynamic symbols a binary defines (exports) and .comment."""
    is64 = data[4] == 2
    end = "<" if data[5] == 1 else ">"
    if is64:
        shoff, = struct.unpack_from(end + "Q", data, 0x28)
        shentsize, shnum, shstrndx = struct.unpack_from(end + "HHH", data, 0x3A)
    else:
        shoff, = struct.unpack_from(end + "I", data, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from(end + "HHH", data, 0x2E)
    sections = []
    for i in range(shnum):
        base = shoff + i * shentsize
        if is64:
            name, typ, _flags, _addr, offset, size, link, _info, _align, entsize = struct.unpack_from(end + "IIQQQQIIQQ", data, base)
        else:
            name, typ, _flags, _addr, offset, size, link, _info, _align, entsize = struct.unpack_from(end + "IIIIIIIIII", data, base)
        sections.append({"name": name, "type": typ, "offset": offset, "size": size, "link": link, "entsize": entsize})
    strtab = sections[shstrndx] if shstrndx < len(sections) else None
    for s in sections:
        s["name"] = _cstr(data, strtab["offset"] + s["name"]) if strtab else str(s["name"])
    facts = {"format": "elf", "sections": {s["name"]: s["size"] for s in sections if s["name"]}, "exports": [], "linker": ""}
    for s in sections:
        if s["type"] == 11 and s["entsize"]:   # SHT_DYNSYM
            names = sections[s["link"]]
            for k in range(1, s["size"] // s["entsize"]):
                base = s["offset"] + k * s["entsize"]
                if is64:
                    name, info, other, shndx = struct.unpack_from(end + "IBBH", data, base)
                else:
                    name, _value, _size, info, other, shndx = struct.unpack_from(end + "IIIBBH", data, base)
                bind, visibility = info >> 4, other & 3
                if shndx != 0 and bind in (1, 2) and visibility in (0, 3):
                    facts["exports"].append(_cstr(data, names["offset"] + name))
        if s["name"] == ".comment":
            raw = data[s["offset"]:s["offset"] + s["size"]]
            facts["linker"] = "; ".join(sorted({p.decode("utf-8", "replace") for p in raw.split(b"\0") if p}))
    facts["exports"].sort()
    return facts


def pe_facts(data: bytes) -> dict:
    """Sections (virtual size), the export table's names and the optional header's linker version."""
    pe, = struct.unpack_from("<I", data, 0x3C)
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE signature")
    nsections, = struct.unpack_from("<H", data, pe + 6)
    optional_size, = struct.unpack_from("<H", data, pe + 20)
    opt = pe + 24
    magic, major, minor = struct.unpack_from("<HBB", data, opt)
    dirs = opt + (112 if magic == 0x20B else 96)
    export_rva, _export_size = struct.unpack_from("<II", data, dirs)
    sections, table = {}, []
    for i in range(nsections):
        base = opt + optional_size + i * 40
        name = data[base:base + 8].rstrip(b"\0").decode("latin-1")
        vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, base + 8)
        sections[name] = vsize
        table.append((vaddr, max(vsize, rawsize), rawptr))

    def at(rva: int) -> int:
        for vaddr, size, rawptr in table:
            if vaddr <= rva < vaddr + size:
                return rawptr + rva - vaddr
        raise ValueError(f"RVA {rva:#x} in no section")

    exports = []
    if export_rva:
        e = at(export_rva)
        nnames, = struct.unpack_from("<I", data, e + 24)
        names_rva, = struct.unpack_from("<I", data, e + 32)
        for k in range(nnames):
            exports.append(_cstr(data, at(struct.unpack_from("<I", data, at(names_rva) + 4 * k)[0])))
    return {"format": "pe", "sections": sections, "exports": sorted(exports), "linker": f"{major}.{minor}"}


def macho_facts(data: bytes, prefix: str = "") -> dict:
    """Sections (segment,section: size), the external defined symbols and LC_BUILD_VERSION's ld version, per
    architecture of a universal file (prefixed by its CPU type)."""
    magic = data[:4]
    if magic in (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
        wide = magic == b"\xca\xfe\xba\xbf"
        count, = struct.unpack_from(">I", data, 4)
        merged = {"format": "macho", "sections": {}, "exports": [], "linker": ""}
        for i in range(count):
            if wide:
                cpu, _sub, offset, size = struct.unpack_from(">iiQQ", data, 8 + i * 32)
            else:
                cpu, _sub, offset, size = struct.unpack_from(">iiII", data, 8 + i * 20)
            one = macho_facts(data[offset:offset + size], f"{cpu}:")
            merged["sections"].update(one["sections"])
            merged["exports"] += one["exports"]
            merged["linker"] = "; ".join(x for x in (merged["linker"], one["linker"]) if x)
        merged["exports"].sort()
        return merged
    if magic != b"\xcf\xfa\xed\xfe":
        raise ValueError("not a 64-bit Mach-O")
    ncmds, = struct.unpack_from("<I", data, 16)
    pos = 32
    sections, exports, linker = {}, [], []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", data, pos)
        if cmd == 0x19:   # LC_SEGMENT_64
            nsects, = struct.unpack_from("<I", data, pos + 64)
            for k in range(nsects):
                base = pos + 72 + k * 80
                sect = data[base:base + 16].rstrip(b"\0").decode("latin-1")
                seg = data[base + 16:base + 32].rstrip(b"\0").decode("latin-1")
                sections[f"{prefix}{seg},{sect}"], = struct.unpack_from("<Q", data, base + 40)
        elif cmd == 0x2:   # LC_SYMTAB
            symoff, nsyms, stroff, _strsize = struct.unpack_from("<IIII", data, pos + 8)
            for k in range(nsyms):
                strx, ntype, sect, _desc, _value = struct.unpack_from("<IBBHQ", data, symoff + 16 * k)
                if ntype & 0x01 and (ntype & 0x0E) == 0x0E and not ntype & 0xE0:   # N_EXT, N_SECT, not a stab
                    exports.append(f"{prefix}{_cstr(data, stroff + strx)}")
        elif cmd == 0x32:  # LC_BUILD_VERSION
            ntools, = struct.unpack_from("<I", data, pos + 20)
            for k in range(ntools):
                tool, version = struct.unpack_from("<II", data, pos + 24 + 8 * k)
                if tool == 3:   # TOOL_LD
                    linker.append(f"{prefix}ld {version >> 16}.{(version >> 8) & 0xFF}.{version & 0xFF}")
        pos += size
    return {"format": "macho", "sections": sections, "exports": sorted(exports), "linker": "; ".join(linker)}


def _leb(data: bytes, pos: int) -> tuple[int, int]:
    value = shift = 0
    while True:
        byte = data[pos]
        pos += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return value, pos


def wasm_facts(data: bytes) -> dict:
    """Sections (by id, a custom one by name: size), the export names and the producers section's tools."""
    names = {1: "type", 2: "import", 3: "function", 4: "table", 5: "memory", 6: "global", 7: "export", 8: "start",
             9: "element", 10: "code", 11: "data", 12: "datacount", 13: "tag"}
    pos, sections, exports, linker = 8, {}, [], ""
    while pos < len(data):
        sid = data[pos]
        size, body = _leb(data, pos + 1)
        payload = data[body:body + size]
        if sid == 0:
            n, p = _leb(payload, 0)
            name = payload[p:p + n].decode("utf-8", "replace")
            sections[f"custom:{name}"] = size
            if name == "producers":
                linker = payload[p + n:].decode("utf-8", "replace")
                linker = re.sub(r"[^ -~]+", " ", linker).strip()
        else:
            sections[names.get(sid, str(sid))] = size
        if sid == 7:
            count, p = _leb(payload, 0)
            for _ in range(count):
                n, p = _leb(payload, p)
                exports.append(payload[p:p + n].decode("utf-8", "replace"))
                p += n + 1
                _, p = _leb(payload, p)
        pos = body + size
    return {"format": "wasm", "sections": sections, "exports": sorted(exports), "linker": linker}


def binary_facts(path: Path) -> dict:
    return binary_facts_bytes(path.read_bytes(), str(path))


def binary_facts_bytes(data: bytes, what: str = "the binary") -> dict:
    if data[:4] == b"\x7fELF":
        return elf_facts(data)
    if data[:2] == b"MZ":
        return pe_facts(data)
    if data[:4] in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
        return macho_facts(data)
    if data[:4] == b"\0asm":
        return wasm_facts(data)
    raise ValueError(f"{what}: not an ELF, PE, Mach-O or wasm binary")


# the sections that hold no code or data of the game: debug information, notes and ids differ per build; lld's
# .relro_padding is the zero fill from the RELRO segment's end to its page boundary, so its size follows where that
# end falls (two builds whose RELRO data differ by 32 bytes pad by 3,488 and 2,992)
VOLATILE = re.compile(r"(^|,)(\.?debug|__debug|\.note|\.gnu_debuglink|\.comment|\.symtab|\.strtab|\.build.id|custom:name|"
                      r"custom:external_debug_info|custom:producers|\.reloc$|\.relro_padding$)")


def compare(prebuilt: dict, local: dict, tolerance: float = SECTION_TOLERANCE, slack: int = SECTION_SLACK) -> list[str]:
    """AC6's binary comparison: the same exports, the same linker, every section within tolerance or slack bytes."""
    problems = []
    if prebuilt["exports"] != local["exports"]:
        only_p = sorted(set(prebuilt["exports"]) - set(local["exports"]))[:20]
        only_l = sorted(set(local["exports"]) - set(prebuilt["exports"]))[:20]
        problems.append(f"the exported dynamic symbols differ: only prebuilt {only_p}, only local {only_l}")
    if prebuilt["linker"] != local["linker"]:
        problems.append(f"another linker: prebuilt {prebuilt['linker']!r}, local {local['linker']!r}")
    names = sorted(n for n in set(prebuilt["sections"]) | set(local["sections"]) if not VOLATILE.search(n))
    for name in names:
        a, b = prebuilt["sections"].get(name), local["sections"].get(name)
        if a is None or b is None:
            problems.append(f"section {name} only in the {'local' if a is None else 'prebuilt'} build")
        elif max(a, b) and abs(a - b) > max(tolerance * max(a, b), slack):
            problems.append(f"section {name}: {a:,} bytes prebuilt, {b:,} local ({abs(a - b) / max(a, b):.2%} apart, "
                            f"over {tolerance:.0%} and {slack:,} bytes)")
    return problems


# ------------------------------------------------------------------------------------------- the build log

def ninja_objects(log: Path) -> list[str]:
    """The objects a Ninja build compiled, from its .ninja_log (v5/v6: start, end, mtime, output, hash)."""
    objects = []
    for line in log.read_text(errors="replace").splitlines():
        parts = line.split("\t")
        if len(parts) >= 4 and re.search(r"\.(o|obj)$", parts[3]):
            objects.append(parts[3])
    return sorted(set(objects))


def xcode_sources(log_text: str) -> list[str]:
    """The sources an xcodebuild log compiled (its CompileC lines name the object, then the source; a space in a
    path is escaped: `JasperEngine\\ iOS.build`)."""
    paths = re.findall(r"^CompileC (?:\\ |\S)+?\.o ((?:\\ |\S)+) ", log_text, re.M)
    return sorted({p.replace("\\ ", " ") for p in paths})


ENGINE_SOURCE = re.compile(r"[/\\]engine[/\\](core|renders|libs|platform|player)[/\\]")
ENGINE_DIRS = ("core", "renders", "libs", "platform", "player")


def foreign_sources(sources: list[str], per_game: list[str], export_root: Path | None = None) -> list[str]:
    """The engine sources an Xcode build compiled (the exported project copies the engine tree, so a source of it
    is the engine's whatever its target) but the per-game units. A source export holds that tree at its root
    (<export>/core/...), the repository under engine/."""
    allowed = {re.sub(r"\.(c|cc|cpp|cxx|m|mm)$", "", Path(u.replace("\\", "/")).name) for u in per_game}

    def engine(source: str) -> bool:
        if ENGINE_SOURCE.search(source):
            return True
        if export_root is None:
            return False
        try:
            return Path(source).relative_to(export_root).parts[0] in ENGINE_DIRS
        except ValueError:
            return False

    return [s for s in sources if engine(s) and re.sub(r"\.(c|cc|cpp|cxx|m|mm)$", "", Path(s).name) not in allowed]


def object_target(path: str) -> str:
    """The CMake target of an object (CMakeFiles/<target>.dir/...), or "" (Xcode: its .build directory)."""
    m = re.search(r"CMakeFiles[/\\]([^/\\]+)\.dir[/\\]", path) or re.search(r"[/\\]([^/\\]+)\.build[/\\]", path)
    return m.group(1) if m else ""


def library_targets(info: dict) -> set[str]:
    """The targets whose libraries an archive ships (lib/libjasperengine.a: jasperengine; lib/rmlui.lib: rmlui)."""
    out = set()
    for rel in info.get("files", {}):
        m = re.match(r"lib/(?:.*/)?(?:lib)?([^/]+?)\.(a|lib)$", rel)
        if m:
            out.add(m.group(1))
    return out


def foreign_objects(objects: list[str], targets: set[str], per_game: list[str]) -> list[str]:
    """The objects a prebuilt build compiled that the archive already holds (AC3: only the game's units)."""
    allowed = {re.sub(r"\.(c|cc|cpp|cxx|m|mm)$", "", Path(u.replace("\\", "/")).name) for u in per_game}
    bad = []
    for obj in objects:
        stem = re.sub(r"\.(c|cc|cpp|cxx|m|mm)$", "", re.sub(r"\.(o|obj)$", "", Path(obj.replace("\\", "/")).name))
        if object_target(obj) in targets and stem not in allowed:
            bad.append(obj)
    return bad


# ------------------------------------------------------------------------------------------- the run

def run(args: list, *, cwd: Path | None = None, env: dict | None = None, timeout: float = 3600, check: bool = True,
        log: Path | None = None) -> subprocess.CompletedProcess:
    started = time.monotonic()
    result = subprocess.run([str(a) for a in args], cwd=cwd, env=env, capture_output=True, text=True, errors="replace", timeout=timeout)
    result.seconds = time.monotonic() - started  # type: ignore[attr-defined]
    if log:
        log.parent.mkdir(parents=True, exist_ok=True)
        log.write_text(f"$ {' '.join(str(a) for a in args)}\n{result.stdout}\n{result.stderr}\nexit {result.returncode}\n")
    if check and result.returncode != 0:
        raise Failure(f"{' '.join(str(a) for a in args)} exited {result.returncode}\n{result.stdout[-4000:]}\n{result.stderr[-4000:]}")
    return result


def keyed(result: subprocess.CompletedProcess, key: str) -> list[str]:
    return [line[len(key) + 2:].strip() for line in result.stdout.splitlines() if line.startswith(key + ": ")]


def all_modules() -> list[str]:
    """Every optional engine module (engine/player/variants.json), what the full variant holds."""
    return json.loads((REPO / "engine/player/variants.json").read_text(encoding="utf-8"))["modules"]


def compile_every_module(project: Path) -> None:
    """Strip Engine Code off in the project's copy (export.stripEngineCode: false): the editor compiles every
    module, not only those the game's content needs."""
    path = project / "project.yaml"
    text = path.read_text(encoding="utf-8")
    if re.search(r"^export:[ \t]*\n", text, re.M):
        text = re.sub(r"^export:[ \t]*\n", "export:\n  stripEngineCode: false\n", text, count=1, flags=re.M)
    else:
        text = text.rstrip("\n") + "\nexport:\n  stripEngineCode: false\n"
    path.write_text(text, encoding="utf-8")


def linked_archive(prebuilt: "Build", infos: list[dict]) -> dict:
    """The enginelib-info.json of the archive the prebuilt build linked; Android's names one per ABI (`prebuilt
    android-arm64-gles3-release, android-x64-gles3-release`), of one variant: the first's."""
    said = keyed(prebuilt.result, "engine_library")[0]
    ids = [i.strip() for i in said.removeprefix("prebuilt").split(",") if i.strip()]
    known = {i.get("id"): i for i in infos}
    if not ids or any(i not in known for i in ids):
        raise Failure(f"prebuilt: it linked {said.removeprefix('prebuilt').strip()}, not only archives unpacked ({', '.join(known)})")
    return known[ids[0]]


def archive_modules(prebuilt: "Build", infos: list[dict]) -> list[str]:
    """The modules of the archive the prebuilt build linked (its enginelib-info.json), which its game ships whatever
    the game needs of them: AC6's shared-tree build must compile the same set to be the same engine."""
    info = linked_archive(prebuilt, infos)
    modules = sorted(info.get("modules") or [])
    shipped = sorted(" ".join(keyed(prebuilt.result, "modules")).split())
    if shipped != modules:
        raise Failure(f"prebuilt: the game ships the modules {shipped}, not its archive's {modules}")
    if modules != sorted(all_modules()):
        # the editor compiles either what the content needs or every module (Strip Engine Code off)
        raise Failure(f"AC6: the archive {info['id']} holds {modules}, which a shared-tree build cannot be told to compile; "
                      "compare a game whose prebuilt build links the full variant")
    return modules


class Build:
    """One build of the fixture by the editor, in <out>/<mode>/ with its own caches (so its build tree is found).
    modules: compile exactly these (every module: see archive_modules). machine_code: no link-time optimisation
    (JASPERENGINE_RELEASE_LTO=OFF, Android's JASPERENGINE_ANDROID_THINLTO=OFF), as an archive of machine-code objects is linked (S102 §9: the prebuilt game is
    the same code as a shared-tree build without LTO, not the players' ThinLTO code)."""

    def __init__(self, ns, mode: str, modules: list[str] | None = None, machine_code: bool = False):
        self.ns, self.mode, self.modules, self.machine_code = ns, mode, modules, machine_code
        self.root = ns.out / mode
        self.home = self.root / "home"
        self.game_out = self.root / "game-out"
        self.result: subprocess.CompletedProcess | None = None

    def env(self) -> dict:
        env = dict(os.environ)
        env.update(XDG_CACHE_HOME=str(self.home / "cache"), XDG_DATA_HOME=str(self.home / "data"), CMAKE_GENERATOR="Ninja",
                   JASPER_ENGINE_LIBS_DIR=str(self.ns.libs), JASPER_TOOLCHAINS_DIR=str(self.ns.toolchains))
        if self.ns.platform == "windows":
            env["LOCALAPPDATA"] = str(self.home / "localappdata")
        if self.machine_code:
            env["JASPERENGINE_RELEASE_LTO"] = "OFF"
            env["JASPERENGINE_ANDROID_THINLTO"] = "OFF"
        if self.ns.platform == "ios":
            env["JASPER_ENGINE_LIBRARY"] = self.mode
        if shutil.which("ccache"):
            env.update(CMAKE_C_COMPILER_LAUNCHER="ccache", CMAKE_CXX_COMPILER_LAUNCHER="ccache")
        return env

    def build(self) -> subprocess.CompletedProcess:
        shutil.rmtree(self.root, ignore_errors=True)
        project = self.root / "project"
        shutil.copytree(self.ns.project, project)
        if self.modules is not None:
            compile_every_module(project)
        if self.ns.platform == "ios":
            self.export_xcode_project(project)
        else:
            args = [self.ns.editor, "build", "--project", project, "--platform", self.ns.platform, "--backend", self.ns.backend,
                    "--method", "compile", "--engine-library", self.mode, "--engine-libs-dir", self.ns.libs, "--out", self.game_out]
            if self.ns.players_dir:
                args += ["--players-dir", self.ns.players_dir]
            if self.ns.platform == "android":
                # the universal APK, which the emulator installs and AC6 reads (a project's default is the App Bundle)
                args += ["--android-format", "apk"]
            if self.ns.platform == "linux" and shutil.which("dbus-run-session"):
                args = ["dbus-run-session", "--", *args]
            self.result = run(args, cwd=self.root, env=self.env(), log=self.root / "build.log")
        said = keyed(self.result, "engine_library")
        want = "prebuilt " if self.mode == "prebuilt" else "local ("
        if not said or not said[0].startswith(want):
            raise Failure(f"{self.mode}: the build said engine_library {said or '(nothing)'}, not '{want.strip()}...' (R12)\n"
                          f"{self.result.stdout[-3000:]}")
        print(f"ok: {self.mode} build in {self.result.seconds:.0f} s: engine_library: {said[0]}")
        if self.modules is not None:
            compiled = sorted(" ".join(keyed(self.result, "modules")).split())
            if compiled != self.modules:
                raise Failure(f"{self.mode}: the build compiled the modules {compiled}, not the archive's {self.modules} (AC6: like with like)")
            print(f"ok: {self.mode}: the archive's {len(self.modules)} modules compiled")
        if self.machine_code and any(line.startswith("Release link:") and ("ThinLTO" in line or "GCC LTO" in line)
                                     for line in (l.split("-- ", 1)[-1] for l in self.result.stdout.splitlines())):
            raise Failure(f"{self.mode}: the build linked with LTO, unlike the archive's machine code (JASPERENGINE_RELEASE_LTO=OFF)")
        return self.result

    def export_xcode_project(self, project: Path) -> None:
        """iOS: the Xcode project of the game (Build Settings > Export source; R9), linking the archive's xcframework
        or compiling the engine as JASPER_ENGINE_LIBRARY says, into the export's default folder (where an agent may
        write one). The result is kept with `build`'s keys (R12: engine_library, output)."""
        request = {"mode": "source", "platform": "ios", "backends": ["metal-ios"], "timeout_seconds": 3000}
        result = run([self.ns.editor, "call", "--project", project, "--timeout", "3600", "--structured", "build_project",
                      json.dumps(request)], cwd=self.root, env=self.env(), timeout=3700, log=self.root / "build.log")
        try:
            job = json.loads(result.stdout[result.stdout.index("{"):])
            content = job.get("result") or {}   # (the finished job's: get_job's shape)
        except (ValueError, AttributeError) as e:
            raise Failure(f"{self.mode}: build_project printed no result ({e})\n{result.stdout[-3000:]}")
        said = content.get("engine_library", "")
        if said == "local":
            said = f"local ({'; '.join(content.get('engine_library_reasons') or []) or 'Compile Locally chosen'})"
        self.game_out = Path(content.get("output_dir", ""))
        if not self.game_out.is_dir():
            raise Failure(f"{self.mode}: the export's output_dir {self.game_out} is no folder\n{result.stdout[-3000:]}")
        result.stdout = f"engine_library: {said}\noutput: {self.game_out}\n" + result.stdout
        log = self.root / "build.log"
        log.write_text(f"engine_library: {said}\noutput: {self.game_out}\n" + log.read_text(errors="replace"))
        self.result = result

    def load(self) -> None:
        """--run-only: the result of an earlier invocation's build (its build.log)."""
        log = self.root / "build.log"
        if not log.is_file():
            raise Failure(f"{self.mode}: no build at {self.root} (--run-only runs what an earlier invocation built)")
        text = log.read_text(errors="replace")
        self.result = subprocess.CompletedProcess([], 0, stdout=text, stderr="")
        if self.ns.platform == "ios" and keyed(self.result, "output"):
            self.game_out = Path(keyed(self.result, "output")[0])

    def executable(self) -> Path:
        found = keyed(self.result, "executable")
        if not found:
            raise Failure(f"{self.mode}: the build printed no executable")
        exe = Path(found[0])
        return exe if exe.is_absolute() else self.root / exe

    def ninja_logs(self) -> list[Path]:
        """The Ninja logs of the build: under its root (Linux, where XDG_CACHE_HOME puts the editor's compile tree),
        else in the build tree its configure names (CMake's "Build files have been written to"), else in the shared
        compile tree the editor names. Windows keeps that tree in the known LocalAppData folder whatever LOCALAPPDATA
        says (SHGetKnownFolderPath), macOS in ~/Library/Caches."""
        logs = set(self.root.rglob(".ninja_log"))
        text = f"{self.result.stdout}\n{self.result.stderr}" if self.result else ""
        for tree in re.findall(r"Build files have been written to: (.+?)\s*$", text, re.M):
            logs.update(p for p in [Path(tree) / ".ninja_log"] if p.is_file())
        if not logs:
            for tree in re.findall(r"Building in the shared compile tree (.+?)\s*$", text, re.M):
                logs.update(p for p in Path(tree).glob("build*/.ninja_log") if p.parent.name.endswith("-prebuilt") == (self.mode == "prebuilt"))
        return sorted(logs, key=lambda p: p.stat().st_mtime)


# the pinned toolchains a platform's build needs, which the editor installs (`toolchains install <group>`); Windows
# and Apple use the vendor's, which it only checks (R8)
TOOLCHAIN_GROUP = {"linux": "linux", "web": "web", "android": "android"}


def ensure_toolchains(ns) -> None:
    """Installs the platform's pinned toolchains into ns.toolchains (the SDK licences accepted, as CI's Android image
    accepts them); a second call finds them ready."""
    group = TOOLCHAIN_GROUP.get(ns.platform)
    if not group:
        return
    env = dict(os.environ, JASPER_TOOLCHAINS_DIR=str(ns.toolchains))
    result = subprocess.run([str(ns.editor), "toolchains", "install", group], input="y\n" * 20, env=env, capture_output=True,
                            text=True, errors="replace", timeout=3600)
    (ns.out / f"toolchains-{group}.log").write_text(result.stdout + result.stderr)
    if result.returncode != 0:
        raise Failure(f"toolchains install {group} exited {result.returncode}\n{result.stdout[-2000:]}\n{result.stderr[-2000:]}")
    print(f"ok: the pinned {group} toolchains in {ns.toolchains}")


def platform_archives(directory: Path, platform: str) -> list[Path]:
    """The platform's engine library archives in `directory`: not their -symbols.zip, which the packager writes beside
    them and which holds no enginelib-info.json (the editor and enginelib_fetch.py leave it out too)."""
    return sorted(p for p in directory.glob(f"jasperengine-enginelib-{platform}-*.zip") if not p.name.endswith("-symbols.zip"))


def check_units(build: Build, infos: list[dict]) -> None:
    """AC3: the prebuilt build compiled the game's units only, and says which."""
    targets = set().union(*(library_targets(i) for i in infos))
    per_game = [u for i in infos for u in i.get("perGameUnits", [])]
    if build.ns.platform == "ios":
        objects = xcode_sources((build.root / "xcodebuild.log").read_text(errors="replace"))
        bad = foreign_sources(objects, per_game, build.game_out)
    else:
        logs = build.ninja_logs()
        if not logs:
            raise Failure("prebuilt: no .ninja_log under the build's directories: where did it build?")
        objects = sorted({o for log in logs for o in ninja_objects(log)})
        bad = foreign_objects(objects, targets, per_game)
    print(f"enginelib: the prebuilt build compiled {len(objects)} unit(s): " + ", ".join(Path(o).name for o in objects[:60])
          + (" ..." if len(objects) > 60 else ""))
    if bad:
        raise Failure(f"prebuilt: it compiled {len(bad)} unit(s) the archive holds (AC3: only the game's units): {bad[:20]}")
    if not objects:
        raise Failure("prebuilt: the build log shows no unit compiled (not even the game's scripts)")
    print("ok: only the game's units (scripts, generated scenes, the per-game units)")


def run_game(build: Build) -> Path | None:
    """Runs the built game the platform's way; the frame for AC6 (None where the run gives none)."""
    ns = build.ns
    shot = build.root / "frame.png"
    if ns.platform in ("linux", "windows", "macos"):
        exe = build.executable()
        args = [exe, "--headless", "--after-ready", "--quit-after", "30", "--fixed-fps", "60", "--screenshot", shot, "--fail-on-error"]
        if ns.platform == "linux" and not os.environ.get("DISPLAY"):
            args = [REPO / "tools/with-xvfb.sh", *args]
        game = run(args, cwd=exe.parent, timeout=600, check=False, log=build.root / "run.log")
        if game.returncode != 0 or not shot.is_file():
            raise Failure(f"{build.mode}: the game exited {game.returncode}\n{game.stdout[-3000:]}\n{game.stderr[-3000:]}")
        if pngdiff.flat(pngdiff.load(shot), tolerance=FRAME_TOLERANCE):
            raise Failure(f"{build.mode}: the frame is one colour (nothing drawn): {shot}")
    elif ns.platform == "web":
        result = run([sys.executable, REPO / "tools/web/browser_gate.py", "--root", build.game_out, "--page", "index.html",
                      "--until-ready", "--screenshot", shot, "--transcript", build.root / "gate.log"], timeout=600, check=False,
                     log=build.root / "run.log")
        if result.returncode != 0 or not shot.is_file():
            raise Failure(f"{build.mode}: the browser gate failed ({result.returncode})\n{result.stdout[-3000:]}")
    elif ns.platform == "android":
        if not Path("/dev/kvm").exists():
            raise Failure("android: no /dev/kvm on this runner: the emulator check cannot run (AC3)")
        apk = next(iter(sorted(build.game_out.rglob("*.apk"))), None)
        if apk is None:
            raise Failure(f"{build.mode}: the build made no APK")
        # (its --out is a path under build/ of the checkout; screen.png is the frame before the relaunch)
        # (JASPER_DOCKER_IMAGE is the Android build image CI's image action sets, which the emulator check would take
        # as its emulator image: it builds its own instead)
        emulator = build.root / "emulator"
        env = {k: v for k, v in os.environ.items() if k != "JASPER_DOCKER_IMAGE"}
        # (--shaders-shipped: the game draws with the .sdat files its build ships, none missing or compiled at runtime)
        # (--task-relaunch: the activity started again while it lives, as a launcher's CLEAR_TASK intent and an
        # intent stacking a second instance do: one engine run at a time in the process, the survivor drawing)
        # (--plain-start --task-relaunch launcher: the launcher icon after a start that was not the launcher's
        # puts a second instance on the first; it yields, as the stacked one does: one engine run in all)
        # Only CppCube reports Screen.orientation. Exercise the turns once, on the prebuilt leg.
        rotation = ["--rotation-check"] if build.mode == "prebuilt" and ns.project == REPO / "tools/fixtures/cpp-cube" else []
        run([REPO / "tools/android-emulator-test.sh", apk, "--relaunch", "--plain-start", "--task-relaunch", "launcher",
             "--task-relaunch", "stack", "--task-relaunch", "clear-task", "--shaders-shipped", "--forbid", "GameTextInput_init twice",
             *rotation, "--forbid", "E/JasperEngine",
             # Swappy's display manager from the app's dex (#971)
             "--forbid", "E/SwappyDisplayManager", "--out",
             emulator.relative_to(REPO)], cwd=REPO, env=env, timeout=1800, log=build.root / "run.log")
        if (emulator / "screen.png").is_file():
            shutil.copy(emulator / "screen.png", shot)
    elif ns.platform == "ios":
        run([REPO / "tools/ci/enginelib_ios.sh", "run", build.game_out, shot], timeout=1800, log=build.root / "run.log")
    print(f"ok: {build.mode}: the game ran" + (f", frame {shot}" if shot.is_file() else ""))
    return shot if shot.is_file() else None


def compare_frames(frame: Path | None, local_frame: Path | None) -> None:
    if frame and local_frame:
        same, fraction = pngdiff.compare(pngdiff.load(frame), pngdiff.load(local_frame), FRAME_TOLERANCE, FRAME_FRACTION)[:2]
        if not same:
            raise Failure(f"AC6: the prebuilt frame is not the shared tree's: {fraction:.4%} of the pixels differ "
                          f"(at most {FRAME_FRACTION:.1%} may, by over {FRAME_TOLERANCE})")
        print(f"ok: the prebuilt and the shared-tree games draw the same frame ({fraction:.4%} of the pixels differ)")


def run_only(ns) -> int:
    builds = [Build(ns, mode) for mode in ("prebuilt", "local") if (ns.out / mode / "build.log").is_file()]
    if not builds or builds[0].mode != "prebuilt":
        raise Failure(f"no prebuilt build under {ns.out} to run")
    for b in builds:
        b.load()
    frames = [run_game(b) for b in builds]
    if len(frames) == 2:
        compare_frames(*frames)
    print(f"enginelib_link: {ns.platform}: every run passed")
    return 0


SIZE_BUDGET = HERE / "enginelib-size-budget.json"
# configure values of an archive's tree a game's configure does not take: its own LTO and manifest, the archive itself,
# the archive builder's compiler launchers and make program
SIZE_SKIPPED_CACHE = {"JASPERENGINE_ANDROID_THINLTO", "JASPERENGINE_ENGINELIB_MANIFEST", "JASPERENGINE_PREBUILT_ENGINE",
                      "CMAKE_C_COMPILER_LAUNCHER", "CMAKE_CXX_COMPILER_LAUNCHER", "CMAKE_MAKE_PROGRAM"}


def size_problems(measured: dict[str, float], budget: dict) -> tuple[list[str], list[str]]:
    """The size check's verdict: measured is ABI -> the ratio of the prebuilt-linked engine to the published player of the
    same commit. Over the recorded ratio times (1 + tolerance), or unrecorded: a failure; under it by more than a
    thousandth: a note asking for the budget to be lowered."""
    tolerance = float(budget.get("tolerance", 0.02))
    recorded = budget.get("android", {})
    failures, notes = [], []
    for abi, ratio in sorted(measured.items()):
        limit = recorded.get(abi)
        if not isinstance(limit, (int, float)):
            failures.append(f"{abi}: {ratio:.4f} of the player has no recorded budget: add \"{abi}\": {ratio:.4f} to "
                            "tools/ci/enginelib-size-budget.json")
        elif ratio > limit * (1 + tolerance):
            failures.append(f"{abi}: the prebuilt-linked engine is {ratio:.4f} of the from-source player, over the recorded "
                            f"{limit:.4f} by more than {tolerance:.0%}: the archive's objects or the game's link lost something "
                            "(sections, gc, ICF), or the archive carries more than its variant")
        elif ratio < limit - 0.001:
            notes.append(f"{abi}: {ratio:.4f} of the player, under the recorded {limit:.4f}: lower it in "
                         "tools/ci/enginelib-size-budget.json (the ratchet)")
    return failures, notes


def android_engine_link(info: dict, archive_dir: Path, engine: Path, out: Path) -> Path:
    """The archive's own configuration (its enginelib-info.json cmakeCache) linked against the archive: the engine part of
    every prebuilt game's library (about 15 s); the stripped .so"""
    cache = info.get("cmakeCache") or {}
    sdk = Path(os.environ.get("ANDROID_HOME") or "/opt/android-sdk")
    ndk = Path(cache.get("ANDROID_NDK") or sdk / "ndk" / str((info.get("toolchain") or {}).get("ndk", "")))
    cmake_bins = sorted((sdk / "cmake").glob("*/bin"), key=lambda p: [int(x) for x in re.findall(r"\d+", p.parent.name)])
    if not ndk.is_dir() or not cmake_bins:
        raise Failure(f"size check: no NDK {ndk} or SDK CMake under {sdk / 'cmake'}")
    cmake = cmake_bins[-1]
    args = [f"-D{k}={v}" for k, v in cache.items() if k not in SIZE_SKIPPED_CACHE and " " not in str(v)]
    shutil.rmtree(out, ignore_errors=True)
    run([cmake / "cmake", "-S", engine, "-B", out, "-G", "Ninja", *args, f"-DCMAKE_MAKE_PROGRAM={cmake / 'ninja'}",
         f"-DCMAKE_TOOLCHAIN_FILE={ndk / 'build/cmake/android.toolchain.cmake'}", f"-DANDROID_NDK={ndk}", "-DJASPERENGINE_PLAYER=ON",
         f"-DJASPERENGINE_PREBUILT_ENGINE={archive_dir}"], timeout=1800)
    run([cmake / "cmake", "--build", out, "--target", "jasperengine-android"], timeout=1800)
    built = next(out.rglob("libjasperengine-android.so"), None)
    if not built:
        raise Failure(f"size check: the engine-only link made no libjasperengine-android.so under {out}")
    stripped = out / "stripped.so"
    run([next(ndk.glob("toolchains/llvm/prebuilt/*/bin/llvm-strip")), "--strip-all", "-o", stripped, built])
    return stripped


def size_check(ns, infos: list[dict]) -> int:
    budget = json.loads(SIZE_BUDGET.read_text())
    measured = {}
    for info in infos:
        if info.get("variant", "full") != "full" or info.get("flavour") != "release":
            continue
        abi = info.get("abi", "")
        player = (ns.players_dir / f"android-universal-{info.get('backend', 'gles3')}-release" / "android" / "lib" / abi /
                  "libjasperengine-android.so")
        if not player.is_file():
            raise Failure(f"size check: no published player library {player} for the archive {info['id']}")
        linked = android_engine_link(info, ns.libs / info["id"], ns.engine_tree, ns.out / "size" / info["id"])
        measured[abi] = linked.stat().st_size / player.stat().st_size
        print(f"size: {info['id']}: prebuilt-linked engine {linked.stat().st_size:,} bytes, from-source player "
              f"{player.stat().st_size:,} bytes, ratio {measured[abi]:.4f} (budget {budget.get('android', {}).get(abi, 'none')})")
    if not measured:
        raise Failure("size check: no full-variant release Android archive in --archives")
    failures, notes = size_problems(measured, budget)
    for note in notes:
        print(f"note: {note}")
    if failures:
        raise Failure("size check:\n  " + "\n  ".join(failures))
    print(f"ok: the prebuilt-linked engine is within its recorded size of the from-source player for {', '.join(sorted(measured))}")
    return 0


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--platform", required=True, choices=PLATFORMS)
    ap.add_argument("--archives", required=True, type=Path, help="the run's archives (jasperengine-enginelib-*.zip)")
    ap.add_argument("--backend", help="default: the platform's first")
    ap.add_argument("--editor", type=Path, help="default: build/linux/editor-install/bin/jasperengine-editor (Windows: the "
                    "release zip's jasperengine-editor-cmd.exe, macOS: the app's binary, given here)")
    # (a C++-script game that draws: a flat frame would pass AC6's comparison and prove nothing)
    ap.add_argument("--project", type=Path, default=REPO / "tools/fixtures/cpp-cube")
    ap.add_argument("--compare-local", action="store_true", help="AC6: also the shared-tree build, compared")
    ap.add_argument("--no-run", action="store_true", help="build and check the units only")
    ap.add_argument("--run-only", action="store_true", help="run (and compare the frames of) what an earlier --no-run "
                    "invocation built, e.g. Android's emulator check outside the image that built it")
    ap.add_argument("--units-of", type=Path, help="only AC3's unit check, of the Ninja logs under this directory (a build "
                    "another script made, e.g. tools/ci/android_compile.sh's)")
    ap.add_argument("--toolchains-dir", type=Path, help="the pinned toolchains every build uses (JASPER_TOOLCHAINS_DIR; default: "
                    "the environment's, else <out>/toolchains); the platform's are installed there first")
    ap.add_argument("--players-dir", type=Path, help="the player runtimes a build needs (`build --players-dir`: Android's "
                    "template, S103 R6)")
    ap.add_argument("--size-check", action="store_true", help="Android: the prebuilt-linked engine against the published "
                    "player, within tools/ci/enginelib-size-budget.json (no editor, no game)")
    ap.add_argument("--engine-tree", type=Path, default=REPO / "engine", help="--size-check: the archives' commit's engine/")
    ap.add_argument("--out", type=Path, default=REPO / "build/enginelib-link")
    ns = ap.parse_args(argv)
    ns.backend = ns.backend or DEFAULT_BACKEND[ns.platform]
    ns.editor = (ns.editor or REPO / "build/linux/editor-install/bin/jasperengine-editor").resolve()
    ns.out = ns.out.resolve()
    ns.libs = ns.out / "engine-libs"
    ns.project = ns.project.resolve()
    ns.players_dir = ns.players_dir.resolve() if ns.players_dir else None
    ns.toolchains = (ns.toolchains_dir or Path(os.environ.get("JASPER_TOOLCHAINS_DIR") or ns.out / "toolchains")).resolve()
    if ns.run_only and ns.no_run:
        print("enginelib_link: --run-only and --no-run exclude each other", file=sys.stderr)
        return 2
    ns.engine_tree = ns.engine_tree.resolve()
    if ns.size_check and (ns.platform != "android" or not ns.players_dir):
        print("enginelib_link: --size-check is Android's, with --players-dir", file=sys.stderr)
        return 2
    if not ns.editor.is_file() and not ns.run_only and not ns.units_of and not ns.size_check:
        print(f"enginelib_link: no editor at {ns.editor}", file=sys.stderr)
        return 2
    try:
        if ns.run_only:
            return run_only(ns)
        infos = enginelib_fetch.extract(platform_archives(ns.archives, ns.platform), ns.libs)
        if not infos:
            raise Failure(f"no jasperengine-enginelib-{ns.platform}-*.zip in {ns.archives}")
        print(f"ok: {len(infos)} archive(s) unpacked into {ns.libs}: {', '.join(i['id'] for i in infos)}")
        if ns.size_check:
            ns.out.mkdir(parents=True, exist_ok=True)
            return size_check(ns, infos)
        if ns.units_of:
            other = Build(ns, "prebuilt")
            other.root = ns.units_of.resolve()
            check_units(other, infos)
            return 0
        ns.out.mkdir(parents=True, exist_ok=True)
        ensure_toolchains(ns)
        prebuilt = Build(ns, "prebuilt")
        prebuilt.build()
        if ns.platform == "ios":
            run([REPO / "tools/ci/enginelib_ios.sh", "build", prebuilt.game_out, prebuilt.root / "xcodebuild.log"], timeout=3600)
        check_units(prebuilt, infos)
        frame = None if ns.no_run else run_game(prebuilt)
        if ns.compare_local:
            archive = linked_archive(prebuilt, infos)
            if ns.platform == "ios":
                # a source export compiles every module (Exporter::compiledModules), the full variant's
                if sorted(archive.get("modules") or []) != sorted(all_modules()):
                    raise Failure(f"AC6: the archive {archive['id']} is not the full variant, which a source export compiles")
                local = Build(ns, "local")
            else:
                local = Build(ns, "local", modules=archive_modules(prebuilt, infos),
                              machine_code=(archive.get("lto") or {}).get("kind", "none") == "none")
            local.build()
            if ns.platform == "ios":
                run([REPO / "tools/ci/enginelib_ios.sh", "build", local.game_out, local.root / "xcodebuild.log"], timeout=3600)
            local_frame = None if ns.no_run else run_game(local)
            compare_frames(frame, local_frame)
            if ns.platform in ("linux", "windows", "macos", "web", "android"):
                a, b = (binary_facts(enginelib_fetch.game_binary(x.game_out, ns.platform)) for x in (prebuilt, local))
                problems = compare(a, b)
                if problems:
                    raise Failure("AC6: the prebuilt game is not the shared tree's:\n  " + "\n  ".join(problems))
                print(f"ok: the same {len(a['exports'])} exported symbols, the same linker ({a['linker'] or 'none recorded'}), "
                      f"every one of {len(a['sections'])} sections within {SECTION_TOLERANCE:.0%} or {SECTION_SLACK:,} bytes")
        print(f"enginelib_link: {ns.platform} {ns.backend}: every check passed")
        return 0
    except Failure as e:
        print(f"FAIL: {e}")
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
