#!/usr/bin/env bash
# The iOS leg of tools/ci/enginelib_link.py (docs/specs/S102-prebuilt-engine-library.md AC3, R9, R19): the Xcode
# project the editor exported for a C++-script game (its source export: the "JasperEngine iOS" target, which has no
# shared scheme; else the project's first scheme), built for the simulator with xcodebuild into fresh derived data
# (so its log's CompileC lines are every unit it compiled), then run on a simulator device of this script's own
# until the engine's `Engine ready:` line, with a screenshot.
#
#   tools/ci/enginelib_ios.sh build <game output dir> <xcodebuild log>
#   tools/ci/enginelib_ios.sh run <game output dir> <screenshot.png>
#
# Xcode: DEVELOPER_DIR, which the nightly's iOS job pins to Xcode 27.0 (tools/ci/xcode_pin.sh XCODE_PIN_FOR=ios). Exit 0 when
# it built (ran to its ready line), 1 when not, 2 on usage.
set -euo pipefail
[[ $# -eq 3 && ( "$1" == build || "$1" == run ) ]] || { sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
MODE="$1" OUT="$2" ARG="$3"
fail() { echo "FAIL: $*" >&2; exit 1; }

# (a source export's is under workspaces/xcode, beside the engine tree's own projects)
project="$(find "$OUT/workspaces/xcode" -maxdepth 1 -name '*.xcodeproj' -type d 2>/dev/null | head -n 1)"
[[ -n "$project" ]] || project="$(find "$OUT" -maxdepth 3 -name '*.xcodeproj' -type d | head -n 1)"
[[ -n "$project" ]] || fail "no Xcode project under $OUT"
derived="$OUT/derived-data"

if [[ "$MODE" == build ]]; then
    rm -rf "$derived"
    if xcodebuild -list -json -project "$project" | python3 -c 'import json, sys; sys.exit("JasperEngine iOS" not in json.load(sys.stdin)["project"]["targets"])'; then
        # (a target build: its products and intermediates where a scheme build's derived data has them)
        xcodebuild -project "$project" -target "JasperEngine iOS" -configuration Release -sdk iphonesimulator \
            SYMROOT="$derived/Build/Products" OBJROOT="$derived/Build/Intermediates.noindex" CODE_SIGNING_ALLOWED=NO build \
            > "$ARG" 2>&1 || { tail -n 60 "$ARG"; fail "xcodebuild"; }
    else
        scheme="$(xcodebuild -list -json -project "$project" | python3 -c 'import json, sys; print(json.load(sys.stdin)["project"]["schemes"][0])')"
        xcodebuild -project "$project" -scheme "$scheme" -configuration Release -sdk iphonesimulator -destination 'generic/platform=iOS Simulator' \
            -derivedDataPath "$derived" CODE_SIGNING_ALLOWED=NO build > "$ARG" 2>&1 || { tail -n 60 "$ARG"; fail "xcodebuild"; }
    fi
    echo "ok: xcodebuild built $(basename "$project") for the simulator ($(grep -c '^CompileC ' "$ARG" || true) units compiled)"
    exit 0
fi

APP="$(find "$derived/Build/Products" -maxdepth 2 -name '*.app' -type d | head -n 1)"
[[ -n "$APP" ]] || fail "no .app under $derived (build first)"
BUNDLE="$(plutil -extract CFBundleIdentifier raw "$APP/Info.plist")"
EXECUTABLE="$(plutil -extract CFBundleExecutable raw "$APP/Info.plist")"
# the newest iOS runtime and an iPhone it supports (the newest device type of all may need another runtime:
# "Incompatible device")
read -r RUNTIME DEVICE_TYPE < <(xcrun simctl list runtimes -j | python3 -c "
import json, sys
ios = [r for r in json.load(sys.stdin)['runtimes'] if r['platform'] == 'iOS' and r['isAvailable']]
phones = [t for t in (ios[-1].get('supportedDeviceTypes') or []) if t.get('productFamily') == 'iPhone'] if ios else []
print(ios[-1]['identifier'] if ios else '', phones[-1]['identifier'] if phones else '')")
[[ -n "$RUNTIME" ]] || fail "no iOS simulator runtime in this Xcode"
[[ -n "$DEVICE_TYPE" ]] || fail "the iOS runtime $RUNTIME supports no iPhone"
UDID="$(xcrun simctl create "je-enginelib-$$" "$DEVICE_TYPE" "$RUNTIME")"
LOGS="$(dirname "$ARG")"
LOG_STREAM=""
cleanup() {
    [[ -n "$LOG_STREAM" ]] && kill "$LOG_STREAM" >/dev/null 2>&1 || true
    xcrun simctl shutdown "$UDID" >/dev/null 2>&1 || true
    xcrun simctl delete "$UDID" >/dev/null 2>&1 || true
}
trap cleanup EXIT
xcrun simctl boot "$UDID"
xcrun simctl bootstatus "$UDID" -b > "$LOGS/simulator-boot.log" 2>&1 || fail "the simulator did not boot"
xcrun simctl install "$UDID" "$APP" || fail "simctl install"
# the engine logs to the unified log on iOS (AppleLogSink)
xcrun simctl spawn "$UDID" log stream --level info --style compact --predicate "process == \"$EXECUTABLE\"" > "$LOGS/game-log.txt" 2>&1 &
LOG_STREAM=$!
sleep 2
# the engine prints its ready line only when asked (JASPERENGINE_READY_SIGNAL); the app's environment comes from SIMCTL_CHILD_
SIMCTL_CHILD_JASPERENGINE_READY_SIGNAL=1 xcrun simctl launch "$UDID" "$BUNDLE" > "$LOGS/launch.txt" 2>&1 || { cat "$LOGS/launch.txt"; fail "simctl launch"; }
waited=0
until grep -qs "Engine ready:" "$LOGS/game-log.txt"; do
    sleep 2
    waited=$((waited + 2))
    (( waited <= 300 )) || { tail -n 30 "$LOGS/game-log.txt" || true; fail "no 'Engine ready:' line after ${waited}s"; }
done
echo "ok: the engine is ready after ${waited}s: $(grep -m1 'Engine ready:' "$LOGS/game-log.txt" | sed 's/.*Engine ready/Engine ready/')"
sleep 5
# a shot of the screen holds what the system draws over the game too: a new simulator's notification banner ("Ready for
# Apple Intelligence") covered 8 % of one. The game's frame holds still and a banner goes: shots 6 s apart until two
# agree by AC6's bar (S30 AC5's), the later one kept
shoot() { xcrun simctl io "$UDID" screenshot "$1" > "$LOGS/screenshot.txt" 2>&1 || { cat "$LOGS/screenshot.txt"; fail "simctl io screenshot"; }; }
shoot "$ARG"
for try in 1 2 3 4 5; do
    sleep 6
    shoot "$LOGS/screenshot-next.png"
    if python3 -I "$(dirname "${BASH_SOURCE[0]}")/../mcp/pngdiff.py" "$ARG" "$LOGS/screenshot-next.png" --tolerance 8 --max-fraction 0.002 > "$LOGS/screenshot-still.txt"; then
        break
    fi
    mv "$LOGS/screenshot-next.png" "$ARG"
    (( try < 5 )) || fail "the screen did not hold still over 6 shots, 6 s apart ($(cat "$LOGS/screenshot-still.txt"))"
done
rm -f "$LOGS/screenshot-next.png"
