#!/usr/bin/env bash
# Makes the binaries of this folder, which BinarySymbolsTest (editor/tests/export) and
# `tools/ci/check_stripped.py --self-test` check against expected.txt (docs/specs/content-bundles.md R60):
# each format with and without symbols, built from the two small C files below by the pinned Linux
# toolchain's Clang and lld (all of LLVM's targets and linkers), stripped as the engine's builds strip.
#
#   tools/build.sh exec linux editor/tests/fixtures/binary-symbols/make.sh
#
# ELF: a Linux executable (glibc, the toolchain's sysroot) stripped with a debug link as the release
# link's split leaves it, the same before the split, one built -rdynamic; Android libraries (arm64
# with platform/android/exports.map and without it, armv7 unstripped with -g). PE (lld-link, no CRT): a
# PDB-referencing executable, one with DWARF and a COFF symbol table, one with an export, an SDK DLL.
# Mach-O (ld64.lld, no libSystem): stripped (-x), unstripped with -g (stabs), one exporting its
# functions, and a universal arm64 + x86_64 one. Prints what each holds.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
name="$(python3 -I -c 'import json, sys; print(json.load(open(sys.argv[1]))["name"])' "$root/tools/toolchains/linux-clang.json")"
toolchain="${JASPER_LINUX_TOOLCHAIN_DIR:-/opt/jasper-toolchains/$name}"
bin="$toolchain/bin"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
# lld picks its linker by the name it runs as
ln -s "$bin/lld" "$work/lld-link"
ln -s "$bin/lld" "$work/ld64.lld"

cat > "$work/game.c" <<'C'
__attribute__((visibility("hidden"))) int engine_tick(int frame) { return frame * 3 + 1; }
int main(void) { return engine_tick(0) - 1; }
C
cat > "$work/leak.c" <<'C'
int engine_internal(int frame) { return frame * 3 + 1; }
int main(void) { return engine_internal(0) - 1; }
C
cat > "$work/android.c" <<'C'
typedef struct { int namesz, descsz, type; char name[8]; int api; } AndroidIdent;
__attribute__((section(".note.android.ident"), used, aligned(4))) static const AndroidIdent android_ident = {8, 4, 1, "Android", 21};
__attribute__((visibility("default"))) int JNI_OnLoad(void* vm, void* reserved) { return 0x00010006; }
__attribute__((visibility("default"))) void Java_com_jaspergameengine_jasperengine_MainActivity_onBackPressedNative(void* env, void* self) {}
__attribute__((visibility("default"))) void GameActivity_onCreate(void* activity, void* state, unsigned long size) {}
__attribute__((visibility("default"))) int engine_internal(int frame) { return frame * 3 + 1; }
C

cc="$bin/clang"
strip="$bin/llvm-strip"
objcopy="$bin/llvm-objcopy"
out="$here"
rm -f "$out"/elf-* "$out"/pe-* "$out"/macho-*

# ELF, Linux: the release link's split (engine/CMakeLists.txt, JASPERENGINE_SPLIT_SYMBOLS)
"$cc" --target=x86_64-linux-gnu --sysroot="$toolchain/sysroot" -fuse-ld=lld -O1 -g -fvisibility=hidden "$work/game.c" -o "$out/elf-exe-symbols"
"$objcopy" --only-keep-debug "$out/elf-exe-symbols" "$work/elf-exe.debug"
"$strip" --strip-debug --strip-unneeded -o "$out/elf-exe-clean" "$out/elf-exe-symbols"
"$objcopy" "--add-gnu-debuglink=$work/elf-exe.debug" "$out/elf-exe-clean"
"$cc" --target=x86_64-linux-gnu --sysroot="$toolchain/sysroot" -fuse-ld=lld -O1 -rdynamic "$work/leak.c" -o "$out/elf-exe-exports"
"$strip" --strip-unneeded "$out/elf-exe-exports"

# ELF, Android: the release link's version script, then the strip AGP and the editor run
android=(-nostdlib -shared -fPIC -O1 -fvisibility=hidden -fuse-ld=lld -Wl,-soname,libjasperengine-android.so)
"$cc" --target=aarch64-linux-android21 "${android[@]}" "-Wl,--version-script=$root/engine/platform/android/exports.map" \
    "$work/android.c" -o "$out/elf-android-arm64-clean.so"
"$strip" --strip-unneeded "$out/elf-android-arm64-clean.so"
"$cc" --target=aarch64-linux-android21 "${android[@]}" "$work/android.c" -o "$out/elf-android-arm64-exports.so"
"$strip" --strip-unneeded "$out/elf-android-arm64-exports.so"
"$cc" --target=armv7a-linux-androideabi21 "${android[@]}" -g "-Wl,--version-script=$root/engine/platform/android/exports.map" \
    "$work/android.c" -o "$out/elf-android-armv7-symbols.so"

# PE: MSVC's release link names its PDB (a CodeView RSDS entry); DWARF with a COFF symbol table is MinGW's
pe=(/entry:main /subsystem:console /nodefaultlib)
"$cc" --target=x86_64-pc-windows-msvc -c -O1 -g "$work/game.c" -o "$work/game.obj"
"$work/lld-link" "${pe[@]}" /debug "/pdb:$work/game.pdb" "/out:$out/pe-clean.exe" "$work/game.obj"
"$cc" --target=x86_64-pc-windows-msvc -c -O1 -gdwarf "$work/game.c" -o "$work/game-dwarf.obj"
"$work/lld-link" "${pe[@]}" /debug:dwarf "/out:$out/pe-symbols.exe" "$work/game-dwarf.obj"
"$cc" --target=x86_64-pc-windows-msvc -c -O1 "$work/leak.c" -o "$work/leak.obj"
"$work/lld-link" "${pe[@]}" /export:engine_internal "/out:$out/pe-exports.exe" "$work/leak.obj"
"$work/lld-link" /dll /noentry /nodefaultlib /export:engine_internal "/out:$out/pe-sdk.dll" "$work/leak.obj"
rm -f "$out"/*.lib "$out"/*.exp "$out"/*.pdb

# Mach-O: the release link's strip -x; -g objects leave a debug map (stabs) in an unstripped image
for arch in arm64 x86_64; do
    "$cc" --target=$arch-apple-macos11 -c -O1 -fvisibility=hidden "$work/game.c" -o "$work/game-$arch.o"
    "$work/ld64.lld" -arch $arch -platform_version macos 11.0 11.0 -e _main -x -o "$work/macho-clean-$arch" "$work/game-$arch.o"
done
cp "$work/macho-clean-arm64" "$out/macho-clean"
"$cc" --target=arm64-apple-macos11 -c -O1 -g -fvisibility=hidden "$work/game.c" -o "$work/game-g.o"
"$work/ld64.lld" -arch arm64 -platform_version macos 11.0 11.0 -e _main -o "$out/macho-symbols" "$work/game-g.o"
"$cc" --target=arm64-apple-macos11 -c -O1 "$work/leak.c" -o "$work/leak.o"
"$work/ld64.lld" -arch arm64 -platform_version macos 11.0 11.0 -e _main -x -o "$out/macho-exports" "$work/leak.o"
# a universal binary (no lipo in the toolchain): the fat header, each slice at a 16 KB boundary
python3 -I - "$work/macho-clean-arm64" "$work/macho-clean-x86_64" "$out/macho-universal-clean" <<'PY'
import struct, sys
slices = [(0x0100000C, 0, open(sys.argv[1], "rb").read()), (0x01000007, 3, open(sys.argv[2], "rb").read())]
header, body, offset = struct.pack(">II", 0xCAFEBABE, len(slices)), b"", 0x4000
for cputype, subtype, data in slices:
    header += struct.pack(">IIIII", cputype, subtype, offset, len(data), 14)
    body += b"\0" * (offset - 0x4000 - len(body)) + data
    offset = (offset + len(data) + 0x3FFF) & ~0x3FFF
open(sys.argv[3], "wb").write(header + b"\0" * (0x4000 - len(header)) + body)
PY

for file in "$out"/elf-* "$out"/pe-* "$out"/macho-*; do
    echo "== $(basename "$file") ($(stat -c %s "$file") bytes)"
    "$bin/llvm-readobj" --file-headers --sections --dyn-syms --coff-exports --coff-debug-directory --macho-dysymtab "$file" 2>/dev/null \
        | grep -E 'Format|Type:|Name: |Symbol \{|Machine|Arch|SymbolCount|PointerToSymbolTable|ilocalsym|nlocalsym|iextdefsym|nextdefsym|PDBFileName' \
        | head -80 || true
    "$bin/llvm-nm" -a "$file" 2>/dev/null | head -40 || true
done
