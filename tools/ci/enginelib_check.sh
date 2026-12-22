#!/usr/bin/env bash
# AC2's checks of the engine library archives a job packaged (docs/specs/S102-prebuilt-engine-library.md AC2, R2,
# R6, R8, R14): tools/players/package_enginelib.py --check on each archive (R14's size, its per-game units, Windows'
# debug information and /GL code, its files' sha256), then tools/ci/check_enginelib.py over the directories (a
# broken R6 list, the toolchain pins, any asset over 1.5 GB and, unless --no-coverage, an archive per release player).
#
#   tools/ci/enginelib_check.sh [--no-coverage] [--android-abis "<abi> ..."] <archive dir>...
#
# Exit 1 when a check failed (each said), 2 on usage.
set -euo pipefail
# shellcheck source-path=SCRIPTDIR source=platform-common.sh
. "$(dirname "${BASH_SOURCE[0]}")/platform-common.sh"
cd "$ROOT"
extra=()
while [[ $# -gt 0 && "$1" == --* ]]; do
    case "$1" in
        --no-coverage) extra+=(--no-coverage); shift ;;
        --android-abis) extra+=(--android-abis "$2"); shift 2 ;;
        *) ci_usage "usage: tools/ci/enginelib_check.sh [--no-coverage] [--android-abis \"<abi> ...\"] <archive dir>..." ;;
    esac
done
[[ $# -ge 1 ]] || ci_usage "usage: tools/ci/enginelib_check.sh [--no-coverage] [--android-abis \"<abi> ...\"] <archive dir>..."
failed=0 checked=0
for dir in "$@"; do
    for zip in "$dir"/jasperengine-enginelib-*.zip; do
        [[ -f "$zip" && "$zip" != *-symbols.zip ]] || continue
        "$PY" tools/players/package_enginelib.py --check "$zip" || failed=1
        checked=$((checked + 1))
    done
done
[[ $checked -gt 0 ]] || { echo "FAIL: no jasperengine-enginelib-*.zip in $*"; exit 1; }
"$PY" tools/ci/check_enginelib.py ${extra[@]+"${extra[@]}"} "$@" || failed=1
[[ $failed == 0 ]] || { echo "FAIL: AC2's checks of the engine library archives"; exit 1; }
echo "ok: AC2's checks of $checked engine library archive(s)"
