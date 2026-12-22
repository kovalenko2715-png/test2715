#!/usr/bin/env bash
# The release's Linux player runtimes for the nightly's MCP shards (.github/workflows/nightly.yml mcp,
# tools/ci/mcp_shard.sh MCP_RELEASE_PLAYERS): the archives build-release.yml's players-linux job built
# from the same commit, so the shards' export tests run games on those instead of compiling their own
# (tools/mcp/build_cache.py JASPER_MCP_RELEASE_PLAYERS installs and takes them), and the engine library
# archives of the same ids, which their compiled games link instead of compiling the engine (S102 AC8:
# unpacked into <dir>/engine-libs/<id>, the editor's JASPER_ENGINE_LIBS_DIR). One archive of each kind per
# runtime id (default linux-x64-glcore-release; the full runtime only, no module variant):
#
#   tools/ci/nightly-mcp-players.sh run <run id> <version> <dir> [<runtime id>...]
#       that run's <kind>-full-<flavour>-linux-<backend> (else <kind>-archives-linux-<backend>) artifacts, kind
#       player and enginelib, waited for
#   tools/ci/nightly-mcp-players.sh published <version> <dir> [<runtime id>...]
#       the published release <version> (the nightly job's decide found it is of this commit), each file
#       checked against its SHA256SUMS
#
# <dir>/pending lists the ids (and enginelib-<id>) at once; <dir>/status.json is written last, whatever happened:
# {"version", "from", "archives": {<id>: "archives/<file>"}, "engine_libs": {<id>: "engine-libs/<id>"}, "why"},
# an id it could not fetch left out and "why" saying so. A run's artifact is waited for until it is there, its
# Players (Linux <backend>) job ended without it, or MCP_PLAYERS_WAIT_MINUTES passed (default 60: the full one
# comes about 20 min into the job, and a shard that falls back to its own build still ends inside its 180; polled
# every MCP_PLAYERS_POLL seconds, default 30). gh on the host (GITHUB_REPOSITORY, GH_TOKEN). Exit 0 with
# status.json written (an archive missing is the tests' fallback, a build, not a failure), 2 on bad arguments.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

usage() { sed -n '2,23p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
say() { echo "nightly-mcp-players: $*" >&2; }

[[ $# -ge 3 ]] || usage
MODE="$1"
shift
case "$MODE" in
run)
    [[ $# -ge 3 && "$1" =~ ^[0-9]+$ ]] || usage
    RUN="$1"
    shift ;;
published) ;;
*) usage ;;
esac
VERSION="$1" DIR="$2"
shift 2
[[ "$VERSION" =~ ^[A-Za-z0-9][A-Za-z0-9._+-]*$ ]] || usage
IDS=("$@")
[[ ${#IDS[@]} -gt 0 ]] || IDS=(linux-x64-glcore-release)
for id in "${IDS[@]}"; do
    [[ "$id" =~ ^linux-x64-(glcore|gles3|vulkan)-(release|development)$ ]] || { say "not a Linux runtime id: $id"; usage; }
done
REPO="${GITHUB_REPOSITORY:?GITHUB_REPOSITORY (owner/name) names the repository}"

# what it fetches: each runtime id's player, and its engine library as enginelib-<id> (the editor's name of it)
ITEMS=()
for id in "${IDS[@]}"; do ITEMS+=("$id" "enginelib-$id"); done

rm -rf "$DIR"
mkdir -p "$DIR/archives"
printf '%s\n' "${ITEMS[@]}" > "$DIR/pending.new"
mv "$DIR/pending.new" "$DIR/pending"
WHY=()
FROM="$MODE${RUN:+ $RUN}"

# status.json, on every exit: the runner's tests wait for it
write_status() {
    python3 -I - "$DIR" "$VERSION" "$FROM" "${WHY[*]-}" <<'PYSTATUS'
import json, os, sys
directory, version, source, why = sys.argv[1:5]
archives = {}
for name in sorted(os.listdir(os.path.join(directory, "archives"))):
    prefix, suffix = "jasperengine-player-", f"-{version}.zip"
    if name.startswith(prefix) and name.endswith(suffix):
        archives[name[len(prefix):-len(suffix)]] = f"archives/{name}"
libs = os.path.join(directory, "engine-libs")
engine_libs = {name: f"engine-libs/{name}" for name in sorted(os.listdir(libs) if os.path.isdir(libs) else [])
               if not name.startswith(".") and os.path.isfile(os.path.join(libs, name, "enginelib-info.json"))}
status = {"version": version, "from": source, "archives": archives, "engine_libs": engine_libs, "why": why}
with open(os.path.join(directory, "status.json.new"), "w") as f:
    json.dump(status, f, indent=1, sort_keys=True)
os.replace(os.path.join(directory, "status.json.new"), os.path.join(directory, "status.json"))
print(f"nightly-mcp-players: {len(archives)} runtime(s) of {version} ({source}): {', '.join(archives) or 'none'}; "
      f"{len(engine_libs)} engine librar{'y' if len(engine_libs) == 1 else 'ies'}: {', '.join(engine_libs) or 'none'}"
      + (f"; {why}" if why else ""), file=sys.stderr)
PYSTATUS
}
trap write_status EXIT

backend_of() { local rest="${1#linux-x64-}"; echo "${rest%-*}"; }
# an item's kind (player, enginelib) and runtime id
kind_of() { [[ "$1" == enginelib-* ]] && echo enginelib || echo player; }
id_of() { echo "${1#enginelib-}"; }

# the artifact's (or the release's) archive of the item, moved into archives/
take() {
    local item="$1" from="$2" file
    file="jasperengine-$(kind_of "$1")-$(id_of "$1")-$VERSION.zip"
    if [[ -f "$from/$file" ]]; then
        mv "$from/$file" "$DIR/archives/"
    else
        WHY+=("$item: no $file in $from")
    fi
}

# the engine library archives taken, unpacked into engine-libs/<id> (tools/ci/enginelib_fetch.py: each file at
# the sha256 its enginelib-info.json lists), where the editor's JASPER_ENGINE_LIBS_DIR finds them
unpack_engine_libs() {
    local zip out
    for zip in "$DIR"/archives/jasperengine-enginelib-*.zip; do
        [[ -f "$zip" ]] || continue
        if ! out="$(python3 -I tools/ci/enginelib_fetch.py extract "$zip" --out "$DIR/engine-libs" 2>&1)"; then
            WHY+=("$(basename "$zip") did not unpack: ${out//$'\n'/ }")
        fi
        rm -f "$zip"
    done
}

case "$MODE" in
run)
    WAIT="${MCP_PLAYERS_WAIT_MINUTES:-60}" POLL="${MCP_PLAYERS_POLL:-30}"
    [[ "$WAIT" =~ ^[0-9]+$ && "$POLL" =~ ^[0-9]+$ ]] || usage
    deadline=$(( $(date +%s) + WAIT * 60 ))
    left=("${ITEMS[@]}")
    while [[ ${#left[@]} -gt 0 ]]; do
        have="$(gh api "repos/$REPO/actions/runs/$RUN/artifacts" --paginate \
            --jq '.artifacts[] | select(.expired | not) | .name' 2>/dev/null || true)"
        # "<name>\t<status>\t<conclusion>" of the run's jobs (a reusable workflow's carry the caller's prefix)
        jobs="$(gh api "repos/$REPO/actions/runs/$RUN/jobs" --paginate \
            --jq '.jobs[] | "\(.name)\t\(.status)\t\(.conclusion // "")"' 2>/dev/null || true)"
        still=()
        for item in "${left[@]}"; do
            # the job's full runtime (or engine library) of the flavour, uploaded alone as soon as it is built (26 and
            # 54 MB, about 20 min into the job), else the backend's whole artifact (every flavour and variant, 1.5 GB,
            # at the job's end)
            id="$(id_of "$item")" kind="$(kind_of "$item")"
            backend="$(backend_of "$id")" name=""
            for candidate in "$kind-full-${id##*-}-linux-$backend" "$kind-archives-linux-$backend"; do
                if grep -qx "$candidate" <<< "$have"; then name="$candidate"; break; fi
            done
            if [[ -n "$name" ]]; then
                # (once per artifact; a folder of its own, emptied before a retry: gh refuses to overwrite a file)
                # shellcheck disable=SC2016  # (the inner script's own arguments)
                if [[ -f "$DIR/download/$name.done" ]] || tools/ci/retry.sh bash -c \
                        'rm -rf "$4" && gh run download "$1" --repo "$2" -n "$3" -D "$4" && touch "$4.done"' _ \
                        "$RUN" "$REPO" "$name" "$DIR/download/$name"; then
                    take "$item" "$DIR/download/$name"
                else
                    WHY+=("$item: $name did not download")
                fi
            elif awk -F'\t' -v b="Players (Linux $backend)" 'index($1, b) && $2 == "completed" { found = 1 } END { exit !found }' <<< "$jobs"; then
                WHY+=("$item: the run's Players (Linux $backend) job ended without $kind-archives-linux-$backend")
            else
                still+=("$item")
            fi
        done
        left=(${still[@]+"${still[@]}"})
        [[ ${#left[@]} -eq 0 ]] && break
        if [[ $(date +%s) -ge $deadline ]]; then
            WHY+=("not in run $RUN after $WAIT min: ${left[*]}")
            break
        fi
        sleep "$POLL"
    done
    ;;
published)
    # the players, then the engine libraries: a release without the one still brings the other
    for kind in player enginelib; do
        what="" prefix="" patterns=(-p SHA256SUMS)
        [[ "$kind" == enginelib ]] && what=" engine library" prefix="enginelib-"
        for id in "${IDS[@]}"; do patterns+=(-p "jasperengine-$kind-$id-$VERSION.zip"); done
        rm -rf "$DIR/download"
        mkdir -p "$DIR/download"
        if ! tools/ci/retry.sh gh release download "$VERSION" --repo "$REPO" -D "$DIR/download" --clobber "${patterns[@]}"; then
            WHY+=("the release $VERSION$what did not download")
            continue
        fi
        # every archive at the hash the release lists, or none of them (none came: take says so)
        if ! (cd "$DIR/download" || exit 1
              compgen -G 'jasperengine-*.zip' > /dev/null || exit 0
              for f in jasperengine-*.zip; do
                  grep -q "  $f\$" SHA256SUMS || { echo "SHA256SUMS of $VERSION lists no $f"; exit 1; }
              done && sha256sum -c --ignore-missing --quiet SHA256SUMS); then
            WHY+=("the$what archives of $VERSION do not match its SHA256SUMS")
            continue
        fi
        for id in "${IDS[@]}"; do take "$prefix$id" "$DIR/download"; done
    done
    ;;
esac
rm -rf "$DIR/download"
unpack_engine_libs
