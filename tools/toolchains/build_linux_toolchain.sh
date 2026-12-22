#!/usr/bin/env bash
# Builds the pinned Linux toolchain's archives (docs/specs/S102-prebuilt-engine-library.md R18) from
# tools/toolchains/linux-clang.json, byte for byte the same on every machine: the build runs in the
# description file's ubuntu:22.04 image (pinned by digest) with its tools from the same Ubuntu snapshot
# as the sysroot, and every archive is written with sorted names, one time and no owners.
#
#   tools/toolchains/build_linux_toolchain.sh [--out DIR] [--cache DIR] [--check] [--twice]
#
#   --out DIR    where the archives, SHA256SUMS and build.log go (default build/toolchains/linux)
#   --cache DIR  the downloads, kept between runs and checked again on each (default build/toolchains/cache)
#   --check      fails unless the archives match the sha256 and sizes of the description file
#   --twice      builds a second time from an empty output and staging directory, and fails unless
#                every archive is byte-identical to the first build's
#
# Needs Docker and the network. linux_toolchain.py does the work; this script only pins its environment.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/toolchains/linux"
CACHE="$ROOT/build/toolchains/cache"
CHECK=""
TWICE=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --cache) CACHE="$2"; shift 2 ;;
        --check) CHECK="--check"; shift ;;
        --twice) TWICE=1; shift ;;
        *) sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2 ;;
    esac
done
DESCRIPTION="$ROOT/tools/toolchains/linux-clang.json"
field() { python3 -I -c 'import json, sys; d = json.load(open(sys.argv[1])); [d := d[k] for k in sys.argv[2:]]; print(d)' "$DESCRIPTION" "$@"; }
IMAGE="$(field build image)"
MIRROR="$(field ubuntu mirror)"
GH_URL="$(field build gh url)"
GH_SHA256="$(field build gh sha256)"
mkdir -p "$OUT" "$CACHE"
OUT="$(cd "$OUT" && pwd)"
CACHE="$(cd "$CACHE" && pwd)"

# the container of the build in progress: stopped with this script (a killed docker client leaves it running)
CONTAINER=""
trap '[[ -n "$CONTAINER" ]] && docker rm -f "$CONTAINER" >/dev/null 2>&1' EXIT
trap 'exit 143' TERM INT

build() {
    local out="$1"
    mkdir -p "$out"
    CONTAINER="jasper-linux-toolchain-$$-$RANDOM"
    # The container's own tools come from the description file's snapshot. apt checks the snapshot's
    # InRelease signature and every package's hash itself; TLS peer checks are off only for this first
    # install, which brings the CA certificates (the image has none) that every later download checks.
    docker run --rm -i --name "$CONTAINER" -v "$ROOT:/src:ro" -v "$out:/out" -v "$CACHE:/cache" -w /src \
        -e "HOST_UID=$(id -u)" -e "HOST_GID=$(id -g)" -e "MIRROR=$MIRROR" -e "GH_URL=$GH_URL" -e "GH_SHA256=$GH_SHA256" \
        -e "CHECK=$CHECK" "$IMAGE" bash -euo pipefail -c '
            export DEBIAN_FRONTEND=noninteractive
            rm -f /etc/apt/sources.list.d/*
            printf "deb $MIRROR %s main universe\n" jammy jammy-updates jammy-security > /etc/apt/sources.list
            insecure="-o Acquire::https::Verify-Peer=false -o Acquire::https::Verify-Host=false -o Acquire::Retries=5"
            # snapshot.ubuntu.com answers 5xx for minutes at a time (nightlies 48219691706, 48463157475): apt
            # retries each file 5 times within seconds, so the whole update and install are tried again after
            # longer pauses before the build gives up
            for pause in 60 180 300 0; do
                if apt-get $insecure update -qq && apt-get $insecure install -y -qq --no-install-recommends \
                        ca-certificates curl python3 zstd gpgv ubuntu-keyring >/dev/null; then
                    break
                fi
                [[ $pause == 0 ]] && { echo "build_linux_toolchain: the snapshot mirror stayed unreachable" >&2; exit 1; }
                echo "build_linux_toolchain: apt failed against the snapshot mirror; trying again in ${pause} s" >&2
                sleep "$pause"
            done
            python3 -I -c "
import hashlib, sys, urllib.request
data = urllib.request.urlopen(sys.argv[1], timeout=120).read()
if hashlib.sha256(data).hexdigest() != sys.argv[2]: sys.exit(\"gh: sha256 mismatch\")
open(\"/tmp/gh.tar.gz\", \"wb\").write(data)" "$GH_URL" "$GH_SHA256"
            tar -xzf /tmp/gh.tar.gz -C /tmp && install -m 0755 /tmp/gh_*/bin/gh /usr/local/bin/gh
            echo "tools: $(python3 --version), $(zstd --version), $(gh --version | head -1), $(dpkg-query -W -f="dpkg \${Version}" dpkg), $(curl --version | head -1)"
            status=0
            HOME=/tmp python3 -I tools/toolchains/linux_toolchain.py build --out /out --cache /cache $CHECK || status=$?
            chown -R "$HOST_UID:$HOST_GID" /out /cache
            exit $status
        ' 2>&1 | tee "$out/build.log"
    return "${PIPESTATUS[0]}"
}

build "$OUT"
if [[ $TWICE == 1 ]]; then
    second="$(mktemp -d "$OUT.second.XXXXXX")"
    trap '[[ -n "$CONTAINER" ]] && docker rm -f "$CONTAINER" >/dev/null 2>&1; rm -rf "$second"' EXIT
    build "$second"
    (cd "$OUT" && sha256sum -- *.tar.zst *.tar) > "$second/first.sums"
    if (cd "$second" && sha256sum -c --strict first.sums); then
        echo "build_linux_toolchain: the second build is byte-identical to the first"
    else
        echo "build_linux_toolchain: the second build differs from the first" >&2
        exit 1
    fi
fi
