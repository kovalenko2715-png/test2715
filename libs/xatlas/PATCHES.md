# xatlas in JasperEngine

- Upstream: https://github.com/jpcy/xatlas (MIT, `LICENSE` here; `xatlas.cpp` also carries the
  MIT notices of thekla_atlas and Fast-BVH, which it derives from).
- Version: `master` at commit `f700c7790aaa030e794b52ba7791a05c085faf0c` (2022-07-26, "Merge pull
  request #107 from T-rvw/upgrade_premake_to_use_vs2022"), upstream's latest.
- Vendored subset: `source/xatlas/xatlas.h` and `source/xatlas/xatlas.cpp`, unchanged. The C API
  (`xatlas_c.h`), the viewer, the tests and the build scripts are not here.
- Build: `CMakeLists.txt` (ours), a static library linked by the editor only
  (`configure_jasperengine_editor_target`); warnings off like every vendored library. It is
  compiled with `XA_MULTITHREADED=0`: the cook needs the same charts for the same input on every
  machine, and runs on a job lane of its own.
- Users: only `editor/model/LightmapUnwrap.cpp` includes it (no xatlas type leaves that file).

## Patches

None: the two files are upstream's bytes. An upgrade copies them again and rechecks
`LightmapUvTest.GenerateLightmapUvsIsValid` and `.IdenticalInEveryFamily`.
