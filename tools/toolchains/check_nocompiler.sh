#!/usr/bin/env bash
# AC4 of docs/specs/S102-prebuilt-engine-library.md: a Linux player built in a container with no system compiler
# at all (tools/toolchains/nocompiler/Dockerfile), with only the pinned toolchain, which proves the sysroot holds
# everything the engine's Linux link needs. The runtime goes into <players-dir> like tools/build.sh players'.
#
#   tools/toolchains/check_nocompiler.sh [--player-cli] <toolchain dir> [<backend> [<flavour> [<variant> [<players-dir>]]]]
#       [-- <cmake args>...]
#
#   toolchain dir  an install of the description file's toolchain (linux_toolchain.py install)
#   defaults       glcore release full build/players-nocompiler
#   --player-cli   then, in the same container, the editor (tools/build.sh linux's install) builds
#                  tools/fixtures/unified-lighting with that player and runs it to its golden frame
#                  (tools/ci/test_player_cli.py --only linux)
#   cmake args     added to the player's configure (e.g. -DJASPERENGINE_WARNINGS=ON -DJASPERENGINE_WERROR=ON)
# JOBS caps the build's parallelism.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PLAYER_CLI=0
[[ "${1:-}" == --player-cli ]] && { PLAYER_CLI=1; shift; }
POSITIONAL=()
while [[ $# -gt 0 && "$1" != -- ]]; do POSITIONAL+=("$1"); shift; done
[[ "${1:-}" == -- ]] && shift
CMAKE_ARGS="$*"
[[ ${#POSITIONAL[@]} -ge 1 && -d "${POSITIONAL[0]}" ]] || { sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
TOOLCHAIN="$(cd "${POSITIONAL[0]}" && pwd)"
BACKEND="${POSITIONAL[1]:-glcore}" FLAVOUR="${POSITIONAL[2]:-release}" VARIANT="${POSITIONAL[3]:-full}" PLAYERS="${POSITIONAL[4]:-build/players-nocompiler}"
# on the runtime image of tools/build.sh, tagged as it tags it
RUNTIME="jasperengine/runtime-build:$("$ROOT/tools/build.sh" image-tag runtime)"
docker build -q -t "$RUNTIME" -f "$ROOT/docker/runtime.Dockerfile" "$ROOT/docker" >/dev/null
IMAGE="$(docker build -q --build-arg "BASE=$RUNTIME" -t jasperengine/nocompiler -f "$ROOT/tools/toolchains/nocompiler/Dockerfile" "$ROOT/tools/toolchains/nocompiler")"
mkdir -p "$ROOT/build"
JOBS_FLAG=()
[[ -n "${JOBS:-}" ]] && JOBS_FLAG=(--jobs "$JOBS")
LLVM_VERSION="$(python3 -I -c 'import json, sys; print(json.load(open(sys.argv[1]))["llvm_version"])' "$ROOT/tools/toolchains/linux-clang.json")"
# (the script reads its values from the environment: no quoting of them into it)
docker run --rm --user "$(id -u):$(id -g)" -v /etc/passwd:/etc/passwd:ro -v /etc/group:/etc/group:ro \
    -v "$ROOT:/src" -v "$TOOLCHAIN:/toolchain:ro" -w /src \
    -e JASPER_LINUX_TOOLCHAIN_DIR=/toolchain -e HOME=/tmp -e "BACKEND=$BACKEND" -e "FLAVOUR=$FLAVOUR" -e "VARIANT=$VARIANT" \
    -e "PLAYERS=$PLAYERS" -e "PLAYER_CLI=$PLAYER_CLI" -e "LLVM_VERSION=$LLVM_VERSION" -e "JOBS_ARGS=${JOBS_FLAG[*]}" -e "CMAKE_ARGS=$CMAKE_ARGS" \
    "$IMAGE" bash -euo pipefail -c '
        for tool in gcc g++ cc c++ cpp as ld; do
            if command -v "$tool"; then echo "check_nocompiler: $tool is installed: not the container AC4 needs" >&2; exit 1; fi
        done
        echo "check_nocompiler: no system compiler, assembler or linker; building with $(/toolchain/bin/clang --version | head -1)"
        tree="build/players-build/nocompiler-linux-x64-$BACKEND-$FLAVOUR-$VARIANT"
        rm -rf "$tree"
        tools/players/build_linux_player.sh $JOBS_ARGS --variant "$VARIANT" "$BACKEND" "$FLAVOUR" "$tree" "$PLAYERS" -- $CMAKE_ARGS
        # the compiler and linker that made it: the pinned Clang and lld (the start files of the
        # sysroot, glibc and libgcc, keep their own GCC lines)
        comment="$(/toolchain/bin/llvm-readelf -p .comment "$tree/jasperengine-player")"
        echo "$comment"
        grep -q "clang version $LLVM_VERSION" <<< "$comment"
        grep -q "Linker: LLD" <<< "$comment"
        rm -rf "$tree"
        if [[ "$PLAYER_CLI" == 1 ]]; then
            python3 -I tools/ci/test_player_cli.py --only linux --backends "$BACKEND" --players "$PLAYERS" --out build/player-cli-nocompiler
        fi
    '
echo "check_nocompiler: built $PLAYERS/linux-x64-$BACKEND-$FLAVOUR with only the pinned toolchain"
