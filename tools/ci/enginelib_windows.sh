#!/usr/bin/env bash
# The nightly's Windows leg of the engine library archives (docs/specs/S102-prebuilt-engine-library.md AC3, AC5,
# AC6, AC11), in Git Bash inside an x64 MSVC environment (ilammy/msvc-dev-cmd):
#   1. AC5: the runner's MSVC, the newest it has, is the 14.44 floor or newer (VCToolsVersion), and links the
#      archive built with 14.44 (check_enginelib.py holds the archive to its 14.44 record);
#   2. AC3, AC6: tools/ci/enginelib_link.py with the release editor's jasperengine-editor-cmd.exe, d3d11;
#   3. AC11: R21's update command in dry form, against the runner's up-to-date Visual Studio: setup.exe update
#      --installPath <its path> --passive --norestart, from a working directory outside the Installer folder,
#      exits 0.
#
#   tools/ci/enginelib_windows.sh <engine library archive dir> <unpacked release editor dir>
set -euo pipefail
# shellcheck source-path=SCRIPTDIR source=platform-common.sh
. "$(dirname "${BASH_SOURCE[0]}")/platform-common.sh"
cd "$ROOT"
[[ $# -eq 2 ]] || { sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
ARCHIVES="$1" EDITOR_DIR="$2"
fail() { echo "FAIL: $*" >&2; exit 1; }

# 1. the toolset (AC5, R8: a link.exe of 14.44 or newer links the archive)
tools="${VCToolsVersion:-}"
[[ -n "$tools" ]] || fail "no MSVC environment (VCToolsVersion): run inside the x64 Native Tools environment"
IFS=. read -r major minor _ <<< "$tools"
(( major > 14 || (major == 14 && minor >= 44) )) || fail "the runner's MSVC is $tools, below the 14.44 floor (R8)"
echo "ok: MSVC $tools (the runner's newest), at or above the 14.44 floor"
tools/ci/enginelib_check.sh --no-coverage "$ARCHIVES"

# 2. AC3, AC6
editor="$(find "$EDITOR_DIR" -name jasperengine-editor-cmd.exe -type f | head -n 1)"
[[ -n "$editor" ]] || fail "no jasperengine-editor-cmd.exe under $EDITOR_DIR"
"$PY" tools/ci/enginelib_link.py --platform windows --backend d3d11 --editor "$editor" --archives "$ARCHIVES" --compare-local

# 3. AC11: the update command, dry, against an up-to-date install
vswhere="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
setup="/c/Program Files (x86)/Microsoft Visual Studio/Installer/setup.exe"
[[ -x "$vswhere" && -f "$setup" ]] || fail "no Visual Studio Installer on this runner"
install_path="$("$vswhere" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | tr -d '\r')"
[[ -n "$install_path" ]] || fail "vswhere found no Visual Studio with the C++ tools"
mkdir -p build/vs-update
status=0
(cd build/vs-update && "$setup" update --installPath "$install_path" --passive --norestart) > build/vs-update/setup.log 2>&1 || status=$?
cat build/vs-update/setup.log
[[ $status == 0 ]] || fail "setup.exe update --installPath \"$install_path\" --passive --norestart exited $status, not 0 (R21's documented codes: 3010 restart, 740 elevation, 1001/1618 busy, 1003 in use)"
echo "ok: R21's update command, dry, against $install_path: exit 0"
