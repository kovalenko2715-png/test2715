#!/bin/sh
# Builds the APK on a Linux x86-64 machine with the Android SDK and NDK (GitHub Actions).
set -eux
src=$(cd "$(dirname "$0")" && pwd)
export PATH="$HOME/.blood/bin:$PATH"
work=$(mktemp -d)
mkdir -p "$work/deps" "$work/app/android" "$work/app/mac"

# fetch the Android host that ships with Blood's ui packages
cd "$work/deps"
cat > package.blood <<'P'
Package {
    name: "deps"
    deps: [
        Dep { name: "ui", source: .Blood, allow_ffi: true, allow_callbacks: ["blood_ui_live_relayout_cb"] },
        Dep { name: "ui.android", source: .Blood, allow_ffi: true },
    ]
}
P
echo 'namespace deps' > main.blood
blood pkg lock
blood pkg fetch
cache="$HOME/.cache/blood/v1/pkgs"
host=$(dirname "$(find "$cache" -name AndroidApp.h | head -1)")
cp "$host/AndroidApp.h" "$work/app/android/"
cp -r "$host/host" "$work/app/android/"
for h in ui_host_abi.h ui_host_abi_gen.h ui_clips.h ui_icons.h ui_ime.h; do
  cp "$(find "$cache" -name "$h" | head -1)" "$work/app/"
done
cp "$(find "$cache" -path '*mac/ui_types.h' | head -1)" "$work/app/mac/"

cp "$src/package.blood" "$src/main.blood" "$src/view3d.blood" "$src/paste.c" "$src/http.c" "$src/image.c" "$work/app/"
# hand the activity to paste.c: the Blood host keeps it private
na="$work/app/android/host/native_activity.c"
sed -i 's/^\( *\)host->activity = activity;/\1host->activity = activity;\n\1{ extern ANativeActivity *forge_activity; forge_activity = activity; }/' "$na"
grep -q forge_activity "$na"
cd "$work/app"
blood pkg lock
blood build forge.main --release --emit cdylib --target android-arm64 -o libforge.so

bt=$(ls -d "$ANDROID_HOME"/build-tools/* | sort -V | tail -1)
jar=$(ls -d "$ANDROID_HOME"/platforms/android-3*/android.jar | sort -V | tail -1)
"$bt/aapt2" link --manifest "$src/AndroidManifest.xml" -I "$jar" -o unaligned.apk
mkdir -p lib/arm64-v8a && cp libforge.so lib/arm64-v8a/
zip -0 unaligned.apk lib/arm64-v8a/libforge.so
mkdir -p classes dex
javac -source 8 -target 8 -encoding utf-8 -classpath "$jar" -d classes "$src/ForgeActivity.java"
"$bt/d8" --release --min-api 28 --lib "$jar" --output dex $(find classes -name '*.class')
(cd dex && zip ../unaligned.apk classes.dex)
"$bt/zipalign" -P 16 -f 4 unaligned.apk aligned.apk
# throwaway debug key: uninstall the old version before installing a new one
keytool -genkeypair -keystore debug.keystore -alias k -keyalg RSA -validity 10000 -storepass android -keypass android -dname CN=debug
"$bt/apksigner" sign --ks debug.keystore --ks-pass pass:android --out "$src/../bloodforge.apk" aligned.apk
