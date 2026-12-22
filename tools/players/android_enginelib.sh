#!/usr/bin/env bash
# The tree an Android engine library archive is made from (docs/specs/S102-prebuilt-engine-library.md
# R1, R14, §9): the player's own native configuration, read from the CMake tree Gradle made for one ABI
# (its NDK toolchain, ABI, platform, STL, build type, variant and GameActivity/Swappy prefab packages),
# configured again with machine-code objects (JASPERENGINE_ANDROID_THINLTO=OFF): the player's ThinLTO
# bitcode zips to more than R14's 150 MB per ABI (200 MB for x86_64, full variant). Builds only the
# archive's libraries (jasperengine-enginelib), no player and no Gradle.
#
#   tools/players/android_enginelib.sh <gradle-abi-tree> <out-tree> [-- <cmake args>...]
#
# Runs in the android build image, while Gradle's tree (.cxx/<type>/<hash>/<abi>) still exists. Then
# tools/players/package_enginelib.py --platform android --abi <abi> --build <out-tree>.
set -euo pipefail

src="${1:?the Gradle native tree of one ABI}"
out="${2:?the tree to configure}"
shift 2
[[ "${1:-}" == -- ]] && shift
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cache="$src/CMakeCache.txt"
[[ -f "$cache" ]] || { echo "android_enginelib.sh: no $cache" >&2; exit 2; }

value() { sed -n "s/^$1:[A-Z]*=//p" "$cache" | head -n 1; }
args=()
for name in CMAKE_TOOLCHAIN_FILE ANDROID_ABI ANDROID_PLATFORM ANDROID_STL ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES CMAKE_BUILD_TYPE \
        CMAKE_MAKE_PROGRAM ANDROID_NDK CMAKE_ANDROID_NDK GRAPHIC_BACKEND JASPERENGINE_PLAYER_VARIANT JASPERENGINE_DEVELOPMENT_BUILD JASPERENGINE_HTMLUI_DEBUGGER \
        game-activity_DIR games-frame-pacing_DIR CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER; do
    v="$(value "$name")"
    [[ -n "$v" ]] && args+=("-D$name=$v")
done
[[ " ${args[*]} " == *" -DANDROID_ABI="* ]] || { echo "android_enginelib.sh: $cache names no ANDROID_ABI" >&2; exit 2; }
# the CMake Gradle ran (the SDK's), else the one on PATH
CMAKE="$(value CMAKE_COMMAND)"
[[ -x "$CMAKE" ]] || CMAKE=cmake
"$CMAKE" -S "$ROOT/engine" -B "$out" -G Ninja "${args[@]}" -DJASPERENGINE_PLAYER=ON -DJASPERENGINE_ANDROID_THINLTO=OFF "$@"
"$CMAKE" --build "$out" --target jasperengine-enginelib ${JASPERENGINE_ANDROID_JOBS:+-j "$JASPERENGINE_ANDROID_JOBS"}
