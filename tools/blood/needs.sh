#!/bin/sh
# Looks for every program Bloodlathe needs and lists all that are missing at once, each with how to get it. Installs nothing. Ends with 1 if something is missing.
#   sh tools/blood/needs.sh          before setup.sh: Clang is left out where setup.sh can install it by itself
#   sh tools/blood/needs.sh after    Clang has to be there now
missing=; say() { missing="$missing
  $1"; }
has() { command -v "$1" >/dev/null 2>&1; }
root=; [ "$(id -u)" = 0 ] || root=none; [ -z "$root" ] || ! has sudo || root="sudo "
os=$(uname -s); apt=; [ "$os" != Linux ] || ! has apt-get || apt=yes
# how to get PROGRAM, as a package of Debian and Ubuntu
get() { if [ -z "$apt" ]; then echo "install it with your package manager"; elif [ "$root" = none ]; then echo "ask whoever looks after this computer: apt-get install $1"; else echo "${root}apt-get install -y $1"; fi; }
for t in git curl perl tar; do has $t || say "$t: $(if [ "$os" = Darwin ]; then echo "xcode-select --install"; else get $t; fi)"; done
n=none; ! has node || n=$(node -p 'process.versions.node' 2>/dev/null) || n=none
[ "${n%%.*}" != none ] && [ "${n%%.*}" -ge 22 ] 2>/dev/null || say "Node 22 or newer, and here is $n: https://nodejs.org/en/download. Without sudo: take the ready-made archive there, unpack it in your home folder and put its bin folder on the PATH"
v=$("${BLOOD_CC:-clang}" -dumpversion 2>/dev/null | cut -d. -f1); [ -n "$v" ] || v=none
if [ "$v" = none ] || ! [ "$v" -ge 16 ] 2>/dev/null; then
  if [ "$os" = Darwin ]; then say "Apple's compiler, version 16 or newer, and here is $v: xcode-select --install, or update it in System Settings"
  elif [ -n "$apt" ] && [ "$root" != none ] && [ "${1:-}" != after ]; then :
  else say "Clang 16 or newer, and here is $v: $(get "clang lld")$([ -z "$apt" ] || printf '\n    or, without sudo, into your home folder, 400 MB: sh tools/blood/clang-here.sh')
    or name one you have: export BLOOD_CC=/path/to/clang"; fi
fi
[ -n "$missing" ] || exit 0
echo "Before it can go on, this is missing:$missing

Then run ./bloodlathe setup again" >&2; exit 1
