#!/usr/bin/env bash
# Builds the engine and editor inside the Docker images under docker/, so the
# host only needs Docker. Output goes to build/<target>/ (git-ignored); test results
# to build/test-results/. docs/testing.md describes every suite.
#
#   tools/build.sh linux [--clean]     editor + engine sample project (Release)
#   tools/build.sh web [--clean]       engine sample project for Emscripten (WEB_THREADS=1: pthreads, build/web-threads)
#   tools/build.sh android [--clean]   engine sample project APK (debug; every ABI, x86_64 for emulators)
#   tools/build.sh unit-tests [--clean]    builds and runs jasperengine-core-tests and jasperengine-editor-tests
#   tools/build.sh htmlui-tests [--clean]  builds and runs jasperengine-htmlui-tests headless
#   tools/build.sh htmlui-editor-tests      builds the linux editor with jasperengine-htmlui-editor-tests, runs them
#   tools/build.sh mcp-tests [args...]  the MCP tests against build/linux/editor-install (run tools/build.sh linux first)
#   tools/build.sh web-gate            the web build (tools/build.sh web) in headless Chrome (tools/web/browser_gate.py)
#   tools/build.sh players             the prebuilt player runtimes (S30) into build/players/<id>/:
#                                      PLAYER_PLATFORM=linux (default; PLAYER_BACKENDS="glcore gles3 vulkan")
#                                      or web (single-thread and pthreads) or android; PLAYER_FLAVOURS="release development";
#                                      PLAYER_ZIP=1 also writes the archives into build/players/archives/;
#                                      PLAYERS_OUT=<dir> puts the runtimes (and archives) there instead, in or out of the checkout;
#                                      PLAYER_VARIANTS="full lite3d" the release variants (default: every one of
#                                      engine/player/variants.json; the development flavour is the full player);
#                                      android: PLAYER_ANDROID_ABIS=x86_64 builds only those ABIs (an emulator's);
#                                      ENGINELIB=1 also packages each tree's engine library archive (S102 R1;
#                                      Android one per ABI) into build/enginelibs/<id>/, its zips with PLAYER_ZIP=1
#                                      into build/enginelibs/archives/
#   tools/build.sh shell <target>      interactive shell in that target's image
#   tools/build.sh exec <target> <command...>  that command in the image (e.g. exec linux tools/ci/check-presets.sh)
#                                      (target runtime: the no-compiler image, docker/runtime.Dockerfile:
#                                      exec runtime python3 tools/ci/test_player_cli.py runs the S30 player CLI test)
#   tools/build.sh image-tag <target>  the content hash the target's image is tagged with, which CI's GHCR
#                                      images share (linux, web, android, linux-backends, runtime)
#
# JASPERENGINE_EDITOR_VERSION (or JASPERENGINE_VERSION) stamps the build with that version instead of git describe.
# BUILD_TYPE overrides the CMake build type (default Release; Debug for web; RelWithDebInfo for
# unit-tests; Debug for every sanitizer build). SKIP_ENGINE=1 builds only the editor for linux.
# JASPERENGINE_DEBUG_INFO=lines (CI) gives every tree line tables only where it has debug information.
# JOBS caps build parallelism (default: as many compiles as the memory holds, tools/ci/build_jobs.py)
# and, with CPUS (default: DOCKER_CPUS, else JOBS), the CPUs the container may use (docker --cpus),
# which also caps what ignores JOBS: the Android gradle/ninja build and the test binaries. DOCKER_CPUS is the same cap under the name tools/smoke-test.sh
# passes (e.g. DOCKER_CPUS=4 on a shared host). KEEP_GOING=1 lets Ninja build on past a failure.
# DOCKER_GPU=1 runs the container with the host's NVIDIA GPU (see below and tools/gpu/env.sh).
# GRAPHIC_BACKEND=vulkan builds the linux editor for Vulkan (build/linux/editor-vulkan), and
# runs the core tests' GPU suites on Vulkan (lavapipe) for unit-tests; GRAPHIC_BACKEND=gles3 runs them
# in an OpenGL ES 3.2 context (llvmpipe, in the linux-backends image) for unit-tests (UNIT_SUITE=core).
# SANITIZE=address,undefined or SANITIZE=thread (linux, unit-tests, htmlui-tests, mcp-tests) builds with
# those sanitizers into build/linux/<dir>-<sanitizers>; UNITY=1 unity-builds (<dir>-unity; UNITY_BATCH=<n>:
# n sources a unit, <dir>-unity<n>);
# WERROR=1 makes warnings of our targets errors. JASPER_DOCKER_IMAGE=<id|tag> runs that image
# instead of building docker/<target>.Dockerfile (CI pulls ghcr.io/<owner>/jasperengine-<target>-build:
# <image-tag> and passes it, .github/actions/image).
# unit-tests: UNIT_TEST_ARGS goes to both test binaries (e.g. --gtest_filter=Vector3.*), RUN=0
# builds only, UNIT_SUITE=core or editor builds and runs one of the two; UNIT_SHARD=K/N runs shard K
# of N of the tests UNIT_TEST_ARGS selects (whole suites balanced by tools/ci/unit-timings.json,
# tools/ci/unit_split.py args); UNIT_PROCESSES=N
# runs each binary's tests in N processes (each a shard with its own <result>-<k>.xml, for TSan
# shadow memory); UNIT_PARALLEL=P runs up to P shards concurrently in one container (each under its
# own Xvfb and LP_NUM_THREADS=2, tools/ci/unit_split.py run); with either, UNIT_TIMEOUT=<s> stops a
# process still running after that long (default 3600, 7200 with SANITIZE; 0: no limit) and fails it,
# naming the test it was in and printing its thread stacks; UNIT_BUILD_PART=K/N compiles only part K
# of N of the test binary's objects and stops (CI's unit jobs share their parts through ccache,
# tools/ci/unit_split.py objects); UNIT_CTEST=<label> also runs
# the core tree's CTest tests of that label after its gtests, into <result>-ctest.xml through the same
# gate (crash: the crash diagnostics' child-process tests, CI's unit (core) job); JASPER_TEST_UPDATE_GOLDEN=1
# rewrites the core goldens (glcore only) and the reflection snapshot; JASPER_REFLECT_WRITE_FIXTURE=1
# regenerates tools/fixtures/reflection-parity/AllComponents.scene (docs/specs/S08-reflection.md);
# JASPER_BENCH_ENTITIES sets the reflection codec benchmark's scene size (ReflectCodecBench).
# linux, web, unit-tests, htmlui-tests: CXX_STANDARD=<n> builds at another supported C++ standard
# than the default (JASPERENGINE_CXX_STANDARD), next to the default build (build/linux/editor-cxx<n>,
# build/web/cxx<n>, ...). linux first checks engine/ and editor/ with tools/check-cxx-subset.py,
# tools/check-pollers.py and tools/check_event_clears.py.
# htmlui-tests: HTMLUI_BACKEND=glcore|vulkan (default glcore), RUN=0 builds only,
# HTMLUI_TEST_ARGS goes to the test binary (e.g. --gtest_filter=Golden*), HTMLUI_SHARD=K/N runs shard K
# of N of the tests it selects (as UNIT_SHARD), HTMLUI_PARALLEL=P runs up to P shards concurrently
# (with perf suites isolated sequentially afterwards, tools/ci/unit_split.py run), each stopped after
# HTMLUI_TIMEOUT seconds (as UNIT_TIMEOUT),
# JASPER_HTMLUI_UPDATE_GOLDEN=1 rewrites the golden images (glcore only).
# JASPER_HTMLUI_WRITE_ACTUAL=1 keeps every compared image in the test output directory (both backends).
# JASPER_HTMLUI_S16_OFF=1 runs the HTML UI tests with S16's batching, SDF primitives and transform-aware
# text off (docs/specs/S16-ui-render-text.md AC1); JASPER_HTMLUI_BATCHING=0 / JASPER_HTMLUI_SDF_PRIMITIVES=0
# turn one of them off. JASPER_HTMLUI_VERIFY_KEPT=1 replays every frame S92 keeps into a scratch target
# and compares it with the kept image (the golden harnesses draw a second frame for it; S92 R3, AC3).
# JASPER_ZERO_COST_UPDATE=1 rewrites the built-in Lit's zero-cost hash list (ShaderZeroCostTest, unit-tests).
# htmlui-editor-tests: HTMLUI_TEST_ARGS goes to the test binary, RUN=0 builds only,
# HTMLUI_LIVE_NETWORK=1 adds the live Google Fonts test.
# mcp-tests: MCP_SUITE=ci (default; the CI = True files) or all (needs the fixture project,
# mounted read-only at /fixture: JASPER_FIXTURE, else build/fixture-unity of this or the main
# checkout, else ~/je/fixture-unity, the build servers' copy); arguments after the target and MCP_TEST_ARGS go to
# tools/mcp/run-tests.sh (e.g. -j 2, -k undo). Results: build/test-results/mcp.json. MCP_SUITE=all first
# builds the mesh-raycast web test project (build/web-mesh-raycast) its web latency gate loads.
# web, android: WEB_PROJECT=<name> / ANDROID_PROJECT=<name> build the test project
# tools/test-projects/<name>/ instead of engine/project, into build/web-<name> or
# build/android-<name> (core-utilities: the logger and Lua Timer, S09).
# android: ANDROID_ABIS="x86_64" (comma separated) builds only those ABIs (the emulator's is
# x86_64); the default is every ABI an export ships. ANDROID_END_PROCESS_ON_QUIT=false builds the
# APK with Player > Android > End Process On Quit off (default true).
# web, web-gate: WASM_SIMD=0 builds (and gates) the scalar particle kernels instead of simd128
# (-DJASPERENGINE_WASM_SIMD=OFF), next to the default build (build/web*-scalar).
# web-gate: GATE=sample-project (default, build/web), sample-project-threads (build/web-threads)
# or a test project with a gate (tools/web/gates/<name>.json; build/web-<name>, WEB_PROJECT=<name>
# tools/build.sh web first; WEB_THREADS=1 gates its pthreads build, build/web-threads-<name>);
# GATE_ARGS goes to browser_gate.py. Screenshot and transcript in build/test-results/web/.
# From a git worktree, the main checkout's ccache and .git are shared.
# Inside the Linux build image (rb.sh <server> --img 'tools/build.sh ...'; no docker there) the targets
# of that image run directly with the same environment; another image's target exits 3.
# COVERAGE=1 (linux): GCC's --coverage, in build/linux/editor-coverage (tools/mcp/coverage_map.py).
# MCP_SKIP_WEB_BUILD=1 (mcp-tests): no mesh-raycast web build, for a run without test_mesh_raycast.py.
# DOCKER_GPU=1 (mcp-tests): the real-GPU lane, for a plan's chunks of the lane gpu (docs/testing.md).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EDITOR_TARGET=jasperengine-editor
ENGINE_TARGET=jasperengine-project
# AC7 of docs/specs/S02-build-ci-tests.md: what an unfiltered run must at least execute
CORE_MIN_TESTS=300
EDITOR_MIN_TESTS=150
# jasperengine-htmlui-tests skips 9 on purpose (CI runs 45037289790 OpenGL, 45017712750 Vulkan): the 8
# VatEndToEndTest.* without tools/vat_e2e.sh's bundle and HtmlUIRenderPerf.ProfileTarget without
# JASPER_HTMLUI_PROFILE=1; one more for headroom, so a run whose GPU tests skip ("no GPU") fails.
HTMLUI_MAX_SKIPPED=10
# A Debug build (every sanitizer build) has no performance targets: the Release-only perf gates
# (CompatCssPerf.*, CompatFocusTest.PerFrameCost) skip with this reason and are listed, not counted
HTMLUI_ALLOWED_SKIP='performance targets are measured in Release builds'

usage() {
    sed -n '2,80p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 1
}

# The tag of a target's image: a hash of its Dockerfile and of what that COPYs or ADDs from docker/
# (12 hex). linux-backends is built FROM the linux image of that image's hash (its BASE argument),
# so the linux image's hash is part of its own. CI's GHCR images carry the same tags (image-tag).
image_hash() {
    local file="$ROOT/docker/$1.Dockerfile"
    {
        cat "$file"
        # the build-context sources of COPY and ADD (not a --from stage's)
        awk 'toupper($1) == "COPY" || toupper($1) == "ADD" {
                 from = 0; for (i = 2; i <= NF; i++) if ($i ~ /^--from/) from = 1
                 if (!from) for (i = 2; i < NF; i++) if ($i !~ /^--/) print $i
             }' "$file" | while read -r source; do
            (cd "$ROOT/docker" && find "./$source" -type f -print0 2>/dev/null | sort -z | xargs -0 -r sha256sum)
        done
        if [[ "$1" == linux-backends ]]; then echo "FROM linux $(image_hash linux)"; fi
    } | sha256sum | cut -c1-12
}

[[ $# -ge 1 ]] || usage
TARGET="$1"; shift
if [[ "$TARGET" == image-tag ]]; then
    [[ $# -eq 1 && "$1" =~ ^[a-z0-9-]+$ && -f "$ROOT/docker/$1.Dockerfile" ]] || usage
    image_hash "$1"
    exit 0
fi
CLEAN=0
SHELL_MODE=0
EXEC_MODE=0
PASSTHROUGH=()
if [[ "$TARGET" == shell || "$TARGET" == exec ]]; then
    [[ $# -ge 1 ]] || usage
    [[ "$TARGET" == shell ]] && SHELL_MODE=1 || EXEC_MODE=1
    TARGET="$1"; shift
fi
case "$TARGET" in
    linux|web|android|unit-tests|htmlui-tests|htmlui-editor-tests|mcp-tests|web-gate|players) ;;
    # the no-compiler image (docker/runtime.Dockerfile): shell and exec only
    runtime) [[ $SHELL_MODE -eq 1 || $EXEC_MODE -eq 1 ]] || usage ;;
    *) usage ;;
esac
if [[ $EXEC_MODE -eq 1 ]]; then
    [[ $# -ge 1 ]] || usage
    PASSTHROUGH=("$@")
    set --
fi
for arg in "$@"; do
    case "$arg" in
        --clean) CLEAN=1 ;;
        *) [[ "$TARGET" == mcp-tests ]] || usage; PASSTHROUGH+=("$arg") ;;
    esac
done

# The tests run in the image of the build they test, next to its output
IMAGE_TARGET="$TARGET"
case "$TARGET" in
    unit-tests|htmlui-tests|htmlui-editor-tests|mcp-tests) IMAGE_TARGET=linux ;;
    web-gate) IMAGE_TARGET=web ;;
    players)
        case "${PLAYER_PLATFORM:-linux}" in
            web) IMAGE_TARGET=web ;;
            android) IMAGE_TARGET=android ;;
            *) IMAGE_TARGET=linux ;;
        esac ;;
esac
IMAGE="jasperengine/${IMAGE_TARGET}-build"
OUT="build/$IMAGE_TARGET"
RESULTS="build/test-results"
CACHE="build/.cache"
# The main checkout, even when running from a git worktree.
MAIN="$(cd "$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)"
# the compiles at once: JOBS, else as many as the memory holds (tools/ci/build_jobs.py; Ninja's default,
# cores + 2, ran a 16 GB machine's unity build out of memory). Not CPUS's default: the tests keep the cores
BUILD_JOBS="${JOBS:-$(python3 -I "$ROOT/tools/ci/build_jobs.py" || true)}"
JOBS_FLAG=""
[[ -n "$BUILD_JOBS" ]] && JOBS_FLAG="-j $BUILD_JOBS"
# say it: an exit 137 mid build reads against this number
[[ -n "$BUILD_JOBS" && -z "${JOBS:-}" ]] && echo "build.sh: $BUILD_JOBS compiles at once (tools/ci/build_jobs.py)" >&2
# KEEP_GOING=1: Ninja builds every target it can after a failure (all the errors of one run)
[[ "${KEEP_GOING:-0}" == 1 ]] && JOBS_FLAG="$JOBS_FLAG -- -k 0"

# mcp-tests, the full suite: the web build test_mesh_raycast.py's latency gate loads (the
# mesh-raycast test project for Emscripten, in the web image), built once and kept up to date
# (ninja, ccache), in Release: its budgets are release figures (a Debug build's overlap queries took
# 0.12 ms of spatial-queries' 0.04). Before the Linux image is picked below: while it builds, another worktree's
# image build may retag the shared name and its old image be pruned.
# (MCP_SKIP_WEB_BUILD=1: a shard of the suite without test_mesh_raycast.py, tools/mcp/shard.py)
if [[ "$TARGET" == mcp-tests && "${MCP_SUITE:-ci}" == all && "${MCP_SKIP_WEB_BUILD:-0}" != 1 && $SHELL_MODE -eq 0 && $EXEC_MODE -eq 0 ]]; then
    env -u WEB_THREADS -u WASM_SIMD -u CXX_STANDARD -u SANITIZE -u JASPER_DOCKER_IMAGE BUILD_TYPE=Release WEB_PROJECT=mesh-raycast "$ROOT/tools/build.sh" web \
        || { echo "mcp-tests: the mesh-raycast web build (BUILD_TYPE=Release WEB_PROJECT=mesh-raycast tools/build.sh web) failed" >&2; exit 1; }
fi
# Rebuilding an unchanged image is a no-op thanks to the layer cache. The image is tagged with
# image_hash (above, jasperengine/<target>-build:<12 hex>), and :latest names the newest build (for
# people): worktrees with different Dockerfiles each keep theirs, instead of retagging one name back and
# forth and leaving the other image untagged, for a prune to delete under a job that still runs it. The
# containers run it by id.
# Already inside the Linux build image (rb.sh --img, tools/check-changed there): no Docker; the
# targets of that image run here directly, with the same environment (IN_IMAGE=1)
IN_IMAGE=0
if [[ -f /.dockerenv ]] && ! command -v docker >/dev/null 2>&1; then
    IN_IMAGE=1
    [[ "$IMAGE_TARGET" == linux ]] || { echo "tools/build.sh $TARGET needs the $IMAGE_TARGET image: run it on the host (this is the linux image)" >&2; exit 3; }
fi
if [[ $IN_IMAGE == 1 ]]; then
    IMAGE_ID=""
elif [[ -n "${JASPER_DOCKER_IMAGE:-}" ]]; then
    IMAGE_ID="$JASPER_DOCKER_IMAGE"
else
    IMAGE_ID="$(docker build -q -t "$IMAGE:$(image_hash "$IMAGE_TARGET")" -t "$IMAGE:latest" \
        -f "$ROOT/docker/$IMAGE_TARGET.Dockerfile" "$ROOT/docker")"
fi

HTMLUI_BACKEND="${HTMLUI_BACKEND:-glcore}"
LINUX_BACKEND="${GRAPHIC_BACKEND:-glcore}"
if [[ "$TARGET" == htmlui-tests && "$HTMLUI_BACKEND" != glcore && "$HTMLUI_BACKEND" != vulkan ]]; then
    echo "HTMLUI_BACKEND must be glcore or vulkan" >&2; exit 1
fi
if [[ "$TARGET" == linux && "$LINUX_BACKEND" != glcore && "$LINUX_BACKEND" != vulkan ]]; then
    echo "GRAPHIC_BACKEND must be glcore or vulkan for $TARGET" >&2; exit 1
fi
if [[ "$TARGET" == unit-tests && "$LINUX_BACKEND" != glcore && "$LINUX_BACKEND" != vulkan && "$LINUX_BACKEND" != gles3 ]]; then
    echo "GRAPHIC_BACKEND must be glcore, vulkan or gles3 for $TARGET" >&2; exit 1
fi
# GRAPHIC_BACKEND=gles3 unit-tests: the core GPU suites in an OpenGL ES context, which needs the GLES
# headers and library of docker/linux-backends.Dockerfile (built on this image, as
# tools/smoke-test.sh does)
if [[ "$TARGET" == unit-tests && "$LINUX_BACKEND" == gles3 && $IN_IMAGE == 0 && -z "${JASPER_DOCKER_IMAGE:-}" ]]; then
    IMAGE_ID="$(docker build -q -t "jasperengine/linux-backends:$(image_hash linux-backends)" -t jasperengine/linux-backends:latest \
        --build-arg "BASE=$IMAGE:$(image_hash linux)" -f "$ROOT/docker/linux-backends.Dockerfile" "$ROOT/docker")"
fi

# SANITIZE=address,undefined | thread: the CMake list, and the suffix of the build directories
SANITIZE_LIST=""
SANITIZE_SUFFIX=""
if [[ -n "${SANITIZE:-}" ]]; then
    case "$TARGET" in
        linux|unit-tests|htmlui-tests|mcp-tests) ;;
        *) echo "SANITIZE is for linux, unit-tests, htmlui-tests and mcp-tests" >&2; exit 1 ;;
    esac
    IFS=', ' read -r -a sanitizers <<< "$SANITIZE"
    for s in "${sanitizers[@]}"; do
        [[ "$s" =~ ^(address|undefined|thread)$ ]] || { echo "SANITIZE: unknown sanitizer '$s' (address, undefined, thread)" >&2; exit 1; }
    done
    SANITIZE_LIST="$(IFS=';'; echo "${sanitizers[*]}")"
    SANITIZE_SUFFIX="-$(IFS='-'; echo "${sanitizers[*]}")"
fi
# UNIT_TIMEOUT and HTMLUI_TIMEOUT's default, a test process's limit (tools/ci/unit_split.py run --timeout):
# over three times the longest process CI ran (run 50087631252 on Namespace 8x16, 4 at a time: a core part
# 901 s, an HTML UI part 950 s, its perf phase 1115 s), as Windows' TEST_TIMEOUT; twice that with
# sanitizers (the nightly's TSan processes took up to 1662 s, run 49708683653)
PROCESS_TIMEOUT=3600
[[ -n "$SANITIZE_LIST" ]] && PROCESS_TIMEOUT=7200
# TSan's shadow memory needs the low-entropy layout: kernels with vm.mmap_rnd_bits=32 (Ubuntu 22.04+
# hosts, GitHub runners) make a GCC 11 TSan binary die with "unexpected memory mapping". The test
# binaries start without ASLR (setarch -R), and Docker's default seccomp profile refuses that
# personality, so a TSan run's container has none.
TEST_WRAP=""
SECURITY_FLAGS=()
if [[ ",${SANITIZE:-}," == *,thread,* ]]; then
    TEST_WRAP="setarch x86_64 -R"
    SECURITY_FLAGS=(--security-opt seccomp=unconfined)
fi
# When CI runs tools/ci/ccache_remote_proxy.py on host loopback (127.0.0.1), the build container
# needs host networking to reach the local HTTP->HTTPS keep-alive proxy.
NETWORK_FLAGS=()
if [[ "${CCACHE_REMOTE_STORAGE:-}" == *http://127.0.0.1:* ]]; then
    NETWORK_FLAGS=(--network=host)
fi
UNITY_SUFFIX=""
[[ "${UNITY:-0}" == 1 ]] && UNITY_SUFFIX="-unity"
# UNITY_BATCH=<n> (with UNITY=1): n sources a unit instead of 16, in a tree of its own (<dir>-unity<n>)
if [[ -n "${UNITY_BATCH:-}" ]]; then
    [[ "${UNITY:-0}" == 1 && "$UNITY_BATCH" =~ ^[1-9][0-9]*$ ]] || { echo "UNITY_BATCH=<n> needs UNITY=1 and a positive number" >&2; exit 1; }
    UNITY_SUFFIX="-unity$UNITY_BATCH"
fi
# COVERAGE=1 (linux): GCC's --coverage, next to the default tree (build/linux/editor-coverage): the
# MCP suite's coverage map (tools/mcp/coverage_map.py) is recorded with it
COVERAGE_SUFFIX=""
if [[ "${COVERAGE:-0}" == 1 ]]; then
    [[ "$TARGET" == linux ]] || { echo "COVERAGE=1 is for linux" >&2; exit 1; }
    COVERAGE_SUFFIX="-coverage"
fi
WERROR_VALUE=OFF
[[ "${WERROR:-0}" == 1 ]] && WERROR_VALUE=ON
# what every CMake configure of a build gets on top of its preset
OPTION_FLAGS="-DJASPERENGINE_SANITIZE='$SANITIZE_LIST'"
[[ "${UNITY:-0}" == 1 ]] && OPTION_FLAGS="$OPTION_FLAGS -DJASPERENGINE_UNITY_BUILD=ON -DJASPERENGINE_UNITY_BATCH_SIZE=${UNITY_BATCH:-16}" || OPTION_FLAGS="$OPTION_FLAGS -DJASPERENGINE_UNITY_BUILD=OFF"
# (WERROR needs WARNINGS, which the standalone engine tree has off by default)
ENGINE_WARNING_FLAGS="-DJASPERENGINE_WERROR=$WERROR_VALUE"
[[ "$WERROR_VALUE" == ON ]] && ENGINE_WARNING_FLAGS="$ENGINE_WARNING_FLAGS -DJASPERENGINE_WARNINGS=ON"
VARIANT="$SANITIZE_SUFFIX$UNITY_SUFFIX$COVERAGE_SUFFIX"
[[ -n "$COVERAGE_SUFFIX" ]] && OPTION_FLAGS="$OPTION_FLAGS -DCMAKE_C_FLAGS=--coverage -DCMAKE_CXX_FLAGS=--coverage -DCMAKE_EXE_LINKER_FLAGS=--coverage -DCMAKE_SHARED_LINKER_FLAGS=--coverage"

# What --clean removes: the whole output of the target, or only this test build
CLEAN_DIR="$OUT"
[[ "$TARGET" == htmlui-tests ]] && CLEAN_DIR="$OUT/htmlui-tests-$HTMLUI_BACKEND$VARIANT"
[[ "$TARGET" == unit-tests ]] && CLEAN_DIR="$OUT/core-tests*$VARIANT $OUT/editor-tests$VARIANT"
[[ "$TARGET" == mcp-tests || "$TARGET" == web-gate ]] && CLEAN_DIR="$RESULTS"

if [[ $CLEAN -eq 1 ]]; then
    # Files inside may belong to the container user; remove them from inside.
    if [[ $IN_IMAGE == 1 ]]; then (cd "$ROOT" && rm -rf $CLEAN_DIR)
    else docker run --rm -v "$ROOT:/src" -w /src "$IMAGE_ID" bash -c "rm -rf $CLEAN_DIR"; fi
fi
mkdir -p "$ROOT/$OUT" "$ROOT/$RESULTS"
[[ $IN_IMAGE == 1 ]] || mkdir -p "$ROOT/$CACHE/home" "$MAIN/$CACHE/ccache"

TTY_FLAGS=()
[[ -t 0 && -t 1 ]] && TTY_FLAGS=(-it)
CPU_FLAGS=()
CPUS="${CPUS:-${DOCKER_CPUS:-${JOBS:-}}}"
[[ -n "$CPUS" ]] && CPU_FLAGS=(--cpus "$CPUS")
ENV_FLAGS=()
# DOCKER_GPU=1 (opt-in, a host with the NVIDIA container runtime): the host GPU in the container, and
# tools/with-xvfb.sh (unit tests, htmlui tests) sources tools/gpu/env.sh: the NVIDIA Vulkan/EGL
# loader manifests and, while tools/gpu/xorg-headless.sh runs, its headless NVIDIA X server instead
# of a Mesa Xvfb (docs/perf/gpu-campaign.md). Goldens stay the llvmpipe/lavapipe CI reference.
if [[ "${DOCKER_GPU:-0}" == 1 ]]; then
    CPU_FLAGS+=(--gpus all -e NVIDIA_DRIVER_CAPABILITIES=all)
    ENV_FLAGS+=(-e DOCKER_GPU=1)
    [[ -n "${JE_GPU_DISPLAY:-}" ]] && ENV_FLAGS+=(-e "JE_GPU_DISPLAY=$JE_GPU_DISPLAY")
fi
# no editor in the image asks GitHub for a newer nightly (editor/util/UpdateCheck.h): a test, a CI job
# or a release's launch check never reaches the network; JASPER_NO_UPDATE_CHECK=0 lets one through
ENV_FLAGS+=(-e "JASPER_NO_UPDATE_CHECK=${JASPER_NO_UPDATE_CHECK:-1}")
for name in JASPER_HTMLUI_UPDATE_GOLDEN JASPER_HTMLUI_WRITE_ACTUAL JASPER_TEST_UPDATE_GOLDEN JASPER_TITLE_UPDATE_GOLDEN JASPER_TITLE_LIBRARY_KINDS JASPER_TITLE_LIBRARY_ONLY JASPER_TEST_WRITE_ACTUAL \
            JASPER_TEST_KEEP_TEMP JASPER_REFLECT_WRITE_FIXTURE JASPER_BENCH_ENTITIES JASPER_BENCH_OFF_ENV JASPER_BENCH_OBJECTS JASPER_BENCH_FRAMES JASPER_BENCH_WARMUP JASPER_HTMLUI_PERF_SLACK JASPER_TEST_PERF_SLACK \
            HTMLUI_LIVE_NETWORK JASPER_CHROME JASPER_ZERO_COST_UPDATE JASPER_PICK_SIMD \
            JASPER_HTMLUI_S16_OFF JASPER_HTMLUI_BATCHING JASPER_HTMLUI_SDF_PRIMITIVES JASPER_HTMLUI_VERIFY_KEPT JASPERENGINE_GPU_TIMER JASPER_HTMLUI_PROFILE \
            JASPER_TEST_UPDATE_FIXTURES JASPER_SLOW_BUILD JASPER_SLOW_TESTS JASPER_BUILD_TIMEOUT JASPER_MCP_PERF_SLACK \
            JASPER_UPDATE_GOLDEN JASPER_PARTICLES_UPDATE_GOLDEN JASPER_POST_FX_UPDATE_GOLDEN JASPER_REFLECTION_UPDATE_GOLDEN \
            JASPER_RENDER_UPDATE_GOLDEN JASPER_SCENE_VIEW_UPDATE_GOLDEN JASPER_SHADOW_UPDATE_GOLDEN \
            JASPERENGINE_VERSION JASPERENGINE_EDITOR_VERSION JASPERENGINE_DEBUG_INFO JASPERENGINE_DRAW_RANGE_CHECK \
            JASPER_ENGINE_LIBS_DIR JASPER_ENGINE_LIBS_ANY_VERSION JASPER_ENGINE_LIBRARY JASPER_LINUX_TOOLCHAIN_DIR; do
    # (JASPER_HTMLUI_PERF_SLACK: the HTML UI performance tests' tolerance on a loaded host, compat_perf_test.cpp;
    # JASPER_TEST_PERF_SLACK: the core tests' wall-clock budgets are enforced only when it is set;
    # JASPER_BENCH_OFF_ENV, JASPER_BENCH_OBJECTS, JASPER_BENCH_FRAMES, JASPER_BENCH_WARMUP: test_many_moving_objects.py's
    # switch for its off phase and its sizes;
    # JASPER_PICK_SIMD: the picking BVH's slab test path, scalar|avx2|neon, S26 AC2;
    # JASPER_TEST_UPDATE_FIXTURES: the editor's TextureFormatFixtures writes the GPU format test's cooks, S14;
    # JASPER_SLOW_BUILD, JASPER_SLOW_TESTS, JASPER_BUILD_TIMEOUT, JASPER_MCP_PERF_SLACK: the MCP suite's opt-ins;
    # JASPER_*_UPDATE_GOLDEN: the MCP tests' golden update modes, so mcp-tests can rewrite them in the image;
    # JASPERENGINE_VERSION / JASPERENGINE_EDITOR_VERSION: a release's stamp, which package_player.py names archives by;
    # JASPERENGINE_DEBUG_INFO: for the games the editor and the scripts configure in the image, below;
    # JASPERENGINE_DRAW_RANGE_CHECK: the draw range diagnostic's configure value (engine/CMakeLists.txt);
    # JASPER_ENGINE_LIBS_DIR, JASPER_ENGINE_LIBS_ANY_VERSION, JASPER_ENGINE_LIBRARY: the engine library archives a
    # compiled game links, S102 R4, R17, AC8, a path the image sees;
    # JASPER_LINUX_TOOLCHAIN_DIR: the pinned Linux toolchain the players build with, when not the image's)
    [[ -n "${!name:-}" ]] && ENV_FLAGS+=(-e "$name=${!name}")
done
# Sanitizer runtime options for every run (tools/sanitizers/*.supp: third-party code only)
SUPP=/src/tools/sanitizers
ENV_FLAGS+=(
    -e "ASAN_OPTIONS=abort_on_error=1:detect_leaks=1:strict_string_checks=1"
    -e "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:suppressions=$SUPP/ubsan.supp"
    -e "LSAN_OPTIONS=suppressions=$SUPP/lsan.supp"
    -e "TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:suppressions=$SUPP/tsan.supp"
)
# ccache with precompiled headers (JASPERENGINE_PCH, docs/testing.md "Build speed"): it can only
# cache a unit that uses one when told not to look for #defines and time macros it cannot see
# through the header; no unit of a Linux build uses __DATE__ or __TIME__ (the web image's build
# id does, and is not given this)
[[ "$IMAGE_TARGET" == linux ]] && ENV_FLAGS+=(-e "CCACHE_SLOPPINESS=pch_defines,time_macros")
# The Android Gradle plugin unpacks the NDK inside each container (the image has none), which gives its
# compiler a new mtime, ccache's default compiler check, on every run: name it by its version instead
[[ "$IMAGE_TARGET" == android ]] && ENV_FLAGS+=(-e "CCACHE_COMPILERCHECK=%compiler% --version")
MOUNT_FLAGS=()
# mcp-tests: the fixture project the default-fixture tests copy (the places
# tools/mcp/harness.py default_fixture() looks in), mounted where the harness finds it
if [[ "$TARGET" == mcp-tests && -z "${JASPER_FIXTURE:-}" ]]; then
    for candidate in "$ROOT/build/fixture-unity" "$MAIN/build/fixture-unity" "$HOME/je/fixture-unity"; do
        if [[ -f "$candidate/project.yaml" ]]; then JASPER_FIXTURE="$candidate"; break; fi
    done
fi
if [[ "$TARGET" == mcp-tests && -n "${JASPER_FIXTURE:-}" ]]; then
    MOUNT_FLAGS+=(-v "$JASPER_FIXTURE:/fixture:ro" -e JASPER_FIXTURE=/fixture)
fi
# the UI effects' measuring switches (EffectPerfTest: JASPER_EFFECT_COST_ONLY, JASPER_EFFECT_PERF_*;
# EffectFluidTest: JASPER_EFFECT_FLUID_PROFILE)
for name in $(compgen -e | grep '^JASPER_EFFECT_' || true); do ENV_FLAGS+=(-e "$name=${!name}"); done
# the MCP suite's switches (JASPER_MCP_CALL_LOG, JASPER_MCP_BUILD_JOBS, ...: tools/mcp/harness.py,
# tools/mcp/build_cache.py) and ccache's own (CCACHE_STATSLOG, CCACHE_LOGFILE, ...; not CCACHE_DIR,
# which names the shared cache's mount below)
for name in $(compgen -e | grep -E '^(JASPER_MCP_|CCACHE_)' || true); do
    [[ "$name" == CCACHE_DIR || "$name" == JASPER_MCP_SHARED_BUILD_CACHE ]] || ENV_FLAGS+=(-e "$name=${!name}")
done
# JASPER_MCP_SHARED_BUILD_CACHE=<host dir> (mcp-tests): the machine's shared cache of the MCP suite's
# prebuilt player runtimes (tools/mcp/build_cache.py), mounted at /mcp-build-cache: every worktree
# and run of the machine reuses a runtime of its content key instead of building its own (the
# build servers' rb.sh sets ~/je/mcp-build-cache)
if [[ "$TARGET" == mcp-tests && -n "${JASPER_MCP_SHARED_BUILD_CACHE:-}" ]]; then
    mkdir -p "$JASPER_MCP_SHARED_BUILD_CACHE"
    MOUNT_FLAGS+=(-v "$(cd "$JASPER_MCP_SHARED_BUILD_CACHE" && pwd):/mcp-build-cache" -e JASPER_MCP_SHARED_BUILD_CACHE=/mcp-build-cache)
fi
# A non-root uid has no entry in the image's /etc/passwd; dbus (dbus-run-session, used by the MCP
# tests and tool docs) and getpwuid() callers then fail ("User ??? unknown"). Lend the host's tables
# (whose home directory the container lacks: the Android Gradle plugin, which would take Java's
# user.home from them, gets ANDROID_USER_HOME below).
if [[ "$(uname -s)" == Linux && "$(id -u)" != 0 && -r /etc/passwd && -r /etc/group ]]; then
    MOUNT_FLAGS+=(-v /etc/passwd:/etc/passwd:ro -v /etc/group:/etc/group:ro)
fi

run() {
    if [[ $IN_IMAGE == 1 ]]; then
        # the container's own mounts and HOME/CCACHE_DIR (jimg's); the run's -e variables as docker would set them
        local assignments=() i=0
        while [[ $i -lt ${#ENV_FLAGS[@]} ]]; do
            [[ "${ENV_FLAGS[$i]}" == -e ]] && assignments+=("${ENV_FLAGS[$((i + 1))]}") && i=$((i + 2)) && continue
            i=$((i + 1))
        done
        (cd "$ROOT" && env ${assignments[@]+"${assignments[@]}"} "$@")
        return $?
    fi
    # (the ${a[@]+...} form: an empty array under set -u fails on bash before 4.4, e.g. macOS)
    docker run --rm ${TTY_FLAGS[@]+"${TTY_FLAGS[@]}"} ${CPU_FLAGS[@]+"${CPU_FLAGS[@]}"} \
        ${NETWORK_FLAGS[@]+"${NETWORK_FLAGS[@]}"} \
        --user "$(id -u):$(id -g)" \
        -v "$ROOT:/src" -w /src \
        -v "$MAIN/.git:$MAIN/.git:ro" \
        -v "$MAIN/$CACHE/ccache:/ccache" \
        -e HOME="/src/$CACHE/home" \
        -e CCACHE_DIR=/ccache \
        -e GRADLE_USER_HOME="/src/$CACHE/gradle" \
        -e ANDROID_USER_HOME="/src/$CACHE/home/.android" \
        -e UV_CACHE_DIR="/src/$CACHE/uv" \
        ${ENV_FLAGS[@]+"${ENV_FLAGS[@]}"} \
        ${MOUNT_FLAGS[@]+"${MOUNT_FLAGS[@]}"} \
        ${SECURITY_FLAGS[@]+"${SECURITY_FLAGS[@]}"} \
        "$IMAGE_ID" "$@"
}

if [[ $SHELL_MODE -eq 1 ]]; then
    run bash
    exit 0
fi
if [[ $EXEC_MODE -eq 1 ]]; then
    run "${PASSTHROUGH[@]}"
    exit $?
fi

CCACHE_FLAGS="-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache"
# googletest XML results through the no-silent-green gate (tools/ci/gtest-gate.py)
GTEST_GATE="python3 tools/ci/gtest-gate.py"

# A non-default standard gets build directories of its own, so the default trees keep theirs
CXX_STANDARD_FLAGS=""
CXX_SUFFIX=""
if [[ -n "${CXX_STANDARD:-}" ]]; then
    if [[ ! "$CXX_STANDARD" =~ ^[0-9]+$ ]]; then
        echo "CXX_STANDARD must be a number (e.g. 23)" >&2; exit 1
    fi
    CXX_STANDARD_FLAGS="-DJASPERENGINE_CXX_STANDARD=$CXX_STANDARD"
    CXX_SUFFIX="-cxx$CXX_STANDARD"
fi
OPTION_FLAGS="$OPTION_FLAGS $CXX_STANDARD_FLAGS"
# A release's version stamp (CI: nightly-YYYYMMDD or vX.Y.Z); without it CMake asks git describe.
# Checked here because the flags are expanded inside the container's bash -c.
STAMP="${JASPERENGINE_EDITOR_VERSION:-${JASPERENGINE_VERSION:-}}"
if [[ -n "$STAMP" ]]; then
    [[ "$STAMP" =~ ^[A-Za-z0-9._+-]+$ ]] || { echo "build.sh: JASPERENGINE_EDITOR_VERSION must match [A-Za-z0-9._+-]+, got '$STAMP'" >&2; exit 2; }
    OPTION_FLAGS="$OPTION_FLAGS -DJASPERENGINE_EDITOR_VERSION=$STAMP"
fi
# the standalone engine tree's development and test builds (linux's sample project, unit-tests,
# htmlui-tests) with precompiled headers; exports, web, Android and players keep it off
DEV_ENGINE_FLAGS="-DJASPERENGINE_PCH=ON"
# JASPERENGINE_PCH=OFF (CI, ci.yml): none in any tree. A GCC precompiled header is not the same bytes
# twice, so once ccache has lost its entry every unit built on it misses; and a warm build without
# them is faster (docs/testing.md "Build speed")
if [[ -n "${JASPERENGINE_PCH:-}" ]]; then
    [[ "$JASPERENGINE_PCH" =~ ^(ON|OFF)$ ]] || { echo "build.sh: JASPERENGINE_PCH is ON or OFF, got '$JASPERENGINE_PCH'" >&2; exit 2; }
    DEV_ENGINE_FLAGS="-DJASPERENGINE_PCH=$JASPERENGINE_PCH"
    OPTION_FLAGS="$OPTION_FLAGS -DJASPERENGINE_PCH=$JASPERENGINE_PCH"
fi
# JASPERENGINE_DEBUG_INFO=lines (CI, ci.yml): line tables only instead of full debug information
# (engine/cmake/JasperDebugInfo.cmake), explicit in every tree so that unsetting it goes back to full
DEBUG_INFO="${JASPERENGINE_DEBUG_INFO:-full}"
[[ "$DEBUG_INFO" =~ ^(full|lines)$ ]] || { echo "build.sh: JASPERENGINE_DEBUG_INFO is full or lines, got '$DEBUG_INFO'" >&2; exit 2; }
OPTION_FLAGS="$OPTION_FLAGS -DJASPERENGINE_DEBUG_INFO=$DEBUG_INFO"
# Optional linker override (engine/cmake/JasperLinker.cmake): only for non-shipped linux targets
# (Emscripten/Android reject it, and shipped Linux GCC Release builds use -flto=auto which ld.lld cannot link).
LINKER_FLAGS=""
if [[ "$IMAGE_TARGET" == linux && -n "${JASPERENGINE_LINKER:-}" ]]; then
    [[ "$JASPERENGINE_LINKER" =~ ^(AUTO|DEFAULT|LLD|MOLD|GOLD)$ ]] || { echo "build.sh: JASPERENGINE_LINKER is AUTO|DEFAULT|LLD|MOLD|GOLD, got '$JASPERENGINE_LINKER'" >&2; exit 2; }
    LINKER_FLAGS="-DJASPERENGINE_LINKER=$JASPERENGINE_LINKER"
fi
VARIANT="$CXX_SUFFIX$VARIANT"

case "$TARGET" in
linux)
    BT="${BUILD_TYPE:-Release}"
    [[ -n "$SANITIZE_LIST" ]] && BT="${BUILD_TYPE:-Debug}"
    # glcore keeps the historical paths; vulkan, sanitizer and unity builds go next to them
    EDITOR_DIR="editor"
    PRESET=linux-release
    if [[ "$LINUX_BACKEND" == vulkan ]]; then
        EDITOR_DIR="editor-vulkan"
        PRESET=linux-vulkan-release
    fi
    EDITOR_DIR="$EDITOR_DIR$VARIANT"
    ENGINE_DIR="engine$VARIANT"
    # (a sanitizer's reports need the symbols)
    INSTALL_STRIP="--strip"
    [[ -n "$SANITIZE_LIST" ]] && INSTALL_STRIP=""
    run bash -euo pipefail -c "
        python3 tools/check-cxx-subset.py
        python3 tools/check-pollers.py
        python3 tools/check_event_clears.py
        cmake --preset $PRESET -B $OUT/$EDITOR_DIR -DCMAKE_BUILD_TYPE=$BT $OPTION_FLAGS $LINKER_FLAGS \
            -DJASPERENGINE_WERROR=$WERROR_VALUE \
            -DCMAKE_INSTALL_PREFIX=$OUT/$EDITOR_DIR-install $CCACHE_FLAGS
        cmake --build $OUT/$EDITOR_DIR --target $EDITOR_TARGET $JOBS_FLAG
        cmake --install $OUT/$EDITOR_DIR $INSTALL_STRIP
        # (a sanitizer build ships nothing, and at -O0 exports the std templates it instantiates on these types)
        if [[ -z '$SANITIZE_LIST' ]]; then
        # RmlUi stays inside the shared engine (engine/libs/rmlui/hidden-symbols.map)
        leaked=\$(nm -D -C $OUT/$EDITOR_DIR-install/bin/libjasperengine.so | grep -c 'Rml::' || true)
        if [[ \$leaked != 0 ]]; then
            echo \"libjasperengine.so exports \$leaked RmlUi symbols:\" >&2
            nm -D -C $OUT/$EDITOR_DIR-install/bin/libjasperengine.so | grep 'Rml::' | head -20 >&2
            exit 1
        fi
        # and so does lexbor, the compat layer's HTML parser (engine/libs/lexbor)
        leaked=\$(nm -D $OUT/$EDITOR_DIR-install/bin/libjasperengine.so | grep -cE ' (lxb|lexbor)_' || true)
        if [[ \$leaked != 0 ]]; then
            echo \"libjasperengine.so exports \$leaked lexbor symbols:\" >&2
            nm -D $OUT/$EDITOR_DIR-install/bin/libjasperengine.so | grep -E ' (lxb|lexbor)_' | head -20 >&2
            exit 1
        fi
        # and the <video> decoders: dav1d, libopus, libwebm's parser (engine/libs/{dav1d,opus,libwebm})
        leaked=\$(nm -D -C $OUT/$EDITOR_DIR-install/bin/libjasperengine.so | grep -cE ' (dav1d|opus)_|mkvparser::' || true)
        if [[ \$leaked != 0 ]]; then
            echo \"libjasperengine.so exports \$leaked video decoder symbols:\" >&2
            nm -D -C $OUT/$EDITOR_DIR-install/bin/libjasperengine.so | grep -E ' (dav1d|opus)_|mkvparser::' | head -20 >&2
            exit 1
        fi
        fi
        [[ '${SKIP_ENGINE:-0}' == 1 ]] && exit 0
        cmake --preset engine-linux-release -S engine -B $OUT/$ENGINE_DIR -DCMAKE_BUILD_TYPE=$BT $OPTION_FLAGS \
            $ENGINE_WARNING_FLAGS $DEV_ENGINE_FLAGS $CCACHE_FLAGS
        cmake --build $OUT/$ENGINE_DIR --target $ENGINE_TARGET $JOBS_FLAG
        ccache --show-stats --verbose | grep -E 'Hits|Misses' || true
    "
    ;;
web)
    BT="${BUILD_TYPE:-Debug}"
    PRESET=engine-web-debug
    WEB_DIR="$OUT"
    if [[ "${WEB_THREADS:-0}" == 1 ]]; then
        PRESET=engine-web-threads
        WEB_DIR="$OUT-threads"
    fi
    PROJECT_FLAGS=""
    if [[ -n "${WEB_PROJECT:-}" ]]; then
        [[ "$WEB_PROJECT" =~ ^[A-Za-z0-9_-]+$ && -d "$ROOT/tools/test-projects/$WEB_PROJECT" ]] \
            || { echo "WEB_PROJECT must name a directory of tools/test-projects (got $WEB_PROJECT)" >&2; exit 1; }
        # WEB_THREADS=1: build/web-threads-<name>
        WEB_DIR="$WEB_DIR-$WEB_PROJECT"
        PROJECT_FLAGS="-DPROJECT_ROOT=/src/tools/test-projects/$WEB_PROJECT"
    fi
    [[ -n "$CXX_SUFFIX" ]] && WEB_DIR="$WEB_DIR/cxx$CXX_STANDARD"
    SIMD_FLAGS=""
    if [[ "${WASM_SIMD:-1}" == 0 ]]; then
        WEB_DIR="$WEB_DIR-scalar"
        SIMD_FLAGS="-DJASPERENGINE_WASM_SIMD=OFF"
    fi
    run bash -euo pipefail -c "
        cmake --preset $PRESET -S engine -B $WEB_DIR -DCMAKE_BUILD_TYPE=$BT $PROJECT_FLAGS $OPTION_FLAGS $SIMD_FLAGS $CCACHE_FLAGS
        cmake --build $WEB_DIR --target $ENGINE_TARGET $JOBS_FLAG
    "
    ;;
players)
    PLAYER_PLATFORM="${PLAYER_PLATFORM:-linux}"
    PLAYER_FLAVOURS="${PLAYER_FLAVOURS:-release development}"
    # PLAYERS_OUT: where the runtimes go (default build/players); a directory outside the checkout
    # is mounted into the container. The build trees stay in the checkout (build/players-build, and
    # Gradle's engine/workspaces/androidstudio/app/build)
    mkdir -p "${PLAYERS_OUT:-$ROOT/build/players}"
    PLAYERS_OUT_HOST="$(cd "${PLAYERS_OUT:-$ROOT/build/players}" && pwd -P)"
    ROOT_REAL="$(cd "$ROOT" && pwd -P)"
    if [[ "$PLAYERS_OUT_HOST" == "$ROOT_REAL" ]]; then
        echo "PLAYERS_OUT is the checkout itself: name a directory inside it or outside" >&2; exit 2
    elif [[ "$PLAYERS_OUT_HOST" == "$ROOT_REAL"/* ]]; then
        PLAYERS_OUT="${PLAYERS_OUT_HOST#"$ROOT_REAL"/}"
    elif [[ $IN_IMAGE == 1 ]]; then
        PLAYERS_OUT="$PLAYERS_OUT_HOST"
    else
        [[ "$PLAYERS_OUT_HOST" != *:* ]] || { echo "PLAYERS_OUT cannot hold ':' (a Docker mount)" >&2; exit 2; }
        MOUNT_FLAGS+=(-v "$PLAYERS_OUT_HOST:/players-out")
        PLAYERS_OUT=/players-out
    fi
    # (expanded inside the container's bash -c)
    [[ "$PLAYERS_OUT" =~ ^[A-Za-z0-9._/+-]+$ ]] || { echo "PLAYERS_OUT must be a path of [A-Za-z0-9._/+-] (got '$PLAYERS_OUT_HOST')" >&2; exit 2; }
    echo "players: the runtimes go to $PLAYERS_OUT_HOST"
    ZIP_FLAG=""
    [[ "${PLAYER_ZIP:-0}" == 1 ]] && ZIP_FLAG="--zip $PLAYERS_OUT/archives"
    # the engine library archives (docs/specs/S102-prebuilt-engine-library.md R1) of the same trees
    ENGINELIBS_OUT=build/enginelibs
    ENGINELIB_ZIP=""
    [[ "${PLAYER_ZIP:-0}" == 1 ]] && ENGINELIB_ZIP="--zip $ENGINELIBS_OUT/archives"
    ENGINELIB="${ENGINELIB:-0}"
    for flavour in $PLAYER_FLAVOURS; do
        [[ "$flavour" =~ ^(release|development)$ ]] || { echo "PLAYER_FLAVOURS lists release and development (got $flavour)" >&2; exit 1; }
    done
    # the release variants (docs/specs/S34-player-size.md R4): name:suffix pairs
    ALL_VARIANTS="$(python3 -c "import json; print(' '.join(v['name'] + ':' + v['suffix'] for v in json.load(open('$ROOT/engine/player/variants.json'))['variants']))")"
    RELEASE_VARIANTS=""
    for pair in $ALL_VARIANTS; do
        if [[ -z "${PLAYER_VARIANTS:-}" || " $PLAYER_VARIANTS " == *" ${pair%%:*} "* ]]; then RELEASE_VARIANTS="$RELEASE_VARIANTS $pair"; fi
    done
    for name in ${PLAYER_VARIANTS:-}; do
        [[ " $ALL_VARIANTS" == *" $name:"* ]] || { echo "PLAYER_VARIANTS: $name is not in engine/player/variants.json ($ALL_VARIANTS)" >&2; exit 1; }
    done
    case "$PLAYER_PLATFORM" in
    linux)
        PLAYER_BACKENDS="${PLAYER_BACKENDS:-glcore gles3 vulkan}"
        for backend in $PLAYER_BACKENDS; do
            [[ "$backend" =~ ^(glcore|gles3|vulkan)$ ]] || { echo "PLAYER_BACKENDS lists glcore, gles3 and vulkan (got $backend)" >&2; exit 1; }
        done
        # (one runtime's build and packaging: tools/players/build_linux_player.sh, which the MCP
        # suite's shared build cache runs too)
        BUILD_PLAYER_FLAGS=""
        [[ -n "$BUILD_JOBS" ]] && BUILD_PLAYER_FLAGS="--jobs $BUILD_JOBS"
        [[ "${KEEP_GOING:-0}" == 1 ]] && BUILD_PLAYER_FLAGS="$BUILD_PLAYER_FLAGS --keep-going"
        [[ "$ENGINELIB" == 1 ]] && BUILD_PLAYER_FLAGS="$BUILD_PLAYER_FLAGS --enginelib $ENGINELIBS_OUT"
        run bash -euo pipefail -c "
            for flavour in $PLAYER_FLAVOURS; do
                variants='$RELEASE_VARIANTS'; [[ \$flavour == development ]] && variants='full:'
                for pair in \$variants; do
                    variant=\${pair%%:*} suffix=\${pair#*:}
                    for backend in $PLAYER_BACKENDS; do
                        tree=build/players-build/linux-x64-\$backend-\$flavour\${suffix:+-\$suffix}
                        tools/players/build_linux_player.sh $BUILD_PLAYER_FLAGS $ZIP_FLAG --variant \$variant \$backend \$flavour \
                            \$tree $PLAYERS_OUT -- $OPTION_FLAGS $ENGINE_WARNING_FLAGS $CCACHE_FLAGS
                        # packaged: its tree (objects with debug information, about 9 GB) only fills the disk;
                        # all of them took 87 GB of the nightly parity job's 96 (ccache rebuilds one)
                        rm -rf \$tree
                    done
                done
            done
        "
        ;;
    web)
        run bash -euo pipefail -c "
            for flavour in $PLAYER_FLAVOURS; do
                variants='$RELEASE_VARIANTS'; [[ \$flavour == development ]] && variants='full:'
                for pair in \$variants; do
                    variant=\${pair%%:*} suffix=\${pair#*:}
                    id=web-wasm32-gles3-\$flavour\${suffix:+-\$suffix}
                    dev=OFF; bt=Release; [[ \$flavour == development ]] && { dev=ON; }
                    for threads in OFF ON; do
                        tree=build/players-build/\$id-threads\$threads
                        cmake --preset engine-web-release -S engine -B \$tree -DCMAKE_BUILD_TYPE=\$bt -DJASPERENGINE_PLAYER=ON \
                            -DGRAPHIC_BACKEND=gles3 -DEMSCRIPTEN_THREAD_SUPPORT=\$threads -DJASPERENGINE_DEVELOPMENT_BUILD=\$dev \
                            -DJASPERENGINE_PLAYER_VARIANT=\$variant $OPTION_FLAGS $CCACHE_FLAGS
                        cmake --build \$tree --target jasperengine-player $JOBS_FLAG
                    done
                    python3 tools/players/package_player.py --platform web --arch wasm32 --backend gles3 --flavour \$flavour \
                        --variant \$variant --build build/players-build/\$id-threadsOFF --build-mt build/players-build/\$id-threadsON \
                        --out $PLAYERS_OUT $ZIP_FLAG
                    if [[ $ENGINELIB == 1 ]]; then
                        python3 tools/players/package_enginelib.py --platform web --arch wasm32 --backend gles3 --flavour \$flavour \
                            --variant \$variant --build build/players-build/\$id-threadsOFF --build-mt build/players-build/\$id-threadsON \
                            --out $ENGINELIBS_OUT $ENGINELIB_ZIP
                    fi
                done
            done
        "
        ;;
    android)
        PLAYER_BACKENDS="${PLAYER_BACKENDS:-gles3}"
        for backend in $PLAYER_BACKENDS; do
            [[ "$backend" == gles3 ]] || { echo "PLAYER_BACKENDS is gles3 for android: its platform layer makes an EGL context only (got $backend)" >&2; exit 1; }
        done
        run bash -euo pipefail -c "
            for flavour in $PLAYER_FLAVOURS; do
                variants='$RELEASE_VARIANTS'; [[ \$flavour == development ]] && variants='full:'
                for pair in \$variants; do
                    variant=\${pair%%:*} suffix=\${pair#*:}
                    for backend in $PLAYER_BACKENDS; do
                        dir=build/players-build/android-\$backend-\$flavour\${suffix:+-\$suffix}
                        CMAKE_CXX_COMPILER_LAUNCHER=ccache JASPERENGINE_ANDROID_ABIS=${PLAYER_ANDROID_ABIS:-} JASPERENGINE_ANDROID_JOBS=$BUILD_JOBS \
                            tools/players/android_player.sh \$flavour \$dir \$backend \$variant
                        python3 tools/players/package_player.py --platform android --arch universal --backend \$backend --flavour \$flavour \
                            --variant \$variant --android-dir \$dir --symbols \$dir/symbols --out $PLAYERS_OUT $ZIP_FLAG
                        # one engine library archive per ABI, from each of Gradle's native trees (.cxx/<type>/<hash>/<abi>)
                        # configured again with machine-code objects: the player's ThinLTO bitcode passes R14 (S102 §9)
                        if [[ $ENGINELIB == 1 ]]; then
                            trees=\$(find engine/workspaces/androidstudio/app/.cxx -path '*/enginelib/fingerprint.txt' | sed 's|/enginelib/fingerprint.txt\$||' | sort)
                            [[ -n \"\$trees\" ]] || { echo 'ENGINELIB=1: no Android tree wrote enginelib/' >&2; exit 1; }
                            for tree in \$trees; do
                                abi=\$(basename \$tree)
                                libtree=build/players-build/enginelib-android-\$abi
                                JASPERENGINE_ANDROID_JOBS=$BUILD_JOBS tools/players/android_enginelib.sh \$tree \$libtree
                                python3 tools/players/package_enginelib.py --platform android --arch universal --abi \$abi \
                                    --backend \$backend --flavour \$flavour --variant \$variant --build \$libtree --out $ENGINELIBS_OUT $ENGINELIB_ZIP
                                rm -rf \$libtree
                            done
                        fi
                        # packaged: the variant's native trees (every ABI's objects with debug information, about
                        # 35 GB) only fill the disk; the next variant configures trees of its own. All five took 151
                        # GB, and the linker died of SIGBUS on a full 96 GB disk (nightly 46192772195)
                        rm -rf engine/workspaces/androidstudio/app/.cxx engine/workspaces/androidstudio/app/build/intermediates/cxx \$dir
                    done
                done
            done
        "
        ;;
    *) echo "PLAYER_PLATFORM is linux, web or android here (Windows, macOS and iOS runtimes have no build target)" >&2; exit 1 ;;
    esac
    ;;
unit-tests)
    BT="${BUILD_TYPE:-RelWithDebInfo}"
    CORE_PRESET=engine-linux-tests
    EDITOR_PRESET=linux-ci
    case "$SANITIZE_LIST" in
        "") ;;
        thread) CORE_PRESET=engine-linux-tsan; EDITOR_PRESET=linux-tsan; BT="${BUILD_TYPE:-Debug}" ;;
        *) CORE_PRESET=engine-linux-asan; EDITOR_PRESET=linux-asan; BT="${BUILD_TYPE:-Debug}" ;;
    esac
    CORE_DIR="$OUT/core-tests$VARIANT"
    CORE_RESULT="core$VARIANT"
    VK_ENV=""
    if [[ "$LINUX_BACKEND" == vulkan ]]; then
        [[ -z "$SANITIZE_LIST" ]] && CORE_PRESET=engine-linux-tests-vulkan
        CORE_DIR="$OUT/core-tests-vulkan$VARIANT"
        CORE_RESULT="core-vulkan$VARIANT"
        VK_ENV="VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json"
    elif [[ "$LINUX_BACKEND" == gles3 ]]; then
        [[ -z "$SANITIZE_LIST" ]] && CORE_PRESET=engine-linux-tests-gles3
        CORE_DIR="$OUT/core-tests-gles3$VARIANT"
        CORE_RESULT="core-gles3$VARIANT"
    fi
    EDITOR_DIR="$OUT/editor-tests$VARIANT"
    EDITOR_RESULT="editor$VARIANT"
    # a filtered run proves only that something ran; an unfiltered one has to reach AC7's counts
    CORE_MIN=$CORE_MIN_TESTS
    EDITOR_MIN=$EDITOR_MIN_TESTS
    UNIT_SHARD="${UNIT_SHARD:-}"
    UNIT_PROCESSES="${UNIT_PROCESSES:-1}"
    [[ "$UNIT_PROCESSES" =~ ^[1-9][0-9]*$ ]] || { echo "UNIT_PROCESSES is a positive number" >&2; exit 1; }
    UNIT_PARALLEL="${UNIT_PARALLEL:-1}"
    [[ "$UNIT_PARALLEL" =~ ^[1-9][0-9]*$ ]] || { echo "UNIT_PARALLEL is a positive number" >&2; exit 1; }
    UNIT_LP_THREADS="${UNIT_LP_THREADS:-2}"
    [[ "$UNIT_LP_THREADS" =~ ^[1-9][0-9]*$ ]] || { echo "UNIT_LP_THREADS is a positive number" >&2; exit 1; }
    UNIT_TIMEOUT="${UNIT_TIMEOUT:-$PROCESS_TIMEOUT}"
    [[ "$UNIT_TIMEOUT" =~ ^[0-9]+$ ]] || { echo "UNIT_TIMEOUT is a number of seconds (0: no limit)" >&2; exit 1; }
    UNIT_BUILD_PART="${UNIT_BUILD_PART:-}"
    UNIT_CTEST="${UNIT_CTEST:-}"
    [[ "$UNIT_CTEST" =~ ^[a-z0-9_-]*$ ]] || { echo "UNIT_CTEST is a CTest label (e.g. crash)" >&2; exit 1; }
    for part in "$UNIT_SHARD" "$UNIT_BUILD_PART"; do
        [[ -z "$part" || "$part" =~ ^[1-9][0-9]*/[1-9][0-9]*$ ]] || { echo "UNIT_SHARD and UNIT_BUILD_PART are K/N, e.g. 1/2" >&2; exit 1; }
    done
    PART_NINJA_FLAGS="${BUILD_JOBS:+-j $BUILD_JOBS}"
    [[ "${KEEP_GOING:-0}" == 1 ]] && PART_NINJA_FLAGS="$PART_NINJA_FLAGS -k 0"
    # a shard of an unfiltered run has its share of AC7's counts
    if [[ -n "$UNIT_SHARD" ]]; then
        SHARDS="${UNIT_SHARD#*/}"
        CORE_MIN=$(( (CORE_MIN + SHARDS - 1) / SHARDS ))
        EDITOR_MIN=$(( (EDITOR_MIN + SHARDS - 1) / SHARDS ))
    fi
    if [[ "${UNIT_TEST_ARGS:-}" == *--gtest_filter* ]]; then CORE_MIN=1; EDITOR_MIN=1; fi
    # (UNIT_SUITES=core|editor: the name S03's interim target used)
    UNIT_SUITE="${UNIT_SUITE:-${UNIT_SUITES:-all}}"
    [[ "$UNIT_SUITE" == "core editor" ]] && UNIT_SUITE=all
    [[ "$UNIT_SUITE" =~ ^(all|core|editor)$ ]] || { echo "UNIT_SUITE must be all, core or editor" >&2; exit 1; }
    CORE=0; EDITOR=0
    [[ "$UNIT_SUITE" != editor ]] && CORE=1
    [[ "$UNIT_SUITE" != core ]] && EDITOR=1
    run bash -euo pipefail -c "
        # <tree> <target>: the target, or with UNIT_BUILD_PART only that part of its objects
        build_tests() {
            if [[ -n '$UNIT_BUILD_PART' ]]; then
                python3 -I tools/ci/unit_split.py objects --build-dir \"\$1\" --target \"\$2\" --part '$UNIT_BUILD_PART' > \"\$1/unit-build-part.txt\"
                ninja -C \"\$1\" -f unit-part.ninja $PART_NINJA_FLAGS \$(cat \"\$1/unit-build-part.txt\")
            else
                cmake --build \"\$1\" --target \"\$2\" $JOBS_FLAG
            fi
        }
        # <binary>: the test arguments, with UNIT_SHARD narrowed to that shard's suites
        test_args() {
            if [[ -n '$UNIT_SHARD' ]]; then
                $TEST_WRAP python3 -I tools/ci/unit_split.py args --binary \"\$1\" --shard '$UNIT_SHARD' \
                    --timings tools/ci/unit-timings.json -- ${UNIT_TEST_ARGS:-}
            else
                echo '${UNIT_TEST_ARGS:-}'
            fi
        }
        if [[ $CORE == 1 ]]; then
            cmake --preset $CORE_PRESET -S engine -B $CORE_DIR -DCMAKE_BUILD_TYPE=$BT -DGRAPHIC_BACKEND=$LINUX_BACKEND \
                $OPTION_FLAGS $LINKER_FLAGS -DJASPERENGINE_WARNINGS=ON -DJASPERENGINE_WERROR=$WERROR_VALUE $DEV_ENGINE_FLAGS $CCACHE_FLAGS
            build_tests $CORE_DIR jasperengine-core-tests
        fi
        if [[ $EDITOR == 1 ]]; then
            cmake --preset $EDITOR_PRESET -B $EDITOR_DIR -DCMAKE_BUILD_TYPE=$BT $OPTION_FLAGS $LINKER_FLAGS \
                -DJASPERENGINE_WERROR=$WERROR_VALUE $CCACHE_FLAGS
            build_tests $EDITOR_DIR jasperengine-editor-tests
        fi
        [[ '${RUN:-1}' == 0 || -n '$UNIT_BUILD_PART' ]] && exit 0
        set -f  # a --gtest_filter pattern is not a glob
        status=0
        # <binary> <result> <min tests> [env...]: its tests, gated; with UNIT_PARALLEL>1 or UNIT_PROCESSES>1
        # runs balanced shards through unit_split.py run (each under its own Xvfb and LP_NUM_THREADS cap
        # when parallel), writing <result>-<k>.xml and gating all XMLs together
        run_binary() {
            local binary=\$1 result=\$2 min=\$3 base out shards rc=0
            shift 3
            base=\$(test_args \$binary) || return 1
            if [[ $UNIT_PARALLEL -gt 1 || $UNIT_PROCESSES -gt 1 ]]; then
                shards=$UNIT_PROCESSES
                [[ $UNIT_PARALLEL -gt \$shards ]] && shards=$UNIT_PARALLEL
                env \"\$@\" python3 -I tools/ci/unit_split.py run \
                    --binary \$binary --result-prefix $RESULTS/\$result \
                    --parallel $UNIT_PARALLEL --shards \$shards \
                    --timings tools/ci/unit-timings.json \
                    --min-tests \$min --max-skipped 0 \
                    --xvfb --lp-threads $UNIT_LP_THREADS --timeout $UNIT_TIMEOUT \
                    --wrapper '$TEST_WRAP' -- \$base || rc=1
                return \$rc
            fi
            out=$RESULTS/\$result.xml
            rm -f \$out
            env \"\$@\" tools/with-xvfb.sh $TEST_WRAP \$binary --gtest_output=xml:\$out \$base || rc=1
            $GTEST_GATE --xml \$out --min-tests \$min --max-skipped 0 || rc=1
            return \$rc
        }
        if [[ $CORE == 1 ]]; then
            run_binary $CORE_DIR/tests/core/jasperengine-core-tests $CORE_RESULT $CORE_MIN $VK_ENV || status=1
            # the CTest tests of the label (CTest's JUnit XML, which the gate reads too)
            if [[ -n '$UNIT_CTEST' ]]; then
                rm -f $RESULTS/$CORE_RESULT-ctest.xml
                ctest --test-dir $CORE_DIR -L '^$UNIT_CTEST\$' --output-on-failure \
                    --output-junit \$PWD/$RESULTS/$CORE_RESULT-ctest.xml || status=1
                $GTEST_GATE --xml $RESULTS/$CORE_RESULT-ctest.xml --max-skipped 0 || status=1
            fi
        fi
        if [[ $EDITOR == 1 ]]; then
            run_binary $EDITOR_DIR/jasperengine-editor-tests $EDITOR_RESULT $EDITOR_MIN || status=1
        fi
        exit \$status
    "
    ;;
htmlui-tests)
    BT="${BUILD_TYPE:-Release}"
    [[ -n "$SANITIZE_LIST" ]] && BT="${BUILD_TYPE:-Debug}"
    TESTS_DIR="$OUT/htmlui-tests-$HTMLUI_BACKEND$VARIANT"
    RESULT="htmlui-$HTMLUI_BACKEND$VARIANT"
    VK_ENV=""
    [[ "$HTMLUI_BACKEND" == vulkan ]] && VK_ENV="VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json"
    HTMLUI_SHARD="${HTMLUI_SHARD:-}"
    [[ -z "$HTMLUI_SHARD" || "$HTMLUI_SHARD" =~ ^[1-9][0-9]*/[1-9][0-9]*$ ]] || { echo "HTMLUI_SHARD is K/N, e.g. 1/2" >&2; exit 1; }
    HTMLUI_PARALLEL="${HTMLUI_PARALLEL:-1}"
    [[ "$HTMLUI_PARALLEL" =~ ^[1-9][0-9]*$ ]] || { echo "HTMLUI_PARALLEL is a positive number" >&2; exit 1; }
    HTMLUI_PERF_FILTER='*Perf*.*:CompatFocusTest.PerFrameCost'
    HTMLUI_TIMEOUT="${HTMLUI_TIMEOUT:-$PROCESS_TIMEOUT}"
    [[ "$HTMLUI_TIMEOUT" =~ ^[0-9]+$ ]] || { echo "HTMLUI_TIMEOUT is a number of seconds (0: no limit)" >&2; exit 1; }
    run bash -euo pipefail -c "
        cmake --preset engine-linux-release -S engine -B $TESTS_DIR -DCMAKE_BUILD_TYPE=$BT \
            -DJASPERENGINE_HTMLUI_TESTS=ON -DGRAPHIC_BACKEND=$HTMLUI_BACKEND $OPTION_FLAGS $LINKER_FLAGS $ENGINE_WARNING_FLAGS $DEV_ENGINE_FLAGS $CCACHE_FLAGS
        cmake --build $TESTS_DIR --target jasperengine-htmlui-tests $JOBS_FLAG
        [[ '${RUN:-1}' == 0 ]] && exit 0
        set -f  # a --gtest_filter pattern is not a glob
        binary=$TESTS_DIR/tests/htmlui/jasperengine-htmlui-tests
        args='${HTMLUI_TEST_ARGS:-}'
        if [[ -n '$HTMLUI_SHARD' ]]; then
            args=\$($TEST_WRAP python3 -I tools/ci/unit_split.py args --binary \$binary --shard '$HTMLUI_SHARD' \
                --timings tools/ci/unit-timings.json -- \$args)
        fi
        status=0
        if [[ $HTMLUI_PARALLEL -gt 1 ]]; then
            env $VK_ENV python3 -I tools/ci/unit_split.py run \
                --binary \$binary --result-prefix $RESULTS/$RESULT \
                --parallel $HTMLUI_PARALLEL \
                --timings tools/ci/unit-timings.json \
                --min-tests 1 --max-skipped $HTMLUI_MAX_SKIPPED \
                --allow-skip-reason '$HTMLUI_ALLOWED_SKIP' \
                --xvfb --lp-threads 2 \
                --isolate-perf '$HTMLUI_PERF_FILTER' --timeout $HTMLUI_TIMEOUT \
                --wrapper '$TEST_WRAP' -- \$args || status=1
        else
            rm -f $RESULTS/$RESULT.xml
            env $VK_ENV tools/with-xvfb.sh $TEST_WRAP \$binary --gtest_output=xml:$RESULTS/$RESULT.xml \$args || status=1
            $GTEST_GATE --xml $RESULTS/$RESULT.xml --max-skipped $HTMLUI_MAX_SKIPPED --allow-skip-reason '$HTMLUI_ALLOWED_SKIP' || status=1
        fi
        exit \$status
    "
    ;;
htmlui-editor-tests)
    BT="${BUILD_TYPE:-Release}"
    run bash -euo pipefail -c "
        cmake --preset linux-release -B $OUT/editor -DCMAKE_BUILD_TYPE=$BT -DJASPERENGINE_HTMLUI_EDITOR_TESTS=ON \
            $OPTION_FLAGS $LINKER_FLAGS -DJASPERENGINE_WERROR=$WERROR_VALUE -DCMAKE_INSTALL_PREFIX=$OUT/editor-install $CCACHE_FLAGS
        cmake --build $OUT/editor --target jasperengine-editor jasperengine-htmlui-editor-tests $JOBS_FLAG
        [[ '${RUN:-1}' == 0 ]] && exit 0
        set -f  # a --gtest_filter pattern is not a glob
        rm -f $RESULTS/htmlui-editor.xml
        status=0
        tools/with-xvfb.sh $OUT/editor/jasperengine-htmlui-editor-tests \
            --gtest_output=xml:$RESULTS/htmlui-editor.xml ${HTMLUI_TEST_ARGS:-} || status=1
        # the live Google Fonts test skips without HTMLUI_LIVE_NETWORK=1
        $GTEST_GATE --xml $RESULTS/htmlui-editor.xml --max-skipped 1 || status=1
        exit \$status
    "
    ;;
mcp-tests)
    SUITE="${MCP_SUITE:-ci}"
    [[ "$SUITE" == ci || "$SUITE" == all ]] || { echo "MCP_SUITE must be ci or all" >&2; exit 1; }
    [[ "$SUITE" == all && -z "${JASPER_FIXTURE:-}" ]] && { echo "MCP_SUITE=all needs the fixture project: JASPER_FIXTURE, build/fixture-unity or ~/je/fixture-unity" >&2; exit 1; }
    # (SANITIZE: the install of that build, `SANITIZE=... tools/build.sh linux`; TSan's start needs its wrapper)
    EDITOR_INSTALL="build/linux/editor$SANITIZE_SUFFIX-install"
    [[ -x "$ROOT/$EDITOR_INSTALL/bin/jasperengine-editor" ]] || { echo "No editor at $EDITOR_INSTALL; run ${SANITIZE:+SANITIZE=$SANITIZE }tools/build.sh linux" >&2; exit 1; }
    [[ -n "$SANITIZE_SUFFIX" ]] && ENV_FLAGS+=(-e "JASPER_EDITOR=${TEST_WRAP:+$TEST_WRAP }/src/$EDITOR_INSTALL/bin/jasperengine-editor")
    # (no leak check here: an editor's exit reports what the GL driver it unloaded kept, frames of an unmapped
    # module that no suppression can name; the unit tests hold the leak check)
    [[ -n "$SANITIZE_SUFFIX" ]] && ENV_FLAGS+=(-e "ASAN_OPTIONS=abort_on_error=1:detect_leaks=0:strict_string_checks=1")
    SUITE_FLAGS="--suite $SUITE"
    [[ "$SUITE" == all ]] && SUITE_FLAGS=""
    # (each argument quoted once more: the command runs through bash -c)
    ARGS="$(printf '%q ' ${PASSTHROUGH[@]+"${PASSTHROUGH[@]}"}) ${MCP_TEST_ARGS:-}"
    # DOCKER_GPU=1: the real-GPU lane (docs/testing.md): the chunks a plan puts on the lane "gpu" run
    # on the host's NVIDIA GPU through tools/gpu/env.sh's headless X server(s) (JE_GPU_DISPLAY,
    # JASPER_MCP_GPU_DISPLAYS); every other test of the run on llvmpipe, as everywhere
    GPU_LANE=""
    [[ "${DOCKER_GPU:-0}" == 1 ]] && GPU_LANE=". tools/gpu/env.sh && export JASPER_MCP_GPU_LANE=1 &&"
    run bash -euo pipefail -c "
        rm -f $RESULTS/mcp.json
        $GPU_LANE dbus-run-session -- tools/mcp/run-tests.sh $SUITE_FLAGS --json $RESULTS/mcp.json $ARGS
    "
    ;;
web-gate)
    NAME="${GATE:-sample-project}"
    case "$NAME" in
        sample-project) WEB_DIR="$OUT" ;;
        sample-project-threads) WEB_DIR="$OUT-threads" ;;
        *)
            [[ "$NAME" =~ ^[A-Za-z0-9_-]+$ && -f "$ROOT/tools/web/gates/$NAME.json" ]] \
                || { echo "GATE must be sample-project, sample-project-threads or a tools/web/gates/<name>.json" >&2; exit 1; }
            # a gate of another test project's build names it ("project": savegame-quota runs build/web-savegame)
            PROJECT_NAME="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1])).get("project", sys.argv[2]))' \
                "$ROOT/tools/web/gates/$NAME.json" "$NAME")"
            WEB_DIR="$OUT-$PROJECT_NAME"
            # a test project's pthreads build (WEB_THREADS=1 WEB_PROJECT=<name> tools/build.sh web)
            [[ "${WEB_THREADS:-0}" == 1 ]] && WEB_DIR="$OUT-threads-$PROJECT_NAME" ;;
    esac
    SHOT_NAME="$NAME"
    if [[ "${WASM_SIMD:-1}" == 0 ]]; then
        WEB_DIR="$WEB_DIR-scalar"
        SHOT_NAME="$NAME-scalar"
    fi
    [[ -f "$ROOT/$WEB_DIR/$ENGINE_TARGET.html" ]] || { echo "No web build at $WEB_DIR; run tools/build.sh web" >&2; exit 1; }
    run bash -euo pipefail -c "
        mkdir -p $RESULTS/web
        python3 tools/web/browser_gate.py --root $WEB_DIR --page $ENGINE_TARGET.html --until-ready \
            --baseline tools/web/gates/$NAME.json --screenshot $RESULTS/web/$SHOT_NAME.png \
            --transcript $RESULTS/web/$SHOT_NAME.log ${GATE_ARGS:-}
    "
    ;;
android)
    # Gradle writes its intermediates next to the project, so the output
    # directory is only used for the copied APK.
    APK_DIR="$OUT"
    PROJECT_ENV=""
    if [[ -n "${ANDROID_PROJECT:-}" ]]; then
        [[ "$ANDROID_PROJECT" =~ ^[A-Za-z0-9_-]+$ && -d "$ROOT/tools/test-projects/$ANDROID_PROJECT" ]] \
            || { echo "ANDROID_PROJECT must name a directory of tools/test-projects (got $ANDROID_PROJECT)" >&2; exit 1; }
        APK_DIR="$OUT-$ANDROID_PROJECT"
        # app/build.gradle builds this project instead of engine/project
        PROJECT_ENV="JASPERENGINE_PROJECT_ROOT=/src/tools/test-projects/$ANDROID_PROJECT"
    fi
    if [[ -n "${ANDROID_ABIS:-}" ]]; then
        [[ "$ANDROID_ABIS" =~ ^(arm64-v8a|armeabi-v7a|x86_64)(,(arm64-v8a|armeabi-v7a|x86_64))*$ ]] \
            || { echo "ANDROID_ABIS must list arm64-v8a, armeabi-v7a, x86_64 (got $ANDROID_ABIS)" >&2; exit 1; }
        # app/build.gradle builds only these
        PROJECT_ENV="$PROJECT_ENV JASPERENGINE_ANDROID_ABIS=$ANDROID_ABIS"
    fi
    if [[ -n "${ANDROID_END_PROCESS_ON_QUIT:-}" ]]; then
        [[ "$ANDROID_END_PROCESS_ON_QUIT" == true || "$ANDROID_END_PROCESS_ON_QUIT" == false ]] \
            || { echo "ANDROID_END_PROCESS_ON_QUIT must be true or false (got $ANDROID_END_PROCESS_ON_QUIT)" >&2; exit 1; }
        # the manifest's jasperengine.endProcessOnQuit (Player > Android > End Process On Quit)
        PROJECT_ENV="$PROJECT_ENV JASPERENGINE_ANDROID_END_PROCESS_ON_QUIT=$ANDROID_END_PROCESS_ON_QUIT"
    fi
    mkdir -p "$ROOT/$APK_DIR"
    # Gradle's output also goes to gradle.log: a deprecation in our Gradle files fails the build
    # (tools/ci/check_gradle_warnings.py; the template sets --warning-mode all)
    # The NDK app/build.gradle pins, installed before Gradle when the SDK lacks it: the Android Gradle
    # plugin's own download of it has no retry (main's run 44404218432 failed on a Premature EOF)
    run bash -euo pipefail -c "
        # the NDK and CMake the template pins are the image's (no download in a fresh container)
        tools/ci/check_android_image.sh
        cd engine/workspaces/androidstudio
        ndk=\$(sed -n 's/^ *ndkVersion = \"\\(.*\\)\"\$/\\1/p' app/build.gradle)
        [[ -n \"\$ndk\" ]] || { echo 'no ndkVersion in app/build.gradle' >&2; exit 1; }
        if [[ ! -f \"\$ANDROID_HOME/ndk/\$ndk/source.properties\" ]]; then
            /src/tools/ci/retry.sh bash -c \"sdkmanager --install 'ndk;\$ndk' > /dev/null && test -f '\$ANDROID_HOME/ndk/\$ndk/source.properties'\"
        fi
        env $PROJECT_ENV CMAKE_CXX_COMPILER_LAUNCHER=ccache JASPERENGINE_ANDROID_JOBS=$BUILD_JOBS ./gradlew --no-daemon assembleDebug 2>&1 | tee /src/$APK_DIR/gradle.log
        # (ccache hashes the build folder into each object: a folder that changes between runs misses them all)
        echo \"android: $BUILD_JOBS jobs; CMake build folders: \$(cd app && ls -d .cxx/*/*/* 2> /dev/null | tr '\\n' ' ')\"
        cp app/build/outputs/apk/debug/*.apk /src/$APK_DIR/
        python3 /src/tools/ci/check_gradle_warnings.py /src/$APK_DIR/gradle.log
    "
    ls -l "$ROOT/$APK_DIR"/*.apk
    ;;
esac
