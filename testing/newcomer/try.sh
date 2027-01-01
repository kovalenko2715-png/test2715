#!/bin/sh
# What the README says to do on Linux and in WSL, from a machine with nothing on it to a finished model. .github/workflows/newcomer.yml runs it in fresh ones.
#   sh testing/newcomer/try.sh      from the root of the repository. Installs programs with apt, so not on a machine you want to keep as it is
set -eu; cd "$(dirname "$0")/../.."; root=; [ "$(id -u)" = 0 ] || root=sudo
export DEBIAN_FRONTEND=noninteractive
. /etc/os-release; echo "$PRETTY_NAME, $(uname -rm), $(nproc) processors"; free -h | sed -n 2p
$root apt-get update -qq; $root apt-get install -y -qq git curl clang lld nodejs > /dev/null
if [ "$(node -p 'process.versions.node.split(".")[0]')" -lt 22 ]; then
  echo "Its Node is $(node -v), too old: taking 24 from NodeSource"
  if [ -n "$root" ]; then curl -fsSL https://deb.nodesource.com/setup_24.x | sudo -E bash - > /dev/null; else curl -fsSL https://deb.nodesource.com/setup_24.x | bash - > /dev/null; fi
  $root apt-get install -y -qq nodejs > /dev/null
fi
echo "Node $(node -v), $(clang --version | head -1)"
./bloodlathe setup
node testing/newcomer/robot.mjs test-robot
began=$(date +%s); NOOPEN=1 ./bloodlathe build test-robot; echo "The build took $(($(date +%s) - began)) s"
f=out/figure/test-robot/test-robot.glb
grep -aq '"skins"' $f || { echo "It has no bones"; exit 1; }
curl -fsS http://localhost:4170/models.json | grep -q test-robot || { echo "The stage doesn't show it"; exit 1; }
echo "GOOD: $f, on bones, and the stage shows it"
