#!/usr/bin/env python3
"""Tests of the pinned Linux toolchain's tooling (python3 -I tools/toolchains/test_linux_toolchain.py;
docs/specs/S102-prebuilt-engine-library.md R18, AC4): the description file and docker/linux.Dockerfile agree,
archives are written byte for byte from contents alone, the source offer check refuses a binary package without
its exact source, the dependency closure, the install refuses a changed byte and leaves nothing, and
engine/cmake/JasperLinuxClang.cmake refuses a missing, incomplete or other-revision toolchain rather than
configure with the system compiler. Needs python3 and cmake 3.20 or newer.
"""

from __future__ import annotations

import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(HERE))
import linux_toolchain as lt  # noqa: E402

TOOLCHAIN_FILE = REPO / "engine" / "cmake" / "JasperLinuxClang.cmake"


def make_tree(root: Path, files: dict[str, bytes], links: dict[str, str] | None = None, executable: set[str] = frozenset()) -> None:
    for name, data in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        path.chmod(0o755 if name in executable else 0o644)
    for name, target in (links or {}).items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        os.symlink(target, path)


class TempCase(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="linux-toolchain-test-"))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)


class DescriptionTest(unittest.TestCase):
    def setUp(self):
        self.d = lt.load_description()

    def test_names_follow_the_revision(self):
        d = self.d
        self.assertRegex(d["revision"], r"^r[1-9][0-9]*$")
        self.assertEqual(d["name"], f"linux-x64-clang-{d['llvm_version']}-{d['revision']}")
        self.assertEqual(d["release_tag"], f"toolchain-{d['name']}")
        self.assertTrue(d["release_url"].endswith(f"/releases/download/{d['release_tag']}/"))
        self.assertEqual(d["assets"]["toolchain"]["name"], f"{d['name']}.tar.zst")
        self.assertEqual(d["assets"]["sysroot"]["name"], f"linux-x64-sysroot-glibc2.35-{d['revision']}.tar.zst")
        self.assertEqual(d["assets"]["sources"]["name"], f"linux-x64-sysroot-glibc2.35-{d['revision']}-sources.tar")
        major = d["llvm_version"].split(".")[0]
        self.assertIn(f"llvmorg-{d['llvm_version']}/", d["llvm"]["url"])
        self.assertIn(f"bin/clang-{major}", d["llvm"]["files"])
        self.assertIn(f"lib/clang/{major}/include/", d["llvm"]["files"])

    def test_inputs_are_pinned(self):
        d = self.d
        self.assertRegex(d["build"]["image"], r"@sha256:[0-9a-f]{64}$")
        self.assertRegex(d["ubuntu"]["mirror"], r"^https://snapshot\.ubuntu\.com/ubuntu/[0-9]{8}T[0-9]{6}Z$")
        for digest in [d["llvm"]["sha256"], d["build"]["gh"]["sha256"]] + [x["sha256"] for x in d["llvm"]["licenses"] + d["extras"]]:
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertTrue(d["ubuntu"]["packages"], "ubuntu.packages is empty: linux_toolchain.py resolve prints it")
        for root in d["ubuntu"]["roots"]:
            self.assertIn(root, d["ubuntu"]["packages"])
        for name in d["ubuntu"]["exclude"]:
            self.assertNotIn(name, d["ubuntu"]["packages"])

    def test_the_image_installs_what_the_description_pins(self):
        dockerfile = (REPO / "docker" / "linux.Dockerfile").read_text()
        args = dict(re.findall(r"^ARG (JASPER_LINUX_[A-Z0-9_]+)=(.*)$", dockerfile, re.M))
        d = self.d
        self.assertEqual(args.get("JASPER_LINUX_TOOLCHAIN"), d["name"])
        self.assertEqual(args.get("JASPER_LINUX_TOOLCHAIN_RELEASE"), d["release_url"].rstrip("/"))
        self.assertEqual(args.get("JASPER_LINUX_TOOLCHAIN_ARCHIVE"), d["assets"]["toolchain"]["name"])
        self.assertEqual(args.get("JASPER_LINUX_TOOLCHAIN_SHA256"), d["assets"]["toolchain"]["sha256"])
        self.assertEqual(args.get("JASPER_LINUX_SYSROOT_ARCHIVE"), d["assets"]["sysroot"]["name"])
        self.assertEqual(args.get("JASPER_LINUX_SYSROOT_SHA256"), d["assets"]["sysroot"]["sha256"])
        for kind in ("toolchain", "sysroot", "sources"):
            self.assertRegex(d["assets"][kind]["sha256"], r"^[0-9a-f]{64}$", f"{kind}: no published sha256")
            self.assertGreater(d["assets"][kind]["size"], 0)


class PublishTest(unittest.TestCase):
    def test_the_release_is_a_prerelease_never_latest(self):
        # a toolchain release must not become the repository's "Latest release" (stable editors only)
        script = (HERE / "publish_linux_toolchain.sh").read_text()
        create = next(line for line in script.splitlines() if line.startswith("gh release create"))
        self.assertIn("--prerelease", create)
        self.assertIn("--latest=false", create)
        self.assertIn('"true false false"', script, "the script checks isPrerelease, isLatest and isDraft after publishing")


class ArchiveTest(TempCase):
    def test_bytes_depend_only_on_the_contents(self):
        files = {"bin/tool": b"#!/bin/sh\n", "lib/a.txt": b"a" * 5000, "lib/b/c.h": b"c"}
        first, second = self.tmp / "one", self.tmp / "two"
        make_tree(first, files, {"bin/alias": "tool"}, {"bin/tool"})
        # created in another order, other times and another umask's modes
        for name in reversed(list(files)):
            make_tree(second, {name: files[name]}, executable={"bin/tool"})
        make_tree(second, {}, {"bin/alias": "tool"})
        os.utime(second / "lib/a.txt", (1, 1))
        (second / "lib/b/c.h").chmod(0o600)
        streams = []
        for root in (first, second):
            out = io.BytesIO()
            lt.write_tar(root, out, 1795824000)
            streams.append(out.getvalue())
        self.assertEqual(streams[0], streams[1])
        with tarfile.open(fileobj=io.BytesIO(streams[0])) as tar:
            members = {m.name: m for m in tar.getmembers()}
        self.assertEqual(members["bin/tool"].mode, 0o755)
        self.assertEqual(members["lib/b/c.h"].mode, 0o644)
        self.assertEqual(members["bin/alias"].linkname, "tool")
        self.assertEqual({m.mtime for m in members.values()}, {1795824000})
        self.assertEqual({(m.uid, m.gid, m.uname, m.gname) for m in members.values()}, {(0, 0, "", "")})
        self.assertEqual(list(members), sorted(members))

    def test_a_changed_byte_changes_the_archive(self):
        root = self.tmp / "t"
        make_tree(root, {"f": b"abc"})
        before = io.BytesIO()
        lt.write_tar(root, before, 0)
        (root / "f").write_bytes(b"abd")
        after = io.BytesIO()
        lt.write_tar(root, after, 0)
        self.assertNotEqual(before.getvalue(), after.getvalue())


class SourceOfferTest(TempCase):
    """check_sources on a sysroot of two binary packages from one source package and one of another."""

    BINARIES = {
        "libc6": {"version": "2.35-0ubuntu3.18", "sha256": "0" * 64, "source": "glibc", "source_version": "2.35-0ubuntu3.18"},
        "libc6-dev": {"version": "2.35-0ubuntu3.18", "sha256": "1" * 64, "source": "glibc", "source_version": "2.35-0ubuntu3.18"},
        "libx11-6": {"version": "2:1.7.5-1ubuntu0.4", "sha256": "2" * 64, "source": "libx11", "source_version": "2:1.7.5-1ubuntu0.4"},
    }
    FILES = {
        "glibc_2.35-0ubuntu3.18": {"glibc_2.35-0ubuntu3.18.dsc": b"dsc", "glibc_2.35.orig.tar.xz": b"orig"},
        "libx11_2:1.7.5-1ubuntu0.4": {"libx11_1.7.5-1ubuntu0.4.dsc": b"dsc2", "libx11_1.7.5.orig.tar.gz": b"orig2"},
    }

    def archives(self, drop: str | None = None, alter: str | None = None, manifest_drop: str | None = None):
        sysroot = self.tmp / "sysroot"
        make_tree(sysroot, {lt.SYSROOT_STAMP: json.dumps({"name": "x", "packages": self.BINARIES}).encode(), "sysroot/usr/include/a.h": b""})
        sources = self.tmp / "sources"
        manifest = {"schemaVersion": 1, "binaries": self.BINARIES, "sources": {}}
        for key, files in self.FILES.items():
            if key == manifest_drop:
                continue
            manifest["sources"][key] = {}
            for name, data in files.items():
                manifest["sources"][key][name] = {"sha256": lt.hashlib.sha256(data).hexdigest(), "size": len(data)}
                if name == drop:
                    continue
                make_tree(sources, {f"sources/{key}/{name}": data + (b"!" if name == alter else b"")})
        make_tree(sources, {lt.SOURCES_MANIFEST: json.dumps(manifest).encode()})
        lt.write_archive(sysroot, self.tmp / "sysroot.tar", 0, None)
        lt.write_archive(sources, self.tmp / "sources.tar", 0, None)
        return self.tmp / "sysroot.tar", self.tmp / "sources.tar"

    def test_complete_offer_passes(self):
        self.assertEqual(lt.main(["check-sources", *map(str, self.archives())]), 0)

    def test_a_missing_source_file_fails(self):
        with self.assertRaisesRegex(lt.ToolchainError, r"libx11-6: libx11_2:1.7.5-1ubuntu0.4/libx11_1.7.5.orig.tar.gz is missing"):
            lt.check_sources(*self.archives(drop="libx11_1.7.5.orig.tar.gz"))

    def test_a_changed_source_file_fails(self):
        with self.assertRaisesRegex(lt.ToolchainError, r"glibc_2.35.orig.tar.xz has sha256"):
            lt.check_sources(*self.archives(alter="glibc_2.35.orig.tar.xz"))

    def test_a_binary_package_without_its_source_package_fails(self):
        with self.assertRaisesRegex(lt.ToolchainError, r"libc6 2.35-0ubuntu3.18: no source package glibc_2.35-0ubuntu3.18"):
            lt.check_sources(*self.archives(manifest_drop="glibc_2.35-0ubuntu3.18"))

    def test_the_command_exits_1(self):
        sysroot, sources = self.archives(drop="glibc_2.35-0ubuntu3.18.dsc")
        result = subprocess.run([sys.executable, "-I", str(HERE / "linux_toolchain.py"), "check-sources", str(sysroot), str(sources)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("the source offer is incomplete", result.stderr)


class ResolveTest(unittest.TestCase):
    class FakeArchive:
        def __init__(self, stanzas):
            self.packages = {}
            for s in stanzas:
                self.packages.setdefault(s["Package"], []).append(s)

        def newest(self, name):
            return self.packages[name][-1]

    def test_closure_alternatives_provides_and_exclusions(self):
        archive = self.FakeArchive([
            {"Package": "libfoo-dev", "Version": "1", "Depends": "libfoo1 (= 1), libbar-mesa0 | libbar-vendor, tool"},
            {"Package": "libfoo1", "Version": "1", "Pre-Depends": "libc6", "Depends": "virtual-thing"},
            {"Package": "libc6", "Version": "2", "Depends": "libgcc-s1"},
            {"Package": "libgcc-s1", "Version": "12"},
            {"Package": "libbar-mesa0", "Version": "3", "Depends": "libllvm15"},
            {"Package": "libllvm15", "Version": "15"},
            {"Package": "tool", "Version": "1", "Depends": "perl-base"},
            {"Package": "real-thing", "Version": "4", "Provides": "virtual-thing"},
            {"Package": "perl-base", "Version": "5"},
        ])
        description = {"ubuntu": {"roots": ["libfoo-dev"], "exclude": ["libbar-mesa0", "perl-base"]}}
        self.assertEqual(lt.resolve(description, archive),
                         {"libc6": "2", "libfoo-dev": "1", "libfoo1": "1", "libgcc-s1": "12", "real-thing": "4", "tool": "1"})

    def test_an_unsatisfiable_dependency_fails(self):
        archive = self.FakeArchive([{"Package": "a", "Version": "1", "Depends": "nowhere"}])
        with self.assertRaisesRegex(lt.ToolchainError, "unsatisfiable dependency 'nowhere'"):
            lt.resolve({"ubuntu": {"roots": ["a"], "exclude": []}}, archive)


class InstallTest(TempCase):
    """install() with a description of plain .tar archives (the real ones are .tar.zst, unpacked the same way)."""

    def setUp(self):
        super().setUp()
        self.release = self.tmp / "release"
        self.release.mkdir()
        self.description = {"name": "linux-x64-clang-1.0.0-r7", "assets": {}}
        trees = {
            "toolchain": ({lt.TOOLCHAIN_STAMP: json.dumps({"name": "linux-x64-clang-1.0.0-r7"}).encode(), "bin/clang-1": b"\x7fELF"},
                          {"bin/clang": "clang-1"}),
            "sysroot": ({lt.SYSROOT_STAMP: json.dumps({"name": "linux-x64-clang-1.0.0-r7"}).encode(), "sysroot/usr/lib/libc.so": b"GROUP"},
                        {"sysroot/lib": "usr/lib"}),
        }
        for kind, (files, links) in trees.items():
            make_tree(self.tmp / kind, files, links, {"bin/clang-1"})
            archive = self.release / f"{kind}.tar"
            lt.write_archive(self.tmp / kind, archive, 0, None)
            self.description["assets"][kind] = {"name": archive.name, "sha256": lt.sha256_file(archive), "size": archive.stat().st_size}
        self.parent = self.tmp / "toolchains"

    def left_over(self):
        return sorted(p.name for p in self.parent.iterdir()) if self.parent.exists() else []

    def test_installs_both_archives_into_one_directory(self):
        final = lt.install(self.description, self.parent, str(self.release))
        self.assertEqual(final, self.parent / "linux-x64-clang-1.0.0-r7")
        self.assertTrue((final / "bin" / "clang").resolve().samefile(final / "bin" / "clang-1"))
        self.assertTrue(os.access(final / "bin" / "clang-1", os.X_OK))
        self.assertTrue((final / "sysroot" / "lib" / "libc.so").is_file())
        self.assertEqual(self.left_over(), ["linux-x64-clang-1.0.0-r7"])

    def test_one_changed_byte_is_refused_and_leaves_nothing(self):
        archive = self.release / "sysroot.tar"
        data = bytearray(archive.read_bytes())
        data[600] ^= 0x01
        archive.write_bytes(bytes(data))
        with self.assertRaisesRegex(lt.ToolchainError, r"sysroot.tar: sha256 [0-9a-f]{64}, expected [0-9a-f]{64}: refused"):
            lt.install(self.description, self.parent, str(self.release))
        self.assertEqual(self.left_over(), [])

    def test_another_revision_inside_is_refused_and_leaves_nothing(self):
        other = dict(self.description, name="linux-x64-clang-1.0.0-r8")
        with self.assertRaisesRegex(lt.ToolchainError, "names linux-x64-clang-1.0.0-r7, expected linux-x64-clang-1.0.0-r8"):
            lt.install(other, self.parent, str(self.release))
        self.assertEqual(self.left_over(), [])

    def test_an_unsafe_member_is_refused(self):
        bad = self.tmp / "bad"
        bad.mkdir()
        with tarfile.open(bad / "toolchain.tar", "w") as tar:
            info = tarfile.TarInfo("../escape")
            info.size = 1
            tar.addfile(info, io.BytesIO(b"x"))
        description = json.loads(json.dumps(self.description))
        description["assets"]["toolchain"]["sha256"] = lt.sha256_file(bad / "toolchain.tar")
        with self.assertRaisesRegex(lt.ToolchainError, "unsafe member ../escape"):
            lt.install(description, self.parent, str(bad))
        self.assertEqual(self.left_over(), [])


class CMakeToolchainFileTest(TempCase):
    """A configure with JasperLinuxClang.cmake fails, naming the fix, unless the toolchain is complete and
    of the expected revision: it never falls through to the system compiler."""

    def configure(self, toolchain: Path | None, expect: str = "linux-x64-clang-23.1.6-r1") -> subprocess.CompletedProcess:
        cmake = shutil.which("cmake")
        self.assertIsNotNone(cmake, "these tests need cmake 3.20 or newer on PATH")
        project = self.tmp / "project"
        make_tree(project, {"CMakeLists.txt": b"cmake_minimum_required(VERSION 3.20)\nproject(probe CXX)\n"
                                                 b"message(STATUS \"compiler: ${CMAKE_CXX_COMPILER}\")\n"})
        args = [cmake, "-S", str(project), "-B", str(self.tmp / "build"), f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN_FILE}",
                f"-DJASPER_LINUX_TOOLCHAIN_EXPECT={expect}"]
        if toolchain is not None:
            args.append(f"-DJASPER_LINUX_TOOLCHAIN_DIR={toolchain}")
        env = {k: v for k, v in os.environ.items() if not k.startswith("JASPER_LINUX_TOOLCHAIN")}
        return subprocess.run(args, capture_output=True, text=True, env=env)

    def fake_toolchain(self, name: str, sysroot_name: str | None = None, without: str | None = None) -> Path:
        root = self.tmp / "tc"
        tools = ["clang", "clang++", "ld.lld", "llvm-ar", "llvm-ranlib", "llvm-objcopy", "llvm-strip", "llvm-nm", "llvm-readelf"]
        files = {f"bin/{t}": b"#!/bin/sh\nexit 1\n" for t in tools if t != without}
        files[lt.TOOLCHAIN_STAMP] = json.dumps({"name": name}).encode()
        files[lt.SYSROOT_STAMP] = json.dumps({"name": sysroot_name or name}).encode()
        make_tree(root, files, executable=set(files))
        return root

    def assert_refused(self, result: subprocess.CompletedProcess, *texts: str):
        output = result.stdout + result.stderr
        self.assertNotEqual(result.returncode, 0, output)
        flat = " ".join(output.split())
        for text in texts:
            self.assertIn(text, flat)
        self.assertNotIn("compiler: ", output)
        self.assertNotIn("The CXX compiler identification", output)

    def test_absent_toolchain_is_refused_not_replaced_by_the_system_compiler(self):
        self.assert_refused(self.configure(self.tmp / "nowhere"),
                            "The pinned Linux toolchain linux-x64-clang-23.1.6-r1 is not installed", "Install it:")

    def test_the_default_location_is_the_images(self):
        result = self.configure(None, expect="linux-x64-clang-0.0.0-r0")
        self.assert_refused(result, "not installed at /opt/jasper-toolchains/linux-x64-clang-0.0.0-r0")

    def test_another_revision_is_refused(self):
        self.assert_refused(self.configure(self.fake_toolchain("linux-x64-clang-23.1.6-r2")),
                            "is linux-x64-clang-23.1.6-r2 (jasper-toolchain.json), and this engine needs linux-x64-clang-23.1.6-r1")

    def test_a_sysroot_of_another_revision_is_refused(self):
        self.assert_refused(self.configure(self.fake_toolchain("linux-x64-clang-23.1.6-r1", "linux-x64-clang-23.1.6-r0")),
                            "(sysroot/jasper-sysroot.json), and this engine needs linux-x64-clang-23.1.6-r1")

    def test_an_incomplete_toolchain_is_refused(self):
        self.assert_refused(self.configure(self.fake_toolchain("linux-x64-clang-23.1.6-r1", without="ld.lld")),
                            "is incomplete (no bin/ld.lld)")

    def test_the_checkout_names_the_expected_revision(self):
        # without JASPER_LINUX_TOOLCHAIN_EXPECT the file reads tools/toolchains/linux-clang.json
        cmake = shutil.which("cmake")
        self.assertIsNotNone(cmake)
        script = self.tmp / "p.cmake"
        script.write_text(f'set(JASPER_LINUX_TOOLCHAIN_DIR "{self.fake_toolchain("other")}")\n'
                          f'include("{TOOLCHAIN_FILE}")\n')
        result = subprocess.run([cmake, "-P", str(script)], capture_output=True, text=True,
                                env={k: v for k, v in os.environ.items() if not k.startswith("JASPER_LINUX_TOOLCHAIN")})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(f"this engine needs {lt.load_description()['name']}", " ".join((result.stdout + result.stderr).split()))


class NinjaRebuildTest(TempCase):
    """With the real pinned toolchain (the linux image's /opt/jasper-toolchains/<name>, or JASPER_LINUX_TOOLCHAIN_DIR):
    a second build with nothing changed does no work, and a touched source rebuilds its own unit alone (#1131: Ninja
    took the libstdc++ headers of every C++ unit for missing). Skipped where no toolchain is installed (the lint lane's
    host); tools/ci/linux_clang.sh runs it in the image and fails when it did not run."""

    def ninja(self, ninja: str, *args: str) -> str:
        result = subprocess.run([ninja, "-C", str(self.tmp / "build"), *args], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def test_an_unchanged_build_does_nothing_and_a_touched_source_rebuilds_only_its_unit(self):
        given = os.environ.get("JASPER_LINUX_TOOLCHAIN_DIR")
        toolchain = Path(given or f"/opt/jasper-toolchains/{lt.load_description()['name']}")
        if not (toolchain / lt.TOOLCHAIN_STAMP).is_file():
            self.assertFalse(given, f"JASPER_LINUX_TOOLCHAIN_DIR={given} holds no {lt.TOOLCHAIN_STAMP}")
            self.skipTest(f"no pinned Linux toolchain at {toolchain}")
        cmake, ninja = shutil.which("cmake"), shutil.which("ninja")
        self.assertTrue(cmake and ninja, "this test needs cmake and ninja on PATH")
        project = self.tmp / "project"
        # a C++ unit includes libstdc++ (the headers Clang finds through the GCC installation), a C unit glibc's
        make_tree(project, {"CMakeLists.txt": b"cmake_minimum_required(VERSION 3.20)\nproject(probe C CXX)\n"
                                                 b"add_library(probe OBJECT vector.cpp string.cpp stdio.c)\n",
                            "vector.cpp": b"#include <vector>\nint probeVector() { return int(std::vector<int>(3).size()); }\n",
                            "string.cpp": b"#include <string>\nint probeString() { return int(std::string(\"ab\").size()); }\n",
                            "stdio.c": b"#include <stdio.h>\nint probeStdio(void) { return puts(\"probe\"); }\n"})
        env = {k: v for k, v in os.environ.items() if not k.startswith("JASPER_LINUX_TOOLCHAIN")}
        configure = subprocess.run([cmake, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja}", "-S", str(project),
                                    "-B", str(self.tmp / "build"), f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN_FILE}",
                                    f"-DJASPER_LINUX_TOOLCHAIN_DIR={toolchain}"], capture_output=True, text=True, env=env)
        self.assertEqual(configure.returncode, 0, configure.stdout + configure.stderr)
        self.assertEqual(len(re.findall(r"Building (?:C|CXX) object", self.ninja(ninja))), 3)

        # (-d explain names the dependency that made an edge dirty)
        second = self.ninja(ninja, "-d", "explain")
        self.assertTrue("no work to do" in second, f"a second build with nothing changed did work:\n{second}")

        os.utime(project / "vector.cpp")
        touched = self.ninja(ninja, "-d", "explain")
        built = re.findall(r"Building (?:C|CXX) object \S+", touched)
        self.assertEqual(len(built), 1, touched)
        self.assertIn("vector.cpp", built[0])
        third = self.ninja(ninja, "-d", "explain")
        self.assertTrue("no work to do" in third, f"the build after the touched one did work:\n{third}")


if __name__ == "__main__":
    unittest.main()
