#!/usr/bin/env bash
# AC4 of docs/specs/S102-prebuilt-engine-library.md: the Linux archive linked with the pinned toolchain alone (R18),
# its negatives, and the toolchain's reproducible build. Run on the host (it starts the containers itself), with the
# release editor at build/linux/editor-install and the run's Linux archives:
#   1. the editor installs the pinned toolchain (`toolchains install linux`, JASPER_TOOLCHAINS_DIR), then AC3's game
#      is built against the archive in the container with no compiler, assembler or linker at all
#      (tools/toolchains/nocompiler/Dockerfile: `! command -v gcc g++ cc c++`), and run in the runtime image
#      (tools/ci/enginelib_link.py --no-run, then --run-only): the sysroot is complete;
#   2. in the Linux image (which has the system GCC), a build with each R8 toolchain rule broken stops with the
#      Linux toolchain's reason and its install command (R5, D9: a toolchain reason offers the fix, never compiles
#      the engine instead): the toolchain absent; a toolchain of another revision; and a toolchain archive with
#      one byte changed (put where the install resumes its download, the network refused) is refused with a
#      sha256 error, leaving no toolchain directory behind;
#   3. tools/toolchains/build_linux_toolchain.sh --twice --check: byte-identical archives, as the description says.
#
#   tools/ci/enginelib_ac4.sh <archive dir>
#
# GH_TOKEN for the toolchain release's archive (step 2). The images: JASPER_IMAGE_RUNTIME and JASPER_IMAGE_LINUX (the
# image action's references, which the lane pulls), else tools/build.sh's own. Results in build/enginelib-ac4/. Exit 1
# on a failure.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
[[ $# -eq 1 ]] || { sed -n '2,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
ARCHIVES="$1"
EDITOR=build/linux/editor-install/bin/jasperengine-editor
DESCRIPTION=tools/toolchains/linux-clang.json
OUT=build/enginelib-ac4
fail() { echo "FAIL: $*" >&2; exit 1; }
field() { python3 -I -c 'import json, sys; d = json.load(open(sys.argv[1])); [d := d[k] for k in sys.argv[2:]]; print(d)' "$DESCRIPTION" "$@"; }
[[ -x "$EDITOR" ]] || fail "no editor at $EDITOR"
[[ -f "$DESCRIPTION" ]] || fail "no $DESCRIPTION (R18's description file)"
NAME="$(field name)"
rm -rf "$OUT" && mkdir -p "$OUT"
# each step in its image: JASPER_DOCKER_IMAGE (the image action's last, the linux one in the lane) would run both
in_image() {  # target, command...
    local target="$1" ref
    shift
    ref="JASPER_IMAGE_$(tr '[:lower:]-' '[:upper:]_' <<< "$target")"
    if [[ -n "${!ref:-}" ]]; then JASPER_DOCKER_IMAGE="${!ref}" tools/build.sh exec "$target" "$@"
    else env -u JASPER_DOCKER_IMAGE tools/build.sh exec "$target" "$@"; fi
}

# 1. the pinned toolchain alone
in_image linux env JASPER_TOOLCHAINS_DIR="/src/$OUT/toolchains" "$EDITOR" toolchains install linux > "$OUT/install.log" 2>&1 \
    || { tail -n 30 "$OUT/install.log"; fail "toolchains install linux"; }
[[ -x "$OUT/toolchains/$NAME/bin/clang++" ]] || fail "toolchains install linux left no $OUT/toolchains/$NAME"
# on the runtime image: the lane's (a registry reference: a remote BuildKit, as Namespace's, resolves FROM there and
# never sees an image of this machine's), else one built here, as tools/toolchains/check_nocompiler.sh builds it
RUNTIME="${JASPER_IMAGE_RUNTIME:-}"
if [[ -z "$RUNTIME" ]]; then
    RUNTIME="jasperengine/runtime-build:$(tools/build.sh image-tag runtime)"
    docker build -q -t "$RUNTIME" -f docker/runtime.Dockerfile docker >/dev/null
fi
# (--load: a builder other than the docker driver keeps its result in its cache, where docker run cannot find it)
IMAGE="jasperengine/nocompiler:${RUNTIME##*:}"
docker buildx build -q --load --build-arg "BASE=$RUNTIME" -t "$IMAGE" -f tools/toolchains/nocompiler/Dockerfile tools/toolchains/nocompiler >/dev/null
docker run --rm --user "$(id -u):$(id -g)" -v "$ROOT:/src" -w /src -e HOME=/tmp "$IMAGE" bash -euo pipefail -c "
    for tool in gcc g++ cc c++; do if command -v \"\$tool\"; then echo \"FAIL: \$tool is in the no-compiler container\"; exit 1; fi; done
    python3 tools/ci/enginelib_link.py --platform linux --backend glcore --archives $ARCHIVES --toolchains-dir /src/$OUT/toolchains \
        --out /src/$OUT/no-compiler --no-run
" || fail "the archive did not link with the pinned toolchain alone"
in_image runtime python3 tools/ci/enginelib_link.py --platform linux --archives "$ARCHIVES" --out "/src/$OUT/no-compiler" --run-only \
    || fail "the game linked without a system compiler did not run"
echo "ok: linked with $NAME alone, in a container with no compiler, and ran"

# 2. the negatives (the Linux image: the system GCC is there)
blocked() {  # name, toolchains dir: a build stops with the Linux toolchain reason and its install command
    local name="$1" toolchains="$2" dir="$OUT/$1" status=0
    rm -rf "$dir" && mkdir -p "$dir" && cp -R tools/fixtures/prefab-runtime "$dir/project"
    in_image linux bash -c "cd /src/$dir && HOME=/src/$dir/home XDG_CACHE_HOME=/src/$dir/home/cache JASPER_TOOLCHAINS_DIR=/src/$toolchains \
        JASPER_ENGINE_LIBS_DIR=/src/$OUT/no-compiler/engine-libs /src/$EDITOR build --project project --platform linux --method compile \
        --engine-library auto --out game-out" > "$dir/build.log" 2>&1 || status=$?
    [[ $status != 0 ]] || { tail -n 30 "$dir/build.log"; fail "$name: the build went on (R5: a toolchain reason stops it and offers the fix)"; }
    grep -q "toolchains install linux" "$dir/build.log" || { tail -n 30 "$dir/build.log"; fail "$name: the refusal does not name 'toolchains install linux'"; }
    if grep -q "^engine_library: local" "$dir/build.log"; then fail "$name: it compiled the engine instead of offering the toolchain (R5, D9)"; fi
    echo "ok: $name: the build stops: $(grep -m1 -i 'linux toolchain' "$dir/build.log" || grep -m1 'toolchains install linux' "$dir/build.log")"
}
mkdir -p "$OUT/absent"
blocked toolchain-absent "$OUT/absent"
mkdir -p "$OUT/other-revision"
cp -R "$OUT/toolchains/$NAME" "$OUT/other-revision/${NAME%-r*}-r9999"
blocked toolchain-other-revision "$OUT/other-revision"

tampered="$OUT/tampered"
mkdir -p "$tampered/download"
file="$(field assets toolchain name)" sum="$(field assets toolchain sha256)"
[[ -n "$sum" ]] || fail "$DESCRIPTION records no sha256 of $file yet (R18: the toolchain release is not published)"
tools/ci/retry.sh gh release download "$(field release_tag)" --pattern "$file" --dir "$tampered/download" || fail "could not download $file"
mkdir -p "$tampered/toolchains/.downloads"
target="$tampered/toolchains/.downloads/${sum:0:12}-$file"
cp "$tampered/download/$file" "$target"
# one byte changed, the size kept
python3 -I -c 'import sys; p = sys.argv[1]; d = bytearray(open(p, "rb").read()); d[len(d) // 2] ^= 0xFF; open(p, "wb").write(d)' "$target"
status=0
in_image linux env JASPER_TOOLCHAINS_DIR="/src/$tampered/toolchains" https_proxy=http://127.0.0.1:9 http_proxy=http://127.0.0.1:9 \
    "$EDITOR" toolchains install linux > "$tampered/install.log" 2>&1 || status=$?
[[ $status != 0 ]] || fail "a toolchain archive with one byte changed was installed"
grep -qi "sha-\{0,1\}256" "$tampered/install.log" || { cat "$tampered/install.log"; fail "the refusal does not say sha256"; }
left="$(find "$tampered/toolchains" -mindepth 1 -maxdepth 1 \( -name 'linux-x64-clang-*' -o -name '.installing-*' \) -print)"
[[ -z "$left" ]] || fail "the refused install left $left"
echo "ok: a toolchain archive with one byte changed is refused (sha256), nothing installed"

# 3. the reproducible build (WS-C's script, which runs its own pinned container)
tools/toolchains/build_linux_toolchain.sh --out "$OUT/toolchain-build" --cache "$OUT/toolchain-cache" --twice --check \
    > "$OUT/toolchain-build.log" 2>&1 || { tail -n 40 "$OUT/toolchain-build.log"; fail "build_linux_toolchain.sh --twice --check"; }
echo "ok: the toolchain built twice, byte-identical, matching $DESCRIPTION"
echo "PASS: AC4"
