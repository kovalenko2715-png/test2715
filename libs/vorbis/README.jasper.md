# libvorbis in JasperEngine

- Upstream: https://xiph.org/vorbis/, release `libvorbis-1.3.7`
  (`https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.xz`, SHA-256
  `b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b`). BSD-3-Clause (`COPYING`;
  contributors in `AUTHORS`).
- Used by: the export's audio cook (`editor/audio/AudioCook`), which re-encodes clips as Ogg Vorbis
  when their Compression Format is Vorbis. Editor only: a game never links it (it plays Ogg Vorbis
  through SoLoud's stb_vorbis).

## Vendored (byte for byte from the release)
`COPYING`, `AUTHORS`, `include/vorbis/codec.h`, `include/vorbis/vorbisenc.h`, every `lib/*.h`,
`lib/books/**/*.h`, `lib/modes/*.h`, and the `.c` files of upstream's `vorbis` and `vorbisenc`
libraries (`lib/CMakeLists.txt`'s `VORBIS_SOURCES` and `VORBISENC_SOURCES`): `mdct.c smallft.c
block.c envelope.c window.c lsp.c lpc.c analysis.c synthesis.c psy.c info.c floor1.c floor0.c
res0.c mapping0.c registry.c codebook.c sharedbook.c lookup.c bitrate.c vorbisenc.c`.

Not vendored: `vorbisfile` (the engine decodes with stb_vorbis), the tools of `lib/` (`barkmel.c`,
`psytune.c`, `tone.c`), `test/`, `examples/`, `doc/`, `vq/`, the platform folders and the
autotools/CMake files.

## Patches

Every vendored file is byte for byte the release's but for the patches below. A change goes here, numbered, and the changed
place carries a `JasperEngine patch` comment.

1. `lib/psy.c` (`_vp_psy_init`, `p->bark[i]`) and `lib/floor1.c` (`floor1_encode`, `val=-1-(val*2)`): a left shift
   of a negative int, undefined in C, done as a multiply. UBSan stopped the editor's ASan/UBSan unit tests at the
   first Vorbis encode (`psy.c:319: left shift of negative value -11`). Upstream's own fix, xiph/vorbis
   `c2aa86b05e981c96bf381fc6aa11cdd03eccc2fb` (after 1.3.7), taken as is: the same values on every two's-complement
   compiler, so the same bytes.
2. `lib/psy.c` (`_vp_psy_init`, the noise offsets): when `halfoc` hits its `P_BANDS-1` clamp, the interpolation read
   `noiseoff[j][P_BANDS]`, one past the row, with a weight of 0 (UBSan: `psy.c:348: index 17 out of bounds for type
   'float [17]'`, the next report once 1 was in). Upstream's own fix, xiph/vorbis
   `315da9cc9d30484c802b2e2ea150df39e060e2b9` (after 1.3.7), taken as is: the interval moves down one band, whose
   weights are then 0 and 1, so the value is the same `noiseoff[j][P_BANDS-1]` and the bytes are the same.

Both keep `AudioCook.TheSameInputGivesTheSameBytes`' golden hash. Drop them when a release that holds those commits
is vendored.

## Ours
- No source changes beyond the patches above.
- `CMakeLists.txt` (root): the static library `vorbis_encoder` with libogg (`libs/ogg/`),
  `HAVE_ALLOCA_H` off Windows (what upstream's configure finds), external warnings off, and
  `JASPERENGINE_NO_FMA_FLAGS`, so a build does not contract a*b+c differently from another: the
  same input gives the same bytes on every Linux editor (what the export-parity lane compares).
  Identity across operating systems is not guaranteed: the encoder's tables call the C library's
  `sin`, `cos`, `log`, `pow`, `atan` and `rint` (`os.h` maps `rint` to `floor(x + 0.5)` on Windows).

## Updating
Copy the same file set from the new release, build the editor, then run the cook's unit tests
(`UNIT_SUITE=editor UNIT_TEST_ARGS=--gtest_filter=AudioCook*`). Their Linux x86-64 golden hash
changes when the encoder's output does: check the new bytes decode as before, then update it and
bump `kAudioCookVersion` (`editor/audio/AudioCook.h`) so cached cooks are made again.
