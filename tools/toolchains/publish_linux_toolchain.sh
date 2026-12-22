#!/usr/bin/env bash
# Publishes the pinned Linux toolchain's release (docs/specs/S102-prebuilt-engine-library.md R18): the permanent
# GitHub release <release_tag> of tools/toolchains/linux-clang.json with the toolchain and sysroot archives, the
# source archive of the sysroot's packages (the GPL/LGPL source offer), SHA256SUMS and the build log. It refuses
# unless every archive matches the description file and the source offer is complete, and never replaces an
# existing release: a changed toolchain is a new revision. tools/ci/release.sh's prune only touches nightly-*.
# It is a pre-release and never the repository's "Latest release", which only stable editor releases are.
#
#   tools/toolchains/publish_linux_toolchain.sh <dir>       (the --out of build_linux_toolchain.sh)
#
# GITHUB_REPOSITORY (default Arakuma-Studio/JasperEngine) names the repository; gh must be logged in.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
[[ $# -eq 1 && -d "$1" ]] || { sed -n '2,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2; exit 2; }
DIR="$(cd "$1" && pwd)"
REPO="${GITHUB_REPOSITORY:-Arakuma-Studio/JasperEngine}"
TOOL="$ROOT/tools/toolchains/linux_toolchain.py"
field() { python3 -I -c 'import json, sys; d = json.load(open(sys.argv[1])); [d := d[k] for k in sys.argv[2:]]; print(d)' "$ROOT/tools/toolchains/linux-clang.json" "$@"; }
TAG="$(field release_tag)"
NAME="$(field name)"
TOOLCHAIN="$(field assets toolchain name)"
SYSROOT="$(field assets sysroot name)"
SOURCES="$(field assets sources name)"

python3 -I "$TOOL" verify "$DIR"
python3 -I "$TOOL" check-sources "$DIR/$SYSROOT" "$DIR/$SOURCES"
(cd "$DIR" && sha256sum -c --strict SHA256SUMS)
[[ -s "$DIR/build.log" ]] || { echo "publish: no build.log in $DIR" >&2; exit 1; }
# the tag names the commit whose description file the archives match, which must be on GitHub
COMMIT="$(git -C "$ROOT" rev-parse HEAD)"
git -C "$ROOT" diff --quiet HEAD -- tools/toolchains || { echo "publish: tools/toolchains has uncommitted changes" >&2; exit 1; }
[[ -n "$(git -C "$ROOT" branch -r --contains "$COMMIT")" ]] || { echo "publish: push $COMMIT first" >&2; exit 1; }
if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
    echo "publish: $TAG exists; a toolchain release is never replaced (bump the revision for a new one)" >&2
    exit 1
fi
# the source offer's list, readable without the archive
manifest="$(mktemp -d)/${SOURCES%.tar}.json"
python3 -I -c 'import sys, tarfile; sys.stdout.buffer.write(tarfile.open(sys.argv[1]).extractfile("sources.json").read())' "$DIR/$SOURCES" > "$manifest"
notes="$(mktemp)"
cat > "$notes" <<EOF
The pinned Linux toolchain $NAME of docs/specs/S102-prebuilt-engine-library.md (R18): Clang and lld $(field llvm_version)
from LLVM's official release, and a glibc 2.35 sysroot with GCC 11's libstdc++ from Ubuntu 22.04's packages
(snapshot $(field ubuntu mirror)). Every Linux player and Linux C++ game build of JasperEngine compiles with it;
the editor installs it on demand and checks the sha256 values it was built with.

Unpack both archives into one directory: \`$TOOLCHAIN\` (bin/, lib/clang/, share/licenses/) and \`$SYSROOT\` (sysroot/).
Built reproducibly by \`tools/toolchains/build_linux_toolchain.sh\` from \`tools/toolchains/linux-clang.json\`.

Licences: LLVM is Apache-2.0 WITH LLVM-exception (share/licenses/). The sysroot holds Ubuntu packages under their
own licences (usr/share/doc/<package>/copyright), among them GPL and LGPL ones (glibc, GCC's libraries, the Linux
headers). Their complete corresponding sources, the exact Ubuntu source packages, are \`$SOURCES\`, listed in
\`$(basename "$manifest")\`. Vulkan-Headers (Apache-2.0 OR MIT) is in usr/local/include.

This release is permanent: it is never pruned or replaced.
EOF
gh release create "$TAG" --repo "$REPO" --target "$COMMIT" --title "Linux toolchain $NAME" --notes-file "$notes" --prerelease --latest=false \
    "$DIR/$TOOLCHAIN" "$DIR/$SYSROOT" "$DIR/$SOURCES" "$DIR/SHA256SUMS" "$DIR/build.log" "$manifest"
# what was published is what was checked
download="$(mktemp -d)"
gh release download "$TAG" --repo "$REPO" --dir "$download" --pattern '*.tar*' --pattern SHA256SUMS
(cd "$download" && sha256sum -c --strict SHA256SUMS)
python3 -I "$TOOL" verify "$download"
rm -rf "$download"
owner="${REPO%%/*}" name="${REPO#*/}"
flags="$(gh api graphql -f query='query($o: String!, $n: String!, $t: String!) { repository(owner: $o, name: $n) { release(tagName: $t) { isPrerelease isLatest isDraft } } }' \
    -f o="$owner" -f n="$name" -f t="$TAG" --jq '.data.repository.release | "\(.isPrerelease) \(.isLatest) \(.isDraft)"')"
if [[ "$flags" != "true false false" ]]; then
    echo "publish: $TAG is published with isPrerelease isLatest isDraft = $flags, expected true false false: fix it on GitHub" >&2
    exit 1
fi
echo "publish: $TAG published as a pre-release (not Latest) with every asset verified"
