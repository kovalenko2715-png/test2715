#!/usr/bin/env bash
# tools/ci/mcp_shard.sh <shard-id> <plan-dir>: one CI MCP shard (contract C2; CI design §8.2, §9).
#
# Runs <plan-dir>/mcp-plan/plan-<shard-id>.json (tools/ci/plan_lanes.py, tools/mcp/shard.py plan) in
# the Linux image against build/linux/editor-install, at the plan's "workers" editors (-j; 2 when it has
# none, MCP_WORKERS overrides), without the uncommitted default fixture
# (the CI suite needs none: run_tests.py's ci_files guard), with the MCP suite's slow opt-ins on (the
# real player builds), then gates the results with tools/ci/mcp_gate.py. Writes
# build/test-results/mcp.json and build/test-results/mcp-test-seconds.json.
#
# tools/build.sh mcp-tests cannot run a plan without the fixture: MCP_SUITE=ci passes --suite ci,
# which run_tests.py refuses with --plan, and MCP_SUITE=all requires the fixture. So this runs the
# same command in the image through `tools/build.sh exec linux` (the same mounts and forwarded
# variables, no fixture mount).
#
# The editors' crash reports go to build/test-results/mcp-crash-reports, each failed test's editor logs to
# build/test-results/mcp-failed-logs/<test>, the GNU build IDs of the editor and its engine library to
# build/test-results/mcp-build-ids.txt, followed by what the editors render with (the Mesa package, glxinfo's
# renderer and version, LP_NUM_THREADS, GALLIUM_DRIVER, the CPUs, the heap checks: tools/mcp/harness.py
# graphics_record, which run_tests.py appends as it starts): all are uploaded with the shard's results.
# JASPER_MCP_HEAP_CHECK=1 (the nightly's mcp job; tools/build.sh forwards JASPER_MCP_*) turns glibc's heap checks
# on in the editors (tools/mcp/harness.py heap_check_env).
#
# MCP_WEB_BUILD=1 (the nightly): when the shard holds test_mesh_raycast.py, build its web project
# first (WEB_PROJECT=mesh-raycast tools/build.sh web) and gate as the lane "nightly", where the
# allow list's "runs in nightly" skips must run. JASPER_CI_LANE names the lane otherwise (default mcp).
# MCP_RELEASE_PLAYERS="run <run id> <version>" or "published <version>" (the nightly, when its release is
# of this commit and the editor is stamped <version>): tools/ci/nightly-mcp-players.sh fetches that
# release's linux-x64-glcore-release archive into build/mcp-release-players in the background while the
# shard runs, and tools/mcp/build_cache.py installs and uses it instead of compiling the runtime (a runtime
# the release lacks, or one that did not come, is built as before). Its engine library archive comes with it,
# into build/mcp-release-players/engine-libs, the editor's JASPER_ENGINE_LIBS_DIR: the compile tests link it
# instead of compiling the engine (S102 AC8; their editors wait for it, tools/mcp/harness.py).
# With engine library archives (those, or ci.yml's R17 override), JASPER_LINUX_TOOLCHAIN_DIR names the image's
# pinned Linux toolchain (docker/linux.Dockerfile): the toolchain a prebuilt Linux link needs (S102 R8, R18).
# Exit 1 when the shard fails its gate (or has no plan), 2 on usage.
set -euo pipefail
[[ $# -eq 2 ]] || { echo "usage: tools/ci/mcp_shard.sh <shard-id> <plan-dir>" >&2; exit 2; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
SHARD="$1"
[[ "$SHARD" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "mcp_shard: a shard id is [A-Za-z0-9_-]+, not '$SHARD'" >&2; exit 2; }
PLAN_SRC="$2/mcp-plan/plan-$SHARD.json"
if [[ ! -f "$PLAN_SRC" ]]; then
    echo "mcp_shard: no plan for shard $SHARD at $PLAN_SRC: the changes job could not plan the MCP shards" \
         "(see the fallbacks in $2/lanes.json)" >&2
    exit 1
fi
[[ -x build/linux/editor-install/bin/jasperengine-editor ]] \
    || { echo "mcp_shard: no editor at build/linux/editor-install (tools/build.sh linux, or the editor-install artifact)" >&2; exit 1; }
# (the image sees the checkout at /src: the plan goes inside it)
mkdir -p build/ci-shard build/test-results
PLAN="build/ci-shard/plan-$SHARD.json"
cp "$PLAN_SRC" "$PLAN"
LANE="${JASPER_CI_LANE:-mcp}"
FETCH=""
if [[ -n "${MCP_RELEASE_PLAYERS:-}" ]]; then
    read -r -a players_from <<< "$MCP_RELEASE_PLAYERS"
    export JASPER_MCP_RELEASE_PLAYERS=build/mcp-release-players
    # (the image's path of it: tools/build.sh exec mounts the checkout at /src)
    export JASPER_ENGINE_LIBS_DIR="${JASPER_ENGINE_LIBS_DIR:-/src/$JASPER_MCP_RELEASE_PLAYERS/engine-libs}"
    # (from here: the web build and the tests run meanwhile; a file that needs the runtime waits for it)
    tools/ci/nightly-mcp-players.sh "${players_from[@]}" "$JASPER_MCP_RELEASE_PLAYERS" &
    FETCH=$!
    # a shard that never needed the runtime does not wait for it. (`|| true`: under set -e a failed kill, the
    # fetcher having ended already, made the trap exit 1, so a shard that had passed its gate failed)
    trap 'kill "$FETCH" 2> /dev/null || true' EXIT
fi
if [[ -n "${JASPER_ENGINE_LIBS_DIR:-}" && -z "${JASPER_LINUX_TOOLCHAIN_DIR:-}" ]]; then
    toolchain="$(python3 -I -c 'import json, sys; print(json.load(open(sys.argv[1]))["name"])' tools/toolchains/linux-clang.json)"
    export JASPER_LINUX_TOOLCHAIN_DIR="/opt/jasper-toolchains/$toolchain"
fi
if [[ "${MCP_WEB_BUILD:-0}" == 1 ]]; then
    LANE=nightly
    if grep -q '"file": "test_mesh_raycast.py"' "$PLAN"; then
        env -u JASPER_DOCKER_IMAGE WEB_PROJECT=mesh-raycast tools/build.sh web
    fi
fi
rm -f build/test-results/mcp.json
# the editors' crash reports and the failed tests' editor logs, which their scratch dirs (in the container's
# /tmp) would take with them (tools/mcp/harness.py save_crash_reports, save_failed_logs), and the build IDs
# of the binaries that ran, which symbolize the crashes' frames (tools/ci/report.py names them)
CRASH_DIR=build/test-results/mcp-crash-reports
LOG_DIR=build/test-results/mcp-failed-logs
rm -rf "$CRASH_DIR" "$LOG_DIR"
# (a record: never the shard's failure)
python3 -I tools/ci/report.py build-ids --out build/test-results/mcp-build-ids.txt \
    build/linux/editor-install/bin/jasperengine-editor build/linux/editor-install/bin/libjasperengine.so \
    || echo "mcp_shard: the build IDs were not recorded" >&2
status=0
# the games' builds (an hour or more each, cold) run in the nightly; PR and merge-queue shards leave them to
# the smoke lane, and mcp_gate.py lets their "set JASPER_SLOW_BUILD=1" skips pass outside the nightly
SLOW_BUILD=0
[[ "$LANE" == nightly ]] && SLOW_BUILD=1
WORKERS="${MCP_WORKERS:-$(python3 -I -c 'import json, sys; print(max(1, int(json.load(open(sys.argv[1])).get("workers", 2))))' "$PLAN" 2>/dev/null || echo 2)}"
JASPER_SLOW_BUILD="${JASPER_SLOW_BUILD:-$SLOW_BUILD}" JASPER_SLOW_TESTS=1 tools/build.sh exec linux env -u JASPER_FIXTURE JASPER_MCP_CRASH_DIR="$CRASH_DIR" JASPER_MCP_LOG_DIR="$LOG_DIR" \
    JASPER_MCP_GRAPHICS_RECORD=build/test-results/mcp-build-ids.txt dbus-run-session -- tools/mcp/run-tests.sh --plan "$PLAN" -j "$WORKERS" --json build/test-results/mcp.json || status=$?
echo "mcp_shard: run_tests.py exited $status"
python3 tools/ci/mcp_gate.py --json build/test-results/mcp.json --allowed tools/ci/mcp-allowed-skips.txt \
    --plan "$PLAN" --lane "$LANE" || exit 1
# (a failed test or a crash makes the gate fail above; any other exit of the runner is a failure too)
[[ $status -eq 0 ]] || { echo "mcp_shard: the runner failed (exit $status) though the gate passed" >&2; exit 1; }
