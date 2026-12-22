#!/usr/bin/env bash
# Install an APK on a headless Android emulator, launch it, check its logcat and what it shows.
#
#   tools/android-emulator-test.sh <apk or aab> [options]
#
#   An .aab goes through bundletool (--bundletool): build-apks for the connected device, signed
#   with the debug key, then install-apks, as Google Play would serve it.
#   --bundletool JAR    the bundletool jar for an .aab
#   --expect TEXT       a `logcat -v tag` line must contain TEXT, e.g. 'W/JasperEngine: [render] lag'
#                       (priority letter V D I W E F, then the tag: the priority and tag are checked
#                       with the text). Repeatable. {scene} stands for the run's --scene.
#   --expect-file FILE  one --expect per line ('#' comments and blank lines are skipped)
#   --ordered           the expected lines must arrive in the order given
#   --forbid TEXT       fail if a line contains TEXT (repeatable; default: none)
#   --timeout SECONDS   how long to wait for the expected lines after the launch (default 120)
#   --no-ready          do not require the engine's ready line (below)
#   --seconds SECONDS   with --no-ready and no --expect: how long the app runs before the checks
#                       (default 20)
#   --expect-native-crash require our report and the OS tombstone; a deliberate crash passes
#                       (implies --no-ready: the fixture may crash before its ready line)
#   --two-finger-tap    TAP_AFTER seconds (--tap-after, default 10) after the launch, two fingers
#                       touch the screen together and lift (tools/android-two-finger-tap.sh)
#   --tap-after SECONDS when --two-finger-tap taps
#   --relaunch          once the expected lines are in, change the font scale: Android relaunches
#                       the activity in the same process (the manifest does not handle fontScale),
#                       and the engine starts again in it. The run then needs a new view (the
#                       engine's 'Graphics:' line), the process still running and no crash; the
#                       font scale is restored after. The screenshot is the one before it: the
#                       relaunched scene is still loading after the new view.
#   --rotation-check    CppCube only: after any task relaunches, turn to both landscapes and
#                       back to portrait. Each turn needs Android, the engine and the running
#                       game to agree (rotation-check.txt).
#   --task-relaunch MODE  once the engine's ready line is in and TASK_RELAUNCH_AFTER seconds
#                       (--task-relaunch-after, default 14) more (or once a line contains
#                       --task-relaunch-at TEXT), start the activity again while it lives:
#                       clear-task is `am start -W -f 0x10008000` (NEW_TASK | CLEAR_TASK: the old
#                       instance is finished, the new one waits with no native side and recreates
#                       once it is destroyed: one engine run ends, the next starts, a new view);
#                       stack is `am start -W -f 0x18000000 -d jasperengine-test://relaunch`
#                       (NEW_TASK | MULTIPLE_TASK: a second instance in a task of its own while the
#                       first is NOT finishing) and launcher is Home, then the launcher's
#                       `am start -a MAIN -c LAUNCHER -f 0x10200000` (after --plain-start, a second
#                       instance on top of the first in its task): the new one yields (no native side,
#                       finished), the running game goes on (one engine run in all), the stacked
#                       start's intent reaches its plugins and the bare launcher intent does not.
#                       Repeatable: the modes run in turn in one launch. Each also needs one
#                       MainActivity left (dumpsys), the same process, the turns that reported a
#                       rotation on the cold start reporting a rotation on it too (the engine's
#                       lines; values not checked) and, after the last, a screenshot that is not blank
#                       (task-relaunch.png, tools/android-screen-check.py; after clear-task, the cold
#                       start's first scene).
#                       --two-finger-tap and --ime act on the instance that survives (the taps after the
#                       rotation probe, and after the relaunch unless --task-relaunch-at; the keyboard
#                       after the relaunch)
#   --task-relaunch-at TEXT  with --task-relaunch: relaunch once a line contains TEXT (a game state the
#                       running instance must keep, e.g. a focused field)
#   --plain-start       launch with `am start -n` (no MAIN, no category: an installer's or an IDE's
#                       start) instead of the launcher's intent
#   --task-relaunch-after SECONDS  when --task-relaunch starts the activity again
#   --view-loss         once the engine's ready line is in, the app goes to the background (Home),
#                       gets a trim-memory call (COMPLETE: APP_CMD_LOW_MEMORY without a window drops
#                       the EGL context) and comes back from the launcher. The run then needs a new
#                       view (the engine's 'Graphics:' line) and the expected lines, which may come
#                       from either side of the return (the ready line is required before it, not in
#                       the --ordered list)
#   --once TEXT         a line containing TEXT may appear at most once (repeatable), e.g. what a
#                       library logs when it initialises
#   --kill-relaunch-after TEXT  once a logcat line contains TEXT, send the app to the background
#                       (HOME), kill its process (am kill, as Android does to a backgrounded app)
#                       and launch it again; the expected lines are then checked on the new
#                       process only (SaveGame's slot survives: tools/test-projects/savegame)
#   --quit-relaunch MODE  once the engine's ready line is in (or a line contains --quit-at TEXT),
#                       press Back, which the game answers by quitting (Engine.quit: the activity
#                       finishes; tools/test-projects/app-quit), wait for the engine run to end, then
#                       start the game again with the launcher's intent. new-process: the quit
#                       game's process ended and the relaunch runs in a new one, whose screen
#                       matches the first run's (quit-relaunch.png against quit-cold.png); same-process:
#                       the process lived on and the relaunch is a second engine run in it. Both need
#                       one engine run at a time (started, ended, started) and a new view. A tap then
#                       lands on the relaunched game (its lines go in --expect)
#   --quit-at TEXT      with --quit-relaunch: press Back once a line contains TEXT
#   --process-stays MODE  once the engine's ready line is in, destroy the activity in a way that must
#                       keep the process (MainActivity logs "destroyed: the process stays (<why>)"):
#                       config is a configuration change the manifest does not handle (bold text,
#                       font_weight_adjustment: the activity is made again); dont-keep is "Don't keep
#                       activities" (always_finish_activities, applied by a reboot: give it last; the
#                       logcat before it is gone), the game, Home, then the launcher. Each needs the
#                       same process, a new view and its line; the settings are restored. Repeatable
#   --notify-leave      once the engine is ready (after --task-relaunch, on the survivor), leave the
#                       game as a tap on another app's notification does: post one (`cmd notification
#                       post`) that opens Settings (else another package's launcher activity; where the
#                       shell may not post one with an activity, the system's keyboard-layout notification,
#                       which opens Settings), pull the shade, tap it at its bounds (`uiautomator dump`);
#                       when no tap opens another app, a simulated notification click (the shade down,
#                       `am start` of that app, the shade collapsed: SystemUI's order), said in the result. Once the game is stopped it
#                       must be paused with its audio (the engine's '[android] lifecycle' lines) and its
#                       scripts must not hear a resume; back through the launcher it must resume once.
#                       The lifecycle lines of the round trip go in notify-leave.txt
#   --locale-change TAG once the expected lines are in, set the system language to TAG
#                       (`adb shell cmd locale set-system-locales`, falling back to the app's own
#                       locales, `cmd locale set-app-locales`) while the game runs, and require its
#                       '[Localization] language <TAG's language>' line within --timeout: the game
#                       language re-resolves without a relaunch (game-ui-localization.md R10, AC15).
#                       The language is restored to en-US after
#   --ime TEXT          once a logcat line contains TEXT (the game focused a text field), save
#                       `dumpsys input_method` (ime.txt: the field's EditorInfo), type "abcdefgh"
#                       (`input text`) and press Enter; the game's lines for them go in --expect
#   --ime-editor-info TEXT  with --ime: a line of ime.txt must contain TEXT, e.g.
#                       'inputType=0x21 imeOptions=0x12000004' (an e-mail field with a send key)
#   --scene NAME        launch the app once per --scene (repeatable), with the property
#                       debug.jasperengine.scene set to NAME (a test project picks what it shows
#                       by it: tools/test-projects/render-gate); every run is checked on its own
#   --setprop NAME=VALUE  an Android system property set before each launch (repeatable),
#                       e.g. debug.jasperengine.titleart_rgba8=1 (the render gate's forced RGBA8 path),
#                       or player arguments: "debug.jasperengine.args=--run-tests --test-filter tag:smoke".
#                       VALUE is letters, digits and _ . - : , = / and spaces only: it reaches the
#                       device's shell double-quoted, where none of those is special
#   --self-test         check the --setprop rule (what passes, what is refused) and exit
#   --golden DIR        check what the screen shows: each run waits for the engine's
#                       'I/JasperEngine: Engine presented:' line (30 frames presented after the
#                       ready line), screenshots the device and fails when the screen is black or
#                       one colour (nothing drawn over the clear colour) or differs from
#                       DIR/<scene>.png (DIR/screen.png without --scene) beyond the tolerances of
#                       tools/android-screen-check.py. JASPER_UPDATE_GOLDEN=1 writes the goldens
#                       from the screenshots instead (they must still pass the content check).
#   --shaders-shipped   the game draws with the shaders its build shipped: the player arguments
#                       get --log-level trace (one debug.jasperengine.args: give no other), and a
#                       line naming a missing shader, a stand-in variant or one compiled or cached
#                       at runtime fails the run; the screen after the 'Engine presented:' line
#                       must not be black or one colour (tools/android-screen-check.py, no golden)
#   --push-data FILE PATH  before the launch, FILE (in the checkout) becomes files/PATH of the app,
#                       its data:// (repeatable), as a download the game made leaves it there, e.g. a
#                       content bundle into bundles/ (docs/specs/content-bundles.md AC12). Needs a
#                       debuggable package (a Development Build: run-as); PATH is letters, digits and
#                       _ . - / without ".."
#   --out DIR           results (default build/android-emulator): logcat.txt (-v tag, the run),
#                       logcat-full.txt (-v threadtime, everything), screen.png (<scene>.png),
#                       result.txt, stacks.txt on a failure; in DIR/<scene>/ for each --scene.
#                       emulator.log and the overall result.txt in DIR
#
# Runs in docker/android-emulator.Dockerfile (the Android build image plus the emulator and an
# x86_64 system image, EMULATOR_API / EMULATOR_TAG, default 34 / aosp_atd; EMULATOR_TAG=default builds an
# image with SystemUI and Settings, which --notify-leave needs), with --device /dev/kvm:
# the host needs KVM (Linux, /dev/kvm) and Docker; the golden check runs on the host (python3).
# The emulator is headless (-no-window) and renders on the CPU: EMULATOR_GPU (default
# swangle_indirect: ANGLE on SwiftShader Vulkan, GLES 3.1, the goldens' renderer) is passed to
# -gpu; swiftshader_indirect is the older GLES 3.0 translator (docs/testing.md, "The emulator's
# GPU"). The AVD starts from a wiped userdata each run and stops at the end. The APK needs the x86_64 ABI (tools/build.sh android builds
# every ABI; ANDROID_ABIS=x86_64 only that one). The app is launched with its LAUNCHER intent;
# the package comes from the APK (aapt2).
#
# Unless --no-ready, the run also expects the engine's own line 'I/JasperEngine: Engine ready:'
# (the property debug.jasperengine.ready_signal, which the runner sets, turns it on as
# JASPERENGINE_READY_SIGNAL does on the desktop): the native library loaded, the engine started
# and drew its scenes. An app that never gets there fails, and the native stacks of its threads
# (debuggerd -b) are written to stacks.txt.
#
# Every run fails on what the GLES path logs when it goes wrong, whatever the expectations: an
# OpenGL error (NativeEngine reads glGetError after every frame; a debug build's sokol also
# asserts on one after each call), a shader that did not compile or link (sokol's GL backend,
# the runtime shader compiler), an incomplete framebuffer, an EGL error or a failed swap, a
# sokol panic, and libEGL's "call to OpenGL ES API with no current context".
#
# Exit 0: every expectation met (and the app did not crash). 1: an expectation missed, a forbidden
# or GLES error line, the app crashed (a FATAL EXCEPTION or a native crash of the package), or a
# screen check failed. 2: the test could not run (no KVM, the emulator did not boot, the APK did
# not install).
#
# EMULATOR_BOOT_TIMEOUT (default 600 s), EMULATOR_MEMORY (MB, default 3072), EMULATOR_CORES
# (default 4), EMULATOR_TMPFS_GB (the tmpfs the AVD lives on, default 10: only what the run
# writes takes memory) and JASPER_DOCKER_IMAGE (an emulator image id/tag, skips docker build)
# tune it. The emulator image builds FROM JASPER_IMAGE_ANDROID when set (CI's image action sets it
# to the pulled registry image), else FROM the Android build image built here.
#
# Examples (S09: the logger's logcat sink; BF3: rendering against goldens):
#   ANDROID_PROJECT=core-utilities tools/build.sh android
#   tools/android-emulator-test.sh build/android-core-utilities/app-debug.apk --ordered \
#       --expect-file tools/test-projects/core-utilities/android-expect.txt
#   ANDROID_PROJECT=render-gate ANDROID_ABIS=x86_64 tools/build.sh android
#   tools/android-emulator-test.sh build/android-render-gate/app-debug.apk \
#       --expect-file tools/test-projects/render-gate/android-expect.txt \
#       --scene lit3d --scene ui2d --scene htmlui --golden tools/test-projects/render-gate/golden
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

usage() {
    sed -n '2,147p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 2
}

# --setprop's VALUE reaches `adb shell` (a shell on the device) inside double quotes: no quote,
# $, backquote, backslash, ; | & < > ( ) or newline, so nothing in it is special there
setprop_valid() {
    local rule='^[A-Za-z0-9_.]+=[A-Za-z0-9_.:,=/ -]*$'
    [[ "$1" =~ $rule ]]
}

if [[ "${1:-}" == --self-test ]]; then
    failed=0
    for ok in "debug.jasperengine.titleart_rgba8=1" "debug.jasperengine.args=--run-tests --test-filter tag:smoke" \
              "debug.jasperengine.args=--test-filter=tag:smoke,tag:red --keep-test-data" "a.b=" \
              "debug.jasperengine.args=--input-script tests/Input/menu.input.json --quit-after-input"; do
        setprop_valid "$ok" || { echo "self-test: refused a good value: $ok" >&2; failed=1; }
    done
    for bad in "debug.x=a;reboot" "debug.x=\$(id)" "debug.x=\`id\`" "debug.x=a\"b" "debug.x=a'b" "debug.x=a|b" "debug.x=a&b" \
               "debug.x=a>b" "debug.x=a\\b" "debug.x=(a)" $'debug.x=a\nb' "debug x=1" "=1" "debug.x"; do
        setprop_valid "$bad" && { echo "self-test: passed a dangerous value: $bad" >&2; failed=1; }
    done
    [[ $failed == 0 ]] && echo "android-emulator-test self-test: ok"
    exit $failed
fi

[[ $# -ge 1 ]] || usage
APK="$1"; shift
[[ "$APK" == -h || "$APK" == --help ]] && usage
EXPECTS=()
FORBIDS=()
SCENES=()
SETPROPS=()
GOLDEN=""
SHADERS_SHIPPED=0
ORDERED=0
EXPECT_NATIVE_CRASH=0
READY=1
TIMEOUT=120
SECONDS_TO_RUN=20
TWO_FINGER_TAP=0
TAP_AFTER=10
RELAUNCH=0
ROTATION_CHECK=0
TASK_RELAUNCH=""
TASK_RELAUNCH_AFTER=14
TASK_RELAUNCH_AT=""
PLAIN_START=0
NOTIFY_LEAVE=0
VIEW_LOSS=0
ONCES=()
KILL_AFTER=""
QUIT_RELAUNCH=""
QUIT_AT=""
PROCESS_STAYS=""
LOCALE_CHANGE=""
IME_AFTER=""
IME_EDITOR_INFO=""
OUT="build/android-emulator"
BUNDLETOOL=""
PUSHES=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --expect) EXPECTS+=("$2"); shift 2 ;;
        --expect-file)
            while IFS= read -r line || [[ -n "$line" ]]; do
                [[ -z "${line// }" || "$line" == \#* ]] && continue
                EXPECTS+=("$line")
            done < "$2"
            shift 2 ;;
        --ordered) ORDERED=1; shift ;;
        --expect-native-crash) EXPECT_NATIVE_CRASH=1; READY=0; shift ;;
        --no-ready) READY=0; shift ;;
        --forbid) FORBIDS+=("$2"); shift 2 ;;
        --timeout) TIMEOUT="$2"; shift 2 ;;
        --seconds) SECONDS_TO_RUN="$2"; shift 2 ;;
        --two-finger-tap) TWO_FINGER_TAP=1; shift ;;
        --tap-after) TAP_AFTER="$2"; shift 2 ;;
        --relaunch) RELAUNCH=1; shift ;;
        --rotation-check) ROTATION_CHECK=1; shift ;;
        --task-relaunch)
            [[ "$2" == clear-task || "$2" == stack || "$2" == launcher ]] || { echo "android-emulator-test: --task-relaunch takes clear-task, stack or launcher (got $2)" >&2; exit 2; }
            TASK_RELAUNCH="${TASK_RELAUNCH:+$TASK_RELAUNCH }$2"; shift 2 ;;
        --task-relaunch-at) TASK_RELAUNCH_AT="$2"; shift 2 ;;
        --plain-start) PLAIN_START=1; shift ;;
        --notify-leave) NOTIFY_LEAVE=1; shift ;;
        --task-relaunch-after)
            [[ "$2" =~ ^[0-9]+$ ]] || { echo "android-emulator-test: --task-relaunch-after takes seconds (got $2)" >&2; exit 2; }
            TASK_RELAUNCH_AFTER="$2"; shift 2 ;;
        --view-loss) VIEW_LOSS=1; shift ;;
        --once) ONCES+=("$2"); shift 2 ;;
        --kill-relaunch-after) KILL_AFTER="$2"; shift 2 ;;
        --quit-relaunch)
            [[ "$2" == new-process || "$2" == same-process ]] || { echo "android-emulator-test: --quit-relaunch takes new-process or same-process (got $2)" >&2; exit 2; }
            QUIT_RELAUNCH="$2"; shift 2 ;;
        --quit-at) QUIT_AT="$2"; shift 2 ;;
        --process-stays)
            [[ "$2" == config || "$2" == dont-keep ]] || { echo "android-emulator-test: --process-stays takes config or dont-keep (got $2)" >&2; exit 2; }
            PROCESS_STAYS="${PROCESS_STAYS:+$PROCESS_STAYS }$2"; shift 2 ;;
        --locale-change) LOCALE_CHANGE="$2"; shift 2 ;;
        --ime) IME_AFTER="$2"; shift 2 ;;
        --ime-editor-info) IME_EDITOR_INFO="$2"; shift 2 ;;
        --scene)
            [[ "$2" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "android-emulator-test: --scene takes a name of letters, digits, _ and - (got $2)" >&2; exit 2; }
            SCENES+=("$2"); shift 2 ;;
        --setprop)
            setprop_valid "$2" || { echo "android-emulator-test: --setprop takes NAME=VALUE, VALUE of letters, digits, spaces and _ . - : , = / (got $2)" >&2; exit 2; }
            SETPROPS+=("$2"); shift 2 ;;
        --golden) GOLDEN="$2"; shift 2 ;;
        --shaders-shipped) SHADERS_SHIPPED=1; shift ;;
        --out) OUT="$2"; shift 2 ;;
        --bundletool) BUNDLETOOL="$2"; shift 2 ;;
        --push-data)
            [[ $# -ge 3 && -f "$2" ]] || { echo "android-emulator-test: --push-data takes a file and a path under files/ (got ${2:-})" >&2; exit 2; }
            [[ "$3" =~ ^[A-Za-z0-9_./-]+$ && "$3" != *..* && "$3" != /* ]] \
                || { echo "android-emulator-test: --push-data's path is letters, digits and _ . - / without .. (got $3)" >&2; exit 2; }
            PUSH_ABS="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"
            [[ "$PUSH_ABS" == "$ROOT"/* ]] || { echo "android-emulator-test: --push-data's file must be in the checkout (got $2)" >&2; exit 2; }
            PUSHES+=("/src/${PUSH_ABS#"$ROOT"/} $3"); shift 3 ;;
        *) usage ;;
    esac
done

[[ -f "$APK" ]] || { echo "android-emulator-test: no APK at $APK" >&2; exit 2; }
if [[ "$APK" == *.aab ]]; then
    [[ -f "$BUNDLETOOL" ]] || { echo "android-emulator-test: an .aab needs --bundletool <jar> (got '$BUNDLETOOL')" >&2; exit 2; }
fi
[[ -e /dev/kvm ]] || { echo "android-emulator-test: no /dev/kvm here: the emulator needs KVM (servers A and C have it)" >&2; exit 2; }
[[ "$OUT" =~ ^build/[A-Za-z0-9_./-]+$ ]] || { echo "android-emulator-test: --out must be under build/ (got $OUT)" >&2; exit 2; }
[[ -z "$IME_EDITOR_INFO" || -n "$IME_AFTER" ]] || { echo "android-emulator-test: --ime-editor-info needs --ime" >&2; exit 2; }
(( !ROTATION_CHECK || READY )) || { echo "android-emulator-test: --rotation-check needs the ready line (no --no-ready)" >&2; exit 2; }
if [[ -n "$GOLDEN" ]]; then
    (( READY )) || { echo "android-emulator-test: --golden needs the ready line (no --no-ready)" >&2; exit 2; }
    command -v python3 >/dev/null || { echo "android-emulator-test: --golden needs python3 on the host" >&2; exit 2; }
    mkdir -p "$GOLDEN"
    GOLDEN="$(cd "$GOLDEN" && pwd)"
fi

# --shaders-shipped: what the shader pool says when the build's own shaders are not found
# (ShaderPool::get, RenderSystem's missing-shader report, RuntimeShaderCompiler at trace level)
if (( SHADERS_SHIPPED )); then
    (( READY )) || { echo "android-emulator-test: --shaders-shipped needs the ready line (no --no-ready)" >&2; exit 2; }
    command -v python3 >/dev/null || { echo "android-emulator-test: --shaders-shipped needs python3 on the host" >&2; exit 2; }
    for prop in ${SETPROPS[@]+"${SETPROPS[@]}"}; do
        [[ "$prop" != debug.jasperengine.args=* ]] || { echo "android-emulator-test: --shaders-shipped sets debug.jasperengine.args itself" >&2; exit 2; }
    done
    SETPROPS+=("debug.jasperengine.args=--log-level trace")
    FORBIDS+=("Missing shader:" "is not in this build, using" "compiled at runtime in" "loaded from the runtime shader cache")
fi

# The APK and the results are seen through the /src mount
APK_ABS="$(cd "$(dirname "$APK")" && pwd)/$(basename "$APK")"
case "$APK_ABS" in
    "$ROOT"/*) APK_IN="/src/${APK_ABS#"$ROOT"/}" ;;
    *) mkdir -p "$ROOT/$OUT"; cp "$APK_ABS" "$ROOT/$OUT/app.${APK_ABS##*.}"; APK_IN="/src/$OUT/app.${APK_ABS##*.}" ;;
esac
BUNDLETOOL_IN=""
if [[ -n "$BUNDLETOOL" ]]; then
    mkdir -p "$ROOT/$OUT"
    cp "$BUNDLETOOL" "$ROOT/$OUT/bundletool.jar"
    BUNDLETOOL_IN="/src/$OUT/bundletool.jar"
fi
mkdir -p "$ROOT/$OUT" "$ROOT/build/.cache/home"
rm -f "$ROOT/$OUT"/{logcat.txt,logcat-full.txt,screen.png,emulator.log,result.txt,stacks.txt,ime.txt}
rm -f "$ROOT/$OUT"/screen.*.png
for scene in ${SCENES[@]+"${SCENES[@]}"}; do rm -rf "${ROOT:?}/$OUT/$scene"; done

if [[ -n "${JASPER_DOCKER_IMAGE:-}" ]]; then
    IMAGE_ID="$JASPER_DOCKER_IMAGE"
else
    # FROM a registry reference where there is one: a remote BuildKit, as a Namespace runner's, resolves FROM
    # there and never sees an image tagged on this machine ("jasperengine/android-build:latest: not found")
    BASE="${JASPER_IMAGE_ANDROID:-}"
    if [[ -z "$BASE" ]]; then
        BASE="jasperengine/android-build:$("$ROOT/tools/build.sh" image-tag android)"
        docker build -q -t "$BASE" -f "$ROOT/docker/android.Dockerfile" "$ROOT/docker" >/dev/null
    fi
    # (--load: a builder other than the docker driver keeps its result in its cache, where docker run cannot find it;
    # :latest too, the image tools/ci/android_patch_run.sh runs)
    # EMULATOR_TAG: another system image (default: one with SystemUI and Settings, which --notify-leave needs) in an
    # image of its own; :latest stays the Automated Test Device's
    if [[ -n "${EMULATOR_TAG:-}" && "$EMULATOR_TAG" != aosp_atd ]]; then
        [[ "$EMULATOR_TAG" =~ ^[a-z0-9_]+$ ]] || { echo "android-emulator-test: EMULATOR_TAG is a system image tag of a-z, 0-9 and _ (got $EMULATOR_TAG)" >&2; exit 2; }
        IMAGE_ID="jasperengine/android-emulator:${BASE##*:}-$EMULATOR_TAG"
        docker buildx build -q --load --build-arg "BASE=$BASE" --build-arg "EMULATOR_TAG=$EMULATOR_TAG" -t "$IMAGE_ID" \
            -f "$ROOT/docker/android-emulator.Dockerfile" "$ROOT/docker" >/dev/null
    else
        IMAGE_ID="jasperengine/android-emulator:${BASE##*:}"
        docker buildx build -q --load --build-arg "BASE=$BASE" -t "$IMAGE_ID" -t jasperengine/android-emulator \
            -f "$ROOT/docker/android-emulator.Dockerfile" "$ROOT/docker" >/dev/null
    fi
fi

# the expectations go in through a file: any character survives (the ready line last: it comes
# after what the scenes log as they start; the presented line after it)
# (--quit-relaunch requires it before its quit itself: a new process logs it again, before the relaunch's lines)
(( READY && ! VIEW_LOSS )) && [[ -z "$QUIT_RELAUNCH" ]] && EXPECTS+=("I/JasperEngine: Engine ready:")
[[ -n "$GOLDEN" ]] || (( SHADERS_SHIPPED )) && EXPECTS+=("I/JasperEngine: Engine presented:")
printf '%s\n' ${EXPECTS[@]+"${EXPECTS[@]}"} > "$ROOT/$OUT/expect-all.txt"
printf '%s\n' ${FORBIDS[@]+"${FORBIDS[@]}"} > "$ROOT/$OUT/forbid.txt"
printf '%s\n' ${ONCES[@]+"${ONCES[@]}"} > "$ROOT/$OUT/once.txt"

TTY_FLAGS=()
[[ -t 0 && -t 1 ]] && TTY_FLAGS=(-it)
status=0
# the properties one a line: a value may hold spaces
SETPROP_LINES=""
for prop in ${SETPROPS[@]+"${SETPROPS[@]}"}; do SETPROP_LINES+="$prop"$'\n'; done
PUSH_LINES=""
for push in ${PUSHES[@]+"${PUSHES[@]}"}; do PUSH_LINES+="$push"$'\n'; done
docker run --rm ${TTY_FLAGS[@]+"${TTY_FLAGS[@]}"} \
    --device /dev/kvm --group-add "$(stat -c %g /dev/kvm)" \
    --user "$(id -u):$(id -g)" \
    -v "$ROOT:/src" -w /src \
    -e HOME=/src/build/.cache/home \
    -e APK="$APK_IN" -e BUNDLETOOL="$BUNDLETOOL_IN" -e OUT="/src/$OUT" -e ORDERED="$ORDERED" -e TIMEOUT="$TIMEOUT" -e SECONDS_TO_RUN="$SECONDS_TO_RUN" \
    -e TWO_FINGER_TAP="$TWO_FINGER_TAP" -e TAP_AFTER="$TAP_AFTER" -e RELAUNCH="$RELAUNCH" -e TASK_RELAUNCH="$TASK_RELAUNCH" -e TASK_RELAUNCH_AFTER="$TASK_RELAUNCH_AFTER" -e TASK_RELAUNCH_AT="$TASK_RELAUNCH_AT" -e PLAIN_START="$PLAIN_START" -e NOTIFY_LEAVE="$NOTIFY_LEAVE" -e VIEW_LOSS="$VIEW_LOSS" -e READY="$READY" -e LOCALE_CHANGE="$LOCALE_CHANGE" \
    -e ROTATION_CHECK="$ROTATION_CHECK" -e IME_AFTER="$IME_AFTER" -e IME_EDITOR_INFO="$IME_EDITOR_INFO" \
    -e EXPECT_NATIVE_CRASH="$EXPECT_NATIVE_CRASH" -e KILL_AFTER="$KILL_AFTER" -e QUIT_RELAUNCH="$QUIT_RELAUNCH" -e QUIT_AT="$QUIT_AT" -e PROCESS_STAYS="$PROCESS_STAYS" \
    -e SCENES="${SCENES[*]+"${SCENES[*]}"}" -e SETPROPS="$SETPROP_LINES" -e PUSHES="$PUSH_LINES" -e SCREENSHOT_ON_PRESENT="$([[ -n "$GOLDEN" ]] || (( SHADERS_SHIPPED )) && echo 1 || echo 0)" \
    -e GPU="${EMULATOR_GPU:-swangle_indirect}" \
    -e BOOT_TIMEOUT="${EMULATOR_BOOT_TIMEOUT:-600}" -e MEMORY="${EMULATOR_MEMORY:-3072}" -e CORES="${EMULATOR_CORES:-4}" \
    --tmpfs "/avd:rw,exec,size=${EMULATOR_TMPFS_GB:-10}g,mode=1777" \
    "$IMAGE_ID" bash -euo pipefail -c '
        log() { echo "android-emulator-test: $*"; }
        # on a tmpfs: the emulator wants room for its sparse userdata image (about 7 GB), of
        # which a run writes a few hundred MB; neither the host disk nor the container layer pays
        export ANDROID_AVD_HOME=/avd
        export ANDROID_EMULATOR_HOME=/avd
        IMAGE="system-images;android-${EMULATOR_API};${EMULATOR_TAG};x86_64"
        echo no | avdmanager --silent create avd --force -n jasper -k "$IMAGE" -d pixel_6 >/dev/null
        log "booting $IMAGE (-gpu $GPU)"
        emulator -avd jasper -no-window -no-audio -no-boot-anim -no-snapshot -wipe-data \
            -gpu "$GPU" -accel on -memory "$MEMORY" -cores "$CORES" -no-metrics \
            > "$OUT/emulator.log" 2>&1 &
        EMULATOR_PID=$!
        cleanup() {
            adb emu kill >/dev/null 2>&1 || true
            sleep 2
            kill "$EMULATOR_PID" >/dev/null 2>&1 || true
            wait "$EMULATOR_PID" 2>/dev/null || true
        }
        trap cleanup EXIT

        start=$SECONDS
        until [[ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d "\r")" == 1 ]]; do
            if ! kill -0 "$EMULATOR_PID" 2>/dev/null; then
                log "the emulator exited while booting"; tail -30 "$OUT/emulator.log"; exit 2
            fi
            if (( SECONDS - start > BOOT_TIMEOUT )); then
                log "not booted after ${BOOT_TIMEOUT}s"; tail -30 "$OUT/emulator.log"; exit 2
            fi
            sleep 3
        done
        log "booted in $((SECONDS - start))s ($(grep -m1 "Graphics API Version" "$OUT/emulator.log" | sed "s/.*Graphics API Version //"))"
        if [[ "$EXPECT_NATIVE_CRASH" == 1 ]]; then
            adb root >/dev/null 2>&1 || true
            adb wait-for-device
        fi
        # no screen lock, no animations: the app is in front at once
        adb shell input keyevent 82 >/dev/null 2>&1 || true
        adb shell settings put global window_animation_scale 0 >/dev/null 2>&1 || true
        adb shell settings put global transition_animation_scale 0 >/dev/null 2>&1 || true

        AAPT2="$(ls -d $ANDROID_HOME/build-tools/*/aapt2 | tail -1)"
        if [[ "$APK" == *.aab ]]; then
            KS="$HOME/.android/debug.keystore"
            if [[ ! -f "$KS" ]]; then
                mkdir -p "$HOME/.android"
                keytool -genkeypair -keystore "$KS" -storepass android -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 \
                    -validity 10000 -dname "CN=Android Debug,O=Android,C=US" 2> /dev/null
            fi
            PACKAGE="$(java -jar "$BUNDLETOOL" dump manifest --bundle="$APK" --xpath=/manifest/@package | tr -d "\r")"
            [[ -n "$PACKAGE" ]] || { log "no package name in $APK"; exit 2; }
            log "bundletool build-apks for the device, then install-apks: $PACKAGE"
            {
                java -jar "$BUNDLETOOL" build-apks --bundle="$APK" --output="$OUT/app.apks" --overwrite --connected-device --adb="$(command -v adb)" \
                    --ks="$KS" --ks-pass=pass:android --ks-key-alias=androiddebugkey --key-pass=pass:android &&
                java -jar "$BUNDLETOOL" install-apks --apks="$OUT/app.apks" --adb="$(command -v adb)"
            } > "$OUT/install.log" 2>&1 || { log "bundletool failed"; cat "$OUT/install.log"; exit 2; }
            unzip -l "$OUT/app.apks" >> "$OUT/install.log"
        else
            PACKAGE="$("$AAPT2" dump packagename "$APK" | tr -d "\r")"
            [[ -n "$PACKAGE" ]] || { log "no package name in $APK"; exit 2; }
            log "installing $PACKAGE"
            adb install -r -g "$APK" > "$OUT/install.log" 2>&1 || { log "install failed"; cat "$OUT/install.log"; exit 2; }
        fi
        # --push-data: "<file> <path>" a line, into the app files/ (run-as: a debuggable package), before it starts
        while IFS= read -r push; do
            [[ -n "$push" ]] || continue
            PUSH_FILE="${push%% *}" PUSH_PATH="${push#* }"
            # (one string: adb joins its arguments for the device shell, which would run the && outside run-as)
            adb exec-in "run-as $PACKAGE sh -c \"mkdir -p files/$(dirname "$PUSH_PATH") && cat > files/$PUSH_PATH\"" < "$PUSH_FILE" \
                || { log "could not put $PUSH_PATH into the files of $PACKAGE (a Development Build is debuggable; this one?)"; exit 2; }
            log "files/$PUSH_PATH of $PACKAGE: $(adb shell run-as "$PACKAGE" stat -c %s "files/$PUSH_PATH" | tr -d "\r") bytes"
        done <<< "${PUSHES:-}"
        adb shell setprop debug.jasperengine.ready_signal 1
        # one property a line (a value may hold spaces), double-quoted for the device shell
        while IFS= read -r prop; do
            [[ -n "$prop" ]] || continue
            adb shell setprop "${prop%%=*}" "\"${prop#*=}\""
        done <<< "${SETPROPS:-}"

        # what the GLES path logs when it goes wrong (NativeEngine, sokol GL, ShaderPool, libEGL)
        GLES_ERRORS="^[A-Z]/JasperEngine: .*(OpenGL error|OPENGL ERRORS|shader compilation failed|shader linking failed|GL_SHADER_COMPILATION_FAILED|GL_SHADER_LINKING_FAILED|framebuffer completeness check failed|GL_FRAMEBUFFER_STATUS|failed to compile at runtime|Shader build failed|Shader resource creation failed|EGL error|SwappyGL_swap failed|\(PANIC\))|^E/libEGL *: call to OpenGL ES API with no current context"

        # every expected line (in order with ORDERED=1) in the logcat; a crash ends the wait
        # check: one line per expectation (found / OUT OF ORDER / MISSING), exit 1 if one is missing
        check() {
            awk -v ordered="$ORDERED" "
                FILENAME == ARGV[1] { if (length(\$0)) expected[++n] = \$0; next }
                { lines[++m] = \$0 }
                END {
                    position = 1; failed = 0
                    for (i = 1; i <= n; i++) {
                        found = 0
                        for (j = (ordered == 1 ? position : 1); j <= m; j++) if (index(lines[j], expected[i])) { found = j; break }
                        if (found) { position = found + 1; print \"found        \" lines[found]; continue }
                        anywhere = 0
                        for (j = 1; j <= m; j++) if (index(lines[j], expected[i])) anywhere = 1
                        print (anywhere ? \"OUT OF ORDER \" : \"MISSING      \") expected[i]
                        failed = 1
                    }
                    exit failed
                }" "$DIR/expect.txt" "$DIR/logcat.txt"
        }

        # one launch: SCENE (empty: no --scene) in DIR, its screenshot SHOT; 1 when it failed
        run() {
            mkdir -p "$DIR"
            # (another file: without --scene DIR is OUT, and sed would empty what it reads)
            sed "s/{scene}/$SCENE/g" "$OUT/expect-all.txt" > "$DIR/expect.txt"
            adb shell am force-stop "$PACKAGE" >/dev/null 2>&1 || true
            # a full-screen game on a system image with SystemUI gets the "Viewing full screen" prompt, which takes
            # the focus: confirmed beforehand, so the notification leave starts from a focused game
            [[ "$NOTIFY_LEAVE" == 1 ]] && adb shell settings put secure immersive_mode_confirmations confirmed
            adb logcat -c
            adb shell setprop debug.jasperengine.scene "\"$SCENE\""
            log "launching $PACKAGE${SCENE:+ (scene $SCENE)}"
            activity="$(adb shell cmd package resolve-activity --brief -c android.intent.category.LAUNCHER "$PACKAGE" | tail -1 | tr -d "\r")"
            if [[ "$PLAIN_START" == 1 ]]; then
                # as an installer, an IDE or adb starts it: not the launcher intent (no MAIN, no category)
                adb shell am start -W -n "$activity" > "$DIR/plain-start.txt" 2>&1
            else
                adb shell monkey -p "$PACKAGE" -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
            fi
            start_tap() {
                [[ "$TWO_FINGER_TAP" == 1 ]] || return 0
                (
                    sleep "$TAP_AFTER"
                    bash /src/tools/android-two-finger-tap.sh
                ) > "$DIR/tap.log" 2>&1 &
            }
            # the focused field: its EditorInfo as the input method service holds it, then text past
            # its limit and the Enter key (expected lines say what the game made of them)
            start_ime() {
                [[ -n "$IME_AFTER" ]] || return 0
                (
                    start=$SECONDS
                    until adb logcat -d -v tag | grep -F -- "$IME_AFTER" >/dev/null; do
                        (( SECONDS - start > TIMEOUT )) && exit 0
                        sleep 1
                    done
                    sleep 2
                    adb shell dumpsys input_method > "$DIR/ime.txt" 2>&1
                    adb shell input text abcdefgh
                    sleep 1
                    adb shell input keyevent KEYCODE_ENTER
                ) > "$DIR/ime.log" 2>&1 &
            }
            taskrelaunched=""
            # each mode in turn on the instance the previous one left; the run lines must alternate
            # (started, ended, started...): one more started a mode
            # the run lines of a logcat, and whether two runs overlapped (the --quit-relaunch check too)
            run_lines() { grep -E "I/JasperEngine: engine run (started|ended)" "$1" | sed -E "s/.*engine run (started|ended).*/\1/" | tr "\n" " " || true; }
            two_at_once() { [[ " $1" == *" started started "* || " $1" == *" ended ended "* || " $1" == " ended "* ]]; }
            # turns the line really reports on the plain cold start first (a game whose orientation is
            # fixed allows none; then the survivor check would prove nothing): from rotation 0, turns
            # until one is reported, then back to 0. The survivor replays the same turns and must report
            # at least one rotation too. This checks only that rotations REACH the survivor: not their
            # values, not their count (a rotation read one turn late reports the return or not); the
            # values against the system rotation are --rotation-check
            turns_seen=""
            cold_lines=0
            rotation_lines() { adb logcat -d -v tag | grep -c "I/JasperEngine: \[android\] display rotation" || true; }
            replay_turns() {
                local before after
                before="$(rotation_lines)"
                for turn in $1 0; do
                    adb shell settings put system user_rotation "$turn"
                    sleep 4
                done
                after="$(rotation_lines)"
                echo $((after - before))
            }
            if [[ -n "$TASK_RELAUNCH" ]]; then
                start=$SECONDS
                until adb logcat -d -v tag | grep -q "I/JasperEngine: Engine ready:"; do
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 1
                done
                sleep 3
                adb shell settings put system accelerometer_rotation 0
                adb shell settings put system user_rotation 0
                sleep 4
                # the first scene of the cold start: a survivor that starts the game again shows it too
                adb exec-out screencap -p > "$DIR/cold.png" 2>/dev/null || true
                before="$(rotation_lines)"
                for turn in 2 1 3; do
                    turns_seen+="$turn "
                    adb shell settings put system user_rotation "$turn"
                    sleep 4
                    (( $(rotation_lines) > before )) && break
                done
                adb shell settings put system user_rotation 0
                sleep 4
                cold_lines=$(( $(rotation_lines) - before ))
                (( cold_lines > 0 )) || taskrelaunched="MISSING      a rotation reported on the cold start ([android] display rotation; user_rotation 2, 1, 3): the survivor check would prove nothing"
            fi
            # A tap may be what produces the requested state. Other input acts on the survivor.
            [[ -n "$TASK_RELAUNCH_AT" ]] && start_tap
            for mode in $TASK_RELAUNCH; do
                [[ -n "$taskrelaunched" && "$taskrelaunched" != found* ]] && break
                start=$SECONDS
                if [[ -n "$TASK_RELAUNCH_AT" ]]; then
                    # (the game state the running instance must keep: e.g. a focused field)
                    until adb logcat -d -v tag | grep -F -- "$TASK_RELAUNCH_AT" >/dev/null; do
                        if (( SECONDS - start > TIMEOUT )); then
                            taskrelaunched="MISSING      before the $mode relaunch: $TASK_RELAUNCH_AT"
                            break 2
                        fi
                        sleep 1
                    done
                    sleep 2
                else
                    until adb logcat -d -v tag | grep -q "I/JasperEngine: Engine ready:"; do
                        (( SECONDS - start > TIMEOUT )) && break
                        sleep 1
                    done
                    sleep "$TASK_RELAUNCH_AFTER"
                fi
                adb logcat -d -v tag > "$DIR/logcat.txt"
                yields="$(grep -c "I/JasperEngine: MainActivity .* it yields to it (no native side)" "$DIR/logcat.txt" || true)"
                intent_line="I/JasperEngine: the second MainActivity.s intent goes to the running game"
                [[ "$mode" == stack ]] && intent_line+=".*jasperengine-test://relaunch"
                forwards="$(grep -c "$intent_line" "$DIR/logcat.txt" || true)"
                waits="$(grep -c "I/JasperEngine: MainActivity .* it starts once that one is destroyed (no native side until then)" "$DIR/logcat.txt" || true)"
                # (the ready line comes once a process: a new engine run makes a new view, its Graphics: line)
                readies="$(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true)"
                # the runs so far: the system may have relaunched the activity before (a configuration change
                # it does not handle, e.g. Config changes=80000000 right after boot), a run each time; this mode
                # checks its own runs only, and a relaunch during it still fails
                expected_runs="$(grep -E "I/JasperEngine: engine run (started|ended)" "$DIR/logcat.txt" | sed -E "s/.*engine run (started|ended).*/\1/" | tr "\n" " ")"
                [[ "$expected_runs" == *"started " ]] || expected_runs+="started "
                pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                case "$mode" in
                    clear-task)
                        log "starting $activity again while it lives (clear-task: am start -W -f 0x10008000)"
                        adb shell am start -W -f 0x10008000 -n "$activity" > "$DIR/task-relaunch-$mode.txt" 2>&1 || true
                        expected_runs+="ended started " ;;
                    stack)
                        log "starting $activity again while it lives (stack: am start -W -f 0x18000000 -d jasperengine-test://relaunch)"
                        adb shell am start -W -f 0x18000000 -d jasperengine-test://relaunch -n "$activity" > "$DIR/task-relaunch-$mode.txt" 2>&1 || true ;;
                    launcher)
                        log "Home, then the launcher icon (am start -W -a MAIN -c LAUNCHER -f 0x10200000)"
                        adb shell input keyevent 3
                        sleep 6
                        adb shell am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -f 0x10200000 -n "$activity" \
                            > "$DIR/task-relaunch-$mode.txt" 2>&1 || true ;;
                esac
                start=$SECONDS
                while true; do
                    sleep 2
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                    crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                    [[ -n "$crashes" ]] && break
                    if [[ "$mode" == clear-task ]]; then
                        (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) > readies )) && break
                    else
                        # the running game goes on: the second instance only says it yields
                        (( $(grep -c "I/JasperEngine: MainActivity .* it yields to it" "$DIR/logcat.txt" || true) > yields )) && break
                    fi
                    (( SECONDS - start > TIMEOUT )) && break
                done
                # frames of the survivor (its scene loads after its view), then the turns of the cold start
                [[ -z "$crashes" ]] && sleep 10
                adb exec-out screencap -p > "$DIR/task-relaunch.png" 2>/dev/null || true
                # the turns of the cold start, replayed on the survivor
                survivor_lines="$(replay_turns "$turns_seen")"
                adb shell dumpsys activity activities > "$DIR/activities-$mode.txt" 2>&1 || true
                adb logcat -d -v tag > "$DIR/logcat.txt"
                adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                after="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                # the histories of the tasks (other lines name records too: an orientation request, a finished one)
                instances="$(grep -E "^ *\* Hist +#[0-9]+: ActivityRecord\{[0-9a-f]+ u[0-9]+ $PACKAGE/[^ ]*MainActivity " "$DIR/activities-$mode.txt" | wc -l | tr -d " ")"
                runs="$(grep -E "I/JasperEngine: engine run (started|ended)" "$DIR/logcat.txt" | sed -E "s/.*engine run (started|ended).*/\1/" | tr "\n" " ")"
                if [[ -n "$crashes" ]]; then
                    taskrelaunched="CRASH        after the $mode relaunch"
                elif [[ -z "$after" || "$after" != "$pid" ]]; then
                    taskrelaunched="NOT RUNNING  $PACKAGE in process $pid after the $mode relaunch (now: ${after:-none})"
                elif [[ "$runs" != "$expected_runs" ]] || two_at_once "$runs"; then
                    taskrelaunched="MISSING      one engine run at a time after the $mode relaunch (wanted: $expected_runs; got: ${runs:-no run lines})"
                elif [[ "$mode" == clear-task ]] && (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) <= readies )); then
                    taskrelaunched="MISSING      a new view of the survivor after the $mode relaunch (I/JasperEngine: Graphics:)"
                elif [[ "$mode" == clear-task ]] && (( $(grep -c "I/JasperEngine: MainActivity .* it starts once that one is destroyed (no native side until then)" "$DIR/logcat.txt" || true) <= waits )); then
                    taskrelaunched="MISSING      the new instance waiting with no native side after the $mode relaunch"
                elif [[ "$mode" == clear-task ]] && grep -q "I/JasperEngine: \[android\] lifecycle " "$DIR/logcat.txt" &&
                     ! grep "I/JasperEngine: \[android\] lifecycle " "$DIR/logcat.txt" | tail -1 | grep -q "audio paused 0"; then
                    taskrelaunched="MISSING      the audio of the survivor playing after the $mode relaunch (last: $(grep "I/JasperEngine: \[android\] lifecycle " "$DIR/logcat.txt" | tail -1 | sed -E "s/.*\] lifecycle //"))"
                elif [[ "$mode" != clear-task ]] && (( $(grep -c "I/JasperEngine: MainActivity .* it yields to it (no native side)" "$DIR/logcat.txt" || true) <= yields )); then
                    taskrelaunched="MISSING      the new instance yielding with no native side after the $mode relaunch"
                elif [[ "$mode" == stack ]] && (( $(grep -c "$intent_line" "$DIR/logcat.txt" || true) <= forwards )); then
                    taskrelaunched="MISSING      the intent of the stacked start handed to the running game (jasperengine-test://relaunch)"
                elif [[ "$mode" == launcher ]] && (( $(grep -c "$intent_line" "$DIR/logcat.txt" || true) > forwards )); then
                    taskrelaunched="FORWARDED    the bare launcher intent was handed to the running game"
                elif [[ "$instances" != 1 ]]; then
                    taskrelaunched="MISSING      one MainActivity after the $mode relaunch ($instances in activities-$mode.txt)"
                elif (( survivor_lines < 1 )); then
                    taskrelaunched="MISSING      the rotations of the cold start reaching the survivor after the $mode relaunch ([android] display rotation: $survivor_lines lines for turns ${turns_seen}0, the cold start had $cold_lines; at least one wanted)"
                else
                    taskrelaunched="found        $TASK_RELAUNCH relaunch: one engine run at a time ($runs), one MainActivity, the rotations reached it"
                fi
            done
            [[ -z "$TASK_RELAUNCH_AT" ]] && start_tap
            start_ime

            # the game quits by itself (Back: its Engine.onBack calls Engine.quit), then the launcher
            # starts it again: in a new process, or (same-process) as a second engine run in the old one
            quitrelaunched=""
            if [[ -n "$QUIT_RELAUNCH" ]]; then
                start=$SECONDS
                until adb logcat -d -v tag | grep -qF -- "${QUIT_AT:-I/JasperEngine: Engine ready:}"; do
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 1
                done
                # frames of the first run: the picture the relaunched game must show again
                sleep 4
                adb exec-out screencap -p > "$DIR/quit-cold.png" 2>/dev/null || true
                pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                adb logcat -d -v tag > "$DIR/logcat.txt"
                runs_before_quit="$(run_lines "$DIR/logcat.txt")"
                log "Back: the game quits (Engine.quit); then the launcher starts it again"
                adb shell input keyevent 4
                start=$SECONDS
                until adb logcat -d -v tag | grep -q "I/JasperEngine: engine run ended"; do
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 1
                done
                # a process that ends goes within moments of its run
                start=$SECONDS
                while [[ -n "$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")" ]] && (( SECONDS - start < 10 )); do
                    sleep 1
                done
                quitpid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                # an ended process: nothing starts it again by itself (10 s), what Android recorded of its
                # end (exit-info: a self exit with status 0, no crash, ANR or signal) and no crash or ANR
                # dialog in front (the window focus)
                restarted=""
                exitrecord=""
                dialog=""
                if [[ "$QUIT_RELAUNCH" == new-process && -z "$quitpid" ]]; then
                    for second in 1 2 3 4 5 6 7 8 9 10; do
                        sleep 1
                        restarted="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                        [[ -n "$restarted" ]] && break
                    done
                    adb shell dumpsys activity exit-info "$PACKAGE" > "$DIR/exit-info.txt" 2>&1 || true
                    exitrecord="$(awk -v p="pid=$pid " "index(\$0, p) { f = 1 } f && /reason=/ { print; exit }" "$DIR/exit-info.txt" | sed "s/^ *//")"
                    adb shell dumpsys window > "$DIR/window-after-quit.txt" 2>&1 || true
                    dialog="$(grep -E "mCurrentFocus|mFocusedApp" "$DIR/window-after-quit.txt" | grep -iE "Application Error|Not Responding|has stopped|keeps stopping|isn.t responding" | head -2 || true)"
                fi
                adb logcat -d -v tag > "$DIR/logcat-quit.txt"
                ready_before_quit="$(grep -c "I/JasperEngine: Engine ready:" "$DIR/logcat-quit.txt" || true)"
                views="$(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat-quit.txt" || true)"
                adb shell am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -f 0x10200000 -n "$activity" \
                    > "$DIR/quit-relaunch.txt" 2>&1 || true
                start=$SECONDS
                while true; do
                    sleep 2
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                    crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                    [[ -n "$crashes" ]] && break
                    (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) > views )) && break
                    (( SECONDS - start > TIMEOUT )) && break
                done
                # frames of the relaunched game (its scene loads after its view), then a tap on it
                [[ -z "$crashes" ]] && sleep 10
                adb exec-out screencap -p > "$DIR/quit-relaunch.png" 2>/dev/null || true
                adb shell input tap 540 1200
                sleep 3
                adb logcat -d -v tag > "$DIR/logcat.txt"
                adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                after="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                runs="$(run_lines "$DIR/logcat.txt")"
                if [[ -n "$crashes" ]]; then
                    quitrelaunched="CRASH        after the quit and the relaunch"
                elif [[ "$READY" == 1 ]] && (( ready_before_quit < 1 )); then
                    quitrelaunched="MISSING      the ready line of the engine before the quit (I/JasperEngine: Engine ready:)"
                elif ! grep -q "I/JasperEngine: engine run ended" "$DIR/logcat-quit.txt"; then
                    quitrelaunched="MISSING      the engine run ending after Back (I/JasperEngine: engine run ended; the game quits on Back?)"
                elif [[ -z "$after" ]]; then
                    quitrelaunched="NOT RUNNING  $PACKAGE after the relaunch"
                elif [[ "$runs" != "${runs_before_quit}ended started " ]] || two_at_once "$runs"; then
                    quitrelaunched="MISSING      one engine run at a time across the quit (wanted: ${runs_before_quit}ended started; got: ${runs:-no run lines})"
                elif (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) <= views )); then
                    quitrelaunched="MISSING      a new view after the relaunch (I/JasperEngine: Graphics:)"
                elif [[ "$QUIT_RELAUNCH" == new-process && -n "$quitpid" ]]; then
                    quitrelaunched="NOT ENDED    process $quitpid lived on after the game quit (the relaunch: process $after)"
                elif [[ "$QUIT_RELAUNCH" == new-process && -n "$restarted" ]]; then
                    quitrelaunched="RESTARTED    $PACKAGE started again by itself within 10 s of its end (process $restarted)"
                elif [[ "$QUIT_RELAUNCH" == new-process && ( "$exitrecord" != *"reason=1 (EXIT_SELF)"* || "$exitrecord" != *"status=0"* ) ]]; then
                    quitrelaunched="MISSING      a self exit with status 0 in exit-info for process $pid (got: ${exitrecord:-no record}; exit-info.txt)"
                elif [[ -n "$dialog" ]]; then
                    quitrelaunched="DIALOG       after the process ended: $dialog"
                elif [[ "$QUIT_RELAUNCH" == new-process && "$after" == "$pid" ]]; then
                    quitrelaunched="MISSING      a new process for the relaunch (still $pid)"
                elif [[ "$QUIT_RELAUNCH" == same-process && "$after" != "$pid" ]]; then
                    quitrelaunched="MISSING      the relaunch in the process of the quit game (pid $pid; after the quit: ${quitpid:-none}; now $after)"
                else
                    quitrelaunched="found        quit, then relaunched in $( [[ "$QUIT_RELAUNCH" == new-process ]] && echo "a new process ($pid ended: $exitrecord; now $after)" || echo "the same process $pid" ): one engine run at a time ($runs)"
                fi
                log "quit and relaunch: pid $pid, after the quit ${quitpid:-none}, after the relaunch ${after:-none}; runs: $runs"
            fi

            # the activity destroyed in ways that keep the process: a configuration change it does not
            # handle (made again), "Do not keep activities" (destroyed in the background, not finishing)
            processstays=""
            for mode in $PROCESS_STAYS; do
                [[ -n "$processstays" && "$processstays" != found* ]] && break
                start=$SECONDS
                until adb logcat -d -v tag | grep -q "I/JasperEngine: Engine ready:"; do
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 1
                done
                sleep 4
                adb logcat -d -v tag > "$DIR/logcat.txt"
                pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                views="$(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true)"
                stays="$(grep -c "I/JasperEngine: MainActivity .* destroyed: the process stays" "$DIR/logcat.txt" || true)"
                if [[ "$mode" == config ]]; then
                    why="a configuration change makes it again"
                    log "a configuration change the manifest does not handle (font_weight_adjustment 300)"
                    adb shell settings put secure font_weight_adjustment 300
                else
                    why="it is not finishing"
                    # (the system reads the setting at boot: the Developer options switch also tells the running
                    # system, which a shell cannot; so a reboot, then the game again)
                    log "Do not keep activities (a reboot to apply it), the game, Home, then the launcher"
                    adb shell settings put global always_finish_activities 1
                    adb reboot
                    adb wait-for-device
                    start=$SECONDS
                    until [[ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d "\r")" == 1 ]]; do
                        (( SECONDS - start > BOOT_TIMEOUT )) && break
                        sleep 3
                    done
                    adb shell input keyevent 82 >/dev/null 2>&1 || true
                    adb shell setprop debug.jasperengine.ready_signal 1
                    adb shell am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -f 0x10200000 -n "$activity" \
                        > "$DIR/process-stays-start.txt" 2>&1 || true
                    start=$SECONDS
                    until adb logcat -d -v tag | grep -q "I/JasperEngine: Engine ready:"; do
                        (( SECONDS - start > TIMEOUT )) && break
                        sleep 1
                    done
                    sleep 4
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                    views="$(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true)"
                    stays="$(grep -c "I/JasperEngine: MainActivity .* destroyed: the process stays" "$DIR/logcat.txt" || true)"
                    adb shell input keyevent 3
                    sleep 6
                    adb shell am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -f 0x10200000 -n "$activity" \
                        > "$DIR/process-stays-$mode.txt" 2>&1 || true
                fi
                start=$SECONDS
                while true; do
                    sleep 2
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                    crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                    [[ -n "$crashes" ]] && break
                    (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) > views )) && break
                    (( SECONDS - start > TIMEOUT )) && break
                done
                [[ -z "$crashes" ]] && sleep 6
                if [[ "$mode" == config ]]; then
                    adb shell settings put secure font_weight_adjustment 0
                else
                    adb shell settings put global always_finish_activities 0
                fi
                sleep 6
                adb logcat -d -v tag > "$DIR/logcat.txt"
                adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                after="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                if [[ -n "$crashes" ]]; then
                    processstays="CRASH        after the $mode step"
                elif [[ -z "$after" || "$after" != "$pid" ]]; then
                    processstays="NOT KEPT     process $pid after the $mode step (now: ${after:-none})"
                elif (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) <= views )); then
                    processstays="MISSING      a new view after the $mode step (I/JasperEngine: Graphics:): was the activity made again?"
                elif (( $(grep -c "I/JasperEngine: MainActivity .* destroyed: the process stays ($why" "$DIR/logcat.txt" || true) <= stays )); then
                    processstays="MISSING      \"destroyed: the process stays ($why\" after the $mode step"
                elif grep -q "I/JasperEngine: the game quit: its process ends" "$DIR/logcat.txt"; then
                    processstays="ENDED        the process was to end after the $mode step"
                else
                    processstays="found        $PROCESS_STAYS: the activity made again in process $pid ($why)"
                fi
            done

            # leaving through a notification of another app (--notify-leave): the shade pulled over the
            # game, the notification tapped, its activity in front; the game is paused with its audio
            # until it is in front again, then resumed once
            notifyleft=""
            if [[ "$NOTIFY_LEAVE" == 1 && -z "${crashes:-}" ]]; then
                start=$SECONDS
                until adb logcat -d -v tag | grep -q "I/JasperEngine: Engine ready:"; do
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 1
                done
                sleep 3
                lifecycle_lines() { adb logcat -d -v tag | grep "I/JasperEngine: \[android\] lifecycle " || true; }
                # the shade as uiautomator sees it; bounds: the notification to tap, ours, else (a shell may not give a
                # notification an activity to open: "Permission Denial: getIntentSender") the system one that opens
                # Settings: "Keyboard layout set to ... Tap to change."
                notification_bounds() {
                    adb shell uiautomator dump /sdcard/jasper-ui.xml > "$DIR/notify-dump.txt" 2>&1 || true
                    adb shell cat /sdcard/jasper-ui.xml > "$DIR/notify-ui.xml" 2>/dev/null || true
                    for title in "text=\"JasperLeave\"" "Tap to change."; do
                        bounds="$(tr ">" "\n" < "$DIR/notify-ui.xml" | grep -F "$title" | head -1 |
                            grep -oE "bounds=\"\[[0-9]+,[0-9]+\]\[[0-9]+,[0-9]+\]\"" | grep -oE "[0-9]+" | tr "\n" " " || true)"
                        [[ -n "$bounds" ]] && { log "the notification to tap: $title"; return; }
                    done
                }
                # the other app: Settings where the image has it, else another package with a launcher activity
                target="$(adb shell cmd package resolve-activity --brief -a android.settings.SETTINGS 2>/dev/null | tail -1 | tr -d "\r ")"
                if [[ "$target" != */* ]]; then
                    target="$(adb shell cmd package query-activities --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER 2>/dev/null |
                        tr -d "\r " | grep / | grep -v "^$PACKAGE/" | head -1 || true)"
                fi
                before="$(lifecycle_lines | wc -l | tr -d " ")"
                resumes="$(adb logcat -d -v tag | grep -c "I/JasperEngine: \[gate\] app resumed" || true)"
                bounds=""
                if [[ "$target" == */* ]]; then
                    log "leaving by a notification that opens $target"
                    adb shell cmd notification post -t JasperLeave -c activity -n "$target" -f 0x10000000 jasperleave Leave \
                        > "$DIR/notify-post.txt" 2>&1 || true
                    sleep 2
                    adb shell cmd statusbar expand-notifications
                    for attempt in 1 2 3 4 5; do
                        sleep 2
                        notification_bounds
                        [[ -n "$bounds" ]] && break
                    done
                fi
                if [[ -z "$(adb shell pm path com.android.systemui 2>/dev/null | tr -d "\r")" ]]; then
                    notifyleft="MISSING      a notification shade: this system image has no SystemUI (EMULATOR_TAG=default has one)"
                elif [[ "$target" != */* ]]; then
                    notifyleft="MISSING      another app for the notification to open (no Settings, no launcher activity of another package)"
                else
                    # a notification in a collapsed group (the system ones): the first tap opens the group, the
                    # next opens its activity
                    clicked="tapped"
                    for tap in 1 2 3; do
                        [[ -n "$bounds" ]] || break
                        read -r x1 y1 x2 y2 <<< "$bounds"
                        log "tapping the notification at $(( (x1 + x2) / 2 )),$(( (y1 + y2) / 2 ))"
                        adb shell input tap $(( (x1 + x2) / 2 )) $(( (y1 + y2) / 2 ))
                        sleep 3
                        adb shell dumpsys activity activities 2>/dev/null | grep -m1 -E "topResumedActivity|mResumedActivity" |
                            grep -q "$PACKAGE/" || break
                        notification_bounds
                        [[ -n "$bounds" ]] || break
                    done
                    # no tap opened another app (the shell may not post a notification with an activity; a system
                    # one in a group may not open from a tap here): what SystemUI does on a notification click, in its
                    # order, with the shade down over the game: the activity started, then the shade collapsed
                    if adb shell dumpsys activity activities 2>/dev/null | grep -m1 -E "topResumedActivity|mResumedActivity" |
                        grep -q "$PACKAGE/"; then
                        clicked="simulated notification click (shade expanded, am start $target, statusbar collapse)"
                        log "$clicked"
                        adb shell cmd statusbar expand-notifications
                        sleep 2
                        adb shell am start -f 0x10000000 -n "$target" > "$DIR/notify-start.txt" 2>&1 || true
                        adb shell cmd statusbar collapse
                    fi
                    # the game stopped (not visible); then what it holds while the other app is in front
                    start=$SECONDS
                    until lifecycle_lines | tail -n +$((before + 1)) | grep -q "lifecycle STOP"; do
                        (( SECONDS - start > TIMEOUT )) && break
                        sleep 1
                    done
                    sleep 5
                    adb shell dumpsys activity activities > "$DIR/notify-activities.txt" 2>&1 || true
                    away="$(lifecycle_lines | tail -n +$((before + 1)))"
                    away_count="$(echo "$away" | grep -c . || true)"
                    away_resumes="$(adb logcat -d -v tag | grep -c "I/JasperEngine: \[gate\] app resumed" || true)"
                    front="$(grep -m1 -E "topResumedActivity|mResumedActivity" "$DIR/notify-activities.txt" | tr -d "\r" || true)"
                    log "back to the game (the launcher)"
                    adb shell am start -W -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -f 0x10200000 -n "$activity" \
                        > "$DIR/notify-return.txt" 2>&1 || true
                    start=$SECONDS
                    until lifecycle_lines | tail -n +$((before + away_count + 1)) | grep -q "lifecycle GAINED_FOCUS"; do
                        (( SECONDS - start > TIMEOUT )) && break
                        sleep 1
                    done
                    sleep 3
                    back="$(lifecycle_lines | tail -n +$((before + away_count + 1)))"
                    back_resumes="$(adb logcat -d -v tag | grep -c "I/JasperEngine: \[gate\] app resumed" || true)"
                    # the system side of the round trip: the activity callbacks and the window focus
                    adb logcat -d -b events -v threadtime 2>/dev/null | grep -E "wm_on_|wm_set_resumed|input_focus|wm_pause|wm_stop|wm_resume" \
                        > "$DIR/notify-events.txt" || true
                    { echo "away (front: ${front:-unknown}):"; echo "$away"; echo "back:"; echo "$back"; } | sed -E "s/.*\] lifecycle /  /" > "$DIR/notify-leave.txt"
                    if ! echo "$away" | grep -q "lifecycle STOP"; then
                        notifyleft="MISSING      the game stopped after the notification tap (notify-leave.txt)"
                    elif [[ "$front" == *"$PACKAGE/"* ]]; then
                        notifyleft="MISSING      the other app in front after the notification tap (notify-activities.txt)"
                    elif ! echo "$away" | tail -1 | grep -q "paused 1 focused 0 audio paused 1"; then
                        notifyleft="MISSING      the game paused with its audio while the other app is in front (last: $(echo "$away" | tail -1 | sed -E "s/.*\] lifecycle //"); notify-leave.txt)"
                    elif (( away_resumes != resumes )); then
                        notifyleft="MISSING      no resume heard by the scripts while the other app is in front ($((away_resumes - resumes)) [gate] app resumed)"
                    elif ! echo "$back" | tail -1 | grep -q "paused 0 focused 1 audio paused 0"; then
                        notifyleft="MISSING      the game resumed with its audio back in front (last: $(echo "$back" | tail -1 | sed -E "s/.*\] lifecycle //"); notify-leave.txt)"
                    elif (( back_resumes != away_resumes + 1 )); then
                        notifyleft="MISSING      one resume heard by the scripts back in front ($((back_resumes - away_resumes)) [gate] app resumed)"
                    else
                        notifyleft="found        notification leave ($clicked): paused with its audio while away ($(echo "$away" | sed -E "s/.*\] lifecycle ([A-Z_]+).*/\1/" | tr "\n" " ")), resumed once back"
                    fi
                fi
            fi

            if [[ -n "$KILL_AFTER" ]]; then
                start=$SECONDS
                until adb logcat -d -v tag | grep -qF -- "$KILL_AFTER"; do
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 1
                done
                adb logcat -d -v tag > "$DIR/logcat-before-kill.txt"
                log "background, kill and relaunch after: $KILL_AFTER"
                adb shell input keyevent HOME
                sleep 3
                adb shell am kill "$PACKAGE" >/dev/null 2>&1 || true
                start=$SECONDS
                while [[ -n "$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")" ]] && (( SECONDS - start < 20 )); do
                    sleep 1
                done
                # am kill spares a process Android still counts as visible: then as a low-memory kill would
                [[ -n "$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")" ]] && adb shell am force-stop "$PACKAGE"
                adb logcat -c
                adb shell monkey -p "$PACKAGE" -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
            fi

            if grep -q . "$DIR/expect.txt"; then WAIT=$TIMEOUT; else WAIT=$SECONDS_TO_RUN; fi
            # the view lost in the background and made again: after the first view is ready
            viewloss=""
            if [[ "$VIEW_LOSS" == 1 ]]; then
                start=$SECONDS
                while true; do
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                    crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                    [[ -n "$crashes" ]] && break
                    [[ "$READY" != 1 ]] && (( SECONDS - start > SECONDS_TO_RUN )) && break
                    grep -q "I/JasperEngine: Engine ready:" "$DIR/logcat.txt" && break
                    (( SECONDS - start > TIMEOUT )) && break
                    sleep 2
                done
                if [[ -z "$crashes" ]] && { [[ "$READY" != 1 ]] || grep -q "I/JasperEngine: Engine ready:" "$DIR/logcat.txt"; }; then
                    # frames of the first view before it goes
                    sleep 5
                    views="$(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true)"
                    log "view loss: Home, then a trim-memory call (COMPLETE), then the launcher"
                    adb shell input keyevent KEYCODE_HOME
                    sleep 4
                    adb shell am send-trim-memory "$PACKAGE" COMPLETE > "$DIR/trim-memory.txt" 2>&1 || true
                    sleep 4
                    adb shell monkey -p "$PACKAGE" -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
                    start=$SECONDS
                    while true; do
                        sleep 2
                        adb logcat -d -v tag > "$DIR/logcat.txt"
                        (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) > views )) && break
                        (( SECONDS - start > TIMEOUT )) && break
                    done
                    if (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) > views )); then
                        viewloss="found        a new view after the return (I/JasperEngine: Graphics:)"
                    else
                        viewloss="MISSING      a new view after the return (I/JasperEngine: Graphics:; trim-memory: $(tr -d "\r\n" < "$DIR/trim-memory.txt"))"
                    fi
                else
                    viewloss="MISSING      the ready line of the engine before the view loss"
                fi
            fi
            start=$SECONDS
            while true; do
                adb logcat -d -v tag > "$DIR/logcat.txt"
                adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                if grep -q . "$DIR/expect.txt" && check > /dev/null; then break; fi
                [[ -n "$crashes" ]] && break
                (( SECONDS - start > WAIT )) && break
                sleep 2
            done
            # what the screen shows now: with --golden, at least 30 frames after the ready line
            adb exec-out screencap -p > "$DIR/$SHOT" 2>/dev/null || true
            rotationchecked=""
            if [[ "$ROTATION_CHECK" == 1 && -z "$crashes" ]]; then
                adb shell settings put system accelerometer_rotation 0
                : > "$DIR/rotation-check.txt"
                # Compare timestamped lines in this process only: an earlier turn on the cold
                # start or another instance of the activity can have exactly the values we want.
                rotation_pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r" || true)"
                read_rotation() {
                    adb logcat -d -v threadtime --pid="$rotation_pid" -s JasperEngine:V > "$DIR/rotation.log"
                    native="$(grep -F "[android] display rotation " "$DIR/rotation.log" | tail -1 || true)"
                    view="$(grep -F "[CPPCUBE] view " "$DIR/rotation.log" | tail -1 || true)"
                }
                rotationchecked="MISSING      a running $PACKAGE for the rotation check"
                if [[ -n "$rotation_pid" ]]; then
                    read_rotation
                    for turn in 1 3 0; do
                        degrees=$((turn * 90))
                        # ScreenOrientation on the portrait-native emulator: LandscapeLeft, LandscapeRight, Portrait.
                        case "$turn" in 1) orientation=3 ;; 3) orientation=4 ;; 0) orientation=1 ;; esac
                        pattern="view ([1-9][0-9]*)x([1-9][0-9]*) orientation $orientation$"
                        old_native="$native"
                        old_view="$view"
                        adb shell settings put system user_rotation "$turn"
                        start=$SECONDS
                        while true; do
                            system="$(adb shell dumpsys window displays | grep -m1 -oE "mRotation=(ROTATION_)?[0-9]+" | grep -oE "[0-9]+$" || true)"
                            if [[ -n "$system" ]] && (( system < 4 )); then system=$((system * 90)); fi
                            read_rotation
                            if [[ "$system" == "$degrees" && "$native" != "$old_native" && "$native" == *"[android] display rotation $degrees" &&
                                  "$view" != "$old_view" && "$view" =~ $pattern ]] &&
                               (( turn == 0 ? BASH_REMATCH[1] < BASH_REMATCH[2] : BASH_REMATCH[1] > BASH_REMATCH[2] )); then
                                rotationchecked="found        Android, engine and CppCube agreed on 90, 270 and 0 degrees"
                                break
                            fi
                            if (( SECONDS - start >= TIMEOUT )); then
                                rotationchecked="MISSING      rotation $degrees (system: ${system:-unknown}, engine: ${native:-none}, game: ${view:-none})"
                                break
                            fi
                            sleep 1
                        done
                        echo "turn $turn: system $system, engine: $native, game: $view" >> "$DIR/rotation-check.txt"
                        [[ "$rotationchecked" == found* ]] || { adb shell settings put system user_rotation 0; break; }
                    done
                fi
                adb logcat -d -v tag > "$DIR/logcat.txt"
                adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
            fi
            # an activity relaunched in the same process: the engine starts again in it
            relaunched=""
            if [[ "$RELAUNCH" == 1 && -z "$crashes" ]]; then
                views="$(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true)"
                pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                log "relaunching the activity in the same process (font scale 1.15)"
                adb shell settings put system font_scale 1.15
                start=$SECONDS
                while true; do
                    sleep 2
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                    crashes="$(grep -E "FATAL EXCEPTION|Fatal signal|>>> $PACKAGE <<<" "$DIR/logcat-full.txt" | head -10 || true)"
                    [[ -n "$crashes" ]] && break
                    (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) > views )) && break
                    (( SECONDS - start > TIMEOUT )) && break
                done
                # frames of the new instance before the checks
                [[ -z "$crashes" ]] && sleep 10
                adb shell settings put system font_scale 1.0
                after="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                if (( $(grep -c "I/JasperEngine: Graphics:" "$DIR/logcat.txt" || true) <= views )); then
                    relaunched="MISSING      a new view after the relaunch (I/JasperEngine: Graphics:)"
                elif [[ -z "$after" ]]; then
                    relaunched="NOT RUNNING  $PACKAGE after the relaunch"
                elif [[ "$after" != "$pid" ]]; then
                    relaunched="MISSING      a relaunch in the same process (pid $pid became $after)"
                else
                    relaunched="found        relaunched in process $pid: a new view, still running"
                fi
            fi
            # the system language changed while the game runs: its game language follows
            localechanged=""
            if [[ -n "$LOCALE_CHANGE" && -z "$crashes" ]]; then
                wanted="[Localization] language ${LOCALE_CHANGE%%-*}"
                log "changing the system language to $LOCALE_CHANGE"
                # the system list where the image has the command; else the locales of the app
                # (Android 13+), which reach the running activity as the same configuration change
                if ! adb shell cmd locale set-system-locales "$LOCALE_CHANGE" > "$DIR/locale.txt" 2>&1 ||
                   grep -qiE "unknown|error|exception" "$DIR/locale.txt"; then
                    adb shell cmd locale set-app-locales "$PACKAGE" --locales "$LOCALE_CHANGE" >> "$DIR/locale.txt" 2>&1 || true
                fi
                start=$SECONDS
                localechanged="MISSING      \"$wanted\" after the system language became $LOCALE_CHANGE"
                while (( SECONDS - start <= TIMEOUT )); do
                    sleep 2
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    if grep -qF "$wanted" "$DIR/logcat.txt"; then
                        localechanged="found        $wanted (the system language became $LOCALE_CHANGE in the same run)"
                        break
                    fi
                done
                adb shell cmd locale set-system-locales en-US >/dev/null 2>&1 || true
                adb shell cmd locale set-app-locales "$PACKAGE" --locales "" >/dev/null 2>&1 || true
            fi
            adb logcat -d -v tag > "$DIR/logcat.txt"
            adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
            imechecked=""
            if [[ -n "$IME_EDITOR_INFO" ]]; then
                if [[ ! -s "$DIR/ime.txt" ]]; then
                    imechecked="MISSING      dumpsys input_method (no line contained: $IME_AFTER)"
                elif grep -qF -- "$IME_EDITOR_INFO" "$DIR/ime.txt"; then
                    imechecked="found        $(grep -F -m1 -- "$IME_EDITOR_INFO" "$DIR/ime.txt" | sed "s/^ *//")"
                else
                    imechecked="MISSING      $IME_EDITOR_INFO in dumpsys input_method (ime.txt: $(grep -m2 -E "inputType=" "$DIR/ime.txt" | sed "s/^ *//" | tr "\n" " "))"
                fi
            fi

            result=0
            : > "$DIR/result.txt"
            if [[ "$EXPECT_NATIVE_CRASH" == 1 ]]; then
                # debuggerd writes after the first fatal log line; wait for the report and
                # tombstone rather than ending the test when the signal is first observed.
                for attempt in $(seq 1 30); do
                    adb logcat -d -v tag > "$DIR/logcat.txt"
                    adb logcat -d -v threadtime > "$DIR/logcat-full.txt"
                    adb shell run-as "$PACKAGE" find files -name crash.txt > "$DIR/crash-paths.txt" 2>/dev/null || true
                    adb shell ls /data/tombstones > "$DIR/tombstones.txt" 2>/dev/null || true
                    if grep -q "JASPERENGINE CRASH:" "$DIR/logcat.txt" && grep -q "crash.txt" "$DIR/crash-paths.txt" &&
                       grep -q tombstone_ "$DIR/tombstones.txt"; then break; fi
                    sleep 1
                done
                REPORT_PATH="$(head -1 "$DIR/crash-paths.txt" | tr -d "\r")"
                if [[ -n "$REPORT_PATH" ]]; then
                    adb exec-out run-as "$PACKAGE" cat "$REPORT_PATH" > "$DIR/crash-report.txt" 2>/dev/null || true
                fi
                # An aosp_atd image runs adbd as root. Preserve the OS artifact too, so the
                # package and faulting thread can be checked against our saved report.
                adb pull /data/tombstones "$DIR/tombstones" >/dev/null 2>&1 || true
                if grep -q "JASPERENGINE CRASH:" "$DIR/logcat.txt" && grep -q "signal:" "$DIR/crash-report.txt" &&
                   grep -q "^#0 libjasperengine-android.so+0x" "$DIR/crash-report.txt" &&
                   grep -R -q "$PACKAGE" "$DIR/tombstones"; then
                    echo "found        engine report and debuggerd tombstone" >> "$DIR/result.txt"
                else
                    echo "MISSING      engine report, game-module frame or matching debuggerd tombstone" >> "$DIR/result.txt"
                    result=1
                fi
            fi
            # A native fault can be observed before our logcat lines have been collected.
            # Check the final snapshot after the report/tombstone wait, not the early one.
            check >> "$DIR/result.txt" || result=1
            if [[ -n "$relaunched" ]]; then
                echo "$relaunched" >> "$DIR/result.txt"
                [[ "$relaunched" == found* ]] || result=1
            fi
            if [[ -n "$viewloss" ]]; then
                echo "$viewloss" >> "$DIR/result.txt"
                [[ "$viewloss" == found* ]] || result=1
            fi
            if [[ -n "$taskrelaunched" ]]; then
                echo "$taskrelaunched" >> "$DIR/result.txt"
                [[ "$taskrelaunched" == found* ]] || result=1
            fi
            if [[ -n "$rotationchecked" ]]; then
                echo "$rotationchecked" >> "$DIR/result.txt"
                [[ "$rotationchecked" == found* ]] || result=1
            fi
            if [[ -n "$quitrelaunched" ]]; then
                echo "$quitrelaunched" >> "$DIR/result.txt"
                [[ "$quitrelaunched" == found* ]] || result=1
            fi
            if [[ -n "$processstays" ]]; then
                echo "$processstays" >> "$DIR/result.txt"
                [[ "$processstays" == found* ]] || result=1
            fi
            while IFS= read -r once; do
                [[ -z "$once" ]] && continue
                n="$(grep -c -F -- "$once" "$DIR/logcat.txt" || true)"
                if (( n > 1 )); then echo "MORE THAN ONCE $n lines contain: $once" >> "$DIR/result.txt"; result=1; fi
            done < "$OUT/once.txt"
            if [[ -n "$notifyleft" ]]; then
                echo "$notifyleft" >> "$DIR/result.txt"
                [[ "$notifyleft" == found* ]] || result=1
            fi
            if [[ -n "$localechanged" ]]; then
                echo "$localechanged" >> "$DIR/result.txt"
                [[ "$localechanged" == found* ]] || result=1
            fi
            if [[ -n "$imechecked" ]]; then
                echo "$imechecked" >> "$DIR/result.txt"
                [[ "$imechecked" == found* ]] || result=1
            fi
            # no expectation (--no-ready): the app must at least still be running after its seconds
            if [[ "$EXPECT_NATIVE_CRASH" != 1 ]] && ! grep -q . "$DIR/expect.txt" &&
               [[ -z "$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")" ]]; then
                echo "NOT RUNNING  $PACKAGE exited within ${WAIT}s" >> "$DIR/result.txt"
                result=1
            fi
            while IFS= read -r forbidden; do
                [[ -z "$forbidden" ]] && continue
                hit="$(grep -F -- "$forbidden" "$DIR/logcat.txt" | head -1 || true)"
                if [[ -n "$hit" ]]; then echo "FORBIDDEN    $hit" >> "$DIR/result.txt"; result=1; fi
            done < "$OUT/forbid.txt"
            gles="$(grep -E -- "$GLES_ERRORS" "$DIR/logcat.txt" | head -10 || true)"
            if [[ -n "$gles" ]]; then
                echo "$gles" | sed "s/^/GLES ERROR   /" >> "$DIR/result.txt"
                result=1
            fi
            if [[ "$EXPECT_NATIVE_CRASH" != 1 && -n "$crashes" ]]; then
                echo "$crashes" | sed "s/^/CRASH        /" >> "$DIR/result.txt"
                result=1
            fi
            if (( result )); then
                # where the app is: the native stack of every thread (a hang loading the library, in
                # JNI_OnLoad, in a static constructor...)
                pid="$(adb shell pidof "$PACKAGE" 2>/dev/null | tr -d "\r")"
                if [[ -n "$pid" ]]; then
                    # (debuggerd wants root: the emulator images are userdebug builds)
                    adb root >/dev/null 2>&1 && adb wait-for-device || true
                    adb shell debuggerd -b "$pid" > "$DIR/stacks.txt" 2>&1 || true
                    echo "STACKS       the app (pid $pid) is still running: its threads are in stacks.txt" >> "$DIR/result.txt"
                else
                    echo "NO PROCESS   $PACKAGE is not running" >> "$DIR/result.txt"
                fi
                echo FAIL >> "$DIR/result.txt"
            else
                echo PASS >> "$DIR/result.txt"
            fi
            sed "s/^/android-emulator-test: ${SCENE:+[$SCENE] }/" "$DIR/result.txt"
            return $result
        }

        failed=0
        if [[ -z "$SCENES" ]]; then
            SCENE="" DIR="$OUT" SHOT=screen.png
            run || failed=1
        else
            for SCENE in $SCENES; do
                DIR="$OUT/$SCENE" SHOT="$SCENE.png"
                run || failed=1
            done
        fi
        exit $failed
    ' || status=$?

# the screenshots against their goldens (the content check first: a black or clear-colour-only
# screen fails whatever the golden says)
if [[ -n "$GOLDEN" && $status -ne 2 ]]; then
    if (( ${#SCENES[@]} )); then
        shots=()
        for scene in "${SCENES[@]}"; do shots+=("$scene:$ROOT/$OUT/$scene/$scene.png"); done
    else
        shots=("screen:$ROOT/$OUT/screen.png")
    fi
    for shot in "${shots[@]}"; do
        name="${shot%%:*}"; png="${shot#*:}"
        dir="$(dirname "$png")"
        if [[ ! -s "$png" ]]; then
            echo "SCREEN       no screenshot for $name" | tee -a "$dir/result.txt" | sed "s/^/android-emulator-test: [$name] /"
            status=1
            continue
        fi
        screen_status=0
        python3 "$ROOT/tools/android-screen-check.py" "$png" --golden "$GOLDEN/$name.png" > "$dir/screen-check.txt" || screen_status=$?
        sed "s/^/SCREEN       /" "$dir/screen-check.txt" >> "$dir/result.txt"
        sed "s/^/android-emulator-test: [$name] SCREEN /" "$dir/screen-check.txt"
        if (( screen_status )); then
            echo "FAIL (screen)" >> "$dir/result.txt"
            (( status == 0 )) && status=1
        fi
    done
fi

# --shaders-shipped without a golden: the screen's content check alone (the golden check makes it too)
if (( SHADERS_SHIPPED )) && [[ -z "$GOLDEN" && $status -ne 2 ]]; then
    shots=()
    if (( ${#SCENES[@]} )); then
        for scene in "${SCENES[@]}"; do shots+=("$ROOT/$OUT/$scene/$scene.png"); done
    else
        shots=("$ROOT/$OUT/screen.png")
    fi
    for png in "${shots[@]}"; do
        dir="$(dirname "$png")"
        screen_status=0
        if [[ -s "$png" ]]; then
            python3 "$ROOT/tools/android-screen-check.py" "$png" > "$dir/screen-check.txt" || screen_status=$?
        else
            echo "no screenshot $(basename "$png")" > "$dir/screen-check.txt"
            screen_status=1
        fi
        sed "s/^/SCREEN       /" "$dir/screen-check.txt" >> "$dir/result.txt"
        sed "s/^/android-emulator-test: SCREEN /" "$dir/screen-check.txt"
        if (( screen_status )); then
            echo "FAIL (screen)" >> "$dir/result.txt"
            (( status == 0 )) && status=1
        fi
    done
fi

# the survivor of --task-relaunch draws: its screenshot is not blank
if [[ -n "$TASK_RELAUNCH" && $status -ne 2 ]]; then
    dirs=("$ROOT/$OUT")
    if (( ${#SCENES[@]} )); then dirs=(); for scene in "${SCENES[@]}"; do dirs+=("$ROOT/$OUT/$scene"); done; fi
    for dir in "${dirs[@]}"; do
        check_status=0
        if [[ -s "$dir/task-relaunch.png" ]]; then
            if [[ "${TASK_RELAUNCH##* }" == clear-task ]]; then
                # the game started again in the survivor: its screen is the cold start's first scene (pngdiff,
                # the golden check's tolerance); the cold screenshot is that golden (scaled, written first)
                if python3 "$ROOT/tools/android-screen-check.py" "$dir/cold.png" --golden "$dir/cold-golden.png" --update --min-detail 0.005 \
                    > "$dir/cold-check.txt" 2>&1; then
                    JASPER_UPDATE_GOLDEN=0 python3 "$ROOT/tools/android-screen-check.py" "$dir/task-relaunch.png" --golden "$dir/cold-golden.png" --min-detail 0.005 \
                        > "$dir/task-relaunch-check.txt" || check_status=$?
                else
                    cp "$dir/cold-check.txt" "$dir/task-relaunch-check.txt"
                    check_status=1
                fi
            else
                # (the running game kept its state: no cold picture to match; a game may draw little over
                # black, a field and a button are 1.5%; a dead window draws nothing)
                python3 "$ROOT/tools/android-screen-check.py" "$dir/task-relaunch.png" --min-detail 0.005 > "$dir/task-relaunch-check.txt" || check_status=$?
            fi
        else
            echo "no screenshot after the relaunch" > "$dir/task-relaunch-check.txt"; check_status=1
        fi
        sed "s/^/SURVIVOR     /" "$dir/task-relaunch-check.txt" | tee -a "$dir/result.txt" | sed "s/^/android-emulator-test: /"
        if (( check_status )); then echo "FAIL (survivor screen)" >> "$dir/result.txt"; (( status == 0 )) && status=1; fi
    done
fi

# the game relaunched in a new process after its quit starts again: its screen is the first run's
# (the cold screenshot is that golden, scaled and written first; the golden check's tolerance)
if [[ "$QUIT_RELAUNCH" == new-process && $status -ne 2 ]]; then
    dirs=("$ROOT/$OUT")
    if (( ${#SCENES[@]} )); then dirs=(); for scene in "${SCENES[@]}"; do dirs+=("$ROOT/$OUT/$scene"); done; fi
    for dir in "${dirs[@]}"; do
        check_status=0
        if [[ -s "$dir/quit-cold.png" && -s "$dir/quit-relaunch.png" ]]; then
            python3 "$ROOT/tools/android-screen-check.py" "$dir/quit-cold.png" --golden "$dir/quit-cold-golden.png" --update --min-detail 0.005 \
                > "$dir/quit-cold-check.txt" 2>&1 || true
            python3 "$ROOT/tools/android-screen-check.py" "$dir/quit-relaunch.png" --golden "$dir/quit-cold-golden.png" --min-detail 0.005 \
                > "$dir/quit-relaunch-check.txt" || check_status=$?
        else
            echo "no screenshot before the quit or after the relaunch" > "$dir/quit-relaunch-check.txt"; check_status=1
        fi
        sed "s/^/RELAUNCHED   /" "$dir/quit-relaunch-check.txt" | tee -a "$dir/result.txt" | sed "s/^/android-emulator-test: /"
        if (( check_status )); then echo "FAIL (relaunched screen)" >> "$dir/result.txt"; (( status == 0 )) && status=1; fi
    done
fi

if (( ${#SCENES[@]} )); then
    for scene in "${SCENES[@]}"; do
        echo "$scene: $(grep -E "^(PASS|FAIL)" "$ROOT/$OUT/$scene/result.txt" 2>/dev/null | tr "\n" " ")"
    done > "$ROOT/$OUT/result.txt"
fi
echo "android-emulator-test: $( (( status == 0 )) && echo PASS || echo FAIL)"
echo "android-emulator-test: results in $OUT (logcat.txt, logcat-full.txt, the screenshots, emulator.log, result.txt, stacks.txt on a failure${SCENES[*]+; per scene in $OUT/<scene>/})"
exit $status
