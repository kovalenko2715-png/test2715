#!/usr/bin/env bash
# The Xcode every Apple archive, player and AC3 job builds with (docs/specs/S102-prebuilt-engine-library.md R19, AC5,
# §10), per platform: XCODE_PIN_FOR=macos (the default) is Xcode 26.1.1, XCODE_PIN_FOR=ios is Xcode 27.0 (the iOS 27
# SDK App Store Connect requires of iOS and iPadOS uploads from April 2027, ITMS-90725; R19's 2026-12-21 deviation).
# The job selects it with DEVELOPER_DIR; both ship on Namespace's macOS images. Nothing is installed and no Apple ID
# is used. This fails, rather than let a build use another Xcode, when DEVELOPER_DIR is not the platform's pinned one,
# when the image no longer has it, or when its xcodebuild reads another version: the floor then moves with the next
# editor release, in a PR that says so (S102 §9), and an installed editor keeps its own floor.
#
#   DEVELOPER_DIR=/Applications/Xcode_26.1.1.app/Contents/Developer tools/ci/xcode_pin.sh
#   XCODE_PIN_FOR=ios DEVELOPER_DIR=/Applications/Xcode_27.app/Contents/Developer tools/ci/xcode_pin.sh
#
# Prints the Xcode and its SDKs. XCODE_PIN_ROOT (default /Applications) is where the pinned app lives (the
# self-test's). Exit 0 when the pinned Xcode is the one selected, 1 when not, 2 on usage.
set -euo pipefail
[[ $# -eq 0 ]] || { sed -n '2,15p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
case "${XCODE_PIN_FOR:-macos}" in
    macos) XCODE_PIN=26.1.1; XCODE_APP=Xcode_26.1.1.app ;;
    ios) XCODE_PIN=27.0; XCODE_APP=Xcode_27.app ;;
    *) echo "xcode_pin: XCODE_PIN_FOR is macos or ios, not '$XCODE_PIN_FOR'" >&2; exit 2 ;;
esac
WANT="${XCODE_PIN_ROOT:-/Applications}/$XCODE_APP/Contents/Developer"
fail() { echo "FAIL: $* (S102 R19: ${XCODE_PIN_FOR:-macos} builds use Xcode $XCODE_PIN and nothing else)" >&2; exit 1; }

[[ "${DEVELOPER_DIR:-}" == "$WANT" ]] || fail "DEVELOPER_DIR is '${DEVELOPER_DIR:-}', not $WANT"
[[ -d "$DEVELOPER_DIR" ]] || fail "this image has no $WANT: Namespace dropped Xcode $XCODE_PIN, so the Apple floor moves in a PR of its own (ls /Applications: $(ls -d /Applications/Xcode*.app 2>/dev/null | tr '\n' ' '))"
version="$(xcodebuild -version 2>&1)" || fail "xcodebuild -version failed under DEVELOPER_DIR: $version"
echo "$version"
first="$(head -n 1 <<< "$version")"
[[ "$first" == "Xcode $XCODE_PIN" ]] || fail "xcodebuild -version reads '$first', not 'Xcode $XCODE_PIN'"
xcodebuild -showsdks 2>/dev/null | grep -E -- '-sdk (macosx|iphoneos|iphonesimulator)' || true
echo "ok: Xcode $XCODE_PIN at $DEVELOPER_DIR"
