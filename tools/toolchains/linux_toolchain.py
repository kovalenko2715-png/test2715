#!/usr/bin/env python3
"""The pinned Linux toolchain of docs/specs/S102-prebuilt-engine-library.md R18: its build, its source offer
and its install, from tools/toolchains/linux-clang.json. Standard library only (plus the zstd, dpkg-deb, gpgv
and gh executables where a command says so).

    linux_toolchain.py build --out DIR --cache DIR [--check]
        (inside build_linux_toolchain.sh's pinned container) downloads every input, checks the LLVM tarball
        against LLVM's signed build attestation and the pinned sha256, and each .deb and source file through
        Ubuntu's signed InRelease -> Packages/Sources -> SHA256 chain, then writes the three archives,
        SHA256SUMS and sources.json into DIR. --check fails unless the archives match the description file.
    linux_toolchain.py resolve --cache DIR
        prints the "packages" of the description file: the closure of ubuntu.roots' dependencies in the
        snapshot, without ubuntu.exclude (maintenance: paste it into the file for a new revision)
    linux_toolchain.py check-sources <sysroot.tar.zst> <sources.tar>
        the GPL/LGPL source offer: fails when a binary package of the sysroot has no source package in the
        sources archive, or a source file is missing or differs from the signed Sources index's sha256
    linux_toolchain.py verify <dir>
        the archives in DIR against the description file's names, sizes and sha256
    linux_toolchain.py install <parent> --from <dir|url>
        checks both archives' sha256, unpacks them into a temporary sibling and renames it to
        <parent>/<name>: a refused or failed install leaves nothing behind
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import lzma
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
from pathlib import Path, PurePosixPath

HERE = Path(__file__).resolve().parent
DESCRIPTION = HERE / "linux-clang.json"
SYSROOT_STAMP = "sysroot/jasper-sysroot.json"
TOOLCHAIN_STAMP = "jasper-toolchain.json"
SOURCES_MANIFEST = "sources.json"
# where a merged-/usr system keeps what the packages still install at the root (Ubuntu 22.04 is merged)
MERGED_USR = ("bin", "sbin", "lib", "lib32", "lib64", "libx32")
# what a sysroot that only compiles and links does not need; usr/share/doc/<package>/copyright stays
DROPPED = (re.compile(r"^usr/share/(man|info|locale|lintian|bug|menu|bash-completion)/"),
           re.compile(r"^usr/share/doc/[^/]+/(?!copyright$)"))


# Python 3.12+ (and the 3.10.12+ backport) take an extraction filter
EXTRACT_FILTER = {"filter": "tar"} if hasattr(tarfile, "tar_filter") else {}


class ToolchainError(Exception):
    pass


def log(message: str) -> None:
    print(f"linux-toolchain: {message}", flush=True)


def load_description(path: Path = DESCRIPTION) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


# ------------------------------------------------------------------------------------------------ downloads

def download(url: str, target: Path, sha256: str | None = None, size: int | None = None) -> Path:
    """url into target (kept as a cache: an existing file of the right sha256 is not fetched again)."""
    if target.exists() and sha256 and sha256_file(target) == sha256:
        return target
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + ".part")
    partial.unlink(missing_ok=True)
    for attempt in range(1, 6):
        try:
            if shutil.which("curl"):
                # curl drops a connection that trickles (a mirror's single stream fell to 50 KB/s) and
                # resumes the file on the next attempt
                subprocess.run(["curl", "-fsSL", "--connect-timeout", "30", "--speed-limit", "100000", "--speed-time", "30",
                                "-C", "-", "-A", "jasperengine-toolchain-build", "-o", str(partial), url], check=True)
            else:
                request = urllib.request.Request(url, headers={"User-Agent": "jasperengine-toolchain-build"})
                with urllib.request.urlopen(request, timeout=120) as response, partial.open("wb") as out:
                    shutil.copyfileobj(response, out, 1 << 20)
            break
        except (OSError, subprocess.CalledProcessError) as e:
            if attempt == 5:
                raise ToolchainError(f"download failed: {url}: {e}") from e
            time.sleep(10 * attempt)
    if size is not None and partial.stat().st_size != size:
        raise ToolchainError(f"{url}: {partial.stat().st_size} bytes, the signed index says {size}")
    if sha256:
        actual = sha256_file(partial)
        if actual != sha256:
            partial.unlink()
            raise ToolchainError(f"{url}: sha256 {actual}, expected {sha256}")
    partial.replace(target)
    return target


# ------------------------------------------------------------------------------------------------ Ubuntu

def parse_control(text: str):
    """The stanzas of a Debian control file (Packages, Sources, InRelease's body)."""
    for block in text.split("\n\n"):
        fields: dict[str, str] = {}
        key = None
        for line in block.split("\n"):
            if not line:
                continue
            if line[0] in " \t" and key:
                fields[key] += "\n" + line.strip()
                continue
            key, _, value = line.partition(":")
            fields[key] = value.strip()
        if fields:
            yield fields


def verify_inrelease(path: Path, keyring: str, fingerprint: str) -> str:
    """The signed body of an InRelease file, after gpgv checked it with Ubuntu's archive key."""
    with tempfile.TemporaryDirectory() as tmp:
        body = Path(tmp) / "body"
        result = subprocess.run(["gpgv", "--status-fd", "1", "--keyring", keyring, "--output", str(body), str(path)],
                                capture_output=True, text=True)
        valid = [line.split()[2] for line in result.stdout.splitlines() if line.startswith("[GNUPG:] VALIDSIG ")]
        if result.returncode != 0 or not valid:
            raise ToolchainError(f"{path.name}: bad signature\n{result.stdout}{result.stderr}")
        if fingerprint.upper() not in (v.upper() for v in valid):
            raise ToolchainError(f"{path.name}: signed by {valid}, not by {fingerprint}")
        return body.read_text(encoding="utf-8")


def release_sha256(body: str) -> dict[str, tuple[str, int]]:
    fields = next(parse_control(body))
    table = {}
    for line in fields.get("SHA256", "").splitlines():
        parts = line.split()
        if len(parts) == 3:
            table[parts[2]] = (parts[0], int(parts[1]))
    return table


class Archive:
    """The signed indexes of the pinned Ubuntu snapshot."""

    def __init__(self, ubuntu: dict, cache: Path):
        self.mirror = ubuntu["mirror"].rstrip("/")
        self.cache = cache / "ubuntu"
        self.packages: dict[str, list[dict]] = {}
        self.sources: dict[tuple[str, str], dict] = {}
        for suite in ubuntu["suites"]:
            inrelease = download(f"{self.mirror}/dists/{suite}/InRelease", self.cache / "dists" / suite / "InRelease")
            table = release_sha256(verify_inrelease(inrelease, ubuntu["keyring"], ubuntu["key_fingerprint"]))
            for component in ubuntu["components"]:
                for index, store in ((f"{component}/binary-amd64/Packages.xz", self._add_package),
                                     (f"{component}/source/Sources.xz", self._add_source)):
                    if index not in table:
                        raise ToolchainError(f"{suite}: InRelease lists no {index}")
                    sha256, size = table[index]
                    path = download(f"{self.mirror}/dists/{suite}/{index}", self.cache / "dists" / suite / index, sha256, size)
                    for fields in parse_control(lzma.decompress(path.read_bytes()).decode("utf-8")):
                        store(fields, suite)

    def _add_package(self, fields: dict, suite: str) -> None:
        fields["_suite"] = suite
        self.packages.setdefault(fields["Package"], []).append(fields)

    def _add_source(self, fields: dict, suite: str) -> None:
        self.sources.setdefault((fields["Package"], fields["Version"]), fields)

    def package(self, name: str, version: str) -> dict:
        for fields in self.packages.get(name, []):
            if fields["Version"] == version:
                return fields
        known = sorted({f["Version"] for f in self.packages.get(name, [])})
        raise ToolchainError(f"{name} {version} is not in the snapshot (it has {known or 'no such package'})")

    def newest(self, name: str) -> dict:
        best = None
        for fields in self.packages[name]:
            if best is None or subprocess.run(["dpkg", "--compare-versions", fields["Version"], "gt", best["Version"]]).returncode == 0:
                best = fields
        return best

    def fetch_package(self, fields: dict) -> Path:
        name = fields["Filename"]
        return download(f"{self.mirror}/{name}", self.cache / name, fields["SHA256"], int(fields["Size"]))

    def fetch_source(self, name: str, version: str) -> list[tuple[str, Path, str, int]]:
        fields = self.sources.get((name, version))
        if fields is None:
            raise ToolchainError(f"no source package {name} {version} in the snapshot's Sources")
        files = []
        for line in fields["Checksums-Sha256"].splitlines():
            parts = line.split()
            if len(parts) != 3:
                continue
            sha256, size, filename = parts[0], int(parts[1]), parts[2]
            path = download(f"{self.mirror}/{fields['Directory']}/{filename}", self.cache / fields["Directory"] / filename, sha256, size)
            files.append((filename, path, sha256, size))
        return files


def source_of(fields: dict) -> tuple[str, str]:
    """The source package (name, version) a binary package was built from."""
    source = fields.get("Source", fields["Package"])
    match = re.fullmatch(r"(\S+)(?: \((\S+)\))?", source)
    if not match:
        raise ToolchainError(f"{fields['Package']}: unreadable Source field {source!r}")
    return match.group(1), match.group(2) or fields["Version"]


def resolve(description: dict, archive: Archive) -> dict[str, str]:
    """ubuntu.roots and their Depends and Pre-Depends, newest versions, without ubuntu.exclude."""
    ubuntu = description["ubuntu"]
    exclude = set(ubuntu["exclude"])
    provides: dict[str, set[str]] = {}
    for name, stanzas in archive.packages.items():
        for fields in stanzas:
            for item in fields.get("Provides", "").split(","):
                if item.strip():
                    provides.setdefault(item.strip().split()[0], set()).add(name)
    chosen: dict[str, dict] = {}
    todo = list(ubuntu["roots"])
    while todo:
        name = todo.pop()
        if name in chosen or name in exclude:
            continue
        if name not in archive.packages:
            raise ToolchainError(f"{name}: no such package in the snapshot")
        fields = chosen[name] = archive.newest(name)
        depends = ",".join(filter(None, (fields.get("Pre-Depends", ""), fields.get("Depends", ""))))
        for group in filter(None, (g.strip() for g in depends.split(","))):
            alternatives = [a.strip().split()[0].split(":")[0] for a in group.split("|")]
            if any(a in chosen for a in alternatives) or any(a in exclude for a in alternatives):
                continue
            for a in alternatives:
                real = [a] if a in archive.packages else sorted(provides.get(a, set()) - exclude)
                if real:
                    todo.append(real[0])
                    break
            else:
                raise ToolchainError(f"{name}: unsatisfiable dependency {group!r}")
    return {name: chosen[name]["Version"] for name in sorted(chosen)}


# ------------------------------------------------------------------------------------------------ archives

def write_tar(root: Path, out, epoch: int) -> None:
    """root's tree as a tar stream that depends only on the paths, contents, symlinks and executable bits:
    sorted names, one time, owner 0, modes 0755/0644."""
    entries = []
    for directory, dirnames, filenames in os.walk(root):
        for name in dirnames + filenames:
            path = Path(directory) / name
            entries.append(path.relative_to(root).as_posix())
    entries.sort()
    with tarfile.open(fileobj=out, mode="w|", format=tarfile.GNU_FORMAT) as tar:
        for relative in entries:
            path = root / relative
            info = tarfile.TarInfo(relative)
            info.mtime = epoch
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            mode = path.lstat().st_mode
            if stat.S_ISLNK(mode):
                info.type = tarfile.SYMTYPE
                info.linkname = os.readlink(path)
                info.mode = 0o777
                tar.addfile(info)
            elif stat.S_ISDIR(mode):
                info.type = tarfile.DIRTYPE
                info.mode = 0o755
                tar.addfile(info)
            else:
                info.size = path.stat().st_size
                info.mode = 0o755 if mode & 0o111 else 0o644
                with path.open("rb") as data:
                    tar.addfile(info, data)


def write_archive(root: Path, target: Path, epoch: int, zstd_args: list[str] | None) -> None:
    """root as target: a plain tar, or zstd-compressed with zstd_args (a fixed level and worker count:
    zstd's output depends on both)."""
    partial = target.with_name(target.name + ".part")
    with partial.open("wb") as out:
        if zstd_args is None:
            write_tar(root, out, epoch)
        else:
            process = subprocess.Popen(["zstd", "-q", "-c", *zstd_args], stdin=subprocess.PIPE, stdout=out)
            try:
                write_tar(root, process.stdin, epoch)
            finally:
                process.stdin.close()
            if process.wait() != 0:
                raise ToolchainError(f"zstd failed writing {target.name}")
    partial.replace(target)


def stamp(description: dict, kind: str, **extra) -> bytes:
    data = {"schemaVersion": 1, "kind": kind, "name": description["name"], "llvm_version": description["llvm_version"],
            "revision": description["revision"], **extra}
    return (json.dumps(data, indent=1, sort_keys=True) + "\n").encode()


def build_toolchain(description: dict, cache: Path, stage: Path) -> None:
    llvm = description["llvm"]
    tarball = download(llvm["url"], cache / "llvm" / PurePosixPath(llvm["url"]).name)
    bundle = download(llvm["attestation"], cache / "llvm" / PurePosixPath(llvm["attestation"]).name)
    # LLVM signs its Linux release binaries with a Sigstore build attestation (no GPG signature), made by
    # the release workflow at the tag: gh checks it offline against Sigstore's public-good root
    log(f"checking {tarball.name} against LLVM's attestation ({llvm['attestation_workflow']} at {llvm['attestation_ref']})")
    result = subprocess.run(["gh", "attestation", "verify", str(tarball), "--bundle", str(bundle),
                             "--repo", llvm["attestation_repo"], "--signer-workflow", llvm["attestation_workflow"],
                             "--source-ref", llvm["attestation_ref"]], capture_output=True, text=True,
                            env={**os.environ, "GH_TOKEN": "", "GITHUB_TOKEN": "", "GH_NO_UPDATE_NOTIFIER": "1"})
    if result.returncode != 0:
        raise ToolchainError(f"{tarball.name}: LLVM's attestation does not verify\n{result.stdout}{result.stderr}")
    actual = sha256_file(tarball)
    if actual != llvm["sha256"]:
        raise ToolchainError(f"{tarball.name}: sha256 {actual}, the description file pins {llvm['sha256']}")
    prefix = llvm["prefix"]
    wanted = llvm["files"]
    found: set[str] = set()
    root = stage / "toolchain"
    zstd = subprocess.Popen(["zstd", "-d", "-c", "--long=31", str(tarball)], stdout=subprocess.PIPE)
    with tarfile.open(fileobj=zstd.stdout, mode="r|") as tar:
        for member in tar:
            if not member.name.startswith(prefix):
                continue
            relative = member.name[len(prefix):]
            match = next((w for w in wanted if relative == w or (w.endswith("/") and relative.startswith(w))), None)
            if match is None or member.isdir():
                continue
            found.add(match)
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            if member.issym():
                os.symlink(member.linkname, target)
            elif member.isfile():
                with tar.extractfile(member) as data, target.open("wb") as out:
                    shutil.copyfileobj(data, out, 1 << 20)
                target.chmod(0o755 if member.mode & 0o111 else 0o644)
            else:
                raise ToolchainError(f"{member.name}: unexpected member type")
    if zstd.wait() != 0:
        raise ToolchainError(f"{tarball.name}: zstd could not read it")
    missing = sorted(set(wanted) - found)
    if missing:
        raise ToolchainError(f"{tarball.name} lacks {missing}")
    for license_ in llvm["licenses"]:
        target = root / license_["path"]
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(download(license_["url"], cache / "llvm" / "licenses" / target.name, license_["sha256"]), target)
    (root / TOOLCHAIN_STAMP).write_bytes(stamp(description, "toolchain", llvm_sha256=llvm["sha256"]))


def usr_merged(path: str) -> str:
    head, _, rest = path.partition("/")
    return f"usr/{path}" if head in MERGED_USR else path


def unpack_deb(deb: Path, sysroot: Path, owners: dict[str, str], package: str) -> None:
    process = subprocess.Popen(["dpkg-deb", "--fsys-tarfile", str(deb)], stdout=subprocess.PIPE)
    with tarfile.open(fileobj=process.stdout, mode="r|") as tar:
        for member in tar:
            relative = usr_merged(member.name.removeprefix("./").rstrip("/"))
            if not relative or any(p.search(relative) for p in DROPPED):
                continue
            target = sysroot / relative
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            if relative in owners:
                raise ToolchainError(f"{relative} is in both {owners[relative]} and {package}")
            owners[relative] = package
            if member.issym():
                link = member.linkname
                if link.startswith("/"):
                    # inside the sysroot, not the host: relative to the link's own directory
                    link = os.path.relpath(usr_merged(link.lstrip("/")), PurePosixPath(relative).parent.as_posix() or ".")
                os.symlink(link, target)
            elif member.islnk():
                source = sysroot / usr_merged(member.linkname.removeprefix("./"))
                shutil.copyfile(source, target)
                target.chmod(source.stat().st_mode & 0o777)
            elif member.isfile():
                with tar.extractfile(member) as data, target.open("wb") as out:
                    shutil.copyfileobj(data, out, 1 << 20)
                target.chmod(0o755 if member.mode & 0o111 else 0o644)
            else:
                raise ToolchainError(f"{package}: {member.name}: unexpected member type")
    if process.wait() != 0:
        raise ToolchainError(f"dpkg-deb could not read {deb.name}")


def add_extra(extra: dict, cache: Path, sysroot: Path) -> None:
    tarball = download(extra["url"], cache / "extras" / f"{extra['name']}-{extra['version']}.tar.gz", extra["sha256"])
    with tarfile.open(tarball, "r:gz") as tar:
        for member in tar.getmembers():
            if not member.name.startswith(extra["strip"]) or not (member.isfile() or member.issym()):
                continue
            relative = member.name[len(extra["strip"]):]
            for source, destination in extra["copy"].items():
                if relative == source or (source.endswith("/") and relative.startswith(source)):
                    target = sysroot / (destination + relative[len(source):] if source.endswith("/") else destination)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    if member.issym():
                        os.symlink(member.linkname, target)
                    else:
                        with tar.extractfile(member) as data:
                            target.write_bytes(data.read())
                        target.chmod(0o644)


def dangling_links(root: Path) -> list[str]:
    bad = []
    for directory, dirnames, filenames in os.walk(root):
        for name in dirnames + filenames:
            path = Path(directory) / name
            if path.is_symlink():
                resolved = (path.parent / os.readlink(path)).resolve()
                if not resolved.exists() or not resolved.is_relative_to(root.resolve()):
                    bad.append(path.relative_to(root).as_posix())
    return sorted(bad)


def build_sysroot(description: dict, archive: Archive, cache: Path, stage: Path) -> dict:
    root = stage / "sysroot"
    sysroot = root / "sysroot"
    sysroot.mkdir(parents=True)
    for top in MERGED_USR:
        if top in ("bin", "sbin", "lib", "lib64"):
            (sysroot / "usr" / top).mkdir(parents=True, exist_ok=True)
            os.symlink(f"usr/{top}", sysroot / top)
    packages = description["ubuntu"]["packages"]
    if not packages:
        raise ToolchainError("the description file lists no ubuntu.packages (linux_toolchain.py resolve prints them)")
    owners: dict[str, str] = {}
    binaries = {}
    for name in sorted(packages):
        fields = archive.package(name, packages[name])
        deb = archive.fetch_package(fields)
        source, source_version = source_of(fields)
        binaries[name] = {"version": fields["Version"], "sha256": fields["SHA256"], "source": source, "source_version": source_version}
        unpack_deb(deb, sysroot, owners, name)
    for extra in description.get("extras", []):
        add_extra(extra, cache, sysroot)
    bad = dangling_links(sysroot)
    if bad:
        raise ToolchainError(f"the sysroot has links that lead nowhere or out of it: {bad[:20]}")
    extras = [{k: extra[k] for k in ("name", "version", "license", "url", "sha256")} for extra in description.get("extras", [])]
    (root / SYSROOT_STAMP).write_bytes(stamp(description, "sysroot", glibc="2.35", ubuntu_mirror=description["ubuntu"]["mirror"],
                                             packages=binaries, extras=extras))
    return binaries


def build_sources(binaries: dict, archive: Archive, stage: Path) -> None:
    root = stage / "sources"
    manifest: dict = {"schemaVersion": 1, "binaries": binaries, "sources": {}}
    for name, version in sorted({(b["source"], b["source_version"]) for b in binaries.values()}):
        key = f"{name}_{version}"
        files = archive.fetch_source(name, version)
        manifest["sources"][key] = {filename: {"sha256": sha256, "size": size} for filename, _, sha256, size in files}
        for filename, path, _, _ in files:
            target = root / "sources" / key / filename
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
    (root / SOURCES_MANIFEST).write_text(json.dumps(manifest, indent=1, sort_keys=True) + "\n")


def command_build(args) -> int:
    description = load_description()
    out = Path(args.out)
    cache = Path(args.cache)
    out.mkdir(parents=True, exist_ok=True)
    epoch = description["build"]["source_date_epoch"]
    zstd_args = description["build"]["zstd_args"]
    assets = description["assets"]
    with tempfile.TemporaryDirectory(dir=out, prefix=".stage-") as tmp:
        stage = Path(tmp)
        log("Ubuntu: the signed indexes of " + description["ubuntu"]["mirror"])
        archive = Archive(description["ubuntu"], cache)
        log("the compiler archive")
        build_toolchain(description, cache, stage)
        write_archive(stage / "toolchain", out / assets["toolchain"]["name"], epoch, zstd_args)
        log("the sysroot archive")
        binaries = build_sysroot(description, archive, cache, stage)
        write_archive(stage / "sysroot", out / assets["sysroot"]["name"], epoch, zstd_args)
        log("the source archive")
        build_sources(binaries, archive, stage)
        write_archive(stage / "sources", out / assets["sources"]["name"], epoch, None)
    sums = "".join(f"{sha256_file(out / assets[k]['name'])}  {assets[k]['name']}\n" for k in ("toolchain", "sysroot", "sources"))
    (out / "SHA256SUMS").write_text(sums)
    for kind in ("toolchain", "sysroot", "sources"):
        path = out / assets[kind]["name"]
        log(f"{kind}: {path.name} {path.stat().st_size} bytes sha256 {sha256_file(path)}")
    check_sources(out / assets["sysroot"]["name"], out / assets["sources"]["name"])
    if args.check:
        return command_verify(argparse.Namespace(dir=str(out)))
    return 0


# ------------------------------------------------------------------------------------------------ checks

def read_member(archive: Path, name: str) -> bytes:
    """One member of a .tar or .tar.zst."""
    if archive.name.endswith(".zst"):
        process = subprocess.Popen(["zstd", "-d", "-c", "-q", str(archive)], stdout=subprocess.PIPE)
        stream = process.stdout
    else:
        process, stream = None, archive.open("rb")
    try:
        with tarfile.open(fileobj=stream, mode="r|") as tar:
            for member in tar:
                if member.name == name and member.isfile():
                    return tar.extractfile(member).read()
    finally:
        stream.close()
        if process:
            process.wait()
    raise ToolchainError(f"{archive.name} has no {name}")


def check_sources(sysroot_archive: Path, sources_archive: Path) -> None:
    """Every binary package of the sysroot has its exact source package, every file of it, in the source archive."""
    binaries = json.loads(read_member(sysroot_archive, SYSROOT_STAMP))["packages"]
    manifest = json.loads(read_member(sources_archive, SOURCES_MANIFEST))
    present: dict[str, str] = {}
    with tarfile.open(sources_archive, "r:") as tar:
        for member in tar:
            if member.isfile() and member.name.startswith("sources/"):
                digest = hashlib.sha256()
                with tar.extractfile(member) as data:
                    for block in iter(lambda: data.read(1 << 20), b""):
                        digest.update(block)
                present[member.name] = digest.hexdigest()
    problems = []
    for package, info in sorted(binaries.items()):
        key = f"{info['source']}_{info['source_version']}"
        files = manifest["sources"].get(key)
        if not files:
            problems.append(f"{package} {info['version']}: no source package {key}")
            continue
        for filename, expected in sorted(files.items()):
            actual = present.get(f"sources/{key}/{filename}")
            if actual is None:
                problems.append(f"{package}: {key}/{filename} is missing")
            elif actual != expected["sha256"]:
                problems.append(f"{package}: {key}/{filename} has sha256 {actual}, the Sources index says {expected['sha256']}")
        if not any(name.endswith(".dsc") for name in files):
            problems.append(f"{package}: {key} has no .dsc")
    if problems:
        raise ToolchainError("the source offer is incomplete:\n  " + "\n  ".join(problems))
    log(f"source offer: {len(binaries)} binary packages, {len(manifest['sources'])} source packages, every file present")


def command_check_sources(args) -> int:
    check_sources(Path(args.sysroot), Path(args.sources))
    return 0


def command_verify(args) -> int:
    description = load_description()
    problems = []
    for kind, asset in sorted(description["assets"].items()):
        path = Path(args.dir) / asset["name"]
        if not path.is_file():
            problems.append(f"{asset['name']}: missing")
            continue
        actual = sha256_file(path)
        if actual != asset["sha256"] or path.stat().st_size != asset["size"]:
            problems.append(f"{asset['name']}: sha256 {actual} size {path.stat().st_size}, "
                            f"the description file says {asset['sha256'] or '(none)'} size {asset['size']}")
    if problems:
        raise ToolchainError("the archives differ from tools/toolchains/linux-clang.json:\n  " + "\n  ".join(problems))
    log("every archive matches the description file")
    return 0


def command_resolve(args) -> int:
    description = load_description()
    archive = Archive(description["ubuntu"], Path(args.cache))
    print(json.dumps(resolve(description, archive), indent=12))
    return 0


# ------------------------------------------------------------------------------------------------ install

def unpack(archive: Path, target: Path) -> None:
    """A .tar.zst (through the zstd executable) or a .tar into target."""
    if archive.name.endswith(".zst"):
        process = subprocess.Popen(["zstd", "-d", "-c", "-q", str(archive)], stdout=subprocess.PIPE)
        stream = process.stdout
    else:
        process, stream = None, archive.open("rb")
    try:
        with tarfile.open(fileobj=stream, mode="r|") as tar:
            for member in tar:
                if member.name.startswith("/") or ".." in PurePosixPath(member.name).parts:
                    raise ToolchainError(f"{archive.name}: unsafe member {member.name}")
                # (the checks above are ours; "tar" only keeps newer Pythons' default filter from refusing links)
                tar.extract(member, target, set_attrs=not member.issym(), **EXTRACT_FILTER)
    finally:
        stream.close()
        if process and process.wait() != 0:
            raise ToolchainError(f"{archive.name}: zstd could not read it")


def install(description: dict, parent: Path, source: str) -> Path:
    """The toolchain and sysroot archives of source (a directory or a release URL) into parent/<name>,
    each checked against the description file's sha256 first; complete or not at all."""
    final = parent / description["name"]
    if final.exists():
        raise ToolchainError(f"{final} exists: remove it first")
    parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(tempfile.mkdtemp(dir=parent, prefix=f".{description['name']}."))
    try:
        for kind in ("toolchain", "sysroot"):
            asset = description["assets"][kind]
            location = source.rstrip("/") + "/" + asset["name"]
            if re.match(r"^https?://", location):
                path = download(location, temporary / ".download" / asset["name"])
            else:
                path = Path(location)
            actual = sha256_file(path)
            if actual != asset["sha256"]:
                raise ToolchainError(f"{asset['name']}: sha256 {actual}, expected {asset['sha256']}: refused")
            unpack(path, temporary)
        shutil.rmtree(temporary / ".download", ignore_errors=True)
        for name in (TOOLCHAIN_STAMP, SYSROOT_STAMP):
            data = json.loads((temporary / name).read_text())
            if data["name"] != description["name"]:
                raise ToolchainError(f"{name} names {data['name']}, expected {description['name']}")
        temporary.chmod(0o755)
        temporary.rename(final)
    except BaseException:
        shutil.rmtree(temporary, ignore_errors=True)
        raise
    return final


def command_install(args) -> int:
    log(f"installed {install(load_description(), Path(args.parent), args.source)}")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("build")
    p.add_argument("--out", required=True)
    p.add_argument("--cache", required=True)
    p.add_argument("--check", action="store_true")
    p.set_defaults(func=command_build)
    p = sub.add_parser("resolve")
    p.add_argument("--cache", required=True)
    p.set_defaults(func=command_resolve)
    p = sub.add_parser("check-sources")
    p.add_argument("sysroot")
    p.add_argument("sources")
    p.set_defaults(func=command_check_sources)
    p = sub.add_parser("verify")
    p.add_argument("dir")
    p.set_defaults(func=command_verify)
    p = sub.add_parser("install")
    p.add_argument("parent")
    p.add_argument("--from", dest="source", required=True)
    p.set_defaults(func=command_install)
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except ToolchainError as e:
        print(f"linux-toolchain: error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
