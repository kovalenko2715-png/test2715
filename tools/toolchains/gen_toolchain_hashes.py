#!/usr/bin/env python3
"""The pinned toolchains the editor installs (docs/specs/S102-prebuilt-engine-library.md R8, R18;
docs/specs/S103-android-compile-in-editor.md R1): their URLs and SHA-256 values.

    python3 -I tools/toolchains/gen_toolchain_hashes.py                  # write editor/toolchains/ToolchainHashes.gen.h
    python3 -I tools/toolchains/gen_toolchain_hashes.py --check          # exit 1 when the header or the Gradle wrapper is stale
    python3 -I tools/toolchains/gen_toolchain_hashes.py --resolve --cache DIR   # refresh the archives from the official sources

Inputs, in tools/toolchains/: android.json, emsdk.json, linux-clang.json. A person edits the pins
(versions, package paths); --resolve writes everything else, and records in each archive's `source`
what proved its bytes:

- Android SDK packages: Google's repository XML (`sdk_repository`) gives each archive's URL, size and
  SHA-1. The archive is downloaded, its size and SHA-1 checked, and its SHA-256 computed. The
  package.xml sdkmanager would write and the licence text come from the same XML.
- Temurin: Adoptium's API v3 (`/v3/assets/release_name/eclipse/<release>`) gives the URL, size and
  SHA-256 itself.
- Gradle: gradle.org's `<distribution>.sha256` file gives the SHA-256; the size is the download's.
- emsdk: GitHub's archive of the release tag (the tag's commit is recorded; GitHub publishes no hash
  of it, so its SHA-256 is computed), then the emscripten release and the node and python builds
  its emscripten-releases-tags.json and emsdk_manifest.json name, from Google's storage. Each is
  checked against the MD5 that storage reports (x-goog-hash) where it reports one, node also
  against nodejs.org's SHASUMS256.txt, and its SHA-256 computed.
- The Linux Clang toolchain: linux-clang.json's values, which the toolchain release writes
  (tools/toolchains/build_linux_toolchain.sh). Nothing is resolved for it here.

Standard library only. --resolve needs the network; the other modes do not.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import re
import subprocess
import sys
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
HERE = REPO / "tools" / "toolchains"
HEADER = REPO / "editor" / "toolchains" / "ToolchainHashes.gen.h"
WRAPPER = REPO / "engine" / "workspaces" / "androidstudio" / "gradle" / "wrapper" / "gradle-wrapper.properties"
SDK_BASE = "https://dl.google.com/android/repository/"
USER_AGENT = "JasperEngine-toolchain-pins/1"

# repository XML host-os/host-arch -> the editor's host keys
HOSTS = {("linux", None): "linux-x64", ("linux", "x64"): "linux-x64", ("macosx", None): "macos-any",
         ("macosx", "x64"): "macos-x64", ("macosx", "aarch64"): "macos-arm64", ("windows", None): "windows-x64",
         ("windows", "x64"): "windows-x64", (None, None): "any"}
ADOPTIUM = {("linux", "x64"): "linux-x64", ("linux", "aarch64"): "linux-arm64", ("mac", "x64"): "macos-x64",
            ("mac", "aarch64"): "macos-arm64", ("windows", "x64"): "windows-x64"}

# sdkmanager's package.xml (cmdline-tools 23.0): its namespace declarations, verbatim
PACKAGE_XML_HEAD = (
    '<?xml version="1.0" encoding="UTF-8"?>\n'
    '<ns2:repository xmlns:ns2="http://schemas.android.com/repository/android/common/02" '
    'xmlns:ns3="http://schemas.android.com/repository/android/common/01" '
    'xmlns:ns4="http://schemas.android.com/repository/android/generic/01" '
    'xmlns:ns5="http://schemas.android.com/repository/android/generic/02" '
    'xmlns:ns6="http://schemas.android.com/sdk/android/repo/repository2/04" '
    'xmlns:ns7="http://schemas.android.com/sdk/android/repo/repository2/01" '
    'xmlns:ns8="http://schemas.android.com/sdk/android/repo/repository2/02" '
    'xmlns:ns9="http://schemas.android.com/sdk/android/repo/repository2/03" '
    'xmlns:ns10="http://schemas.android.com/sdk/android/repo/addon2/01" '
    'xmlns:ns11="http://schemas.android.com/sdk/android/repo/addon2/02" '
    'xmlns:ns12="http://schemas.android.com/sdk/android/repo/addon2/03" '
    'xmlns:ns13="http://schemas.android.com/sdk/android/repo/addon2/04" '
    'xmlns:ns14="http://schemas.android.com/sdk/android/repo/sys-img2/05" '
    'xmlns:ns15="http://schemas.android.com/sdk/android/repo/sys-img2/04" '
    'xmlns:ns16="http://schemas.android.com/sdk/android/repo/sys-img2/03" '
    'xmlns:ns17="http://schemas.android.com/sdk/android/repo/sys-img2/02" '
    'xmlns:ns18="http://schemas.android.com/sdk/android/repo/sys-img2/01">\n')
XSI = "http://www.w3.org/2001/XMLSchema-instance"


def fail(message: str) -> None:
    print(f"gen_toolchain_hashes: {message}", file=sys.stderr)
    sys.exit(1)


def load(name: str) -> dict:
    return json.loads((HERE / name).read_text(encoding="utf-8"))


def save(name: str, data: dict) -> None:
    (HERE / name).write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


# ---------------------------------------------------------------- network (--resolve)

def fetch(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=120) as response:
        return response.read()


def head(url: str) -> dict[str, list[str]]:
    request = urllib.request.Request(url, method="HEAD", headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=120) as response:
        headers: dict[str, list[str]] = {}
        for key, value in response.headers.items():
            headers.setdefault(key.lower(), []).append(value)
        return headers


def download(url: str, cache: Path, name: str) -> Path:
    """The file in the cache (downloaded once): the caller checks its bytes."""
    target = cache / name
    if target.is_file():
        return target
    partial = target.with_name(target.name + ".part")
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    print(f"  download {url}", file=sys.stderr)
    with urllib.request.urlopen(request, timeout=600) as response, open(partial, "wb") as out:
        while True:
            chunk = response.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)
    partial.replace(target)
    return target


def digest(path: Path, algorithm: str) -> str:
    h = hashlib.new(algorithm)
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def single_top_dir(names: list[str]) -> str:
    """The one top-level directory every entry is under ('' when there is none)."""
    tops = {n.split("/", 1)[0] for n in names if n}
    if len(tops) == 1 and all("/" in n for n in names if n and not n.endswith("/")):
        return tops.pop()
    return ""


def zip_top(path: Path) -> str:
    with zipfile.ZipFile(path) as z:
        return single_top_dir(z.namelist())


def tar_top(path: Path) -> str:
    import tarfile
    with tarfile.open(path) as t:
        return single_top_dir([m.name + ("/" if m.isdir() else "") for m in t.getmembers()])


def resolve_android(cache: Path) -> None:
    pins = load("android.json")
    xml_bytes = fetch(pins["sdk_repository"])
    root = ET.fromstring(xml_bytes)
    licences = {lic.get("id"): lic.text for lic in root.iter("license")}
    used_licences = set()
    for package in pins["sdk_packages"]:
        candidates = [p for p in root.iter("remotePackage") if p.get("path") == package["path"]]
        if not candidates:
            fail(f"{package['path']} is not in {pins['sdk_repository']}")

        def revision_of(p):
            r = p.find("revision")
            return tuple(int(r.findtext(k) or 0) for k in ("major", "minor", "micro"))
        remote = max(candidates, key=revision_of)
        licence = remote.find("uses-license").get("ref")
        used_licences.add(licence)
        package["package_xml"] = package_xml(remote, package["path"])
        package["licence"] = licence
        archives = {}
        for archive in remote.iter("archive"):
            os_ = archive.findtext("host-os")
            arch = archive.findtext("host-arch")
            host = HOSTS.get((os_, arch))
            if host is None:
                continue
            complete = archive.find("complete")
            url = SDK_BASE + complete.findtext("url")
            size = int(complete.findtext("size"))
            checksum = complete.find("checksum")
            if checksum.get("type") != "sha1":
                fail(f"{url}: a {checksum.get('type')} checksum in the repository XML")
            path = download(url, cache, complete.findtext("url"))
            if path.stat().st_size != size or digest(path, "sha1") != checksum.text:
                path.unlink()
                fail(f"{url} does not match the repository XML's size and SHA-1: deleted, run again")
            archives[host] = {"url": url, "size": size, "sha256": digest(path, "sha256"), "strip": zip_top(path),
                              "source": f"SHA-1 {checksum.text} from {pins['sdk_repository']}; SHA-256 computed"}
        if "macos-any" in archives:
            archives["macos-x64"] = archives["macos-arm64"] = archives.pop("macos-any")
        package["archives"] = dict(sorted(archives.items()))
    pins["licences"] = {lid: licences[lid] for lid in sorted(used_licences)}
    pins["licences_source"] = pins["sdk_repository"]

    # Temurin, from Adoptium's API
    release = pins["jdk"]["release"]
    api = f"https://api.adoptium.net/v3/assets/release_name/eclipse/{urllib.request.quote(release)}?image_type=jdk&jvm_impl=hotspot"
    data = json.loads(fetch(api))
    archives = {}
    for binary in data["binaries"]:
        host = ADOPTIUM.get((binary["os"], binary["architecture"]))
        if host is None or binary["image_type"] != "jdk" or binary.get("jvm_impl") != "hotspot":
            continue
        p = binary["package"]
        archives[host] = {"url": p["link"], "size": p["size"], "sha256": p["checksum"], "strip": release,
                          "source": f"package.checksum of {api}"}
    if not archives:
        fail(f"Adoptium lists no JDK binaries for {release}")
    pins["jdk"]["archives"] = dict(sorted(archives.items()))

    # Gradle, from gradle.org
    gradle = pins["gradle"]
    url = gradle["distribution_url"]
    sha256 = fetch(url + ".sha256").decode().strip()
    path = download(url, cache, url.rsplit("/", 1)[1])
    if digest(path, "sha256") != sha256:
        path.unlink()
        fail(f"{url} does not match {url}.sha256: deleted, run again")
    gradle["sha256"] = sha256
    gradle["size"] = path.stat().st_size
    gradle["source"] = f"{url}.sha256"
    # the wrapper keeps the distribution in dists/<name>/<base 36 of the MD5 of its URL> (PathAssembler)
    gradle["wrapper_dir"] = url.rsplit("/", 1)[1].rsplit(".", 1)[0] + "/" + base36(int.from_bytes(hashlib.md5(url.encode()).digest(), "big"))
    save("android.json", pins)


def base36(value: int) -> str:
    digits = "0123456789abcdefghijklmnopqrstuvwxyz"
    out = ""
    while value:
        value, r = divmod(value, 36)
        out = digits[r] + out
    return out or "0"


def package_xml(remote: ET.Element, path: str) -> str:
    """The package.xml sdkmanager writes for a package (its license element is added by the editor: @LICENSE@)."""
    details = remote.find("type-details")
    xsi_type = details.get(f"{{{XSI}}}type", "")
    kind = xsi_type.split(":")[-1]
    prefix = {"genericDetailsType": "ns5", "platformDetailsType": "ns6"}.get(kind)
    if prefix is None:
        fail(f"{path}: type-details {xsi_type} has no package.xml form here")
    lines = ['  <localPackage path="' + path + '" obsolete="false">']
    children = list(details)
    head_ = f'    <type-details xmlns:xsi="{XSI}" xsi:type="{prefix}:{kind}"'
    if not children:
        lines.append(head_ + " />")
    else:
        lines.append(head_ + ">")
        for child in children:
            if len(child) == 0 and not (child.text or "").strip():
                attrs = "".join(f' {k}="{v}"' for k, v in child.attrib.items())
                lines.append(f"      <{child.tag}{attrs} />")
            else:
                lines.append(f"      <{child.tag}>{child.text.strip()}</{child.tag}>")
        lines.append("    </type-details>")
    lines.append("    <revision>")
    revision = remote.find("revision")
    for key in ("major", "minor", "micro", "preview"):
        value = revision.findtext(key)
        if value is not None:
            lines.append(f"      <{key}>{value}</{key}>")
    lines.append("    </revision>")
    lines.append(f"    <display-name>{remote.findtext('display-name')}</display-name>")
    lines.append(f'    <uses-license ref="{remote.find("uses-license").get("ref")}" />')
    lines.append("  </localPackage>")
    return "\n".join(lines) + "\n</ns2:repository>"


def resolve_emsdk(cache: Path) -> None:
    pins = load("emsdk.json")
    version = pins["version"]
    tag_url = f"https://github.com/emscripten-core/emsdk/archive/refs/tags/{version}.zip"
    commit = subprocess.run(["git", "ls-remote", "https://github.com/emscripten-core/emsdk", f"refs/tags/{version}"],
                            check=True, capture_output=True, text=True).stdout.split()[0]
    tag_zip = download(tag_url, cache, f"emsdk-{version}.zip")
    with zipfile.ZipFile(tag_zip) as z:
        top = single_top_dir(z.namelist())
        tags = json.loads(z.read(f"{top}/emscripten-releases-tags.json"))
        manifest = json.loads(z.read(f"{top}/emsdk_manifest.json"))
    release = tags["releases"][version]
    parts = {"emsdk": {"any": {"url": tag_url, "size": tag_zip.stat().st_size, "sha256": digest(tag_zip, "sha256"),
                               "strip": top, "source": f"GitHub's archive of tag {version} (commit {commit}); SHA-256 computed"}}}
    sdk = next(s for s in manifest["sdks"] if s["version"] == "releases-%releases-tag%")
    tools = manifest["tools"]

    def tool(id_, version_, arch):
        return next(t for t in tools if t["id"] == id_ and t["version"] == version_ and t.get("arch") == arch)

    node_version = next(d for d in sdk["deps"] if d.startswith("node-")).split("-")[1]
    python_version = next(d for d in sdk["deps"] if d.startswith("python-")).split("-")[1]
    hosts = {"linux-x64": ("linux", "x86_64"), "macos-x64": ("macos", "x86_64"), "macos-arm64": ("macos", "arm64"),
             "windows-x64": ("windows", "x86_64")}
    node_sums = {}
    for line in fetch(f"https://nodejs.org/dist/v{node_version}/SHASUMS256.txt").decode().splitlines():
        sha, name = line.split()
        node_sums[name] = sha
    for part, id_, ver in (("wasm-binaries", "releases", "%releases-tag%"), ("node", "node", node_version),
                           ("python", "python", python_version)):
        entries = {}
        for host, (os_, arch) in hosts.items():
            t = tool(id_, ver, arch)
            url = t.get(f"url_{os_}")
            if url is None:
                continue   # linux takes the system's python3
            url = url.replace("%releases-tag%", release)
            if "://" not in url:
                url = "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/" + url
            file = t.get("download_prefix", "").replace("%releases-tag%", release) + url.rsplit("/", 1)[1]
            path = download(url, cache, f"{host}-{file}")
            proofs = []
            md5 = [h.split("=", 1)[1] for value in head(url).get("x-goog-hash", []) for h in value.split(",") if h.strip().startswith("md5=")]
            if md5:
                if base64.b64decode(md5[0]).hex() != digest(path, "md5"):
                    path.unlink()
                    fail(f"{url} does not match its storage MD5: deleted, run again")
                proofs.append("MD5 from Google storage's x-goog-hash")
            sha256 = digest(path, "sha256")
            if part == "node":
                name = url.rsplit("/", 1)[1]
                if node_sums.get(name) != sha256:
                    fail(f"{url} is not nodejs.org's {name} (SHASUMS256.txt)")
                proofs.append(f"SHA-256 equal to nodejs.org/dist/v{node_version}/SHASUMS256.txt")
            else:
                proofs.append("SHA-256 computed")
            entries[host] = {"url": url, "size": path.stat().st_size, "sha256": sha256, "file": file, "source": "; ".join(proofs)}
            if part == "python":
                # the editor unpacks it itself, to run emsdk.py where the system has no Python
                entries[host]["strip"] = zip_top(path) if url.endswith(".zip") else tar_top(path)
        parts[part] = entries
    pins["commit"] = commit
    pins["releases_hash"] = release
    pins["node_version"] = node_version
    pins["python_version"] = python_version
    pins["archives"] = parts
    save("emsdk.json", pins)


# ---------------------------------------------------------------- the header

def c_string(text: str) -> str:
    return json.dumps(text, ensure_ascii=True)


def raw_string(text: str) -> str:
    # MSVC limits a string literal to ~16 KB: long text goes in pieces it concatenates
    pieces = [text[i:i + 8000] for i in range(0, len(text), 8000)] or [""]
    return "\n".join('R"JE_PIN(' + p + ')JE_PIN"' for p in pieces)


def render() -> str:
    android = load("android.json")
    emsdk = load("emsdk.json")
    linux = load("linux-clang.json")
    rows = []

    def row(tool, version, part, host, a):
        rows.append(f'    {{{c_string(tool)}, {c_string(version)}, {c_string(part)}, {c_string(host)}, {c_string(a["url"])}, '
                    f'{c_string(a["sha256"])}, {int(a["size"])}ull, {c_string(a.get("strip", ""))}, {c_string(a.get("file", ""))}}},')

    jdk_version = android["jdk"]["release"].removeprefix("jdk-")
    for host, a in android["jdk"].get("archives", {}).items():
        row("jdk", jdk_version, "", host, a)
    packages = []
    for p in android["sdk_packages"]:
        for host, a in p.get("archives", {}).items():
            row(p["id"], p["path"], "", host, a)
        packages.append(f'    {{{c_string(p["id"])}, {c_string(p["path"])}, {c_string(p["dir"])}, {int(p.get("api", 0))}u, '
                        f'{c_string(p.get("licence", ""))}, {raw_string(p.get("package_xml", ""))}}},')
    g = android["gradle"]
    if "sha256" in g:
        row("gradle", g["version"], "", "any", {"url": g["distribution_url"], "sha256": g["sha256"], "size": g["size"],
                                                 "file": g["wrapper_dir"]})
    for part, hosts in emsdk.get("archives", {}).items():
        for host, a in hosts.items():
            row("emsdk", emsdk["version"], part, host, a)
    name = f"linux-x64-clang-{linux['llvm_version']}-{linux['revision']}"
    base = f"https://github.com/Arakuma-Studio/JasperEngine/releases/download/{linux['release_tag']}/"
    for part in ("toolchain", "sysroot"):
        a = linux["assets"][part]
        row("linux-clang", name, part, "linux-x64", {"url": base + a["name"], "sha256": a["sha256"], "size": a.get("size", 0)})
    licences = [f"    {{{c_string(lid)}, {c_string(android['licence_acceptance_hash'].get(lid, ''))}, {raw_string(text)}}},"
                for lid, text in android.get("licences", {}).items()]
    return "\n".join([
        "// Written by tools/toolchains/gen_toolchain_hashes.py from tools/toolchains/*.json: do not edit. The pinned",
        "// archives of the toolchains the editor installs, and where each hash came from is in those files",
        "// (docs/specs/S102-prebuilt-engine-library.md R8, R18; docs/specs/S103-android-compile-in-editor.md R1).",
        "#pragma once",
        "",
        '#include "toolchains/ToolchainPins.h"',
        "",
        "namespace jasperengine::editor::toolchains::pins {",
        "",
        f"inline constexpr const char* JDK_VERSION = {c_string(jdk_version)};",
        f"inline constexpr const char* GRADLE_VERSION = {c_string(g['version'])};",
        f"inline constexpr const char* GRADLE_DISTRIBUTION_URL = {c_string(g['distribution_url'])};",
        f"inline constexpr const char* EMSDK_VERSION = {c_string(emsdk['version'])};",
        f"inline constexpr const char* EMSDK_RELEASES_HASH = {c_string(emsdk.get('releases_hash', ''))};",
        f"inline constexpr const char* LINUX_TOOLCHAIN_NAME = {c_string(name)};",
        f"inline constexpr const char* LINUX_LLVM_VERSION = {c_string(linux['llvm_version'])};",
        f"inline constexpr const char* LINUX_TOOLCHAIN_REVISION = {c_string(linux['revision'])};",
        "",
        "inline const PinnedArchive ARCHIVES[] = {",
        *rows,
        "};",
        "",
        "inline const PinnedSdkPackage SDK_PACKAGES[] = {",
        *packages,
        "};",
        "",
        "inline const PinnedLicence LICENCES[] = {",
        *(licences or ['    {"", "", ""},']),
        "};",
        "",
        "}",
        "",
    ])


def wrapper_problem() -> str:
    g = load("android.json")["gradle"]
    text = WRAPPER.read_text(encoding="utf-8")
    url = re.search(r"^distributionUrl=(.*)$", text, re.M)
    sha = re.search(r"^distributionSha256Sum=(.*)$", text, re.M)
    if not url or url.group(1).replace("\\:", ":").strip() != g["distribution_url"]:
        return f"{WRAPPER.relative_to(REPO)}: distributionUrl is not {g['distribution_url']}"
    if not sha or sha.group(1).strip() != g.get("sha256"):
        return f"{WRAPPER.relative_to(REPO)}: distributionSha256Sum is not {g.get('sha256')}"
    return ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="exit 1 when the header or the Gradle wrapper is stale")
    parser.add_argument("--resolve", action="store_true", help="refresh the archives from the official sources (network)")
    parser.add_argument("--cache", type=Path, help="--resolve's download folder (kept between runs)")
    parser.add_argument("--only", choices=["android", "emsdk"], help="--resolve only one file")
    args = parser.parse_args()
    if args.resolve:
        if not args.cache:
            fail("--resolve needs --cache DIR")
        args.cache.mkdir(parents=True, exist_ok=True)
        if args.only in (None, "android"):
            resolve_android(args.cache)
        if args.only in (None, "emsdk"):
            resolve_emsdk(args.cache)
    text = render()
    if args.check:
        problems = []
        if not HEADER.is_file() or HEADER.read_text(encoding="utf-8") != text:
            problems.append(f"{HEADER.relative_to(REPO)} is stale: run python3 -I tools/toolchains/gen_toolchain_hashes.py")
        if why := wrapper_problem():
            problems.append(why)
        for p in problems:
            print(p, file=sys.stderr)
        return 1 if problems else 0
    HEADER.write_text(text, encoding="utf-8")
    print(f"wrote {HEADER.relative_to(REPO)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
