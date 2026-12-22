#!/usr/bin/env bash
# Android packaging end to end (docs/specs/S47-packaging-tests.md R1-R3): what a user pressing Build
# gets, run for real. tools/fixtures/unified-lighting (x86_64 only: the emulator's ABI) goes through
# the editor in the Android image with the prebuilt player, then:
#
#   1. bundletool: the cached jar is removed, so an App Bundle build downloads it from the real URL
#      (pinned SHA-256 checked); a second build uses the cache.
#   2. Signing: the debug key by default; a release keystore (JKS with its own key password, and a
#      PKCS12 one with an EC key) signs an APK and a bundle; a wrong store password, a wrong key
#      password and an unknown alias each fail with their own message; no password reaches a log, a
#      package or the output folder.
#   3. publish prepare validates the APK and the bundle (signed, aligned, the content there).
#   3b. What ships (docs/specs/S98-editor-tooling-gaps.md AC12, AC14): a folder starting with "_"
#      is in the APK and the bundle; a hidden file is left out with W-ANDROID-ASSET-IGNORED; a
#      package that lost a content file (JASPER_TEST_ANDROID_DROP_ENTRY) fails naming it; the
#      bundle's content is the install-time asset pack game_content (bundletool dump manifest), and
#      its universal APK holds all of it; the debug key's package takes the Debug Package Suffix.
#   3c. Content bundles (docs/specs/content-bundles.md AC12): tools/fixtures/bundles, its minigame
#      download-only: the APK holds bundles/index.json and base.json under assets/game and nothing only
#      the minigame holds; the minigame exported for Android. On the emulator (4, development flavour)
#      the bundle put in the app's files/bundles/ mounts at start and its scene plays.
#   4. The emulator (tools/android-emulator-test.sh; needs KVM): the APK installs, runs, relaunches and
#      its screen is compared with tools/fixtures/unified-lighting/golden/android/screen.png.
#      The bundle goes through bundletool build-apks and install-apks and is compared the same way.
#      A texture that fails to load fails the run: the picture would still look like a game.
#      The debug project carries an HTML UI document over the scene, so the GLES log check and
#      the golden cover a multisampled UI target next to the camera's single-sampled one.
#
#   tools/build.sh linux                                   # the editor install
#   PLAYER_PLATFORM=android PLAYER_ANDROID_ABIS=x86_64 PLAYER_FLAVOURS=development tools/build.sh players
#   tools/ci/android_packaging.sh [release|development]    # default development
#
# ANDROID_PACKAGING_SOURCE=1 adds the source export, which compiles the engine (about half an hour):
# the editor's export built with the project's own Gradle into a debug APK and, in a Gradle run of
# its own, a bundle whose content is the install-time asset pack; both run and are compared on the
# emulator as well. The debug type's native code is optimised (-O2, RelWithDebInfo) and its package
# takes the Debug Package Suffix. Gradle signs them with the debug key.
#
# ANDROID_PACKAGING_NO_EMULATOR=1 stops after step 3 (no KVM here). Results in build/android-packaging/.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
FLAVOUR="${1:-development}"
[[ "$FLAVOUR" == release || "$FLAVOUR" == development ]] || { echo "flavour is release or development" >&2; exit 2; }
[[ -d "build/players/android-universal-gles3-$FLAVOUR" ]] || { echo "no android-universal-gles3-$FLAVOUR runtime in build/players" >&2; exit 2; }
[[ -x build/linux/editor-install/bin/jasperengine-editor ]] || { echo "no editor install: tools/build.sh linux" >&2; exit 2; }

OUT=build/android-packaging
rm -rf "$OUT"
mkdir -p "$OUT/logs"
DEV_FLAG=""
[[ "$FLAVOUR" == development ]] && DEV_FLAG="--development"

# a project copy; its android: block, with the emulator's ABI only, then the lines given
make_project() {
    local name="$1"; shift
    cp -r tools/fixtures/unified-lighting "$OUT/$name"
    {
        echo 'android:'
        echo '  packageName: com.jasperengine.packaging'
        echo '  architectures:'
        echo '    armeabi-v7a: false'
        echo '    arm64-v8a: false'
        echo '    x86_64: true'
        printf '%s\n' "$@"
    } >> "$OUT/$name/project.yaml"
}
make_project debug '  debugPackageSuffix: .dbg'
python3 tools/ci/freeze_unified_lighting.py "$OUT/debug"
# what Android's default asset filter drops: a folder starting with "_" (it must ship) and a
# hidden file (it stays out, said)
mkdir -p "$OUT/debug/assets/_Onboarding"
echo '{"step": 1}' > "$OUT/debug/assets/_Onboarding/level.json"
touch "$OUT/debug/assets/_Onboarding/.gitkeep"
# an HTML UI document over the scene, above and below it: its targets are multisampled (4 samples by
# default) and the camera's are not, which the emulator's GLES once failed as an incomplete framebuffer
mkdir -p "$OUT/debug/assets/ui"
cat > "$OUT/debug/assets/ui/packaging.html" <<'HTML'
<html><head><style>
body { width: 100%; height: 100%; margin: 0; }
#panel { position: absolute; left: 6%; top: 6%; width: 88%; height: 18%; background-color: #e04030;
         border-radius: 40px; border: 8px #ffffff; }
#disc { position: absolute; left: 30%; top: 70%; width: 40%; height: 18%; background-color: #2080ffc0; border-radius: 50%; }
</style></head><body><div id="panel"></div><div id="disc"></div></body></html>
HTML
cat >> "$OUT/debug/Main Scene.scene" <<'SCENE'
  - type: Entity
    entity: 1900
    name: Packaging UI
    components:
      transform:
        position: [0, 0, 0]
        rotation: [1, 0, 0, 0]
        scale: [1, 1, 1]
        visible: true
      uidocument:
        enabled: true
        filename: ui/packaging.html
SCENE
# the emulator's renderer has no ASTC: without ETC2 cooks these textures fail to load there
printf 'texture:\n  androidEtc2Fallback: true\n' >> "$OUT/debug/project.yaml"
# content bundles (docs/specs/content-bundles.md AC12): a menu and a download-only minigame bundle
cp -r tools/fixtures/bundles "$OUT/bundles"
printf 'android:\n  packageName: com.jasperengine.bundles\n  architectures:\n    armeabi-v7a: false\n    arm64-v8a: false\n    x86_64: true\n' \
    >> "$OUT/bundles/project.yaml"
make_project release '  keystore:' "    path: ../release.jks" '    alias: game'
make_project release-ec '  keystore:' "    path: ../release-ec.p12" '    alias: ec'
make_project wrong-alias '  keystore:' "    path: ../release.jks" '    alias: nosuchkey'

# what the checks grep for in every log and output: not real secrets, and in no file if all is well
STORE_SECRET=st0re-S47-do-not-log
KEY_SECRET=k3y-S47-do-not-log

tools/build.sh exec android bash -euo pipefail -c "
    OUT=$OUT DEV_FLAG='$DEV_FLAG' STORE_SECRET=$STORE_SECRET KEY_SECRET=$KEY_SECRET
    BT=\$(ls -d \$ANDROID_HOME/build-tools/* | sort -V | tail -n 1)
    fail() { echo \"FAIL: \$*\"; exit 1; }
    ok() { echo \"ok: \$*\"; }

    # one editor build: project, format, output, log (the environment the caller set)
    build() {
        dbus-run-session -- env JASPER_PLAYERS_DIR=/src/build/players build/linux/editor-install/bin/jasperengine-editor build \
            --project \$OUT/\$1 --platform android --method prebuilt --android-format \$2 \$DEV_FLAG --out \$OUT/\$3 > \$OUT/logs/\$3.log 2>&1
    }
    must_build() { build \"\$@\" || { tail -n 30 \$OUT/logs/\$3.log; fail \"the \$2 build of \$1\"; }; grep -q '^method: prebuilt' \$OUT/logs/\$3.log || fail \"\$3 was not prebuilt\"; }
    # the build must fail, and say this
    must_refuse() {
        local text=\"\$1\"; shift
        if build \"\$@\"; then fail \"\$3 was built\"; fi
        grep -qF -- \"\$text\" \$OUT/logs/\$3.log || { tail -n 20 \$OUT/logs/\$3.log; fail \"\$3 does not say: \$text\"; }
        ok \"\$3 refused: \$(grep -F -- \"\$text\" \$OUT/logs/\$3.log | head -n 1)\"
    }

    # ---- 1. bundletool: the real download, then the cache
    JAR=\$HOME/.cache/jasperengine/tools/bundletool-all-1.17.2.jar
    rm -f \"\$JAR\" \"\$JAR.part\"
    must_build debug aab debug-aab
    [[ -f \"\$JAR\" ]] || fail 'the bundle build did not keep bundletool in the cache'
    echo \"2d4ad908faea64047c1cc9cb747e6aa667c6ab192e09607bd16b67246a8cd6ae  \$JAR\" | sha256sum -c - || fail 'the cached bundletool has another hash'
    STAMP=\$(stat -c %Y \"\$JAR\")
    ok \"bundletool downloaded from the real URL (\$(stat -c %s \"\$JAR\") bytes), SHA-256 as pinned\"
    must_build debug aab debug-aab-again
    [[ \$(stat -c %Y \"\$JAR\") == \"\$STAMP\" ]] || fail 'the second bundle build fetched bundletool again'
    ok 'the second bundle build used the cached bundletool'
    cp \"\$JAR\" \$OUT/bundletool.jar

    # ---- 2. signing
    must_build debug apk debug-apk
    grep -q W-ANDROID-DEBUG-KEY \$OUT/logs/debug-apk.log && [[ -z \"\$DEV_FLAG\" ]] || [[ -n \"\$DEV_FLAG\" ]] || fail 'a release build signed with the debug key does not warn'
    \$BT/apksigner verify --print-certs \$OUT/debug-apk/UnifiedLighting.apk | grep -q 'CN=Android Debug' || fail 'the default APK is not signed with the debug key'
    jarsigner -verify -certs -verbose \$OUT/debug-aab/UnifiedLighting.aab > \$OUT/logs/debug-aab-verify.txt 2>&1 || fail 'the bundle does not verify'
    grep -q 'CN=Android Debug' \$OUT/logs/debug-aab-verify.txt || fail 'the default bundle is not signed with the debug key'
    ok 'the debug key signs by default (APK and bundle)'

    keytool -genkeypair -keystore \$OUT/release.jks -storetype JKS -storepass \"\$STORE_SECRET\" -keypass \"\$KEY_SECRET\" -alias game \
        -keyalg RSA -keysize 2048 -validity 1000 -dname 'CN=S47 Release,O=JasperEngine,C=US' 2> /dev/null
    keytool -genkeypair -keystore \$OUT/release-ec.p12 -storetype PKCS12 -storepass \"\$STORE_SECRET\" -alias ec \
        -keyalg EC -groupname secp256r1 -validity 1000 -dname 'CN=S47 EC,O=JasperEngine,C=US' 2> /dev/null

    export JASPER_ANDROID_KS_PASS=\"\$STORE_SECRET\" JASPER_ANDROID_KEY_PASS=\"\$KEY_SECRET\"
    must_build release apk release-apk
    \$BT/apksigner verify --print-certs \$OUT/release-apk/UnifiedLighting.apk | grep -q 'CN=S47 Release' || fail 'the APK is not signed with the release key'
    must_build release aab release-aab
    jarsigner -verify -certs -verbose \$OUT/release-aab/UnifiedLighting.aab > \$OUT/logs/release-aab-verify.txt 2>&1 || fail 'the release bundle does not verify'
    grep -q 'CN=S47 Release' \$OUT/logs/release-aab-verify.txt || fail 'the bundle is not signed with the release key'
    ok 'a release keystore signs the APK and the bundle'

    # (PKCS12: one password for the store and the key)
    export JASPER_ANDROID_KEY_PASS=\"\$STORE_SECRET\"
    must_build release-ec aab release-ec-aab
    must_build release-ec apk release-ec-apk
    jarsigner -verify -certs -verbose \$OUT/release-ec-aab/UnifiedLighting.aab > \$OUT/logs/release-ec-aab-verify.txt 2>&1 || fail 'the EC bundle does not verify'
    grep -q 'CN=S47 EC' \$OUT/logs/release-ec-aab-verify.txt || fail 'the bundle is not signed with the EC key'
    \$BT/apksigner verify --print-certs \$OUT/release-ec-apk/UnifiedLighting.apk | grep -q 'CN=S47 EC' || fail 'the APK is not signed with the EC key'
    ok 'an EC key signs the APK and the bundle'

    export JASPER_ANDROID_KS_PASS=wrong-\$STORE_SECRET JASPER_ANDROID_KEY_PASS=\"\$KEY_SECRET\"
    must_refuse 'the password of the keystore' release apk refused-store-apk
    must_refuse 'the password of the keystore' release aab refused-store-aab
    export JASPER_ANDROID_KS_PASS=\"\$STORE_SECRET\" JASPER_ANDROID_KEY_PASS=wrong-\$KEY_SECRET
    must_refuse 'the password of the key game' release apk refused-key-apk
    must_refuse 'the password of the key game' release aab refused-key-aab
    export JASPER_ANDROID_KS_PASS=\"\$STORE_SECRET\" JASPER_ANDROID_KEY_PASS=\"\$KEY_SECRET\"
    must_refuse 'has no key named nosuchkey' wrong-alias apk refused-alias
    unset JASPER_ANDROID_KS_PASS JASPER_ANDROID_KEY_PASS
    must_refuse 'needs its password' release apk refused-no-password

    # no password in a log, a package or anything the builds left (the project copies list only paths)
    if grep -rlaF -e \"\$STORE_SECRET\" -e \"\$KEY_SECRET\" \$OUT --exclude=release.jks --exclude=release-ec.p12; then fail 'a password was written out'; fi
    if find \$OUT -name '.ks-pass' -o -name '.key-pass' | grep .; then fail 'a password file was left behind'; fi
    ok 'no password in any log, package or output'

    # ---- 3. what publish checks
    # (the debug project's output folders hold what was just built; prepare validates each)
    cat > \$OUT/debug/publishing.json <<JSON
{\"schemaVersion\": 1, \"releasesDir\": \"../releases\", \"targets\": {
  \"apk\": {\"platform\": \"android\", \"arch\": \"universal\", \"flavour\": \"$FLAVOUR\", \"buildDir\": \"../debug-apk\"},
  \"aab\": {\"platform\": \"android\", \"arch\": \"universal\", \"flavour\": \"$FLAVOUR\", \"buildDir\": \"../debug-aab\"}}}
JSON
    dbus-run-session -- build/linux/editor-install/bin/jasperengine-editor publish prepare --project \$OUT/debug --release s47 > \$OUT/logs/publish-prepare.log 2>&1 \
        || { tail -n 30 \$OUT/logs/publish-prepare.log; fail 'publish prepare refused the APK or the bundle'; }
    ok 'publish prepare validates the APK and the bundle'

    # ---- 3b. what ships (listings in files: grep -q on a pipe can end unzip early, a failure
    # under pipefail)
    APK=\$OUT/debug-apk/UnifiedLighting.apk
    AAB=\$OUT/debug-aab/UnifiedLighting.aab
    unzip -Z1 \$APK > \$OUT/logs/apk-entries.txt
    unzip -Z1 \$AAB > \$OUT/logs/aab-entries.txt
    grep -qx 'assets/game/assets/_Onboarding/level.json' \$OUT/logs/apk-entries.txt || fail 'the APK lost the _Onboarding folder'
    grep -q '\.gitkeep' \$OUT/logs/apk-entries.txt && fail 'the APK holds a hidden file'
    grep -q 'W-ANDROID-ASSET-IGNORED.*_Onboarding/.gitkeep' \$OUT/logs/debug-apk.log || fail 'the hidden file is left out without a word'
    ok 'a folder starting with _ ships; a hidden file is left out, named'
    [[ \$(\$BT/aapt2 dump packagename \$APK | tr -d '\r') == com.jasperengine.packaging.dbg ]] || fail 'the debug key package has no Debug Package Suffix'
    ok 'the debug-key package is com.jasperengine.packaging.dbg (Debug Package Suffix)'
    grep -qx 'game_content/assets/game/assets/_Onboarding/level.json' \$OUT/logs/aab-entries.txt || fail 'the bundle content is not in game_content'
    grep -q '^base/assets/game/' \$OUT/logs/aab-entries.txt && fail 'the bundle base module still holds content'
    java -jar \$OUT/bundletool.jar dump manifest --bundle=\$AAB --module=game_content > \$OUT/logs/game_content-manifest.xml
    grep -q 'dist:install-time' \$OUT/logs/game_content-manifest.xml || { cat \$OUT/logs/game_content-manifest.xml; fail 'game_content is not install-time'; }
    java -jar \$OUT/bundletool.jar build-apks --bundle=\$AAB --output=\$OUT/universal.apks --mode=universal --overwrite > \$OUT/logs/universal.log 2>&1 \
        || { cat \$OUT/logs/universal.log; fail 'bundletool build-apks --mode universal'; }
    rm -rf \$OUT/universal && mkdir -p \$OUT/universal && unzip -q -o \$OUT/universal.apks -d \$OUT/universal
    unzip -Z1 \$OUT/universal/universal.apk > \$OUT/logs/universal-entries.txt
    grep '^assets/game/.*[^/]\$' \$OUT/logs/apk-entries.txt | sort > \$OUT/logs/apk-content.txt
    grep '^assets/game/.*[^/]\$' \$OUT/logs/universal-entries.txt | sort > \$OUT/logs/universal-content.txt
    diff \$OUT/logs/apk-content.txt \$OUT/logs/universal-content.txt > \$OUT/logs/universal-diff.txt \
        || { head -20 \$OUT/logs/universal-diff.txt; fail 'the universal APK of the bundle lacks content the APK has'; }
    ok \"the bundle's content is the install-time pack game_content; its universal APK holds all \$(wc -l < \$OUT/logs/apk-content.txt) files\"
    export JASPER_TEST_ANDROID_DROP_ENTRY=assets/game/assets/_Onboarding/level.json
    must_refuse 'lacks 1 file(s) of the game' debug apk dropped-apk
    must_refuse 'game_content/assets/game/assets/_Onboarding/level.json' debug aab dropped-aab
    unset JASPER_TEST_ANDROID_DROP_ENTRY

    # ---- 3c. content bundles (docs/specs/content-bundles.md AC12): a build whose minigame bundle is
    # download-only carries bundles/index.json and base's manifest in assets/game, and neither the
    # minigame's manifest nor the files only it holds; the minigame exported for Android is what the
    # emulator mounts (4)
    dbus-run-session -- build/linux/editor-install/bin/jasperengine-editor bundle create-key --project \$OUT/bundles \
        --secret \$OUT/bundles-key/game.jbkey > \$OUT/logs/bundles-key.log 2>&1 || { tail -n 20 \$OUT/logs/bundles-key.log; fail 'bundle create-key'; }
    export JASPER_BUNDLE_SIGNING_KEY=\$OUT/bundles-key/game.jbkey
    must_build bundles apk bundles-apk
    unzip -Z1 \$OUT/bundles-apk/*.apk > \$OUT/logs/bundles-apk-entries.txt
    for entry in assets/game/bundles/index.json assets/game/bundles/base.json assets/game/assets/data/bundle-url.txt assets/game/lua/Menu.lua; do
        grep -qx \"\$entry\" \$OUT/logs/bundles-apk-entries.txt || fail \"the bundles APK has no \$entry\"
    done
    if grep -E 'bundles/minigame\.json|data/mini\.txt\$|/Mini\.lua\$' \$OUT/logs/bundles-apk-entries.txt; then
        fail 'the bundles APK holds what only the download-only minigame holds'
    fi
    ok 'a build with a download-only bundle: bundles/index.json and base.json in assets/game, nothing only the minigame holds'
    # (R32) Auto Backup leaves files/bundles/ out: the manifest names the player's rules
    \$BT/aapt2 dump xmltree --file AndroidManifest.xml \$OUT/bundles-apk/*.apk > \$OUT/logs/bundles-manifest.txt
    for rules in fullBackupContent dataExtractionRules; do
        grep -q \"android:\$rules\" \$OUT/logs/bundles-manifest.txt || fail \"the bundles APK's manifest has no \$rules\"
    done
    ok 'the manifest names the backup rules that leave files/bundles/ out'
    dbus-run-session -- env JASPER_PLAYERS_DIR=/src/build/players build/linux/editor-install/bin/jasperengine-editor build --project \$OUT/bundles \
        --platform android --bundle minigame --stamp 2000 --out \$OUT/bundles-export > \$OUT/logs/bundles-export.log 2>&1 \
        || { tail -n 30 \$OUT/logs/bundles-export.log; fail 'the Android export of the minigame bundle'; }
    ls \$OUT/bundles-export/minigame-android*.jbundle > /dev/null || fail 'the minigame export wrote no minigame-android .jbundle'
    ok \"the minigame bundle exported for Android: \$(cd \$OUT/bundles-export && ls minigame-android*.jbundle)\"
    unset JASPER_BUNDLE_SIGNING_KEY
"
echo "ok: the packaging, signing and bundletool checks passed"

[[ "${ANDROID_PACKAGING_NO_EMULATOR:-0}" == 1 ]] && { echo "PASS (no emulator: ANDROID_PACKAGING_NO_EMULATOR=1)"; exit 0; }

# ---- 4. on the emulator: the same picture from the APK and from the bundle
GOLDEN=tools/fixtures/unified-lighting/golden/android
FORBID=(--forbid "Failed to load cooked texture")
tools/android-emulator-test.sh "$OUT/debug-apk/UnifiedLighting.apk" --out "$OUT/emulator-apk" --timeout 600 --relaunch --golden "$GOLDEN" "${FORBID[@]}"
tools/android-emulator-test.sh "$OUT/debug-aab/UnifiedLighting.aab" --bundletool "$OUT/bundletool.jar" --out "$OUT/emulator-aab" --timeout 600 --golden "$GOLDEN" "${FORBID[@]}"
# (a run that lost its expectations would pass on whatever the screen held after some seconds)
for run in emulator-apk emulator-aab; do
    grep -q "^found .*Engine presented:" "$OUT/$run/result.txt" || { echo "FAIL: $run never saw 'Engine presented:'" >&2; exit 1; }
done
# content bundles (AC12): the minigame in the app's files/bundles/ before the start (as a download leaves
# it; run-as: the development flavour) is verified and mounted from the internal data path, and its scene plays
if [[ "$FLAVOUR" == development ]]; then
    tools/android-emulator-test.sh "$(ls "$OUT"/bundles-apk/*.apk | head -n 1)" --out "$OUT/emulator-bundles" --timeout 600 --ordered \
        --push-data "$(ls "$OUT"/bundles-export/minigame-android*.jbundle | head -n 1)" bundles/minigame.jbundle \
        --expect "Bundles: 1 embedded, 1 files in" --expect "[bundles] the minigame was there at start" --expect "[bundles] mini scene: mini-only"
fi

# ---- the source export, when asked for: the same picture from what Gradle builds
if [[ "${ANDROID_PACKAGING_SOURCE:-0}" == 1 ]]; then
    tools/build.sh exec android bash -euo pipefail -c "
        BT=\$(ls -d \$ANDROID_HOME/build-tools/* | sort -V | tail -n 1)
        dbus-run-session -- build/linux/editor-install/bin/jasperengine-editor export --project $OUT/debug --out $OUT/source --platform android \
            > $OUT/logs/source-export.log 2>&1 || { tail -n 30 $OUT/logs/source-export.log; echo 'FAIL: the source export'; exit 1; }
        cd $OUT/source/workspaces/androidstudio
        # the APK, then the bundle in a run of its own (its content then goes to the asset pack)
        JASPERENGINE_ANDROID_ABIS=x86_64 CMAKE_CXX_COMPILER_LAUNCHER=ccache ./gradlew --no-daemon assembleDebug \
            > /src/$OUT/logs/source-gradle.log 2>&1 || { tail -n 40 /src/$OUT/logs/source-gradle.log; echo 'FAIL: Gradle on the source export'; exit 1; }
        JASPERENGINE_ANDROID_ABIS=x86_64 CMAKE_CXX_COMPILER_LAUNCHER=ccache ./gradlew --no-daemon bundleDebug \
            > /src/$OUT/logs/source-gradle-bundle.log 2>&1 || { tail -n 40 /src/$OUT/logs/source-gradle-bundle.log; echo 'FAIL: Gradle bundleDebug on the source export'; exit 1; }
        \$BT/apksigner verify --print-certs app/build/outputs/apk/debug/app-debug.apk | grep -q 'CN=Android Debug' || { echo 'FAIL: the APK of the source export is not signed'; exit 1; }
        jarsigner -verify app/build/outputs/bundle/debug/app-debug.aab | grep -q 'jar verified' || { echo 'FAIL: the bundle of the source export is not signed'; exit 1; }
        unzip -Z1 app/build/outputs/apk/debug/app-debug.apk > /src/$OUT/logs/source-apk-entries.txt
        unzip -Z1 app/build/outputs/bundle/debug/app-debug.aab > /src/$OUT/logs/source-aab-entries.txt
        grep -qx 'assets/_Onboarding/level.json' /src/$OUT/logs/source-apk-entries.txt || { echo 'FAIL: the source APK lost the _Onboarding folder'; exit 1; }
        [[ \$(\$BT/aapt2 dump packagename app/build/outputs/apk/debug/app-debug.apk | tr -d '\r') == com.jasperengine.packaging.dbg ]] \
            || { echo 'FAIL: the source debug APK has no Debug Package Suffix'; exit 1; }
        grep -qx 'game_content/assets/_Onboarding/level.json' /src/$OUT/logs/source-aab-entries.txt \
            || { echo 'FAIL: the source bundle content is not in the asset pack game_content'; exit 1; }
        if grep -q '^base/assets/_Onboarding/' /src/$OUT/logs/source-aab-entries.txt; then echo 'FAIL: the source bundle base holds content'; exit 1; fi
        # the debug type native code is optimised (RelWithDebInfo: -O2), not AGP's Debug -O0
        COMMANDS=\$(find app/.cxx -name compile_commands.json | head -n 1)
        grep -q -- '-O2' \"\$COMMANDS\" && ! grep -q -- ' -O0 ' \"\$COMMANDS\" || { echo \"FAIL: the debug native code is not -O2 (\$COMMANDS)\"; exit 1; }
    "
    echo "ok: the source export builds with Gradle: a signed APK and bundle (content in game_content), -O2 debug native code, the suffix"
    SOURCE="$OUT/source/workspaces/androidstudio/app/build/outputs"
    # (both, whatever the first says: each is its own evidence)
    source_status=0
    tools/android-emulator-test.sh "$SOURCE/apk/debug/app-debug.apk" --out "$OUT/emulator-source-apk" --timeout 600 --golden "$GOLDEN" "${FORBID[@]}" || source_status=1
    tools/android-emulator-test.sh "$SOURCE/bundle/debug/app-debug.aab" --bundletool "$OUT/bundletool.jar" --out "$OUT/emulator-source-aab" --timeout 600 --golden "$GOLDEN" "${FORBID[@]}" || source_status=1
    for run in emulator-source-apk emulator-source-aab; do
        grep -q "^found .*Engine presented:" "$OUT/$run/result.txt" || { echo "FAIL: $run never saw 'Engine presented:'" >&2; exit 1; }
    done
    (( source_status == 0 )) || { echo "FAIL: the source export's runs on the emulator (result.txt in each)" >&2; exit 1; }
fi
echo "PASS: Android packaging (APK and bundle: built, signed, installed, run, compared)"
