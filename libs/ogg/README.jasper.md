# libogg in JasperEngine

- Upstream: https://xiph.org/ogg/, release `libogg-1.3.6`
  (`https://downloads.xiph.org/releases/ogg/libogg-1.3.6.tar.xz`, SHA-256
  `5c8253428e181840cd20d41f3ca16557a9cc04bad4a3d04cce84808677fa1061`). BSD-3-Clause (`COPYING`;
  contributors in `AUTHORS`).
- Used by: libvorbis's encoder (`libs/vorbis/`) and the export's audio cook
  (`editor/audio/AudioCook`), which pages its packets. Editor only.

## Vendored (byte for byte from the release)
`COPYING`, `AUTHORS`, `include/ogg/ogg.h`, `include/ogg/os_types.h`, `src/bitwise.c`,
`src/framing.c`, `src/crctable.h`. Not vendored: `doc/`, the build files and the test programs.

## Patches

None: every vendored file is byte for byte the release's. Our own file is `include/ogg/config_types.h` (below),
written in place of configure's output, not a patch to an upstream file. A change to an upstream file goes here,
numbered, and the changed place carries a `JasperEngine patch` comment.

## Ours
- `include/ogg/config_types.h`: written by hand in place of configure's output of
  `config_types.h.in`: the `<stdint.h>` fixed-width types.
- Built inside the `vorbis_encoder` library (root `CMakeLists.txt`, see `libs/vorbis/README.jasper.md`).

## Updating
Copy the same file set from the new release and compare `config_types.h.in` with the hand-written
header; then follow libvorbis's update steps.
