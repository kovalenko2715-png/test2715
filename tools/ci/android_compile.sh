#!/usr/bin/env bash
# S103 AC1, AC2 (docs/specs/S103-android-compile-in-editor.md): an Android game with C++ scripts built in the editor
# by the fast route, without Gradle, with the tools the editor installs from tools/toolchains/android.json into an
# empty home. In the no-compiler image, as tools/ci/android_ac7.sh is for the prebuilt player:
#   - `gradle` and `gradlew` on PATH are stand-ins that log and fail, and Gradle's home under the toolchains
#     (where its wrapper unpacks the distribution on a first run) must stay empty: Gradle never runs;
#   - tools/fixtures/prefab-runtime (arm64-v8a and x86_64) is built with `--platform android --method compile` in
#     each package format (the App Bundle, one APK per ABI, the universal APK), once with S102's Android archive
#     (`--engine-library prebuilt`, whose Ninja logs show only the game's units: tools/ci/enginelib_link.py
#     --units-of) and once with `--engine-library local`; each says `android_route: repack`;
#   - apksigner verify, zipalign -c -P 16 4 and bundletool validate pass; unzip -l shows the selected ABIs; the
#     game's library is 16 KB aligned (every PT_LOAD p_align >= 16384) on the 64-bit ABIs.
#
#   tools/build.sh exec runtime tools/ci/android_compile.sh <engine library archive dir> [<players dir>]
#
# The editor: build/linux/editor-install; the Android player runtimes whose template the fast route packages
# (S103 R6): <players dir> (default build/players, as tools/ci/release-players.sh installs them), JASPER_PLAYERS_DIR.
# Results in build/android-compile/. Exit 1 on a failure, 2 on usage.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
[[ $# -ge 1 && $# -le 2 ]] || { sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
ARCHIVES="$1" PLAYERS="${2:-build/players}"
EDITOR="$ROOT/build/linux/editor-install/bin/jasperengine-editor"
OUT="$ROOT/build/android-compile"
fail() { echo "FAIL: $*" >&2; exit 1; }
[[ -x "$EDITOR" ]] || fail "no editor at $EDITOR"
compgen -G "$PLAYERS/android-universal-gles3-release*" > /dev/null || fail "no Android player runtime in $PLAYERS (tools/ci/release-players.sh)"
export JASPER_PLAYERS_DIR="$(cd "$PLAYERS" && pwd)"
rm -rf "$OUT" && mkdir -p "$OUT/stubs" "$OUT/home"
export HOME="$OUT/home" XDG_DATA_HOME="$OUT/home/data" XDG_CACHE_HOME="$OUT/home/cache" JASPER_TOOLCHAINS_DIR="$OUT/toolchains"
unset ANDROID_HOME ANDROID_SDK_ROOT ANDROID_NDK_HOME ANDROID_NDK_ROOT JAVA_HOME GRADLE_USER_HOME
stub() {
    printf '#!/bin/sh\necho "S103 AC1: %s was run: $*" >> "%s/stubs/ran.log"\nexit 99\n' "$(basename "$1")" "$OUT" > "$1"
    chmod +x "$1"
}
for tool in gradle gradlew; do stub "$OUT/stubs/$tool"; done
export PATH="$OUT/stubs:$PATH"

# the fast route's tools, from android.json, into the empty toolchains folder (no Gradle: the "android" group; CI
# answers the SDK licences' prompt, as its Android image does)
printf 'y\n%.0s' {1..20} | "$EDITOR" toolchains install android > "$OUT/install.log" 2>&1 || { tail -n 40 "$OUT/install.log"; fail "toolchains install android"; }
TOOLS="$JASPER_TOOLCHAINS_DIR/android"
[[ -d "$TOOLS/sdk" ]] || fail "toolchains install android left no $TOOLS/sdk"
BT="$(find "$TOOLS/sdk/build-tools" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -n 1)"
JAVA="$(find "$TOOLS" -maxdepth 4 -type f -path '*/jdk-*/bin/java' | head -n 1)"
[[ -x "$BT/apksigner" && -x "$JAVA" ]] || fail "the installed tools have no build-tools' apksigner or no JDK ($BT, $JAVA)"
export JAVA_HOME="${JAVA%/bin/java}"
export PATH="$JAVA_HOME/bin:$PATH"

# (not their -symbols.zip, which hold no enginelib-info.json: the editor skips them too)
archives=()
for zip in "$ARCHIVES"/jasperengine-enginelib-android-*.zip; do [[ "$zip" == *-symbols.zip ]] || archives+=("$zip"); done
python3 tools/ci/enginelib_fetch.py extract "${archives[@]}" --out "$OUT/engine-libs" > /dev/null \
    || fail "the Android archives would not unpack"
cp -R tools/fixtures/prefab-runtime "$OUT/project"
cat >> "$OUT/project/project.yaml" <<'YAML'
android:
  packageName: com.jasperengine.fastroute
  versionCode: 3
  versionName: "3.0"
  architectures:
    armeabi-v7a: false
    arm64-v8a: true
    x86: false
    x86_64: true
YAML

aligned_16k() {  # apk, abi: the game's library's PT_LOAD segments are 16 KB aligned
    python3 - "$1" "$2" <<'PY'
import struct, sys, zipfile
apk, abi = sys.argv[1:]
data = zipfile.ZipFile(apk).read(f"lib/{abi}/libjasperengine-android.so")
phoff, = struct.unpack_from("<Q", data, 0x20)
size, count = struct.unpack_from("<HH", data, 0x36)
aligns = [struct.unpack_from("<Q", data, phoff + i * size + 48)[0] for i in range(count) if struct.unpack_from("<I", data, phoff + i * size)[0] == 1]
if not aligns or min(aligns) < 16384:
    sys.exit(f"FAIL: {apk} lib/{abi}/libjasperengine-android.so PT_LOAD alignments {aligns}, not 16 KB")
print(f"ok: lib/{abi}/libjasperengine-android.so is 16 KB aligned ({len(aligns)} PT_LOAD)")
PY
}
check_apk() {  # apk, the ABIs it must hold
    "$BT/apksigner" verify --verbose "$1" | grep -q 'Verified using v2 scheme (APK Signature Scheme v2): true' || fail "$1 is not v2 signed"
    "$BT/zipalign" -c -P 16 4 "$1" || fail "$1 is not aligned (zipalign -c -P 16 4)"
    abis="$(unzip -l "$1" | sed -n 's|.* lib/\([^/]*\)/.*|\1|p' | sort -u | paste -sd' ')"
    [[ "$abis" == "$2" ]] || fail "$1 holds the ABIs '$abis', not '$2'"
    for abi in $2; do aligned_16k "$1" "$abi" || exit 1; done
    echo "ok: $(basename "$1"): v2 signed, aligned, ABIs $abis"
}

for mode in prebuilt local; do
    for format in aab apk-per-abi apk; do
        dir="$OUT/$mode-$format"
        mkdir -p "$dir"
        status=0
        (cd "$dir" && JASPER_ENGINE_LIBS_DIR="$OUT/engine-libs" dbus-run-session -- "$EDITOR" build --project "$OUT/project" --platform android \
            --method compile --engine-library "$mode" --engine-libs-dir "$OUT/engine-libs" --android-format "$format" --out "$dir/game-out") \
            > "$dir/build.log" 2>&1 || status=$?
        [[ $status == 0 ]] || { tail -n 40 "$dir/build.log"; fail "the $mode $format build exited $status"; }
        grep -q '^method: compile' "$dir/build.log" || fail "$mode $format: no 'method: compile' line"
        grep -q '^android_route: repack' "$dir/build.log" || fail "$mode $format: not the fast route (android_route: repack, S103 R15)"
        want="engine_library: $([[ $mode == prebuilt ]] && echo 'prebuilt ' || echo 'local (')"
        grep -q "^$want" "$dir/build.log" || fail "$mode $format: no '$want...' line (S102 R12)"
        echo "ok: $mode $format built: $(grep -m1 '^engine_library:' "$dir/build.log")"
    done
    if [[ $mode == prebuilt ]]; then
        python3 tools/ci/enginelib_link.py --platform android --archives "$ARCHIVES" --units-of "$OUT/home/cache" --out "$OUT/units" \
            || fail "the prebuilt Android build compiled more than the game's units (S103 AC2)"
    fi
    check_apk "$(ls "$OUT/$mode-apk/game-out"/*.apk | head -n 1)" 'arm64-v8a x86_64'
    per_abi=("$OUT/$mode-apk-per-abi/game-out"/*.apk)
    [[ ${#per_abi[@]} == 2 ]] || fail "$mode: not one APK per selected ABI (${#per_abi[@]})"
    for apk in "${per_abi[@]}"; do
        case "$apk" in *arm64-v8a*) check_apk "$apk" arm64-v8a ;; *x86_64*) check_apk "$apk" x86_64 ;; *) fail "$apk names no ABI" ;; esac
    done
    aab="$(ls "$OUT/$mode-aab/game-out"/*.aab | head -n 1)"
    # (the toolchains, the editor install, or the editor's cache of the tools it fetched for the AAB)
    BUNDLETOOL="$(find "$TOOLS" "$ROOT/build/linux/editor-install" "$XDG_CACHE_HOME/jasperengine/tools" -name 'bundletool*.jar' 2>/dev/null \
        | head -n 1 || true)"
    [[ -n "$BUNDLETOOL" ]] || fail "no bundletool jar in the toolchains, the editor install or $XDG_CACHE_HOME/jasperengine/tools"
    java -jar "$BUNDLETOOL" validate --bundle="$aab" > "$OUT/$mode-aab/validate.txt" || { cat "$OUT/$mode-aab/validate.txt"; fail "bundletool validate $aab"; }
    abis="$(unzip -l "$aab" | sed -n 's|.* base/lib/\([^/]*\)/.*|\1|p' | sort -u | paste -sd' ')"
    [[ "$abis" == 'arm64-v8a x86_64' ]] || fail "$aab holds the ABIs '$abis'"
    echo "ok: $mode: $(basename "$aab") validates, ABIs $abis"
done
if [[ -s "$OUT/stubs/ran.log" ]]; then
    cat "$OUT/stubs/ran.log"
    fail "Gradle ran in the fast route"
fi
if [[ -n "$(find "$TOOLS/gradle-home" -mindepth 1 -print -quit 2>/dev/null)" ]]; then
    find "$TOOLS/gradle-home" -maxdepth 3
    fail "Gradle's home is not empty: Gradle ran in the fast route"
fi
echo "PASS: S103 AC1, AC2 (no Gradle; prebuilt and local)"
