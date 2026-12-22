#!/usr/bin/env python3
# Rewrites android-sdk-plugins/plugins/native/android/libs/localsdk.aar, the fixture's local SDK
# (docs/specs/S103-android-compile-in-editor.md AC4): a class the plugins call (classes.jar), a string resource, a
# jni/arm64-v8a library and a manifest meta-data that the project's android.manifestApplicationXml replaces with a
# tools:replace rule. Its sources are here, outside the project, so no build compiles them. Byte-reproducible: fixed
# timestamps, no build id.
#
#   python3 -I tools/fixtures/make_android_sdk_plugins_aar.py     (javac 11+ and clang with lld on PATH)
import io
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

JAVA = """package com.jasperengine.localsdk;

/** The fixture's local SDK (S103 AC4): a class the plugins call, beside a resource and a native library. */
public final class LocalSdk {
    private LocalSdk() {}

    public static int version() { return 7; }
}
"""
C = "int sdk_answer(void) { return 42; }\n"
MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.jasperengine.localsdk">
    <application>
        <meta-data android:name="com.jasperengine.localsdk.MODE" android:value="from-aar" />
    </application>
</manifest>
"""
VALUES = """<?xml version="1.0" encoding="utf-8"?>
<resources>
    <string name="localsdk_name">Local SDK</string>
</resources>
"""


def archive(entries) -> bytes:
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zipped:
        for name, data in entries:
            info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            zipped.writestr(info, data)
    return out.getvalue()


def main():
    target = Path(__file__).resolve().parent / "android-sdk-plugins" / "plugins" / "native" / "android" / "libs" / "localsdk.aar"
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        source = work / "src" / "com" / "jasperengine" / "localsdk" / "LocalSdk.java"
        source.parent.mkdir(parents=True)
        source.write_text(JAVA)
        (work / "sdk.c").write_text(C)
        subprocess.run(["javac", "--release", "11", "-d", str(work / "classes"), str(source)], check=True)
        subprocess.run(["clang", "--target=aarch64-linux-android21", "-shared", "-fPIC", "-nostdlib", "-fuse-ld=lld", "-O2",
                        "-Wl,-soname,liblocalsdk.so", "-Wl,-z,max-page-size=16384", "-Wl,--build-id=none",
                        "-o", str(work / "liblocalsdk.so"), str(work / "sdk.c")], check=True)
        jar = archive([("com/jasperengine/localsdk/LocalSdk.class", (work / "classes/com/jasperengine/localsdk/LocalSdk.class").read_bytes())])
        target.write_bytes(archive([("AndroidManifest.xml", MANIFEST.encode()), ("classes.jar", jar),
                                    ("R.txt", b"int string localsdk_name 0x7f010000\n"), ("res/values/values.xml", VALUES.encode()),
                                    ("jni/arm64-v8a/liblocalsdk.so", (work / "liblocalsdk.so").read_bytes())]))
    print(f"wrote {target}")


if __name__ == "__main__":
    sys.exit(main())
