#!/usr/bin/env python3
"""S103 AC7's template parity (docs/specs/S103-android-compile-in-editor.md): the APK and the AAB the template route
made (a cached Gradle template plus the editor's repack, R11) against a full Gradle build of the same project
(R8's project with the real native libraries, content and per-build values, signed with the same key):

    python3 tools/ci/android_parity.py apk <repacked.apk> <gradle.apk> --build-tools <dir>
    python3 tools/ci/android_parity.py aab <repacked.aab> <gradle.aab> --build-tools <dir> --bundletool <jar> \\
        --keystore <ks> --ks-pass <pass> --ks-alias <alias> [--key-pass <pass>]

APK: the entry lists are equal (the signature files aside); classes*.dex, lib/**, assets/** and the Java resources
are byte-identical; `aapt2 dump resources` and `aapt2 dump xmltree --file AndroidManifest.xml` print the same text
(every resource id and value, every manifest attribute); `apksigner verify` passes on both.
AAB: `bundletool dump manifest`, `dump resources` and `dump config` print the same text; each module's entry list
is equal; the dex, lib/, assets/, root/ and every BUNDLE-METADATA/ file are byte-identical; `bundletool build-apks
--mode=universal` of each gives APKs that pass the APK comparison.

Prints each difference (the first 40), exit 1 when there is one, 2 on usage. Standard library, and the SDK's tools.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

# the signature files a signer writes (v1); everything else of META-INF is a Java resource
SIGNATURE = re.compile(r"^META-INF/([^/]+\.(SF|RSA|DSA|EC)|MANIFEST\.MF)$", re.I)
# the APK's entries compared byte for byte: dex, native libraries, assets, and the Java resources (what is not
# compiled resources, the manifest, resources.arsc or a signature file)
APK_COMPILED = re.compile(r"^(res/|AndroidManifest\.xml$|resources\.arsc$)")
AAB_BYTES = re.compile(r"^(BUNDLE-METADATA/|[^/]+/(dex|lib|assets|root)/)")


def digests(path: Path) -> dict[str, str]:
    with zipfile.ZipFile(path) as zf:
        return {i.filename: hashlib.sha256(zf.read(i.filename)).hexdigest() for i in zf.infolist() if not i.is_dir()}


def compare_entries(a: dict[str, str], b: dict[str, str], byte_rule, skip=SIGNATURE) -> list[str]:
    """Equal entry lists (without skip's), and equal bytes for the entries byte_rule says."""
    problems = []
    names_a = {n for n in a if not skip.search(n)}
    names_b = {n for n in b if not skip.search(n)}
    for n in sorted(names_a - names_b):
        problems.append(f"only in the repacked one: {n}")
    for n in sorted(names_b - names_a):
        problems.append(f"only in the Gradle one: {n}")
    for n in sorted(names_a & names_b):
        if byte_rule(n) and a[n] != b[n]:
            problems.append(f"{n} differs")
    return problems


def apk_bytes(name: str) -> bool:
    return not APK_COMPILED.search(name)


def tool_text(args: list) -> str:
    result = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"{' '.join(str(a) for a in args)} exited {result.returncode}: {result.stderr[-2000:]}")
    return result.stdout


def text_diff(what: str, a: str, b: str) -> list[str]:
    if a == b:
        return []
    la, lb = a.splitlines(), b.splitlines()
    first = next((i for i, (x, y) in enumerate(zip(la, lb)) if x != y), min(len(la), len(lb)))
    return [f"{what} differs from line {first + 1}: repacked {la[first] if first < len(la) else '(end)'!r}, "
            f"Gradle {lb[first] if first < len(lb) else '(end)'!r}"]


def compare_apk(a: Path, b: Path, build_tools: Path) -> list[str]:
    problems = compare_entries(digests(a), digests(b), apk_bytes)
    aapt2 = build_tools / "aapt2"
    problems += text_diff("aapt2 dump resources", tool_text([aapt2, "dump", "resources", a]), tool_text([aapt2, "dump", "resources", b]))
    problems += text_diff("aapt2 dump xmltree AndroidManifest.xml", tool_text([aapt2, "dump", "xmltree", "--file", "AndroidManifest.xml", a]),
                          tool_text([aapt2, "dump", "xmltree", "--file", "AndroidManifest.xml", b]))
    for apk in (a, b):
        try:
            tool_text([build_tools / "apksigner", "verify", apk])
        except RuntimeError as e:
            problems.append(f"apksigner verify {apk.name}: {e}")
    return problems


def compare_aab(a: Path, b: Path, build_tools: Path, bundletool: Path, keystore: list[str]) -> list[str]:
    java = ["java", "-jar", bundletool]
    problems = []
    for what in ("manifest", "resources", "config"):
        problems += text_diff(f"bundletool dump {what}", tool_text([*java, "dump", what, f"--bundle={a}"]),
                              tool_text([*java, "dump", what, f"--bundle={b}"]))
    problems += compare_entries(digests(a), digests(b), lambda n: bool(AAB_BYTES.search(n)))
    with tempfile.TemporaryDirectory(prefix="android-parity-") as tmp:
        universal = []
        for name, bundle in (("repacked", a), ("gradle", b)):
            apks = Path(tmp) / f"{name}.apks"
            tool_text([*java, "build-apks", f"--bundle={bundle}", f"--output={apks}", "--mode=universal", *keystore])
            with zipfile.ZipFile(apks) as zf:
                target = Path(tmp) / f"{name}-universal.apk"
                target.write_bytes(zf.read("universal.apk"))
            universal.append(target)
        problems += [f"universal APK: {p}" for p in compare_apk(universal[0], universal[1], build_tools)]
    return problems


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("kind", choices=("apk", "aab"))
    ap.add_argument("repacked", type=Path)
    ap.add_argument("gradle", type=Path)
    ap.add_argument("--build-tools", required=True, type=Path)
    ap.add_argument("--bundletool", type=Path)
    ap.add_argument("--keystore", type=Path)
    ap.add_argument("--ks-pass")
    ap.add_argument("--ks-alias")
    ap.add_argument("--key-pass")
    args = ap.parse_args(argv)
    try:
        if args.kind == "apk":
            problems = compare_apk(args.repacked, args.gradle, args.build_tools)
        else:
            if not (args.bundletool and args.keystore and args.ks_pass and args.ks_alias):
                ap.error("aab needs --bundletool, --keystore, --ks-pass and --ks-alias (build-apks signs the universal APKs)")
            keystore = [f"--ks={args.keystore}", f"--ks-pass=pass:{args.ks_pass}", f"--ks-key-alias={args.ks_alias}",
                        f"--key-pass=pass:{args.key_pass or args.ks_pass}"]
            problems = compare_aab(args.repacked, args.gradle, args.build_tools, args.bundletool, keystore)
    except (RuntimeError, OSError, zipfile.BadZipFile, KeyError) as e:
        print(f"FAIL: {e}")
        return 1
    for p in problems[:40]:
        print(f"FAIL: {p}")
    if problems:
        print(f"android_parity: {args.kind}: {len(problems)} difference(s) between {args.repacked.name} and {args.gradle.name}")
        return 1
    print(f"ok: android_parity: {args.repacked.name} and {args.gradle.name} are the same {args.kind}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
