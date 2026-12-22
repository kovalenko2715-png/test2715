#!/usr/bin/env bash
# S103 AC4 and AC7 (docs/specs/S103-android-compile-in-editor.md): the template route with nothing preinstalled,
# then its parity with a full Gradle build. Run on the host with the release editor at build/linux/editor-install;
# the builds run in the no-compiler image (no JDK, Gradle, Android Studio or SDK: `! command -v java gradle
# sdkmanager`), the emulator check beside it (tools/android-emulator-test.sh, which needs /dev/kvm).
#
#   tools/ci/android_template.sh <engine library archive dir> [<fixture>]
#
# The Android player runtimes (their template, S103 R6, R11): PLAYERS_DIR (default build/players, as
# tools/ci/release-players.sh installs them), passed as JASPER_PLAYERS_DIR.
# The fixture (default tools/fixtures/android-sdk-plugins, S103 AC4's): a Kotlin and a Java plugin class, a local .aar
# with a resource and a jni/arm64-v8a library, one Maven dependency (android.gradleDependencies), a manifest with a
# tools:replace rule, a google-services.json with the google-services plugin, and expect-android.txt: the logcat
# lines its plugins write when the game calls them through the native bridge (tools/android-emulator-test.sh
# --expect-file); its android.keystore names parity.keystore, alias parity, which this script makes.
# AC4: the editor installs R1's tools into an empty home; the first build runs Gradle once (android_route: template,
# android_template: built) and the repack makes an AAB and an APK; on the emulator the plugins log their results; a
# Lua and a C++ edit, then a new version code, label and icon rebuild without Gradle (its launchers are stand-ins
# that fail) from the cached template; a new application id, minSdk and Maven version each build a template again;
# with the network gone (every proxy a closed port) a rebuild of the same fingerprint succeeds from Gradle's cache;
# an unresolvable dependency fails naming its coordinates.
# AC7: in release and Development, the template route's APK and AAB against a full Gradle build of the same project
# (`build --android-full-gradle`, R8's project with the real libraries, content and per-build values), signed with
# one key: tools/ci/android_parity.py, plus a sentinel case that keeps parity: the plugin manifest declares the game's
# activity with android:screenOrientation="portrait" (the fixture's player.defaultOrientation, so the merge has no
# conflict), which moves the orientation setting into the project's template (R10): the build says so and builds the
# template again, and the next build reuses it. Results in build/android-template/. Exit 1 on a failure.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
[[ $# -ge 1 && $# -le 2 ]] || { sed -n '2,30p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
ARCHIVES="$1" FIXTURE="${2:-tools/fixtures/android-sdk-plugins}" PLAYERS="${PLAYERS_DIR:-build/players}"
EDITOR=build/linux/editor-install/bin/jasperengine-editor
OUT=build/android-template
fail() { echo "FAIL: $*" >&2; exit 1; }
[[ -x "$EDITOR" ]] || fail "no editor at $EDITOR"
compgen -G "$PLAYERS/android-universal-gles3-release*" > /dev/null || fail "no Android player runtime in $PLAYERS (tools/ci/release-players.sh)"
[[ -f "$FIXTURE/project.yaml" && -f "$FIXTURE/expect-android.txt" ]] || fail "no S103 AC4 fixture at $FIXTURE (project.yaml, expect-android.txt)"
rm -rf "$OUT" && mkdir -p "$OUT/stubs"
cp -R "$FIXTURE" "$OUT/project"

# in the no-compiler image, with the run's own user data
in_image() { tools/build.sh exec runtime bash -euo pipefail -c "
    export HOME=/src/$OUT/home XDG_DATA_HOME=/src/$OUT/home/data XDG_CACHE_HOME=/src/$OUT/home/cache JASPER_ENGINE_LIBS_DIR=/src/$OUT/engine-libs \
        JASPER_TOOLCHAINS_DIR=/src/$OUT/toolchains JASPER_PLAYERS_DIR=/src/$PLAYERS
    unset ANDROID_HOME ANDROID_SDK_ROOT JAVA_HOME
    $1"; }
in_image 'for c in java gradle sdkmanager; do if command -v "$c"; then echo "FAIL: $c is preinstalled"; exit 1; fi; done' \
    || fail "the image has a JDK, Gradle or the SDK: AC4 proves nothing there"
# (not their -symbols.zip, which hold no enginelib-info.json: the editor skips them too)
archives=()
for zip in "$ARCHIVES"/jasperengine-enginelib-android-*.zip; do [[ "$zip" == *-symbols.zip ]] || archives+=("$zip"); done
python3 tools/ci/enginelib_fetch.py extract "${archives[@]}" --out "$OUT/engine-libs" > /dev/null || fail "the Android archives would not unpack"
# R1's tools with Gradle (the "android-template" group); CI answers the SDK licences' prompt, as its Android image does
in_image "printf 'y\\n%.0s' {1..20} | $EDITOR toolchains install android-template" > "$OUT/install.log" 2>&1 || { tail -n 40 "$OUT/install.log"; fail "toolchains install android-template"; }
TOOLS="$OUT/toolchains/android"
gradles=()
# (the wrapper unpacks Gradle's distribution under its home on the first template build: found then)
find_gradles() { gradles=(); while IFS= read -r g; do gradles+=("$g"); done < <(find "$TOOLS/gradle-home" -path '*/bin/gradle' -type f 2>/dev/null); }
gradle_off() {
    find_gradles
    [[ ${#gradles[@]} -gt 0 ]] || fail "no unpacked Gradle under $TOOLS/gradle-home to stand in for"
    for g in "${gradles[@]}"; do [[ -f "$g.real" ]] || mv "$g" "$g.real"; printf '#!/bin/sh\necho "gradle ran: $*" >> /src/%s/stubs/ran.log\nexit 99\n' "$OUT" > "$g"; chmod +x "$g"; done; }
gradle_on() { for g in "${gradles[@]+"${gradles[@]}"}"; do [[ -f "$g.real" ]] && mv -f "$g.real" "$g"; done; true; }
ran_gradle() { [[ -s "$OUT/stubs/ran.log" ]]; }
BT="$(find "$TOOLS/sdk/build-tools" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -n 1)"
KEYTOOL="$(find "$TOOLS" -maxdepth 4 -type f -path '*/jdk-*/bin/keytool' | head -n 1)"
[[ -n "$BT" && -n "$KEYTOOL" ]] || fail "the installed tools have no build-tools or no keytool"
# one key for both builds of AC7 (the installed JDK's keytool), where the fixture's android.keystore names it
grep -q 'parity.keystore' "$OUT/project/project.yaml" || fail "the fixture's android.keystore does not name parity.keystore (alias parity)"
in_image "/src/$KEYTOOL -genkeypair -keystore /src/$OUT/project/parity.keystore -alias parity -storepass parity1 -keypass parity1 \
    -keyalg RSA -keysize 2048 -validity 3650 -dname CN=parity" > "$OUT/keytool.log" 2>&1 || { cat "$OUT/keytool.log"; fail "keytool"; }
export JASPER_ANDROID_KS_PASS=parity1 JASPER_ANDROID_KEY_PASS=parity1

n=0
build() {  # name, expected template state (built|cached), extra arguments...
    local name="$1" state="$2" status=0
    shift 2
    n=$((n + 1))
    in_image "cd /src/$OUT && JASPER_ANDROID_KS_PASS=parity1 JASPER_ANDROID_KEY_PASS=parity1 dbus-run-session -- /src/$EDITOR build \
        --project project --platform android --method compile --out $name $*" > "$OUT/$name.log" 2>&1 || status=$?
    [[ $status == 0 ]] || { tail -n 40 "$OUT/$name.log"; fail "$name: the build exited $status"; }
    grep -q '^android_route: template' "$OUT/$name.log" || fail "$name: not the template route (android_route: template)"
    grep -q "^android_template: $state" "$OUT/$name.log" || fail "$name: android_template is not $state: $(grep -m1 '^android_template:' "$OUT/$name.log")"
    echo "ok: $name: $(grep -m1 '^android_template:' "$OUT/$name.log")"
}
yaml_set() {  # sed expression on the copy's project.yaml
    sed -i "$1" "$OUT/project/project.yaml"
}

# ---- AC4
gradle_on
build first built --android-format aab
build first-apk cached --android-format apk
grep -q "^android_template: built" "$OUT/first.log" && echo "ok: Gradle built the template once; the APK came from the cache"
if [[ -e /dev/kvm ]]; then
    apk="$(ls "$OUT"/first-apk/*.apk | head -n 1)"
    # (JASPER_DOCKER_IMAGE is the no-compiler image the builds run in, which CI's image action sets: the emulator
    # check builds its own emulator image instead)
    env -u JASPER_DOCKER_IMAGE tools/android-emulator-test.sh "$apk" --expect-file "$FIXTURE/expect-android.txt" --forbid E/JasperEngine --out "$OUT/emulator" \
        || fail "the plugins did not log their results on the emulator"
    echo "ok: the Kotlin and Java plugins answered through the native bridge on the emulator"
else
    fail "no /dev/kvm on this runner: AC4's emulator check cannot run"
fi
gradle_off
lua="$(find "$OUT/project" -name '*.lua' -not -path '*/.jasperengine/*' | head -n 1)"
cpp="$(find "$OUT/project" -name '*.cpp' -not -path '*/.jasperengine/*' | head -n 1)"
[[ -n "$lua" && -n "$cpp" ]] || fail "the fixture has no Lua script or no C++ source to edit"
echo "-- edited by AC4" >> "$lua"
echo "// edited by AC4" >> "$cpp"
build lua-cpp-edit cached --android-format apk
yaml_set 's/^\(  *versionCode:\).*/\1 42/'
build version-code cached --android-format apk
yaml_set 's/^\(name:\).*/\1 AC4 Relabelled/'
build label cached --android-format apk
icon="$(find "$OUT/project" -name '*.png' -path '*icon*' | head -n 1)"
[[ -n "$icon" ]] && printf '\0' >> "$icon"
build icon cached --android-format apk
ran_gradle && { cat "$OUT/stubs/ran.log"; fail "Gradle ran for an edit the template does not hold (R7)"; }
echo "ok: a Lua and a C++ edit, the version code, the label and the icon built without Gradle"
gradle_on
yaml_set 's/^\(  *packageName:\).*/\1 com.jasperengine.acfour.other/'
build application-id built --android-format apk
yaml_set 's/^\(  *minSdk:\).*/\1 29/'
build min-sdk built --android-format apk
dep="$(sed -n 's/^ *- *"\{0,1\}\([A-Za-z0-9_.-]*:[A-Za-z0-9_.-]*\):\([A-Za-z0-9_.-]*\)"\{0,1\}$/\1:\2/p' "$OUT/project/project.yaml" | head -n 1)"
[[ -n "$dep" ]] || fail "the fixture's project.yaml lists no Maven dependency (android.gradleDependencies)"
coords="${dep%:*}" version="${dep##*:}"
echo "ok: application id and minSdk built a template each (the dependency: $coords $version)"
# offline: the same fingerprint from Gradle's cache, every connection refused
in_image "cd /src/$OUT && GRADLE_OPTS='-Dhttp.proxyHost=127.0.0.1 -Dhttp.proxyPort=9 -Dhttps.proxyHost=127.0.0.1 -Dhttps.proxyPort=9' \
    https_proxy=http://127.0.0.1:9 http_proxy=http://127.0.0.1:9 JASPER_ANDROID_KS_PASS=parity1 JASPER_ANDROID_KEY_PASS=parity1 \
    dbus-run-session -- /src/$EDITOR build --project project --platform android --method compile --rebuild-android-template --out offline" \
    > "$OUT/offline.log" 2>&1 || { tail -n 40 "$OUT/offline.log"; fail "an offline rebuild of a cached fingerprint failed"; }
grep -q '^android_template: built' "$OUT/offline.log" || fail "the offline rebuild did not build the template"
echo "ok: offline, the template of the same fingerprint rebuilt from Gradle's cache"
# another released version of the dependency, which Gradle resolves (the fixture's gson: 2.10.1)
other=2.10.1
[[ "$other" != "$version" ]] || fail "the fixture's dependency is already at $other: choose another released version here"
yaml_set "s|$coords:$version|$coords:$other|"
build maven-version built --android-format apk
yaml_set "s|$coords:$other|$coords:999.999.999-missing|"
status=0
in_image "cd /src/$OUT && JASPER_ANDROID_KS_PASS=parity1 JASPER_ANDROID_KEY_PASS=parity1 dbus-run-session -- /src/$EDITOR build \
    --project project --platform android --method compile --out missing" > "$OUT/missing.log" 2>&1 || status=$?
[[ $status != 0 ]] || fail "an unresolvable dependency built"
grep -q "$coords:999.999.999-missing" "$OUT/missing.log" || { tail -n 30 "$OUT/missing.log"; fail "the failure does not name the coordinates"; }
echo "ok: a Maven version change built a template; an unresolvable one fails naming $coords:999.999.999-missing"
yaml_set "s|$coords:999.999.999-missing|$coords:$version|"
echo "PASS: S103 AC4"

# ---- AC7: the repack against a full Gradle build, release and Development, APK and AAB
parity() {  # label, extra arguments
    local label="$1"
    shift
    for format in apk aab; do
        build "parity-$label-$format" "\\(built\\|cached\\)" --android-format "$format" "$@"
        in_image "cd /src/$OUT && JASPER_ANDROID_KS_PASS=parity1 JASPER_ANDROID_KEY_PASS=parity1 dbus-run-session -- /src/$EDITOR build \
            --project project --platform android --method compile --android-full-gradle --android-format $format --out parity-$label-$format-gradle $*" \
            > "$OUT/parity-$label-$format-gradle.log" 2>&1 || { tail -n 40 "$OUT/parity-$label-$format-gradle.log"; fail "the full Gradle build ($label $format)"; }
        # (the full Gradle build is the template route's project built whole: no template of its own)
        grep -q '^android_route: template' "$OUT/parity-$label-$format-gradle.log" || fail "the full Gradle build ($label $format) is not the template route's"
        if grep -q '^android_template:' "$OUT/parity-$label-$format-gradle.log"; then fail "the full Gradle build ($label $format) used a template"; fi
        a="$(ls "$OUT/parity-$label-$format"/*."$format" | head -n 1)"
        b="$(ls "$OUT/parity-$label-$format-gradle"/*."$format" | head -n 1)"
        # (apksigner and bundletool run on the JDK the editor installed: the image has none; the bundletool is the
        # editor's runnable jar, not the library jar in Gradle's cache)
        in_image "export PATH=/src/${KEYTOOL%/keytool}:\$PATH && python3 tools/ci/android_parity.py $format /src/$a /src/$b --build-tools /src/$BT \
            --bundletool \$(find /src/$TOOLS /src/build/linux/editor-install /src/$OUT/home/cache/jasperengine/tools -path '*/gradle-home' -prune \
                -o -name 'bundletool*.jar' -print 2>/dev/null | head -n 1) \
            --keystore /src/$OUT/project/parity.keystore --ks-pass parity1 --ks-alias parity" | tee "$OUT/parity-$label-$format.txt"
        [[ ${PIPESTATUS[0]} == 0 ]] || fail "AC7: $label $format: the repack is not the Gradle build"
    done
}
parity release
parity development --development
# the sentinel (R10): the plugin manifest declares the game's activity in portrait, the orientation the project already
# has (a different value would be a merge conflict Gradle refuses), so the merge writes the orientation where the repack
# would: the setting moves into this project's template, which is built again, then reused; and parity holds
grep -Eq '^ +defaultOrientation: *"?portrait"?' "$OUT/project/project.yaml" \
    || fail "the fixture's player.defaultOrientation is not portrait (the sentinel case needs the plugin's value)"
sdk_manifest="$(find "$OUT/project/plugins/native/android" -name AndroidManifest.xml | head -n 1)"
[[ -n "$sdk_manifest" ]] || fail "the fixture has no Android plugin manifest for the sentinel case"
if ! grep -q 'android:screenOrientation="portrait"' "$sdk_manifest"; then
    grep -q '<application[^>]*/>' "$sdk_manifest" && sed -i 's|<application\([^>]*\)/>|<application\1></application>|' "$sdk_manifest"
    sed -i 's|</application>|    <activity android:name="com.jaspergameengine.jasperengine.MainActivity" android:screenOrientation="portrait" />\n    </application>|' "$sdk_manifest"
fi
grep -q 'com.jaspergameengine.jasperengine.MainActivity" android:screenOrientation="portrait"' "$sdk_manifest" \
    || fail "could not declare the sentinel activity in $sdk_manifest"
build sentinel built --android-format apk
grep -q "moves the orientation setting into this project's Android template" "$OUT/sentinel.log" \
    || { tail -n 30 "$OUT/sentinel.log"; fail "the sentinel build does not say the orientation moved into the template (R10)"; }
build sentinel-again cached --android-format apk
echo "ok: the plugin's activity orientation moved the setting into the template, which was built again, then reused"
parity sentinel
echo "PASS: S103 AC7"
