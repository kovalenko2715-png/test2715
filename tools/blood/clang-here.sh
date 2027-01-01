#!/bin/sh
# Clang for somebody who may not install programs: Debian's and Ubuntu's own packages, unpacked into ~/.blood/clang instead of installed. Needs no sudo.
#   sh tools/blood/clang-here.sh
# ~/.blood/bin/clang then calls it, and ./bloodlathe finds that by itself. To be rid of it: delete ~/.blood/clang and ~/.blood/bin/clang
set -eu
for t in apt-get apt-cache dpkg-deb; do command -v $t >/dev/null 2>&1 || { echo "This way works only on Debian and Ubuntu. Elsewhere unpack a ready-made Clang 16 or newer from https://github.com/llvm/llvm-project/releases into your home folder, and name it: export BLOOD_CC=/that/folder/bin/clang" >&2; exit 1; }; done
to=$HOME/.blood/clang; bin=$HOME/.blood/bin; rm -rf "$to"; mkdir -p "$to/apt/lists/partial" "$to/apt/cache/archives/partial" "$to/debs" "$bin"; : > "$to/apt/status"
# its own list of packages, because the machine's may be empty or too old to fetch from, and as if nothing were installed, so that it fetches all it needs
apt() { c=$1; shift; "$c" -o Dir::State::Lists="$to/apt/lists" -o Dir::Cache="$to/apt/cache" -o Dir::Cache::Archives="$to/apt/cache/archives" -o Dir::State::status="$to/apt/status" -o Debug::NoLocking=1 "$@"; }
echo "Looking up the packages"; apt apt-get update -qq
v=$(apt apt-cache depends clang | sed -n 's/^ *Depends: clang-\([0-9]*\)$/\1/p' | head -1)
[ -n "$v" ] && [ "$v" -ge 16 ] || { echo "The newest Clang of this system is ${v:-none}, and it takes 16" >&2; exit 1; }
all=$(apt apt-cache depends --recurse --no-recommends --no-suggests --no-conflicts --no-breaks --no-replaces --no-enhances "clang-$v" "lld-$v" | grep '^[a-z0-9]' | sort -u)
echo "Fetching Clang $v with what it needs, about 150 MB"; cd "$to/debs"
# shellcheck disable=SC2086
apt apt-get download -qq $all
for d in *.deb; do dpkg-deb -x "$d" "$to/root"; done; cd /; rm -rf "$to/debs" "$to/apt"
r=$to/root; for d in lib lib64; do [ -e "$r/$d" ] || [ ! -d "$r/usr/$d" ] || ln -s "usr/$d" "$r/$d"; done
# the libraries Clang runs with. Not the C library: for that it has to take the one of the machine
mkdir -p "$to/lib"; for f in "$r"/usr/lib/*-linux-gnu/*.so.* "$r"/lib/*-linux-gnu/*.so.*; do
  case ${f##*/} in ld-*|libc.so*|libm.so*|libmvec*|libpthread*|libdl.so*|librt.so*|libresolv*|libnss*|libutil*|libanl*|libnsl*|libthread_db*|libBrokenLocale*|libc_malloc*|libmemusage*|libpcprofile*) ;; *) [ ! -e "$f" ] || ln -sf "$f" "$to/lib/" ;; esac; done
cat > "$bin/clang" <<END
#!/bin/sh
# written by tools/blood/clang-here.sh
LD_LIBRARY_PATH='$to/lib'\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}; export LD_LIBRARY_PATH
exec '$r/usr/lib/llvm-$v/bin/clang' --sysroot='$r' -B'$r/usr/bin' "\$@"
END
chmod +x "$bin/clang"; "$bin/clang" --version | head -1
