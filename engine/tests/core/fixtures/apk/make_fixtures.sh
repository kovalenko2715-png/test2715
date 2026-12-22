#!/usr/bin/env bash
# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
#
# Makes the signed APKs of ApkSignatureTest (engine/tests/core/bundle/ApkSignatureTest.cpp) with the
# Android SDK's own tools, in the Android build image:
#
#   tools/build.sh exec android bash engine/tests/core/fixtures/apk/make_fixtures.sh
#
# Two throwaway keys (a: EC P-256, b: RSA 2048) sign one manifest-only APK four ways:
#   v1-only.apk  JAR signing only: no APK Signing Block
#   v2-only.apk  scheme v2 by key a
#   v2-v3.apk    schemes v2 and v3 by key b
#   rotated.apk  key a rotated to key b from API 33: v2 and v3 by a, v3.1 by b
# expected-digests.txt holds the SHA-256 of each key's certificate (DER), computed by keytool's
# export, independently of apksigner; <apk>.txt holds `apksigner verify --print-certs` of each.
# Each run makes new keys, so it rewrites every file here; the test reads the digests from
# expected-digests.txt.

set -euo pipefail

OUT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_TOOLS="$(ls -d "$ANDROID_HOME"/build-tools/* | sort -V | tail -n 1)"
PLATFORM="$(ls -d "$ANDROID_HOME"/platforms/android-* | sort -V | tail -n 1)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

PASS=fixture
keytool -genkeypair -keystore "$WORK/a.jks" -storepass "$PASS" -keypass "$PASS" -alias a \
    -keyalg EC -groupname secp256r1 -sigalg SHA256withECDSA -validity 36500 \
    -dname "CN=JasperEngine APK fixture A" >/dev/null 2>&1
keytool -genkeypair -keystore "$WORK/b.jks" -storepass "$PASS" -keypass "$PASS" -alias b \
    -keyalg RSA -keysize 2048 -sigalg SHA256withRSA -validity 36500 \
    -dname "CN=JasperEngine APK fixture B" >/dev/null 2>&1

# (target API 29: from 30 apksigner refuses to verify the JAR-signed-only APK)
cat > "$WORK/AndroidManifest.xml" <<'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="org.jasperengine.apkfixture"
    android:versionCode="1" android:versionName="1">
    <uses-sdk android:minSdkVersion="24" android:targetSdkVersion="29" />
    <application android:hasCode="false" />
</manifest>
EOF
"$BUILD_TOOLS/aapt2" link --manifest "$WORK/AndroidManifest.xml" -I "$PLATFORM/android.jar" -o "$WORK/linked.apk"
"$BUILD_TOOLS/zipalign" -f -p 4 "$WORK/linked.apk" "$WORK/unsigned.apk"

sign() {
    local out="$1"; shift
    "$BUILD_TOOLS/apksigner" sign "$@" --out "$OUT/$out" "$WORK/unsigned.apk"
    rm -f "$OUT/$out.idsig"
    "$BUILD_TOOLS/apksigner" verify --verbose --print-certs "$OUT/$out" > "$OUT/$out.txt"
}
KEY_A=(--ks "$WORK/a.jks" --ks-pass "pass:$PASS" --ks-key-alias a)
KEY_B=(--ks "$WORK/b.jks" --ks-pass "pass:$PASS" --ks-key-alias b)
sign v1-only.apk "${KEY_A[@]}" --min-sdk-version 24 --v1-signing-enabled true --v2-signing-enabled false \
    --v3-signing-enabled false --v4-signing-enabled false
sign v2-only.apk "${KEY_A[@]}" --v1-signing-enabled false --v2-signing-enabled true --v3-signing-enabled false \
    --v4-signing-enabled false
sign v2-v3.apk "${KEY_B[@]}" --v1-signing-enabled false --v2-signing-enabled true --v3-signing-enabled true \
    --v4-signing-enabled false
"$BUILD_TOOLS/apksigner" rotate --out "$WORK/lineage" --old-signer "${KEY_A[@]}" --new-signer "${KEY_B[@]}"
sign rotated.apk "${KEY_A[@]}" --next-signer "${KEY_B[@]}" --lineage "$WORK/lineage" --rotation-min-sdk-version 33 \
    --v1-signing-enabled false --v2-signing-enabled true --v3-signing-enabled true --v4-signing-enabled false

{
    for key in a b; do
        digest="$(keytool -exportcert -keystore "$WORK/$key.jks" -storepass "$PASS" -alias "$key" | sha256sum | cut -d' ' -f1)"
        echo "$key $digest"
    done
} > "$OUT/expected-digests.txt"
cat "$OUT/expected-digests.txt"
for f in "$OUT"/*.apk.txt; do echo "== $(basename "$f")"; cat "$f"; done
ls -l "$OUT"
