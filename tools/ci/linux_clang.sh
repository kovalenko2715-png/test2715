#!/usr/bin/env bash
# The linux-clang lane of .github/workflows/ci.yml (docs/specs/S102-prebuilt-engine-library.md §10): the Linux
# players' configuration (the full variant, so every module, release) built with the pinned Linux toolchain
# (R18: Clang, lld and the glibc 2.35 sysroot, which tools/build.sh players selects, R20) under WERROR=1. The
# players ship Clang's output while contributors build with GCC 11, so both stay warning-free. Then the player's
# .comment section must name Clang and LLD: a build that fell back to GCC is a red lane, not a green one.
#
#   WERROR=1 tools/ci/linux_clang.sh
#
# Writes build/players/linux-x64-glcore-release/ (and its tree under build/players-build/, removed after
# packaging). Log: build/test-results/linux-clang.log.
set -euo pipefail
# shellcheck source-path=SCRIPTDIR source=platform-common.sh
. "$(dirname "${BASH_SOURCE[0]}")/platform-common.sh"

[[ $# -eq 0 ]] || ci_usage "usage: WERROR=1 tools/ci/linux_clang.sh"
PLAYER="build/players/linux-x64-glcore-release"

clang_build() {
    [[ "${WERROR:-0}" == 1 ]] || { echo "FAIL: linux-clang builds with WERROR=1 (warnings are errors)"; return 1; }
    # a game's second Ninja build with nothing changed does nothing (#1131); it needs the image's toolchain, so the
    # lint lane's host skips it, and here a skip is a failure
    local rebuild
    rebuild="$("$ROOT/tools/build.sh" exec linux python3 -I tools/toolchains/test_linux_toolchain.py -v NinjaRebuildTest 2>&1)" \
        || { echo "$rebuild"; echo "FAIL: NinjaRebuildTest with the pinned toolchain"; return 1; }
    echo "$rebuild"
    grep -q '\.\.\. ok$' <<< "$rebuild" || { echo "FAIL: NinjaRebuildTest did not run with the pinned toolchain"; return 1; }
    rm -rf "$PLAYER"
    PLAYER_FLAVOURS=release PLAYER_BACKENDS=glcore PLAYER_VARIANTS=full WERROR=1 "$ROOT/tools/build.sh" players
    local binary
    for binary in "$PLAYER/files/jasperengine-player" "$PLAYER/symbols/jasperengine-player.debug"; do
        [[ -f "$binary" ]] || { echo "FAIL: no $binary: the players build made no runtime"; return 1; }
    done
    # (readelf from the image: the host may have none)
    local comment
    comment="$("$ROOT/tools/build.sh" exec linux readelf -p .comment "$PLAYER/symbols/jasperengine-player.debug")"
    echo "$comment"
    grep -q 'clang version' <<< "$comment" \
        || { echo "FAIL: the player's .comment names no Clang: it was not built with the pinned toolchain (R18, R20)"; return 1; }
    grep -q 'Linker: LLD' <<< "$comment" \
        || { echo "FAIL: the player's .comment names no LLD: it was not linked with the pinned toolchain's lld (R18)"; return 1; }
    echo "ok: the full Linux player built with Clang and LLD, warnings as errors"
}

ci_logged linux-clang clang_build
