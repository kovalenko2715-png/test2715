# S102 — Prebuilt engine library for C++-script games

**Status.** Proposal for review (draft PR #628). Nothing here is implemented. The user answered every open question on
2026-11-29 (D8), and then the review findings of that revision (D9). No question is open.
**Companion.** S103 (`docs/specs/S103-android-compile-in-editor.md`): Android builds with native code, made in the editor
without Android Studio or Gradle, on this spec's Android archive.
**Supersedes.** S33 D6 ("A shared compile tree, not a relocatable package") and S33 Deviations (g). S33 R8-R11
(the shared compile tree) stay as written: they become this spec's fallback.
**Depends on.** S30 (players, runtime archives, the hash table compiled into the editor, `chooseBuildMethod`), S33 R5 (project
settings off the engine library) and R8-R11, S34 (modules, variants, `compiledModules()`), the release workflow
(`.github/workflows/build-release.yml`).
**Reference.** Unity's documented build layout (section 4), as a general approach only. No Unity code or file format is taken.
Nothing here touches the do-not-copy list in `README.md` (vcpkg and package managers stay out: the archive is our own
release asset, in the shape S30's player archives already have).

## 1. Goal

A game with C++ scripts (S30's Compile method) compiles only its own code and links an engine library that CI built and the
release ships. Today its first build compiles the whole engine on the user's machine (687 s on 8 cores, 1,630 units, S33 M11).
That compile happens again for every new kit, every module set and every editor update.
The library links safely because the toolchain is pinned or bounded per platform:
- Android, the web and Linux pin an exact toolchain, which the editor installs: the NDK, the emsdk, and for Linux a Clang
  toolchain plus a glibc 2.35 sysroot of our own, as Unity does.
- Windows and Apple use the vendor's documented binary compatibility from a floor toolset: VS 2022 17.14 and Xcode 26.1.1.
  A Windows user below the floor is asked to update Visual Studio, with one click, instead of compiling the engine.

When no prebuilt library fits, the build uses today's shared compile tree (S33 R8), unchanged.

## 2. Scope

**In scope**
- One static engine library archive per platform × backend × variant (S34) × flavour, built by the same CI jobs as the players.
- How the archive is packaged, hashed, downloaded and selected.
- The per-platform toolchain rule that guarantees a match, and the editor's install of the pinned NDK, emsdk and Linux
  toolchain.
- Moving the Linux players and release builds to the pinned Clang toolchain, and the CI images and lanes that follows.
- The game's CMake configure in "prebuilt engine" mode, a fingerprint that proves headers and flags match, and the fallback.
- CI tests of both paths on every platform.
- The nightly MCP suite's compile tests, which then link the run's own archives.
- Android builds with native code made in the editor: specified in the companion S103.

**Out of scope**
- A shared-library engine (`UnityPlayer.so` style). Our C++ scripts use the engine's C++ API (classes, `std::` types), not a C
  ABI, so a DLL boundary needs the same toolchain match and also loses `--gc-sections`, LTO and the S34 module stripping.
- Linking a game on a machine without a compiler. That is still S30's prebuilt-player path; S34 D1 still holds.
- Raising the toolchain floor of engine contributors (README: GCC 11, Clang 16, Xcode 15, VS 2022). The floors here apply
  only to linking a prebuilt library; a contributor's or user's other compiler keeps the shared tree.
- The editor's own build and its Play-mode native scripts (S23), which keep the user's toolchain and the GCC-built editor.
- A Linux toolchain for non-Linux hosts. A Linux game is built on a Linux host, as today.
- C++20 modules (S33 §2).

## 3. Current state (read on `main` ca21606a68)

- **The Compile key.** `Exporter::getSharedBuildCacheDir()` (`editor/Exporter.cpp:1668-1692`) hashes these into
  `<cache>/jasperengine/compile-builds/<16 hex>/`: mode, generator, C/C++ compilers, emsdk path, build type, backend, Development
  flag, extra CMake arguments, C++ standard, 2D/3D physics, navigation, runtime shaders, crash handler, hang watchdog, and the VS
  platform. `prepareCacheTarget()` (`:1778-1830`) takes the tree's lock, or uses the project's own tree when the lock is busy or a
  `ProjectBuild.cmake` exists.
- **Modules are not in the key** (inferred from the code). `compiledModules()` (`:1646`) writes 14 module switches into the
  generated CMakeLists.txt (`:5417`): HTML UI, video, sound layer, voxel, Terrain World and the rest. Most of them change the
  engine library's sources and definitions. Two projects with different module sets therefore share one tree and recompile the
  affected engine units each time they alternate.
- **`SceneMaxValues` capacities no longer exist** (commit 6cf53eff4d, "components hold what they use"). S33's key list still
  names them. `chooseBuildMethod` (`editor/ExporterPrebuilt.cpp:186`) only refuses a player built before that commit.
- **Where Compile runs.** It runs in the editor only for the host desktop and the web (`ExporterPrebuilt.cpp:310-322`). Android
  and iOS with native code export a source project for Android Studio or Xcode. That project's
  `engine/workspaces/androidstudio/app/build.gradle` already pins `ndkVersion` 28.2.13676358 (r28c), as
  `docker/android.Dockerfile` notes.
- **Per-game units inside the engine target.** `core/pool/ShaderPool.cpp` and `core/shader/ShaderVariantCompiler.cpp` include
  the game's generated shader headers (`glsl410.h` and the others, stubs in `engine/shaders/`). S33 R8 already compiles them
  per game.
- **Linux release Compile links with GCC LTO by default** (`JASPERENGINE_RELEASE_LTO`, `engine/CMakeLists.txt:1093-1100`). Its
  comment puts that link at "a quarter of an hour"; S34 M9 measured 4.4 min for the player link on server B. S33 M11's 38 s
  second build was measured before S34 added LTO.
- **The player CI already compiles every combination.** The nightly-20261129 release lists 5 variants × (Windows d3d11/glcore/vulkan,
  Linux glcore/gles3/vulkan, macOS metal/glcore universal, Android gles3 with 4 ABIs, iOS metal, web) release players. The
  full Windows glcore player's engine compile took 10 min on CI (job 141168190779, log timestamps 00:20:05 to 00:30:05).
- **What those objects are, per platform** (from `engine/CMakeLists.txt:975-1160`):

  | Platform | Code generation of the players' engine objects | Usable as shipped? |
  |---|---|---|
  | Windows | `/MT`, `/Gy /Gw`, `/OPT:REF,ICF`, no `/GL`, and `/Z7` debug information in every object | Code yes. Size no: `jasperengine.lib` alone is 2,785,170,248 bytes (full) to 1,793,778,932 (lite2d), measured in the nightly log, against lib.exe's 4 GiB limit (LNK1248; `/Zc:inline`, PRs #196, #205) |
  | Linux | GCC 11 `-flto=auto`: slim GIMPLE objects | No: GCC bytecode links only with the exact GCC version that wrote it (D4) |
  | Android | NDK r28c Clang ThinLTO bitcode | Yes, with the same NDK |
  | macOS, iOS | Apple Clang, no LTO, dSYM split | Yes. iOS already ships a static library: `libJasperEnginePlayer.a` in the iOS player archive, which the user's Xcode links (S30 R14, AC8) |
  | Web | emcc 6.0.10 (`docker/web.Dockerfile`), no LTO | Yes, with the same emsdk |

## 4. Reference

Unity's documented build layout. Every quote is from Unity's own manual.
- **IL2CPP.** "The IL2CPP back end converts all managed assemblies into standard C++ code", and "the C++ compiler compiles the
  generated C++ code and the runtime part of IL2CPP with a native platform compiler"
  ([Introduction to IL2CPP](https://docs.unity.com/en-us/engine/current/manual/programming-environment/scripting-backends/il2cpp/il2cpp-introduction)).
- **The engine is prebuilt.** On Linux, "`UnityPlayer.so` ... contains all the native Unity engine code. It's signed with the
  Unity Technologies certificate", and `GameAssembly.so` holds the converted scripts
  ([Build for Linux](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/linux/build-for)).
  On iOS, "the libiPhone-lib.a file is the Unity runtime static library", and the Libraries folder holds `libil2cpp.a`
  ([Structure of a Unity Xcode project](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/iphone/ios-introducing/structure-of-xcode-project)).
  Desktop and Android link the scripts as a separate shared library. iOS and the web link them statically with the engine.
- **The NDK is pinned.** "Each version of Unity requires a specific version of the Android NDK"; for example 6000.0.38f1+ uses
  r27c (27.2.12479018)
  ([Supported dependency versions](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/android/getting-started/sdksetup/supported-dependency-versions)).
- **Emscripten is bundled and pinned.** "Unity bundles the Emscripten compiler with the Web platform package". Its version is
  fixed per Unity version (4.0.19-unity from 6000.5). "The version of Emscripten that's used to compile the plug-ins must match
  the version of Emscripten that Unity uses", because "the LLVM compiler project doesn't guarantee binary compatibility of build
  artifact files across compiler versions"
  ([Native plug-ins with Emscripten](https://docs.unity.com/en-us/engine/6000.6/manual/platform-specific/webgl/develop/native-plugins-with-emscripten)).
- **Linux uses Unity's own toolchain and sysroot.** "The Linux IL2CPP cross-compiler is a set of sysroot and toolchain packages",
  which "Unity automatically installs". "Unity provides a sysroot to build with which works on all supported Linux platforms"
  (462 MB to 2 GB per host;
  [Linux IL2CPP cross-compiler](https://docs.unity.com/en-us/engine/current/manual/programming-environment/scripting-backends/il2cpp/linux-il2cpp-crosscompiler)).
- **Windows and iOS use the user's Visual Studio and Xcode.** Unity recommends Xcode 15+ for iOS
  ([iOS requirements](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/iphone/ios-introducing/ios-requirements-and-compatibility)).

What we take is the shape: a prebuilt engine library per release; the NDK and Emscripten pinned and installed by the editor;
and the user's own compiler where the vendor guarantees compatibility. What differs: our script boundary is C++ itself, so
the library is static and links with the game's units into one binary, with no C ABI layer.

## 5. Requirements

### Functional — the archive

- **R1. Archive.** CI writes `jasperengine-enginelib-<platform>-<arch>-<backend>-<flavour>[-<variant>]-<version>.zip` next to
  each player archive. Its id is the player's id with `enginelib` in place of `player`. It holds:
  - `lib/`: the static engine library without the per-game units (R6), and every vendored static library it links
    (`rmlui`, `joltphysics`, `lexbor` and the rest). The libraries carry no debug information: line tables only where they
    keep the archive within budget (R14). The full debug information is in a `-symbols.zip` beside it, as for the players.
    Windows is the exception: a static library's debug information is its `/Z7` objects (2.8 GB measured, §3). A zip of
    those would come close to GitHub's 2 GB per-asset limit, so Windows archives publish no `-symbols.zip`. Engine frames
    in a Windows C++ game's crash report resolve through the player's symbols of the same version and variant, which are
    built from the same code.
  - `enginelib-info.json` (D3): the build id, the toolchain that built it, the CMake cache values that shaped it, the
    fingerprint (R7) and the sha256 of every file.
  - No headers. The editor's own engine tree (`FileUtils::getEngineDir()`, which every Compile build already copies) is the
    header source. It is the same commit by construction, and R7 proves it.
- **R2. Coverage.** Archives exist for the release players' combinations: every backend; every S34 variant of the release
  flavour; the full Development flavour; build type Release; C++20; the crash handler and hang watchdog as the players build
  them. Apple archives are universal (macOS arm64+x86_64) or an xcframework (iOS device and simulator), as the players are.
  Android archives are one per ABI, so a build downloads only the ABIs it packages and each asset stays within R14. Nightlies
  publish every archive, the same as stable releases (D8).
- **R3. Integrity.** Each archive's sha256 goes into the table compiled into the editor, `PlayerRuntimeHashes.gen.h` (S30 D5),
  and into the release's `SHA256SUMS`. Install refuses a mismatch and installs atomically to
  `<user-data>/jasperengine/enginelibs/<editorVersion>/<id>/`. This is S30 R9's player-install code, reused.
- **R4. Download on demand.** A build downloads only the archive its target, backend, variant and flavour need, the first time,
  with progress and cancel. Nothing is bundled in the editor installer. `JASPER_ENGINE_LIBS_DIR` and `--engine-libs-dir` point a
  dev editor at locally built archives, as `JASPER_PLAYERS_DIR` does for players.

### Functional — the build

- **R5. Selection.** A Compile build (S30 R5) uses a prebuilt library when all of these hold. Otherwise it uses the shared
  compile tree (S33 R8-R11) exactly as today, and says why (R11):
  - (a) the editor has an exact version tag with a hash table, or a libs dir is given;
  - (b) the project has no `ProjectBuild.cmake` (it may change how anything compiles; S33 R9 already treats it this way);
  - (c) build type Release, C++ standard 20, and no extra CMake arguments beyond the variant's own (the threaded web build);
  - (d) an archive's variant covers `compiledModules()`. The smallest such variant is used, the way S34 R6 picks a player, and
    S30 R5(d)'s rule that a superset is allowed applies;
  - (e) the toolchain passes its platform's rule (R8);
  - (f) the fingerprint matches (R7).

  **Toolchain reasons do not fall back on their own** (D9). When (e) fails in Auto, the build stops and offers the fix: install
  the pinned NDK, emsdk or Linux toolchain (R11), or update Visual Studio (R21). It does not spend minutes compiling the engine
  instead. Compiling locally remains an explicit opt-in: the Engine Library override "Compile Locally",
  `build.engineLibrary: local`, or `--engine-library local`. The other reasons ((a)-(d), (f)) still fall back automatically,
  with the reason shown, because the user cannot fix them by installing anything.
- **R6. Per-game units.** The archive's engine library leaves out `ShaderPool.cpp`, `ShaderVariantCompiler.cpp`, the platform
  `main` and launcher sources, and every source that reads the per-project definitions of S33 R5. The game compiles those with
  its scripts and generated scenes. `engine/CMakeLists.txt` names this list in one place, and both the archive build and the
  game build read it.
- **R7. Fingerprint.** CMake computes it the same way in CI and in the game's configure. It is the sha256 of:
  - the engine tree's headers and CMake files (contents, not times);
  - the compile definitions, include directories (relative to the engine root) and compile options of one engine C++ unit and
    one vendored C unit, from the configure;
  - the R8 toolchain identity.

  The game's configure runs `engine/CMakeLists.txt` with `-DJASPERENGINE_PREBUILT_ENGINE=<dir>`. That configures everything
  as today but replaces the engine and vendored library targets with IMPORTED ones from the archive. Then it compares
  fingerprints. A mismatch fails the configure with the first differing input. The editor reports that failure as a fallback
  reason and reconfigures in the shared tree.
- **R8. Toolchain rule per platform** (D2 has the sources):

  | Platform | The archive is built with | The user's build may use | Editor action |
  |---|---|---|---|
  | Android | NDK r28c (28.2.13676358), as today | exactly that NDK | installs `ndk;28.2.13676358` with the SDK's `sdkmanager` (S30 already requires the SDK) |
  | Web | emsdk 6.0.10, as today | exactly that emsdk version | installs it in `<user-data>/jasperengine/toolchains/emsdk-6.0.10` (`emsdk install/activate 6.0.10`). A user's own emsdk is used for the shared tree only |
  | Windows | MSVC toolset 14.44 (VS 2022 17.14), today's CI toolset (D8), no `/GL` | any MSVC v14x whose `link.exe` is 14.44 or newer (VS 2022 17.14+, VS 2026), `/MT` | checks `cl`/`link` versions; older blocks the build and offers **Update Visual Studio** (R21) |
  | macOS | Xcode 26.1.1 (D9, R19), deployment target 12.0 | Xcode 26.1.1 or newer, or the Command Line Tools for Xcode 26.1.1 or newer | checks `xcodebuild -version`, or `pkgutil --pkg-info=com.apple.pkg.CLTools_Executables` for the Command Line Tools |
  | iOS | Xcode 27.0 (R19, deviation (w)), deployment target 15.0 | Xcode 27.0 or newer, in the exported Xcode project | checks `xcodebuild -version` |
  | Linux | the pinned toolchain (R18): one Clang/lld release with a glibc 2.35 sysroot carrying GCC 11's libstdc++, ThinLTO | exactly that toolchain | installs it in `<user-data>/jasperengine/toolchains/linux-x64-clang-<llvm>-r<N>/`, verified by sha256 (R18) |
- **R9. Android and iOS.** An Android build with native code is made in the editor on this spec's Android archive (S103,
  decided by the user, D8). The exported Android Studio and Xcode projects still link the archive when the NDK and Xcode rules
  hold, and compile the engine sources as today when they do not.
- **R10. Unchanged outputs.** The game links the same libraries with the same release link (S30) as a shared-tree build of the
  same commit. The one exception: Windows objects carry no `/Z7` debug information (R1). On Linux, the players and the
  shared tree's builds use the same pinned toolchain (R18, R20), so parity holds there too. AC6 checks behaviour and
  sections.

### Editor UX (human)

- **R11.** Build Settings shows an **Engine Library** row. It reads "Prebuilt (downloaded)", "Prebuilt (download NN MB)" or
  "Compiled locally: <reason>", with an override (Auto / Prebuilt / Compile Locally). Preferences > External Tools lists
  installed engine libraries (size, Remove, Install from file…) and the pinned toolchains with Install: Android NDK r28c,
  emsdk 6.0.10, and the Linux toolchain on Linux hosts. On macOS without Xcode, the Command Line Tools are enough for a macOS
  C++ game. **Install Command Line Tools** runs `xcode-select --install`, which needs no Apple ID and installs the newest
  release for that macOS ([Installing the command-line tools](https://developer.apple.com/documentation/xcode/installing-the-command-line-tools)).
  iOS still needs Xcode. Settings rows go through the existing settings commands, so they have undo. There is no scene edit.

### Agent UX (MCP, CLI, Lua)

- **R12.** `jasperengine-editor build` prints `engine_library: prebuilt <id>` or `engine_library: local (<reason>)`.
  `--engine-library auto|prebuilt|local` sets the choice; `prebuilt` fails with every reason when it cannot be used, as
  `--method prebuilt` does. MCP `build_project` returns `engine_library` and `engine_library_reasons` in `structuredContent`,
  with `next` naming the install command when a download or toolchain is missing. There is no new schema field. If one is
  needed later, it follows `docs/mcp/conventions.md` and `tools/mcp/budget.json`. `players download` gains
  `enginelib-<id>`. There is no Lua API: this is build-time only.

### Performance

- **R13.** A first C++-script build with an installed archive takes at most 2× a second build in a warm shared tree (S33 M11:
  38 s on server F, 8 jobs), plus the download. On Linux and Android, the first ThinLTO link of the engine is included and is
  measured separately; a relink from the ThinLTO cache takes under 30 s. The budgets are checked by
  `tools/perf/build-bench.sh` (AC7).
- **R14.** An archive is at most 150 MB zipped. The measured reference is the iOS full engine library: 156.7 MB, 45.2 MB
  zipped (M2).

### Data & compatibility

- **R15.** New optional keys only: `project.yaml` `build.engineLibrary` (default `auto`); `enginelib-info.json` schema v1; the
  build result's `engineLibrary`. No version bump. Old projects build as before, and a project that cannot use a prebuilt
  library builds exactly as S33 does.

### CI and toolchains

- **R16. PR lane `prebuilt-enginelib-linux`** (decided, D8). The lane is path-filtered. It runs when a pull request or the
  merge queue changes any of these:
  - the R6 unit list, the R7 fingerprint or the `JASPERENGINE_PREBUILT_ENGINE` path in `engine/CMakeLists.txt`;
  - the archive packaging (`tools/players/package_player.py` and its archive step);
  - the editor's selection code;
  - the R18 toolchain description.

  It builds the Linux full-variant archive with the pinned toolchain on its own cache volume, then runs AC3 on Linux. It is
  blocking once it has been green on `main` for a week, and advisory before that.
- **R17. Editor-only PR override (later phase, gated).** The MCP compile tests of a pull request may link the last nightly's
  archives instead of compiling the engine, when two things hold:
  - the PR changes nothing under `engine/` or the toolchain files;
  - R7's fingerprint matches.

  The harness passes `JASPER_ENGINE_LIBS_DIR` with a CI-only flag that lifts R5(a)'s version lock. That flag is never read by
  a release editor. A fingerprint mismatch falls back to the shared tree. **Gate:** turned on only after 10 consecutive
  nightlies in which:
  - AC3 is green on every platform;
  - AC8's MCP compile files are green on the archives;
  - AC6 is green;
  - no failure was traced to the archive path.

  A later archive-path failure on `main` turns the override off again, until 10 more clean nightlies.
- **R18. The Linux toolchain** (decided, D8; replaces S102's first Linux design). It is one pinned set for Linux x86_64 hosts:
  - **Compiler:** Clang, lld and llvm-ar/ranlib from one official LLVM release (`LLVM-<ver>-Linux-X64.tar.xz`), trimmed to
    the compiler, linker, archiver, compiler-rt builtins and Clang's headers.
  - **Sysroot:** glibc 2.35 and GCC 11's libstdc++ headers and libraries, plus every `-dev` package the engine's Linux link
    names (X11, GL, Vulkan loader, ALSA and the rest of `PLATFORM_LIBS`). These come from Ubuntu 22.04's packages, so a game's
    floor stays S30 R11's glibc 2.35, and its libstdc++ needs are those of today's players.
  - **One description file,** `tools/toolchains/linux-clang.json`, holds the LLVM version, the Ubuntu package list with
    versions, and the sha256 of both archives. CMake, the images and the editor read it.
  - **Build:** `tools/toolchains/build_linux_toolchain.sh` builds the two archives reproducibly.
    - It checks the LLVM tarball against LLVM's published signature.
    - It checks each `.deb` against Ubuntu's signed `InRelease` → `Packages` SHA256 chain.
    - It writes `linux-x64-clang-<llvm>-r<N>.tar.zst` and `linux-x64-sysroot-glibc2.35-r<N>.tar.zst`.
  - **Hosting:** a dedicated GitHub release of this repository, `toolchain-linux-x64-clang-<llvm>-r<N>`.
    - It is immutable and never pruned by the nightly's keep-5 job.
    - Its assets are the two archives, their `SHA256SUMS`, the build log, and the source offer for the sysroot's GPL and
      LGPL packages (the Ubuntu source package names and versions, mirrored as assets).
  - **Verification:** the editor compiles in the two sha256 values (`ToolchainHashes.gen.h`, written from the description
    file). It downloads, verifies and installs atomically, as S30 R9 does. The CI images verify the same sha256 values.
  - **Revisions:** a new LLVM, a changed package list or a rebuilt sysroot is a new `r<N>`. That changes R7's fingerprint
    and the build images, and with them every Linux archive, player and ccache key (§10).
- **R19. Xcode 26.1.1 on CI** (decided, D9). The Apple archives, the Apple players and AC3's macOS and iOS jobs build with
  `/Applications/Xcode_26.1.1.app`, the Xcode that Namespace's macOS images ship today (§10). Nothing is installed and no
  Apple ID is used. Each job selects it per step with `DEVELOPER_DIR`, checks that `xcodebuild -version` reads 26.1.1, and
  fails, rather than using another Xcode, when the image no longer has it. Each archive records the Xcode that built it in
  `enginelib-info.json`, and the editor checks the user's Xcode against that record. So if Namespace drops 26.1.1, the floor
  rises with the next editor release, in a PR that says so, and an installed editor keeps its own floor. iOS builds with
  Xcode 27.0 instead (`/Applications/Xcode_27.app`, `XCODE_PIN_FOR=ios`): deviation (w).
- **R20. Linux players and release builds use the pinned toolchain.** Every Linux player, the Linux archives, AC3 and AC6,
  and the release's Linux game builds compile with R18's toolchain. On a user's machine, the Linux shared tree (the
  fallback) uses R18's toolchain too: a Linux C++ build installs it on demand (R5's toolchain rule). The user's own compiler
  is used only when chosen in Preferences > External Tools, and the build then reports that R10's parity does not hold (D9,
  finding 5). The Linux editor release keeps GCC 11: the editor is not linked
  with games.
- **R21. Update Visual Studio** (decided, D9). When the newest Visual Studio the editor finds (`vswhere -products *
  -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64`) has a toolset older than 14.44, a Windows C++ build stops. The
  message reads "This C++ build needs Visual Studio 2022 17.14 or newer (found <version> at <path>)", with two buttons:
  - **Update Visual Studio** runs `"C:\Program Files (x86)\Microsoft Visual Studio\Installer\setup.exe" update
    --installPath "<installationPath>" --passive --norestart`, elevated (UAC), from a working directory outside the
    Installer folder, as Microsoft's documentation requires
    ([command-line parameters](https://learn.microsoft.com/en-us/visualstudio/install/use-command-line-parameters-to-install-visual-studio)).
    The editor maps the documented exit codes to messages: 0 updated; 3010 updated, restart needed; 740 elevation refused;
    1001 and 1618 another install is running; 1003 Visual Studio is in use, so close it first. After an update, the editor
    checks the version again.
  - **Compile Locally** is the explicit opt-in of R5.

  With no Visual Studio at all, the first button reads **Install Visual Studio**. It opens the Community bootstrapper with
  the C++ desktop workload (`vs_community.exe --add Microsoft.VisualStudio.Workload.NativeDesktop --passive`). The CLI and
  MCP report the same block, with the command in `next`. The CI lanes are covered in §10.

## 6. Design constraints & decisions

- **D1. Why D6 is superseded.** D6 said a CI-built static engine "links safely only with the exact toolchain that built it". Per
  platform that is either avoidable or untrue:
  - Android and the web: we make the user's toolchain the exact one, by installing it. Unity does the same.
  - Windows and Apple: the vendors document compatibility from an older toolset to a newer one.
  - Linux: we pin it too, with our own toolchain and sysroot (D4), as Unity does.

  D6's second objection, that a package must re-derive every definition, goes away with R7's design. The game configures the
  same `engine/CMakeLists.txt` of the same commit, so the definitions are equal by construction, and the fingerprint proves it.
- **D2. Sources for R8.**
  - **Windows.** Microsoft: "Binaries created with different versions of the v140, v141, v142, v143, and v145 build tools can
    be combined. The key rule is that the linker should only work with inputs built by build tools that are the same version
    (or earlier) as itself"; and "Static libraries or object files compiled using the /GL ... or linked using /LTCG aren't
    binary-compatible across versions, including minor version updates"
    ([C++ binary compatibility 2015-2026](https://learn.microsoft.com/en-us/cpp/porting/binary-compat-2015-2017)).
    - Our engine has no `/GL` (`engine/CMakeLists.txt:1118-1123`, `/Gy /Gw /OPT:REF,ICF`; verified by reading).
    - `/std:c++20` is ABI-stable from VS 2019 16.11, with the last library ABI changes in 16.11.14 and 17.2
      ([MSVC C++20 and the /std:c++20 switch](https://devblogs.microsoft.com/cppblog/msvc-cpp20-and-the-std-cpp20-switch/),
      [MSVC's STL completes /std:c++20](https://devblogs.microsoft.com/cppblog/msvcs-stl-completes-stdc20/)).
    - A CRT mismatch (`/MT` against `/MD`, debug against release) or an `_ITERATOR_DEBUG_LEVEL` mismatch fails the link with
      LNK2038 rather than running (inferred: MSVC's `detect_mismatch` records). R7 makes it unreachable anyway.
    - The floor is toolset 14.44 (VS 2022 17.14), today's CI toolset (D8). An older one blocks the build with R21's update
      action, and compiling locally is an explicit opt-in (D9).
  - **macOS and iOS.** libc++'s ABI version 1 is "the stable default"
    ([libc++ ABI versioning](https://libcxx.llvm.org/DesignDocs/ABIVersioning.html)). Features behind `-fexperimental-library`
    "are neither API nor ABI stable" ([libc++ user documentation](https://libcxx.llvm.org/UserDocumentation.html)), so the
    archive build refuses that flag. On Apple, libc++ is the OS's dylib, gated by the deployment target
    ([libc++ availability markup](https://www.llvm.org/releases/9.0.1/projects/libcxx/docs/DesignDocs/AvailabilityMarkup.html)).
    The archive is built with the oldest supported Xcode, so a newer linker reads its objects. Apple requires Xcode 26 for App
    Store uploads since 2026-04-28
    ([SDK minimum requirements](https://developer.apple.com/news/upcoming-requirements/)). The floor is Xcode 26.1.1 for
    both macOS and iOS (D9): it is what CI's images have, and the App Store accepts it. Today's precedent: S30's iOS player is a static library that the user's Xcode links.
  - **Android.** The NDK: "While we attempt to maintain ABI compatibility across NDK releases, this is not always possible ...
    you should use ... the same version of the NDK whenever possible"
    ([NDK C++ library support](https://developer.android.com/ndk/guides/cpp-support)). Our player objects are ThinLTO bitcode,
    which needs the identical LLVM, so the NDK is pinned exactly.
  - **Web.** Emscripten: "there is *no* ABI compatibility guarantee between versions ... You should also rebuild object files
    and libraries in your project when you upgrade emscripten"
    ([Emscripten ChangeLog](https://github.com/emscripten-core/emscripten/blob/main/ChangeLog.md)). So the emsdk is pinned
    exactly, as Unity pins it.
  - **Linux** (background for D4; with an exact pinned toolchain, these guarantees now matter only for the end player's system
    libraries).
    - libstdc++ guarantees that "program binaries linked with the initial release of a library binary will still run
      correctly" with later ones, but "the reverse ... is not true"
      ([libstdc++ ABI policy](https://gcc.gnu.org/onlinedocs/libstdc++/manual/abi.html)).
    - The dual ABI has existed since GCC 5.1, and the new one is the default
      ([dual ABI](https://gcc.gnu.org/onlinedocs/libstdc++/manual/using_dual_abi.html)). A distribution that defaults to the
      old ABI fails at link time (`std::__cxx11` symbols), not at run time.
    - glibc keeps old symbol versions, so objects built against glibc 2.35 link and run on newer glibc
      ([how glibc handles backward compatibility](https://developers.redhat.com/blog/2019/08/01/how-the-gnu-c-library-handles-backward-compatibility/)).
- **D3. `enginelib-info.json` v1.** `{schemaVersion, id, engineVersion, gitSha, flavour, variant, modules[], backend, buildType,
  cxxStandard, toolchain{kind, version, linkerMin, ndk?, emsdk?, xcode?, deploymentTarget?, glibcFloor?}, lto{kind, fat?},
  fingerprint, perGameUnits[], files{path: {sha256, size}}}`. Readers refuse a newer major and name the editor version needed
  (S30 R34).
- **D4. Linux: a pinned Clang toolchain and sysroot** (decided by the user, D8).
  - **Why not the system compiler.** GCC's own status page says C++20 support "was experimental and the ABI of C++20
    features was not stable until GCC 16" ([C++ standards support in GCC](https://gcc.gnu.org/projects/cxx-status.html)).
    Our engine is C++20. Also, "bytecode files generated in one version of GCC do not work with an older or newer version of
    GCC" ([GCC optimize options](https://gcc.gnu.org/onlinedocs/gcc/Optimize-Options.html)). Linking a CI-built library with
    whatever GCC a user has is therefore not guaranteed.
  - **What we do.** We ship the exact toolchain instead, as Unity's "Linux IL2CPP cross-compiler" ships "sysroot and
    toolchain packages" (§4).
    - With one Clang and lld everywhere, the archive can carry ThinLTO bitcode, as Android's does.
    - The players move from GCC LTO to Clang ThinLTO, so a C++ game and a prebuilt player are the same code again (R10).
    - The sysroot fixes glibc 2.35 and libstdc++ 11, so a game runs wherever today's players run.
  - **What it costs:**
    - a download of about 0.3-0.6 GB on the first Linux C++ build (estimated; Unity's Linux-host package is 462 MB);
    - a re-measure of S34 M9, where GCC LTO took 16 % off the player and ThinLTO is not yet measured (AC7);
    - the CI changes of §10.
- **D5. Windows archives are a separate compile, not a repack.** Shipping `/Z7` objects would mean 2.8 GB per full library
  (§3). They need their own objects without `/Z7`, or the player objects stripped with `llvm-objcopy --strip-debug`
  (supports COFF; to be proven in AC2 before relying on it). Linux, Apple, Android and web libraries are archive steps over the
  players' existing objects, once the Linux players build with the pinned toolchain (R20). So "mostly an archive step" holds
  for five of six targets.
- **D6. The per-game units stay compiled per game** (R6). They embed the game's shaders, or read per-project settings, which
  S33 R5 already moved off the library.
- **D7. The key gains the modules.** For the fallback path too, `getSharedBuildCacheDir()` adds `compiledModules()` and drops
  nothing. This fixes the thrashing of §3. That is a behaviour change of S33 R8, recorded in Deviations.
- **D8. The user's decisions of 2026-11-29** (from the open questions of the first draft):
  1. **Linux:** option (b). A pinned Clang toolchain plus a glibc 2.35 sysroot that the editor downloads, as Unity does; the
     Linux players move to Clang (D4, R18, R20).
  2. **Windows floor:** VS 2022 17.14, toolset 14.44, today's CI toolset (R8).
  3. **Asset volume:** option A. Nightlies publish every archive, the same as stable releases: every S34 release variant,
     plus the full Development flavour, for every platform × backend (R2; storage in §9 and §10).
  4. **Android in the editor:** in scope. "We need it right from the editor, we need the users to stop relying on android
     studio." Written as the companion spec S103.
  5. **Apple floor:** at first Xcode 26.0 for macOS and iOS. D9 replaces this with 26.1.1.
  6. **The path-filtered PR lane** `prebuilt-enginelib-linux`: yes (R16).
  7. **The editor-only PR override:** yes, after the nightly path is proven (R17, with its gate).
- **D9. The user's answers to the review findings of D8's revision** (2026-11-29):
  1. **Xcode 26.1.1 is the floor for macOS and iOS,** the user's choice (R8, R19).
     - Why not 26.0: an older Xcode or Command Line Tools release is downloadable only from Apple's More Downloads page,
       which needs a sign-in
       ([Installing the command-line tools](https://developer.apple.com/documentation/xcode/installing-the-command-line-tools)).
     - Namespace's images already have 26.1.1, and the App Store accepts any Xcode 26.
     - Nothing is installed on CI, no Apple ID is used, and no unofficial mirror is used.
     - The Command Line Tools matter only to users building macOS games without Xcode (R11).
  2. **Android:** Maven dependencies, Kotlin and manifest merging are covered, with Export as project kept. S103 D1 chose a
     Gradle-free fast route plus a pinned Gradle that the editor runs headless.
  3. **Licences approved.** The sysroot uses Ubuntu's GPL and LGPL packages, with the source offer R18 describes.
  4. **An older Visual Studio is blocked with a one-click update** (R21), instead of a silent local compile. Compiling locally
     stays as an explicit opt-in (R5), for three reasons:
     - the engine still compiles from source with any VS 2022 (the README's contributor floor);
     - a dev editor without a tag has no archive at all;
     - a machine whose Visual Studio cannot be updated (no administrator rights, a pinned corporate image) still needs a
       way to build.

     The same rule now applies to every toolchain reason (R5): offer the fix, and fall back only when asked.
  5. **Finding 4 accepted:** Clang changes the Linux link (S34's GCC LTO becomes ThinLTO). Follow-ups:
     - AC7 re-measures the Linux players against S34 M8/M9;
     - the PR that moves the players records the result in S34's Deviations;
     - a size regression over 5 % is reported there, with S34 R15 still met.
  6. **Finding 5 accepted:** parity holds only with the pinned toolchain. Follow-ups:
     - a Linux C++ build installs the toolchain on demand, so parity is the default (R20);
     - the user's own compiler is a Preferences choice that the build reports;
     - AC6 runs with the toolchain.

## 7. Acceptance criteria

- **AC1. Selection and fallback, unit level.** `EngineLibrary.*` editor tests, on synthetic archives and fake toolchain probes.
  Each R5 condition alone gives its own reason. A toolchain rule broken blocks the build and offers its install or update
  (AC11). Every other condition makes the choice `local`. The conditions:
  - no tag;
  - `ProjectBuild.cmake`;
  - Debug;
  - C++23;
  - extra CMake arguments;
  - a module outside every variant;
  - each R8 toolchain rule broken:
    - NDK r28b;
    - emsdk 6.0.9;
    - `link.exe` 14.43;
    - Xcode 26.0 (below the 26.1.1 floor);
    - a Linux toolchain of another revision, or the system GCC;
  - a fingerprint mismatch.

  A good archive selects the smallest covering variant. `--engine-library prebuilt` fails listing every reason. A sha256
  mismatch, or a `..` entry, is refused and leaves no partial directory (S30 AC15's cases).
- **AC2. Archives build.** The `players-*` jobs of `build-release.yml` produce the archive of every R2 combination. A check
  fails the job when an archive exceeds R14, when it holds a per-game unit (R6), or when (Windows) an object holds a
  `.debug$S` section. The sizes are recorded in section M.
- **AC3. Prebuilt link per platform.** A `prebuilt-enginelib-<platform>` job per target builds `tools/fixtures/cpp-cube`
  (a C++ script on a lit cube; prefab-runtime draws nothing, so its frames would match without proving anything)
  against that run's archive. Ninja's log (Xcode/Gradle logs on iOS/Android) shows only the game's units:
  scripts, generated scenes, R6. Then:
  - Linux, Windows, macOS: S30's `test_player_cli.py` checks on the result, with headless frames against the shared-tree
    build's golden (`pngdiff.py --tolerance 8 --max-fraction 0.002`, S30 AC5's bar);
  - web: the browser gate;
  - Android: the emulator check;
  - iOS: the simulator launch to `Engine ready:`.
- **AC4. Linux: the pinned toolchain only, plus negatives.**
  - The Linux archive links and passes AC3's run with R18's toolchain, in a container with no system compiler at all
    (`! command -v gcc g++ cc c++`). That proves the sysroot is complete.
  - Negative cases, each stopping the build with its reason and the fix (R5, D9: a toolchain reason blocks in Auto and
    offers the install; only a compiler the user chose in Preferences, or the explicit Compile Locally, uses the shared tree):
    - the system GCC with the toolchain absent;
    - the toolchain of another revision;
    - a toolchain archive with one byte changed, which install refuses with a sha256 error and no partial directory.
  - `tools/toolchains/build_linux_toolchain.sh` run twice gives byte-identical archives, matching the description file's
    sha256 values.
- **AC5. Windows and Apple floors.**
  - The archive is built with toolset 14.44. The newest MSVC on the Windows runner links it and passes AC3. A link with
    14.43 is refused with R8's message.
  - The Apple archives are built with Xcode 26.1.1. A newer Xcode links them and passes AC3, on the self-hosted Mac (Xcode
    26.6) or on an image that has one.
  - A macOS game links them with only the Command Line Tools installed (no Xcode in `/Applications`).
  - The job checks `xcodebuild -version` under its `DEVELOPER_DIR` and fails if that is not 26.1.1 (R19).
- **AC6. Unchanged behaviour.** For each platform, the AC3 build and a shared-tree build of the same commit (`--engine-library
  local`, compiling the modules of the archive variant the AC3 build linked, so both hold the same engine code) are
  compared:
  - the same frames (AC3's bar);
  - the same exported dynamic symbols;
  - the same linker (`readelf -p .comment` on Linux);
  - section sizes within 1 %.
- **AC7. Payoff measured.** `tools/perf/build-bench.sh` gains the scenario `compile-prebuilt`. On server F (8 jobs, ccache off)
  it measures prefab-runtime's first build with a fresh cache and an installed archive, against S33 M11's 687 s. It also
  measures the first ThinLTO link and a cached relink. `player_sizes.py` re-measures the Linux players with Clang ThinLTO
  against S34 M8/M9's GCC LTO sizes. R13's budgets must hold; the results go into section M.
- **AC8. Fallback stays tested.** The MCP files that check the compile path itself (`test_build.py` with `lto=True`,
  `test_compile_without_modules`, `test_build_parity`) force `JASPER_ENGINE_LIBRARY=local`. Every other compile test links
  the run's archives (`JASPER_ENGINE_LIBS_DIR` from the run's player jobs). `test_build_method.py` gains the reasons of AC1
  end to end.
- **AC9. PR lane.** `tools/ci/plan_lanes` tests (`tools/ci/test_plan_lanes.py`) show that `prebuilt-enginelib-linux` is
  planned for a change to each R16 path, and not planned for an unrelated engine change. One deliberately broken R6 list
  fails the lane.
- **AC10. Override gate.** `tools/ci/test_plan_inputs.py` shows R17's flag is set only for a PR without `engine/` or
  toolchain changes, and only when the gate file (the count of clean nightlies, written by the nightly report) reads 10
  or more. A release editor started with the flag set ignores it (`EngineLibrary.*`).
- **AC11. Toolchain blocks and opt-in.**
  - `EngineLibrary.*` tests with fake `vswhere` output: toolset 14.43 blocks the build with R21's message and buttons, and
    the update command is built exactly as R21 states (path quoting, `--passive --norestart`, working directory).
  - Each documented exit code maps to its message.
  - With no Visual Studio, the result is Install Visual Studio.
  - The same block, with an install action, applies to a missing NDK, emsdk and Linux toolchain.
  - `--engine-library local` builds in each case.
  - On the Windows runner, the update command runs in dry form (`setup.exe update --installPath <runner's path> --passive`
    against an up-to-date install) and exits 0.

## 8. Dependencies & conflicts

- Depends on S30 (archives, install, hash table, `chooseBuildMethod`), S33 R5 and R8-R11, and S34 (variants,
  `compiledModules()`).
- Merge hotspots: `engine/CMakeLists.txt` (the R6 list, `JASPERENGINE_PREBUILT_ENGINE`, the R7 fingerprint),
  `editor/Exporter.cpp`, `editor/ExporterPrebuilt.cpp`, `editor/players/PlayerRuntimes.*`, `build-release.yml`, `nightly.yml`,
  `tools/ci/players-*.sh`, `tools/players/package_player.py`, `tools/mcp/harness.py`, the Gradle and Xcode templates,
  `docker/linux.Dockerfile`, `tools/toolchains/` (new), `tools/ci/plan_lanes.py` and `.github/actions/ccache-save/trim.sh`.
- S103 depends on this spec's Android archives (with GameActivity's and Swappy's static libraries, S103 R4).
- The Xcode template's source lists (S34 Deviations (g)) gain an "engine from the xcframework" mode. The `xcode_sync` checks
  must cover it.

## 9. Risks & defaults

- **The Linux toolchain is ours to maintain** (D4, R18). Its LLVM, the sysroot's Ubuntu packages and their security updates
  are a revision we cut. Defaults:
  - a new `r<N>` only with an engine release, or for a fix that needs one;
  - the sysroot holds headers and link-time libraries only. A game runs against the end player's own system libraries, so
    no sysroot library ships inside a game.
- **GPL and LGPL sources in the sysroot** (glibc, libstdc++). The user approved this (D9). The toolchain release carries the
  exact Ubuntu source packages as assets beside the binaries (R18). A CI check fails the toolchain release when a binary
  package has no matching source asset.
- **The Linux players change code generation** (GCC LTO to Clang ThinLTO, R20). Defaults:
  - AC7 re-measures the sizes against S34 M8/M9;
  - S30's goldens and the player CLI test must hold, as for any player change;
  - a size regression over 5 % is reported in the PR that moves the players, with S34's budget (R15) still met.
- **Contributors still build with GCC 11** while the players build with Clang. Default: both are warning-free on every PR
  (§10, the `linux-clang` lane), so neither can rot.
- **Archive sizes with bitcode.** Android's and Linux's archives carry ThinLTO bitcode, which S34 D1 estimated at "hundreds
  of MB" for a whole engine. Default: AC2 checks R14 per archive. An archive over budget ships machine-code objects instead,
  linked without LTO, and AC6 reports the size difference that causes.
- **Release asset volume** (D8 option A). The estimate is 84 archives per nightly or release: 18 Windows, 18 Linux,
  12 macOS, 24 Android (6 × 4 ABIs), 6 iOS and 6 web, at 45-100 MB each, so about 5-8 GB. The current nightly is 107
  assets and 16.2 GB (nightly-20261129, measured). With 5 nightlies kept (PR #631), the archives add about 25-40 GB, and
  the nightlies hold about 105-120 GB in total, against about 81 GB today (estimated). Each archive is budgeted at 150 MB
  zipped (R14), far below GitHub's 2 GB per-asset limit. The largest asset today is 862 MB (the Android full player's
  symbols). AC2 fails any asset over 1.5 GB, and Windows publishes no engine-library symbols (R1).
- **The first ThinLTO link on Android and Linux runs code generation for the whole engine.** Estimated at minutes, it is
  cached by `--thinlto-cache-dir` in the shared tree. Default: ship the bitcode for parity with the player; AC7 measures
  it.
- **Pinned toolchains the user must download.** The estimates: NDK r28c about 0.7 GB, emsdk 6.0.10 about 0.4 GB, the Linux
  toolchain and sysroot about 0.3-0.6 GB. Default: on demand, the first time the platform builds C++, with the size shown.
- **A user with another emsdk, NDK, compiler or an older Visual Studio.** Defaults:
  - the build offers the pinned install or R21's update;
  - their own tool is used only when chosen in Preferences, or with the explicit Compile Locally opt-in, and then through
    the shared tree (R5, D9).
- **Namespace drops Xcode 26.1.1 from its images** (R19). Defaults:
  - the Apple jobs fail loudly rather than build with another Xcode;
  - the floor moves to the oldest Xcode the image has, in the next editor release, in a PR that says so;
  - installed editors keep their own recorded floor.
- **The fingerprint is too strict** (a harmless definition order change in CMake). Default: definitions are sorted before
  hashing. A mismatch only costs today's build time, never correctness.
- **The archive and the editor disagree after an editor update.** The version lock (S30 R10) applies: an archive of another
  version is never selected, and old ones are removed with the editor version's players.

## 10. CI impact

These are estimates from this spec and the CI of `main` at the time of writing (`ci.yml`, `nightly.yml`,
`build-release.yml`, the Namespace runner limits), except where marked measured. AC7 and the first nightlies replace them
with measurements.

**Nightly and release (`build-release.yml`, `nightly.yml`)**

- **Archives (R1, AC2).** The Android, iOS, macOS, web and Linux archives repack the player jobs' objects. Linux can do so
  because its players build with the pinned toolchain (R20). Windows needs objects without `/Z7` (D5). The default keeps one
  compile:
  - The players keep `/Z7`. Moving them to `/Zi` was considered and rejected: `engine/CMakeLists.txt:1107-1110` records that
    `/Zi`'s shared compiler PDB "made every object uncacheable" under ccache.
  - The archive is made from a copy of the objects stripped with `llvm-objcopy --strip-debug`, once AC2 proves that this
    links and runs.
  - Until AC2 proves it, each Windows variant compiles a second time without `/Z7` on the same cache volume. The estimate is
    about 8 min each, so about 2.4 h of Windows runner time per nightly over 18 archives, spread across the three backend
    jobs.

  Packaging costs about 5-15 min per nightly.
- **Publishing (D8 option A).** The publish job uploaded 107 assets, 16.2 GB, in 5 min 8 s in the 2026-11-29 nightly
  (measured, job timestamps of run 46205781375). That is about 53 MB/s. Adding 5-8 GB adds about 1.5-2.5 min to it
  (estimated). `SHA256SUMS` and `PlayerRuntimeHashes.gen.h` gain 84 lines.
- **New jobs:**
  - AC3: one `prebuilt-enginelib-<platform>` job per target. Each compiles about 15 units and links, so a few minutes each.
    The Android emulator and iOS simulator runs are the longest.
  - AC4: one Linux job, in a container without a system compiler, plus its negative cases.
  - AC5: one Windows and one macOS job with the newest toolchain.
  - AC6, the largest addition: the shared-tree comparison build compiles the engine once per platform. It reuses the
    nightly's own cache volumes (`jasperengine-nightly-<id>`, PR #625), so it runs mostly warm.
  - S103's AC1-AC4: the in-editor Android fast route in each package format, the template route in a container with no
    preinstalled JDK, Gradle or SDK, the template parity check (S103 AC7), and the emulator runs.
- **Savings (M4, AC8).** Five of the eight MCP files that compile cold link the run's archives instead. That saves an
  estimated 100-300 min of compile per nightly, more than the jobs above add, so the nightly gets shorter overall.
- **Ordering.** The MCP shards and AC3-AC6 need the run's archives, so they wait for the player jobs. The player jobs run
  first in the nightly today, so this adds little wall time.

**The Linux toolchain (D4, R18, R20)**

- **Image.**
  - `docker/linux.Dockerfile` gains the pinned toolchain and sysroot under `/opt/jasper-toolchains/<revision>/`. They come
    from the toolchain release and are checked against `tools/toolchains/linux-clang.json`'s sha256 values, as the image
    already checks clangd's.
  - GCC 11 stays in the image as the default compiler. The toolchain is selected by a CMake toolchain file,
    `engine/cmake/JasperLinuxClang.cmake`, which sets the compiler, `--sysroot`, GCC's installation in the sysroot's `usr`
    (`--gcc-toolchain`), lld and llvm-ar.
  - One image keeps one GHCR pull. A separate `linux-clang` image is the alternative if the layer, estimated at 0.5-1 GB
    unpacked, slows the other lanes' pulls.
  - The image's tag changes once, and again with every toolchain revision.
- **Players and releases.** `tools/players/build_linux_player.sh`, `tools/build.sh players` and the release's Linux player
  jobs configure with that toolchain file. So do the MCP build cache's runtimes (`tools/mcp/build_cache.py`, whose key
  already covers the compiler).
- **ccache.** Objects compiled by Clang are new cache keys, because the compiler is part of every key. The first nightly
  and the first queue run after the switch compile the Linux players cold. That is estimated at 3,700-4,800 CPU-s per
  configuration (S33 M11) across 18 players, mostly within the existing jobs' time. Clang's entries live beside GCC's, so
  the Linux cache volumes need about one engine tree more of space (estimated 2-4 GB). The Linux cap that
  `.github/actions/ccache-save/trim.sh` applies is raised accordingly.
- **CI's own lanes: recommendation.** The `linux`, `unit-tests`, `htmlui-tests` and sanitizer lanes stay on GCC 11:
  - GCC 11 is the documented contributor minimum (README, S01);
  - the TSan clock-wait shim (PR #619) is GCC-specific;
  - their caches stay warm.

  A new blocking `linux-clang` lane compiles the engine tree with the pinned toolchain under `WERROR=1`. It covers the
  player configuration, the full variant and every module ON, and runs on every PR that touches `engine/`, with its own
  cache volume. Estimated cost: a few minutes warm, about 10 min cold on 8 cores. This is the smallest change that keeps
  the invariant "warning-free on both", because the players now ship Clang's output and the contributors build with GCC.
  It is not a second full test run: the shipped behaviour is tested by AC3, AC6 and the player CLI test on the nightly,
  and by R16's lane on the PRs that touch the archive path.

**Pull requests and the merge queue**

- **The engine path.** A PR that touches the engine cannot use `main`'s archives (R7), so its compile tests keep the shared
  tree. It adds the `linux-clang` lane above and AC1's editor unit tests.
- **R16's lane** `prebuilt-enginelib-linux`: path-filtered, so most PRs never run it.
- **R17's override, later.** Once its gate holds (10 clean nightlies), editor-only PRs link the last nightly's archives in
  their MCP compile tests, which cuts the PR and queue MCP compile lanes considerably. Until then they compile as today.

**Costs and constraints**

1. **Release storage.** About 5-8 GB more per nightly or release. With 5 nightlies kept (PR #631), that is 25-40 GB more,
   about 105-120 GB in total (§9).
   - A public repository has no total release storage limit, but every asset must stay under 2 GB. R14's 150 MB budget and
     AC2's 1.5 GB guard keep every archive far below that. Windows publishes no engine-library symbols (R1).
   - The toolchain release adds about 0.3-0.6 GB once per revision, and is never pruned.
2. **macOS runner capacity.** The Namespace macOS quota is 48 vCPU, six 8x14 jobs at once. The nightly already runs four
   macOS jobs: two players, the macOS editor and iOS. AC3 (macOS, iOS simulator) and AC5 add more. Default: they run after
   the release's Apple jobs, so the nightly queues behind itself instead of starving the merge queue's macOS lane.
3. **Xcode 26.1.1 on the runners (R19, D9).**
   - **What was found.** The nightly of 2026-11-29 shows only `/Applications/Xcode_26.1.1.app` on its Namespace macOS runners
     (8x14, arm64). The players-apple and ios job logs of run 46205781375 reference no other Xcode, and the Xcode cache key
     reads `xcode-cas-Xcode26.1.1-`.
   - **What the docs say.** Namespace's macOS documentation says image selectors (`macos.version=26.x`,
     `image.with=xcode-26`) "do not select a specific installed patch version", and that an image may hold several
     `/Applications/Xcode_*.app` ([Namespace macOS runners](https://namespace.so/docs/architecture/compute/macos)). The
     runner images page that lists them needs the workspace login, and was not checked.
   - **What CI does.** Every Apple job that builds an archive or a player sets
     `DEVELOPER_DIR=/Applications/Xcode_26.1.1.app/Contents/Developer` and checks `xcodebuild -version`. Nothing is
     installed: no Apple ID, no `xcodes`, no mirror.
   - **When it is gone,** the job fails, and the floor moves as §9 says.
4. **Windows floor.** 14.44 is today's runner toolset (VS 2022 17.14; the comment at `engine/CMakeLists.txt:982`
   names MSVC 14.44). Nothing is installed. If Namespace's image moves to a newer toolset, CI pins 14.44 with
   `vcvars_ver=14.44` and installs that component when it is missing. AC11's update-command check runs on that runner.
5. **Coverage gap.** Until R16's lane lands, the prebuilt path is covered only by the nightly.

## M. Measurements and estimates

- **M1. Today** (measured, S33 M11, server F, 8 jobs, ccache off): prefab-runtime's first Compile build takes 687 s
  (1,630 units). A second project of the same kit, or a Player setting change, takes 38 s (15 units). Before S33 it was
  872 s. The Linux LTO link since S34 is 4.4 min (S34 M9, player link, server B). The code's comment puts a game's at about
  15 min. The MCP harness puts an engine compile at "20 to 60 minutes" on CI runners (`tools/mcp/build_cache.py`).
- **M2. Archive size** (measured, nightly-20261129): the iOS full player's `ios-arm64/libJasperEnginePlayer.a` is 156,665,568
  bytes with 1,993 members, no `__debug_info` and no bitcode, zipped to 45,212,250. The simulator slice (arm64+x86_64) is
  311,753,760 bytes, zipped to 89,881,602. Windows `jasperengine.lib` with `/Z7` is 2.79 GB (full) and 1.79 GB (lite2d). That
  excludes the vendored libraries, so it cannot ship as is (D5).
- **M3. With a prebuilt library** (estimated):
  - first build: download 45-90 MB (about 10 s at 50 Mbit/s), plus configure, plus the 15 game units, plus the link. That is
    about 40-60 s on 8 cores, against 687 s: roughly 11-17× faster. On Linux and Android, add the first ThinLTO link of the
    engine, which runs once per kit;
  - Linux release relink from the ThinLTO cache: about 10-30 s, against today's GCC LTO link of 4.4-15 min;
  - the first Linux C++ build also downloads the toolchain once, about 0.3-0.6 GB;
  - nothing to recompile after an editor update, a kit change or a module change, where today's shared tree recompiles the
    engine.
- **M4. Nightly** (the brief reports 73-116 min per MCP shard; the 2026-11-29 nightly's shards ran 107-142 min, from job
  timestamps of run 46205781375, failures included). Eight MCP files start from an empty compile home (`compile_env`), and
  each pays a cold engine compile. With AC8, five of them link the run's archives instead, saving an estimated 5 × 20-60 min
  of CI build time per nightly. Three keep the cold compile on purpose.

## Deviations

- **(a) Headers are not in the archive** (the brief listed them). The editor already ships the engine tree that every Compile
  build copies. R7's fingerprint proves it equals the archive's, and a second copy would be a second thing to keep in sync.
- **(b) S33 R8's key gains the S34 modules** (D7). This is a behaviour change of the fallback, which no longer shares one tree
  between projects of different module sets.
- **(c) Windows archives are not pure repacks of the player objects** (D5). Windows needs objects without `/Z7`. Linux
  archives are repacks once the players move to the pinned toolchain (R20).
- **(d) Linux uses a pinned toolchain instead of the system compiler** (D8, the user's choice). This replaces the first
  draft's GCC 11 archive with its CI-proven compiler list. The Linux players move from GCC LTO to Clang ThinLTO (R20), which
  changes S34 R10/D7's Linux link. S34 M9's numbers are re-measured (AC7).
- **(e) Android native builds move into the editor** (S103). This replaces the route through Android Studio that
  `runPlayerBuild`'s refusal gives today (`editor/ExporterPrebuilt.cpp:310-322`), for every project whose reasons S103
  handles.
- **(f) The Linux compiler choice is one Preferences row** (R20, D9 finding 5): Preferences > External Tools > Linux
  Compiler, "Pinned Clang toolchain" (default) or "System compiler" (`preferences.linux_compiler`, stored as
  `externalTools.linuxCompiler: system` in the editor's settings, so older settings files load unchanged).
- **(g) The Linux toolchain's inputs and contents, as built** (R18). Four details differ from R18's text:
  - **The LLVM tarball's signature is its Sigstore build attestation.** LLVM signs its Linux release binaries only
    with a GitHub artifact attestation (`LLVM-<ver>-Linux-X64.tar.zst.jsonl`); the GPG `.sig` files cover the source
    tarballs. The build checks the attestation with `gh attestation verify`, pinned to `llvm/llvm-project`, the
    `release-binaries.yml` workflow and the release tag, and then the sha256 the description file pins.
  - **The compiler archive also carries `llvm-objcopy`/`llvm-strip`, `llvm-nm` and `llvm-readelf`.** The release link
    splits symbols with objcopy and strip, S34's size tools read `nm`, and AC6 compares `readelf -p .comment`.
  - **The sysroot carries Vulkan-Headers 1.3.296 beside Ubuntu's packages,** in `usr/local/include`, as
    `docker/linux.Dockerfile` does: sokol's Vulkan backend needs headers 1.3.235 or newer, and Ubuntu 22.04's
    `libvulkan-dev` has 1.3.204. Its licence is Apache-2.0 or MIT, so it needs no source offer.
  - **Ubuntu's packages come from a dated snapshot** (`snapshot.ubuntu.com`), whose `InRelease` is signed with the same
    archive key, so a rebuild finds the same files after the archive has moved on. The image installs the toolchain under
    `/opt/jasper-toolchains/<name>/`, where the name includes the revision.
- **(h) R6's list has five more units.** `core/player/ContentManifest.cpp` reads the player's id, and `core/net/Http.cpp`,
  `core/audio/AudioCapture.cpp`, `core/save/SaveGameStore.cpp` and `core/script/ToolchainFingerprint.cpp` read the
  editor version. As per-game units they keep an archive independent of the version string, which R17's override needs
  (a pull request's editor links the last nightly's archive).
- **(i) A player's engine objects equal a game's.** So that R1's archives repack the player objects, the player's id
  definitions moved from the whole tree to the player's own sources and `ContentManifest.cpp`, the project's folders
  from every target's include path to the game executable's, and the crash handler and hang watchdog switches are always
  defined (ON when a project does not set them, as `core/Engine.cpp`'s defaults). None of this changes the code.
- **(j) Archive layouts per platform.** The web archive holds the single-thread build in `lib/` and the pthreads one in
  `lib-mt/`, under the player's one id, with `configurations.mt` in `enginelib-info.json`. An Android archive's id
  carries the ABI as `arm64`, `armv7` or `x64` (an ABI name has dashes), and `abi` names it. The iOS archive is
  one `lib/JasperEngine.xcframework` of the merged libraries, with a fingerprint per SDK.
- **(k) AC2's Windows check.** Every MSVC object has a `.debug$S` section, with the object's name and the compiler's
  flags (`S_OBJNAME`, `S_COMPILE3`), with or without `/Z7`. The check refuses `.debug$T`, line tables and any other
  symbol record in `.debug$S`, and `/GL`'s anonymous objects.
- **(l) What R7 hashes.** Debug-information, link-time-optimisation, warning and diagnostic flags are left out: they
  change neither code nor ABI, and the archive and a game differ there by design (a Windows archive compiles without
  `/Z7`, a Linux or Android archive is machine code that a game links with or without ThinLTO, CI's player trees build with warnings). Of
  `engine/CMakeLists.txt`, the options and the library section count: an export patches the rest. For MSVC and Apple
  Clang the toolchain input is the compatibility class (R8); the archive's `compiler.txt` is the floor a game's
  configure checks separately.
- **(m) Linux and Android archives are machine code, so a prebuilt build has no LTO.** The full player's x86_64
  ThinLTO bitcode (Android) zipped to 200.2 MB, over R14, and fat objects would be larger still, so §9's default applies
  to both pinned-Clang platforms: the archive is a second configure of the player's own configuration with machine-code
  objects, building only its libraries (Linux: `JASPERENGINE_RELEASE_LTO=OFF` in `tools/players/build_linux_player.sh
  --enginelib`; Android: `JASPERENGINE_ANDROID_THINLTO=OFF` from Gradle's tree, `tools/players/android_enginelib.sh`),
  not a repack of the player's objects. Apple, web and Windows archives keep D5's plan (Windows' second compile without
  `/Z7`). What follows:
  - **R10 and D4's parity hold for prebuilt builds only without LTO.** A game linked against the archive is the same
    code as a shared-tree build without LTO (prefab-runtime, Linux: the same frame, exported symbols and linker,
    sections within 0.035 %), not the players' ThinLTO code.
  - **What a user gets** (prefab-runtime, Linux glcore, GCC 11 as a stand-in, since the pinned toolchain was not
    installable yet; measured): the prebuilt build's binary is 69.3 MB against 57.3 MB for a shared-tree LTO build
    (21 % larger, about S34 M9's LTO saving), and its link takes 3.5 s against 119.5 s. Frame time showed no
    measurable difference (1.26 against 1.33 ms per frame, headless on llvmpipe: rough).
  - **An LTO build for shipping** is the Compile Locally choice (`build.engineLibrary: local`, `--engine-library
    local`): the shared tree, with the release link's ThinLTO.
  - **R13's relink budget holds without LTO** (3.5 s, against 30 s). Its ThinLTO-cache clause no longer applies to
    prebuilt builds. The players keep their ThinLTO for their own size, but a prebuilt game no longer shares their
    LTO code.
- **(n) AC6 compares the archive with a shared tree built alike.** `tools/ci/enginelib_link.py --compare-local` builds the
  shared-tree game with the modules of the archive variant the prebuilt build linked (Strip Engine Code off in its copy:
  only the full variant can be compared so) and, for a machine-code archive, without LTO (`JASPERENGINE_RELEASE_LTO=OFF`).
  A machine-code release link through lld folds identical code (`--icf=safe`) as the ThinLTO one does, and packaging
  keeps each object's `.llvm_addrsig` table valid through the strip. Android's shared-tree build is made like with like
  the same way: `JASPERENGINE_ANDROID_THINLTO` takes its first configure's default from the environment, as
  `JASPERENGINE_RELEASE_LTO` does, and the check sets it OFF. Without that switch the first archive nightly's Android
  leg linked the shared tree with ThinLTO, and its `.text` was 8.5 % smaller than the prebuilt game's.
- **(o) R7's Apple slices: a game of any slice of a universal archive fits it.** R7 hashes the toolchain identity, whose
  `toolchain-arch` line names the configure's `CMAKE_OSX_ARCHITECTURES`. The macOS archives are universal (R2), and the
  editor's game configure names no architecture: the compiler builds the host's slice, as a shared-tree build does. The
  first nightly with the archives (run 46746928762) fell back to the shared tree on every macOS leg with `this build has
  'toolchain-arch ' where the archive has 'toolchain-arch arm64,x86_64 '`. So a game's line names the slice it compiles
  (`CMAKE_SYSTEM_PROCESSOR` when it names none), and a game whose slices are all in the archive's, with the same SDK,
  matches: `ld` links that slice of the universal libraries. The game stays the host's slice, the same as its
  shared-tree build (R10). Another slice, or another SDK, is still a mismatch. The archives and their fingerprints are
  unchanged (`jasperengine_enginelib_fit_architectures`, `tools/tests/enginelib-fingerprint/run.cmake`).
- **(p) The pinned emsdk is also the one a web build finds when the user has none.** R8 has the user's own emsdk build
  the shared tree, and the pinned one link a prebuilt web build. But the editor only looked for the user's (Preferences,
  `EMSDK`, `emcc` on `PATH`), and its build check runs before the engine library is chosen. So with only the emsdk the
  editor installs, a web C++ game was refused: `the web build of native code needs emsdk (EMSDK or emcc on PATH)`. The
  nightly's web image set `EMSDK` and hid this. Now, when the user has none, `Exporter::detectEmsdk` takes the installed
  pinned one. The shared tree then compiles with the archive's emsdk, and a user's own emsdk still comes first.
- **(q) AC8 in the nightly: the archive comes with the release's runtime, and the image's toolchain is named.** The
  shards do not wait for the player jobs (§10's ordering): build-release.yml uploads the full release runtime's
  engine library alone beside the runtime, and `tools/ci/nightly-mcp-players.sh` fetches both while the shard runs
  (`<dir>/engine-libs`, the editors' `JASPER_ENGINE_LIBS_DIR`); a compile test's editor waits for it as it starts,
  and compiles the engine when it did not come. A prebuilt Linux link needs the pinned toolchain (R8), which the
  editor only found in its own install folder, with its install marker; the image's copy under
  `/opt/jasper-toolchains/<name>` has none. So the editor also reads `JASPER_LINUX_TOOLCHAIN_DIR`, the variable
  `engine/cmake/JasperLinuxClang.cmake` reads, and takes the toolchain there when its stamps are the pin's; the
  shards set it whenever they have archives. With it the shards' shared-tree builds use the pinned Clang too (R20).
  The local build in `test_compile_without_modules.py` also checks that the engine compiled without
  the sound layer, which every archive variant holds.
- **(r) A forced Prebuilt binds the iOS app of a source export only when the export is for iOS.** A source export
  writes the Xcode project whatever its graphics APIs, so a Linux or Android source export forced to Prebuilt (the
  project's Engine Library, or the nightly MCP shards' `JASPER_ENGINE_LIBRARY=prebuilt` of AC8) failed on the iOS
  app when no iOS archive was in reach. Without Metal iOS among the export's graphics APIs the iOS app now takes R9's
  rule as Auto does: it links the archive when it can and compiles the engine otherwise, saying why. An export for iOS
  still fails with the reasons (R12).
- **(s) AC6's section sizes: within 1 % or 4 KiB.** The first macOS comparison (nightly-20261205) drew the same frame,
  exported the same symbols, named the same ld and had `__text` within 0.28 %, but `__TEXT,__eh_frame` was 3,020 bytes
  prebuilt against 2,228 local (26 %). On arm64 that section holds only the DWARF FDEs of the few functions compact
  unwind cannot describe (42 against 32 here; 12 archive members carry one), so it moves by whole entries with the
  codegen differences `__text`'s 1 % already allows. `tools/ci/enginelib_link.py` passes a section within 1 % or
  4,096 bytes; a section apart by more than both still fails.
- **(t) R7's Android API level: an archive links into a game of its level or higher (64-bit ABIs).** R7 hashed
  `toolchain-target <abi> android-<N> <stl>` exactly, so the official android-21 archive refused every game whose minSdk
  is higher (24 is common: SDKs require it), and those built the whole engine from source. The NDK runs code built for
  an API level on every higher one; the engine has no `__ANDROID_API__` code of its own, the vendored guards pick paths
  that still exist at the higher level and change no layout a per-game unit sees, and a real configure of the engine
  at android-21 and android-24 differs in that line alone. So the game's line becomes the archive's when the ABI and
  STL are the same, the ABI is arm64-v8a or x86_64 and the game's level is not lower (the NDK stays on its own exact
  line). 32-bit ABIs stay exact: below API 24 bionic's large-file declarations, which lua, basisu and tinyxml2 compile
  against, change with the level. Apple's `toolchain-target Darwin|iOS <deployment target>` stays exact: the engine's
  CMake sets the deployment target itself (12.0, 15.0), so a game's configure never differs there.
- **(v) Android builds declare minSdk 24, and a 32-bit archive fits from there (owner's decision).** With (t), a minSdk
  24 game still built the whole engine for armeabi-v7a (a game port: 2,268 steps, 529 s, a 6.6 GiB tree, against 16
  steps and 14 s for arm64-v8a and x86_64), because the android-21 armv7 archive matches only its own level. So the
  player, its archives and every Android build declare API level 24 or higher (`AndroidProjectSettings::MIN_SDK_FLOOR`;
  Project Settings > Android > Min SDK refuses less; a project that stores less loads unchanged and builds at 24 with
  `W-ANDROID-MIN-SDK`), and a 32-bit archive of android-24 or higher links into a game of its level or higher. That
  holds because bionic (NDK r28c) declares the large-file functions under `_FILE_OFFSET_BITS=64` (fseeko, ftello,
  fgetpos, fsetpos, funopen, lockf as their `*64` names) behind one availability guard, 24, and every other
  `__USE_FILE_OFFSET64` declaration (lseek, pread, pwrite, truncate, ftruncate, mmap, sendfile) at every level, and
  `off_t` is 64-bit at every level. Measured: the off_t, off64_t and fpos_t declarations of stdio.h, unistd.h,
  fcntl.h, sys/mman.h, sys/sendfile.h, sys/types.h, sys/stat.h and stdlib.h, preprocessed for armeabi-v7a and x86 at
  levels 21 to 35, are the same at 21, 22 and 23; 24 adds those nine; from 24 on a level adds only functions it
  introduces (sync_file_range at 26, copy_file_range at 34), the same two arm64-v8a adds. A 32-bit archive below 24
  (an older release's) still matches only its own level.
- **(u) A release build says what the prebuilt library costs, and the nightly holds that cost.** (m)'s size cost reached a
  game port: on the same commit (nightly-20261215, arm64-v8a, their measurement) its library was 79,691,936 bytes linked
  against the full archive, 73,896,584 compiled locally with the archive's 16 modules, 70,437,504 with its own 14. Ours, the
  engine alone: 57,652,024 linked against the archive against 51,856,008 compiled with ThinLTO (+3.48 MB of code that only
  cross-module optimisation removes, +2.26 MB of unwind and exception tables of the 28,854 functions it keeps out of line).
  So a Release (not Development) build that linked a prebuilt library carries a note in its result (build_project's
  `notes`, the Build window, the CLI's `note:` lines; a note, not a warning, so the default route does not fail a project
  that fails on warnings), written with its build report (`Exporter::writeBuildReport`, every Compile route: desktop, web,
  Android and the iOS Xcode export): the archive's modules the game does not need, by name, the missing optimisation
  across the engine (the figure is this one measurement), and Compile Locally with its cost. And the nightly's
  prebuilt-enginelib-android job links the engine alone against each full archive and holds the stripped library within
  `tools/ci/enginelib-size-budget.json`'s recorded ratio (plus 2 %) of the same commit's published full player
  (`tools/ci/enginelib_link.py --size-check`). "auto" stays the prebuilt library for release and Development builds.
- **(w) iOS builds with Xcode 27.0** (2026-12-21, the owner's choice). App Store Connect accepts iOS and iPadOS
  builds made with the iOS 27 SDK only, from April 2027 (ITMS-90725, raised on an upload built with the iOS 26.5 SDK).
  The iOS archives and players, AC3's iOS job and ci.yml's iOS project build use `/Applications/Xcode_27.app` (27.0,
  the oldest Xcode 27 Namespace's images ship, so any Xcode 27 links the archives), checked by `tools/ci/xcode_pin.sh`
  with `XCODE_PIN_FOR=ios`. The iOS deployment target stays 15.0 (Xcode 27's iOS SDK accepts 15.0 to 27). macOS keeps
  Xcode 26.1.1: the images' Command Line Tools are 26.6, and R11's link with them alone needs a floor they meet.
