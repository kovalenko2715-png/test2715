#!/usr/bin/env bash
# The nightly's Apple legs of the engine library archives (docs/specs/S102-prebuilt-engine-library.md AC3, AC5, AC6,
# R8, R19), with the release's macOS editor (its zip, unpacked here):
#
#   tools/ci/enginelib_apple.sh macos  <release-assets-macos dir> <archive dir> [--compare-local]
#   tools/ci/enginelib_apple.sh ios    <release-assets-macos dir> <archive dir> [--compare-local]
#   tools/ci/enginelib_apple.sh floors <release-assets-macos dir> <archive dir>
#
# macos, ios: tools/ci/enginelib_link.py under the job's DEVELOPER_DIR (Xcode 26.1.1, tools/ci/xcode_pin.sh), after
# check_enginelib.py holds the archives to their Xcode 26.1.1 record. floors (AC5): the archives linked by the newest
# Xcode the image has above 26.1.1 (none fails: AC5 needs one), then with the Command Line Tools alone: every Xcode
# moved out of /Applications (an ephemeral runner's; moved back after), DEVELOPER_DIR on the Command Line Tools,
# whose version must be 26.1.1 or newer (R8). Exit 1 on a failure, 2 on usage.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
[[ $# -ge 3 && "$1" =~ ^(macos|ios|floors)$ ]] || { sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
MODE="$1" RELEASE="$2" ARCHIVES="$3"
shift 3
fail() { echo "FAIL: $*" >&2; exit 1; }

zip="$(find "$RELEASE" -name '*-macos-universal.zip' | head -n 1)"
[[ -n "$zip" ]] || fail "no *-macos-universal.zip in $RELEASE"
where="$ROOT/build/enginelib-editor"
rm -rf "$where" && mkdir -p "$where"
ditto -x -k "$zip" "$where"
EDITOR="$where/JasperEngine.app/Contents/MacOS/JasperEngine"
[[ -x "$EDITOR" ]] || fail "no editor binary at $EDITOR"
tools/ci/enginelib_check.sh --no-coverage "$ARCHIVES"

if [[ "$MODE" != floors ]]; then
    python3 tools/ci/enginelib_link.py --platform "$MODE" --editor "$EDITOR" --archives "$ARCHIVES" "$@"
    exit 0
fi

# AC5: a newer Xcode than the archives' 26.1.1
newest="" newest_version=""
for app in /Applications/Xcode*.app; do
    [[ -d "$app/Contents/Developer" ]] || continue
    version="$(DEVELOPER_DIR="$app/Contents/Developer" xcodebuild -version 2>/dev/null | sed -n 's/^Xcode //p' | head -n 1)"
    [[ -n "$version" ]] || continue
    newer="$(python3 -c "import sys; v=lambda s: tuple(int(x) for x in s.split('.')); print(int(v(sys.argv[1]) > v('26.1.1')))" "$version")"
    if [[ "$newer" == 1 ]] && { [[ -z "$newest" ]] || [[ "$(printf '%s\n%s\n' "$newest_version" "$version" | sort -V | tail -n 1)" == "$version" ]]; }; then
        newest="$app" newest_version="$version"
    fi
done
[[ -n "$newest" ]] || fail "no Xcode newer than 26.1.1 on this image ($(ls -d /Applications/Xcode*.app 2>/dev/null | tr '\n' ' ')): AC5 needs one"
echo "AC5: Xcode $newest_version ($newest) links the archives built with 26.1.1"
DEVELOPER_DIR="$newest/Contents/Developer" python3 tools/ci/enginelib_link.py --platform macos --editor "$EDITOR" \
    --archives "$ARCHIVES" --out "$ROOT/build/enginelib-link/newer-xcode"

# the Command Line Tools alone (R11: a macOS C++ game needs no Xcode)
clt=/Library/Developer/CommandLineTools
[[ -x "$clt/usr/bin/clang" ]] || fail "no Command Line Tools at $clt"
clt_version="$(pkgutil --pkg-info=com.apple.pkg.CLTools_Executables | sed -n 's/^version: //p')"
echo "Command Line Tools $clt_version"
python3 -c "import sys; v=lambda s: tuple(int(x) for x in s.split('.')[:3]); sys.exit(v(sys.argv[1]) < (26, 1, 1))" "$clt_version" \
    || fail "the Command Line Tools are $clt_version, below the 26.1.1 floor (R8)"
hidden=/Applications/.enginelib-hidden-xcode
sudo mkdir -p "$hidden"
# (the links too: an image's Xcode.app or Xcode_26.app is a symlink to a versioned Xcode, and one whose target moved first
# dangles, which -d does not see)
restore() { for app in "$hidden"/Xcode*.app; do [[ -e "$app" || -L "$app" ]] && sudo mv "$app" /Applications/; done; sudo rmdir "$hidden" 2>/dev/null || true; }
trap restore EXIT
for app in /Applications/Xcode*.app; do [[ -e "$app" || -L "$app" ]] && sudo mv "$app" "$hidden/"; done
if ls -d /Applications/Xcode*.app >/dev/null 2>&1; then fail "an Xcode is still in /Applications"; fi
DEVELOPER_DIR="$clt" python3 tools/ci/enginelib_link.py --platform macos --editor "$EDITOR" \
    --archives "$ARCHIVES" --out "$ROOT/build/enginelib-link/command-line-tools"
echo "ok: AC5: Xcode $newest_version and the Command Line Tools $clt_version alone link the archives"
