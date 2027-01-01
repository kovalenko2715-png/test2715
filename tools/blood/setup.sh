#!/bin/sh
# Puts Blood on this machine, in ~/.blood. Safe to run again: it does nothing when the version is there.
#   sh tools/blood/setup.sh          installs it
#   sh tools/blood/setup.sh hook     run by .claude/settings.json when a session starts: installs only in a cloud session,
#                                    and puts blood on the PATH of the session everywhere
# The download is checked against SHA256SUMS.txt beside this file, not against sums fetched with it.
# install.sh is Blood's own installer, unchanged. A newer Blood: change VER, the sums, install.sh and the skill together.
set -eu
VER=0.0.25
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
bin="$HOME/.blood/bin"

add_path() {
  [ -n "${CLAUDE_ENV_FILE:-}" ] && [ -x "$bin/blood" ] || return 0
  printf 'export PATH="%s:$PATH"\n' "$bin" >> "$CLAUDE_ENV_FILE"
}

if [ "${1:-}" = hook ] && [ "${CLAUDE_CODE_REMOTE:-}" != true ]; then add_path; exit 0; fi

# Blood builds through Clang 16 or newer
clang_ok() {
  v=$("${BLOOD_CC:-clang}" -dumpversion 2>/dev/null | cut -d. -f1) || return 1
  [ -n "$v" ] && [ "$v" -ge 16 ] 2>/dev/null
}
if [ "$(uname -s)" = Linux ] && ! clang_ok; then
  as_root=""; [ "$(id -u)" = 0 ] || as_root=sudo
  if command -v apt-get >/dev/null 2>&1 && { [ -z "$as_root" ] || command -v sudo >/dev/null 2>&1; }; then
    { $as_root apt-get update -qq && $as_root apt-get install -y -qq clang lld; } >/dev/null || true
  fi
  clang_ok || echo "Blood needs Clang 16 or newer and this machine has none. Install it, or name it in BLOOD_CC." >&2
fi

if [ ! -s "$HOME/.blood/toolchains/v$VER/std-store/sysroot.k2" ]; then
  case "$(uname -sm)" in
    "Darwin arm64") host=macos-arm64 ;;
    "Linux x86_64") host=linux-x86_64 ;;
    "Linux aarch64") host=linux-arm64 ;;
    *) echo "There is no ready-made Blood for $(uname -sm)." >&2; exit 1 ;;
  esac
  tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
  file="blood-$VER-$host.tar.gz"
  curl -fsSL --proto '=https' --retry 3 -o "$tmp/$file" "https://github.com/anomalyco/blood/releases/download/v$VER/$file"
  sh "$here/install.sh" --version "$VER" --archive "$tmp/$file" --checksums "$here/SHA256SUMS.txt"
fi
add_path
"$bin/blood" --version
