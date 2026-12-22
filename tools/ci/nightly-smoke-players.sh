#!/usr/bin/env bash
# The release editor and Linux player runtimes the nightly's smoke jobs run (.github/workflows/nightly.yml
# smoke, tools/ci/nightly-smoke.sh): the ones CI built for a release (build-release.yml), never a build of
# their own. One backend per call (opengl, gles3 or vulkan: the players of glcore, gles3 or vulkan):
#
#   tools/ci/nightly-smoke-players.sh run <run id> <version> <backend>
#       that run's release: its editor-linux-install and player-archives-linux-<players> artifacts
#   tools/ci/nightly-smoke-players.sh published <backend> <commit>
#       the newest published nightly-YYYYMMDD, when it is of <commit>: its Linux editor zip and its
#       linux-*-<players>-* archives, each checked against the release's SHA256SUMS
#   tools/ci/nightly-smoke-players.sh install
#       what one of those fetched: tools/ci/release-players.sh installs the archives into build/players
#       in the runtime image, each against the hash table the release editor embeds, a tampered copy refused
#
# A fetch puts the editor in build/linux/editor-install (what was there is replaced), the archives and
# the version in build/smoke-players/, and version=<version> in GITHUB_OUTPUT. gh on the host
# (GITHUB_REPOSITORY, GH_TOKEN); install runs `tools/build.sh exec runtime`.
# Exit 3, saying why (a notice on GitHub Actions), when there is nothing to smoke with: the run has no
# Linux editor or players (its release failed before them), no nightly is published yet, or the newest
# is of another commit (smoke the commit the editor is of, or nothing). Exit 2 on bad arguments.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

usage() { sed -n '2,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
OUT=build/smoke-players
PREFIX=""
[[ "${GITHUB_ACTIONS:-}" == true ]] && PREFIX="::notice::"

players_of() {
    case "$1" in
        opengl) echo glcore ;;
        gles3|vulkan) echo "$1" ;;
        *) usage ;;
    esac
}

# nothing to smoke with: say why, in the job's summary too
skip() {
    echo "${PREFIX}nightly smoke skipped: $*" >&2
    [[ -n "${GITHUB_STEP_SUMMARY:-}" ]] && echo "Nightly smoke skipped: $*" >> "$GITHUB_STEP_SUMMARY"
    exit 3
}

# the files Python's zipfile wrote with their Unix modes (tools/ci/platform-common.sh ci_zip_dir), modes kept
unzip_modes() {
    python3 -I - "$1" "$2" <<'PYUNZIP'
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    for info in archive.infolist():
        path = archive.extract(info, sys.argv[2])
        mode = (info.external_attr >> 16) & 0o777
        if mode and not info.is_dir():
            os.chmod(path, mode)
PYUNZIP
}

[[ $# -ge 1 ]] || usage
MODE="$1"
shift
[[ "$MODE" == install ]] || REPO="${GITHUB_REPOSITORY:?GITHUB_REPOSITORY (owner/name) names the repository}"
case "$MODE" in
install)
    [[ $# -eq 0 && -f "$OUT/version" ]] || usage
    VERSION="$(cat "$OUT/version")"
    # the release editor installs every fetched archive, the Linux ones where tools/smoke-test.sh looks
    tools/build.sh exec runtime tools/ci/release-players.sh "$VERSION" "$OUT/archives" build/players linux-
    exit 0
    ;;
run)
    [[ $# -eq 3 && "$1" =~ ^[0-9]+$ && "$2" =~ ^[A-Za-z0-9][A-Za-z0-9._+-]*$ ]] || usage
    RUN="$1" VERSION="$2" PLAYERS="$(players_of "$3")"
    have="$(gh api "repos/$REPO/actions/runs/$RUN/artifacts" --paginate --jq '.artifacts[] | select(.expired | not) | .name')"
    for name in editor-linux-install "player-archives-linux-$PLAYERS"; do
        grep -qx "$name" <<< "$have" || skip "run $RUN has no $name artifact (its release stopped before it; that failure is reported on its own)"
    done
    rm -rf "$OUT"
    mkdir -p "$OUT"
    # (each into a folder of its own, emptied before a retry: gh refuses to overwrite a file)
    for pair in "editor-linux-install editor" "player-archives-linux-$PLAYERS archives"; do
        read -r name dir <<< "$pair"
        # shellcheck disable=SC2016  # (the inner script's own arguments)
        tools/ci/retry.sh bash -c 'rm -rf "$4" && gh run download "$1" --repo "$2" -n "$3" -D "$4"' _ "$RUN" "$REPO" "$name" "$OUT/$dir"
    done
    rm -rf build/linux/editor-install
    mkdir -p build/linux
    tar -C build/linux -xf "$OUT/editor/editor-linux-install.tar"
    ;;
published)
    [[ $# -eq 2 && "$2" =~ ^[0-9a-f]{40}$ ]] || usage
    PLAYERS="$(players_of "$1")" COMMIT="$2"
    found="$(tools/ci/release.sh newest-nightly)"
    [[ -n "$found" ]] || skip "no nightly release is published yet, and this run built none (the first nightly release brings the players)"
    read -r VERSION released <<< "$found"
    [[ "$released" == "$COMMIT" ]] \
        || skip "the newest nightly release, $VERSION, is of $released, not $COMMIT: the next nightly release smokes this commit"
    EDITOR_ZIP="JasperEngine-$VERSION-linux-x86_64.zip"
    rm -rf "$OUT"
    mkdir -p "$OUT/archives"
    tools/ci/retry.sh gh release download "$VERSION" --repo "$REPO" -D "$OUT" --clobber \
        -p SHA256SUMS -p "$EDITOR_ZIP" -p "jasperengine-player-linux-*-$PLAYERS-*-$VERSION.zip"
    # every file downloaded is one the release lists, at its hash
    count=0
    for file in "$OUT"/*; do
        name="$(basename "$file")"
        [[ "$name" == SHA256SUMS || -d "$file" ]] && continue
        grep -q "  $name\$" "$OUT/SHA256SUMS" || { echo "nightly-smoke-players: SHA256SUMS of $VERSION lists no $name" >&2; exit 1; }
        count=$((count + 1))
    done
    (cd "$OUT" && sha256sum -c --ignore-missing --quiet SHA256SUMS)
    [[ -f "$OUT/$EDITOR_ZIP" ]] || { echo "nightly-smoke-players: $VERSION has no $EDITOR_ZIP" >&2; exit 1; }
    compgen -G "$OUT/jasperengine-player-*.zip" > /dev/null \
        || { echo "nightly-smoke-players: $VERSION has no linux $PLAYERS player archive" >&2; exit 1; }
    mv "$OUT"/jasperengine-player-*.zip "$OUT/archives/"
    echo "nightly-smoke-players: $count files of $VERSION match its SHA256SUMS"
    rm -rf build/linux/editor-install
    mkdir -p build/linux/editor-install/bin
    unzip_modes "$OUT/$EDITOR_ZIP" build/linux/editor-install/bin
    ;;
*) usage ;;
esac

echo "$VERSION" > "$OUT/version"
[[ -n "${GITHUB_OUTPUT:-}" ]] && echo "version=$VERSION" >> "$GITHUB_OUTPUT"
echo "nightly-smoke-players: the $VERSION editor in build/linux/editor-install, its linux $PLAYERS player archives in $OUT/archives"
