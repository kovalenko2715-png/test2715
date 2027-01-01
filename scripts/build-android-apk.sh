#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

: "${ANDROID_HOME:?ANDROID_HOME is required}"
BUILD_TOOLS_VERSION="${BUILD_TOOLS_VERSION:-35.0.0}"
ANDROID_JAR="$ANDROID_HOME/platforms/android-35/android.jar"
BUILD_TOOLS="$ANDROID_HOME/build-tools/$BUILD_TOOLS_VERSION"
AAPT2="$BUILD_TOOLS/aapt2"
ZIPALIGN="$BUILD_TOOLS/zipalign"
APKSIGNER="$BUILD_TOOLS/apksigner"

test -f "$ANDROID_JAR"
test -x "$AAPT2"
test -x "$ZIPALIGN"
test -x "$APKSIGNER"
test -f build/libapp.so

OUT="$ROOT/build/apk"
mkdir -p "$OUT/empty"
"$AAPT2" link \
  -I "$ANDROID_JAR" \
  --manifest "$ROOT/android/AndroidManifest.xml" \
  --min-sdk-version 28 \
  --target-sdk-version 32 \
  --version-code 1 \
  --version-name 0.1.0 \
  -o "$OUT/base-unsigned.apk"

mkdir -p "$OUT/lib/arm64-v8a"
cp build/libapp.so "$OUT/lib/arm64-v8a/libapp.so"
(
  cd "$OUT"
  zip -q -u base-unsigned.apk lib/arm64-v8a/libapp.so
)
"$ZIPALIGN" -f 4 "$OUT/base-unsigned.apk" "$OUT/BloodForge3D-unsigned.apk"

if [[ -n "${ANDROID_KEYSTORE_BASE64:-}" ]]; then
  echo "$ANDROID_KEYSTORE_BASE64" | base64 --decode > "$OUT/release.jks"
  "$APKSIGNER" sign \
    --ks "$OUT/release.jks" \
    --ks-key-alias "${ANDROID_KEY_ALIAS:?ANDROID_KEY_ALIAS is required}" \
    --ks-pass "env:ANDROID_KEYSTORE_PASSWORD" \
    --key-pass "env:ANDROID_KEY_PASSWORD" \
    --out "$OUT/BloodForge3D.apk" \
    "$OUT/BloodForge3D-unsigned.apk"
  "$APKSIGNER" verify --verbose "$OUT/BloodForge3D.apk"
fi
