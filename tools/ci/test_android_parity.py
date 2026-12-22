"""Tests of tools/ci/android_parity.py (python3 -I tools/ci/test_android_parity.py; stdlib only, fake SDK tools).

S103 AC7: two equal APKs (signature files apart) pass; a dex, a native library, an asset or a Java resource of other
bytes fails, as does an entry only one has, or another `aapt2 dump` text (a resource id, a manifest attribute); an
AAB is compared by bundletool's dumps, its modules' entries and bytes, and its universal APKs.
"""

from __future__ import annotations

import io
import os
import stat
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import android_parity as ap  # noqa: E402

# aapt2 and apksigner stand-ins: dump prints the zip's res/ and manifest entries with a hash, so a change there
# (another resource id) changes the text; apksigner fails an APK holding UNSIGNED
FAKE_AAPT2 = """#!/usr/bin/env python3
import hashlib, sys, zipfile
z = zipfile.ZipFile(sys.argv[-1])
names = [n for n in sorted(z.namelist()) if n.startswith("res/") or n in ("resources.arsc", "AndroidManifest.xml")]
want = "AndroidManifest.xml" if "xmltree" in sys.argv else None
for n in names:
    if want is None or n == want:
        print(n, hashlib.sha256(z.read(n)).hexdigest())
"""
FAKE_APKSIGNER = """#!/usr/bin/env python3
import sys, zipfile
sys.exit(1 if "UNSIGNED" in zipfile.ZipFile(sys.argv[-1]).namelist() else 0)
"""
# java -jar bundletool <command>: dump prints the bundle's base manifest and resources; build-apks writes a .apks
# whose universal.apk is the base module's files at an APK's paths
FAKE_JAVA = """#!/usr/bin/env python3
import hashlib, io, sys, zipfile
args = sys.argv[3:]
opt = {a.split("=", 1)[0]: a.split("=", 1)[1] for a in args if "=" in a}
z = zipfile.ZipFile(opt["--bundle"])
if args[0] == "dump":
    key = {"manifest": "base/manifest/AndroidManifest.xml", "resources": "base/resources.pb", "config": "BundleConfig.pb"}[args[1]]
    print(key, hashlib.sha256(z.read(key)).hexdigest())
elif args[0] == "build-apks":
    apk = io.BytesIO()
    with zipfile.ZipFile(apk, "w") as out:
        for n in z.namelist():
            if n.startswith("base/"):
                rest = n[len("base/"):]
                rest = rest.replace("manifest/", "").replace("dex/", "").replace("root/", "")
                out.writestr(rest, z.read(n))
    with zipfile.ZipFile(opt["--output"], "w") as apks:
        apks.writestr("universal.apk", apk.getvalue())
"""

APK = {"AndroidManifest.xml": b"manifest", "classes.dex": b"dex1", "classes2.dex": b"dex2", "resources.arsc": b"arsc",
       "res/drawable/icon.png": b"png", "lib/arm64-v8a/libjasperengine-android.so": b"elf", "assets/content.jpak": b"jpak",
       "META-INF/services/com.example.Service": b"impl", "kotlin/kotlin.kotlin_builtins": b"kt"}
AAB = {"BundleConfig.pb": b"cfg", "BUNDLE-METADATA/com.android.tools.build.libraries/dependencies.pb": b"deps",
       "base/manifest/AndroidManifest.xml": b"manifest", "base/resources.pb": b"pb", "base/dex/classes.dex": b"dex1",
       "base/lib/arm64-v8a/libjasperengine-android.so": b"elf", "base/assets/content.jpak": b"jpak",
       "base/root/META-INF/services/com.example.Service": b"impl", "base/res/drawable/icon.png": b"png"}


def write(path: Path, entries: dict[str, bytes], signer: str = "CERT") -> Path:
    with zipfile.ZipFile(path, "w") as z:
        for name, data in entries.items():
            z.writestr(name, data)
        z.writestr(f"META-INF/{signer}.SF", signer)
        z.writestr(f"META-INF/{signer}.RSA", signer)
        z.writestr("META-INF/MANIFEST.MF", signer)
    return path


class Parity(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.tools = self.dir / "build-tools"
        self.tools.mkdir()
        for name, text in (("aapt2", FAKE_AAPT2), ("apksigner", FAKE_APKSIGNER)):
            (self.tools / name).write_text(text)
            (self.tools / name).chmod(0o755)
        (self.dir / "bin").mkdir()
        (self.dir / "bin/java").write_text(FAKE_JAVA)
        (self.dir / "bin/java").chmod(0o755)
        self.path = os.environ["PATH"]
        os.environ["PATH"] = f"{self.dir / 'bin'}:{self.path}"

    def tearDown(self):
        os.environ["PATH"] = self.path
        self.tmp.cleanup()

    def apk(self, kind: str, a: dict, b: dict) -> tuple[int, str]:
        ext = kind
        pa, pb = write(self.dir / f"a.{ext}", a, "REPACK"), write(self.dir / f"b.{ext}", b, "GRADLE")
        extra = [] if kind == "apk" else ["--bundletool", str(self.dir / "bundletool.jar"), "--keystore", "k", "--ks-pass", "p", "--ks-alias", "a"]
        out = io.StringIO()
        with redirect_stdout(out):
            code = ap.main([kind, str(pa), str(pb), "--build-tools", str(self.tools), *extra])
        return code, out.getvalue()

    def test_equal_apks_pass_whatever_signed_them(self):
        code, out = self.apk("apk", APK, APK)
        self.assertEqual(code, 0, out)

    def test_what_fails_an_apk(self):
        for change, text in (({"classes2.dex": b"other"}, "classes2.dex differs"),
                             ({"lib/arm64-v8a/libjasperengine-android.so": b"other"}, "libjasperengine-android.so differs"),
                             ({"assets/content.jpak": b"other"}, "content.jpak differs"),
                             ({"META-INF/services/com.example.Service": b"other"}, "com.example.Service differs"),
                             ({"classes3.dex": b"new"}, "only in the Gradle one: classes3.dex"),
                             ({"res/drawable/icon.png": b"another id"}, "aapt2 dump resources differs"),
                             ({"AndroidManifest.xml": b"another attribute"}, "aapt2 dump xmltree AndroidManifest.xml differs"),
                             ({"UNSIGNED": b""}, "apksigner verify b.apk")):
            code, out = self.apk("apk", APK, {**APK, **change})
            self.assertEqual(code, 1, (change, out))
            self.assertIn(text, out)

    def test_bundles(self):
        code, out = self.apk("aab", AAB, AAB)
        self.assertEqual(code, 0, out)
        for change, text in (({"BUNDLE-METADATA/com.android.tools.build.libraries/dependencies.pb": b"x"}, "dependencies.pb differs"),
                             ({"base/root/META-INF/services/com.example.Service": b"x"}, "com.example.Service differs"),
                             ({"base/manifest/AndroidManifest.xml": b"x"}, "bundletool dump manifest differs"),
                             ({"BundleConfig.pb": b"x"}, "bundletool dump config differs")):
            code, out = self.apk("aab", AAB, {**AAB, **change})
            self.assertEqual(code, 1, (change, out))
            self.assertIn(text, out)

    def test_signature_files_aside(self):
        self.assertTrue(ap.SIGNATURE.search("META-INF/CERT.RSA") and ap.SIGNATURE.search("META-INF/MANIFEST.MF"))
        self.assertFalse(ap.SIGNATURE.search("META-INF/services/x") or ap.SIGNATURE.search("META-INF/androidx.core_core.version"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
