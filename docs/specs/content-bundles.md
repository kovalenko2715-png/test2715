# Content bundles: split a game into scene-based bundles, exported as signed, compressed and encrypted files that an installed game mounts to add or replace content, with content protection for every build

Builds on S30 (shipping, `.jpak`, landed), S04 (asset identity and the dependency index, landed),
S98 (Asset Stripping, landed) and build-profiles.md (landed). Paths are relative to the repository
root.

## 1. Goal

A game ships today as one block: every scene, asset and script goes into the one build, and any
change means a new build that every player downloads whole. A mobile arcade with many minigames
(the motivating project, JasperArcade: a 400 MB+ APK) cannot keep its install small, cannot add a
minigame without a store update, and cannot fix its menu or a shared script without one either. A
PC game cannot ship DLC.

Content bundles let a developer split a project into **bundles**: one or more scenes plus
everything those scenes use. The editor exports each bundle as one signed file per platform. A
built game (an installed APK, a PC game) mounts bundle files it finds in its data folder and gains
their scenes, assets and Lua scripts, or replaces what it already had with a newer build of the
same bundle. Hosting the files and downloading them stays with the game's developer
(`Http.download` already writes to `data://`).

Success, in the developer's terms:

- The base APK holds the menu and whatever bundles the developer chose to ship inside; the rest
  download on demand.
- A minigame finished today is playable today on an APK installed months ago: export its bundle,
  upload it, the game downloads and mounts it.
- A menu change or a fix in a shared script ships the same way: export the bundle that holds the
  Menu scene again.
- Nothing a player has installed breaks because another bundle arrived, in any download order.
- Opening the APK or a downloaded bundle no longer shows the game's scripts and assets: taking
  them needs reverse engineering, not an unzip.

## 2. Scope

**In scope**

- Bundle definitions in the project (`EditorSettings/Bundles/<Name>.bundle`): scenes, extra paths,
  Include In Build, developer data. An implicit `base` bundle.
- Bundle contents computed from the scenes: the dependency closure, Lua `require` chains, fixed
  paths and path patterns in Lua, with warnings where a path cannot be resolved.
- Bundle export per platform to one `.jbundle` file (CLI, MCP, Build Settings), with a size report.
- Player builds that ship the `base` bundle and the Include In Build bundles, stored once.
- Runtime: mounting several bundles (embedded ones and files in `data://bundles/`), registration
  of their scenes and prefabs, newest-wins resolution by build stamp, per-bundle Lua module views
  on a detected break, merged content indexes, every content reader going through the bundles.
- Signing (export) and verification (player, at every start and on every read) of bundle files.
- Compression of the files inside a bundle.
- String Tables that belong to scenes, so a bundle carries its own texts and no others.
- A project setting for whether a mount updates the running game at once or at the next start.
- A catalog file written by the export and one call that tells the game what to download.
- **Protect Content**, for any project, with or without bundles: encryption of everything a
  build and a bundle ship, Lua shipped as bytecode, keys a game's server gives per bundle, the
  key and the decryption hidden in the binary, release binaries without symbols, and an Android
  game that does not run from a repackaged APK.
- Startup protection: a new bundle that makes the game fail to start twice is disabled.
- Lua and C++ API (`Bundles`), editor UI, CLI, MCP tools, docs, tests.
- An editor Play simulation good enough to test a download flow, and a Play trace that reports
  files a scene opened that its bundle does not hold.

**Out of scope (default decisions)**

- Hosting, the download code and its UI: the game's own. The engine writes the catalog of the
  exported bundles and compares it with what is installed (R65, R66); serving it is the game's.
- Store delivery: Play Asset Delivery on-demand or fast-follow packs, iOS On-Demand Resources.
  The existing install-time `game_content` pack stays as it is.
- Native code in a bundle: C++ scripts, native plugins, the engine. A bundle is scenes, prefabs,
  assets and Lua.
- Unmounting a bundle while the game runs. Removal takes effect at the next start.
- Downloading only the files that changed (delta updates) and storing shared files once on the
  device. The file format keeps a SHA-256 per file so both can come later (section 4, approach 2).
- Protection beyond R50 to R62: obfuscating the engine's C++ in general (its source is public,
  it would need modified compilers on six platforms and it costs frame time); Lua obfuscators
  that run a virtual machine inside the virtual machine (ten times slower or worse); debugger,
  hook, root, jailbreak and emulator detection (they fail on legitimate devices); attestation
  services such as Play Integrity (they need the game's server); repackaging detection on iOS,
  desktop and the web (R61 says why).
- A record in the project of what was published. Nothing in this design needs to know what an
  installed game holds.

**Anti-goals** (the feature has failed if any of these happens, even when it "works")

- A project that defines no bundles and has no signing key builds differently because of this
  feature (the one-time prefab naming change of R12 aside), or its player pays any cost at start
  or at run.
- A bundle changes what another installed bundle does, without the engine having decided it is
  compatible by the rules of R20 to R24.
- A base update can leave a game unable to start with no way back.
- Code that the developer did not sign runs in a release player.
- The result depends on the order files were downloaded or mounted.
- A protection keeps a legitimate install from running (the store re-signed the app and the
  build did not know that certificate), or costs anything when Protect Content is off.
- The editor or the docs let a developer believe protected content cannot be taken. It raises
  the cost; it does not make extraction impossible (R58).

## 3. Current state

Read from the code, not run.

- **One pack, fixed at start.** `ResourcePack` holds one `JPak` (`engine/core/io/ResourcePack.cpp`:
  `PackState`, `mountPack` replaces the earlier one, no lock, "Filled once, then read-only").
  `Data::open` looks in that pack, then the old `resources.pak`, then the loose file
  (`engine/core/io/Data.cpp:124-157`). Packing happens only on the web or with Pack Content
  (`editor/ExporterPrebuilt.cpp:817`); otherwise content is loose files (Android: `assets/game/`
  in the APK, read through `AAssetManager`).
- **Scenes and prefabs exist only through `game.json`,** read once in `PlayerMain::configure`
  and registered once in `runGame` (`engine/core/player/GameRunner.cpp:349-387`). `setupStack`
  and `loadStack` consult the private `RunningGame.game.scenes`. `SceneManager::registerScene`
  and `PrefabManager::registerPrefab` can be called later, but nothing does, and no API registers
  a cooked `.jscn`.
- **Scene ids are stable; prefab ids are not.** A scene's id is a random `uint32` kept in its
  file (`Project::allocateSceneId`, `editor/Project.cpp:10769`). A prefab's id is its position in
  `collectAllPrefabs()` plus one (`editor/cook/SceneCooker.cpp:448-469`), so two exports number
  the same prefab differently. Cooked scenes link prefabs by name, path and GUID, not by id.
- **Cooked content resolves assets by path.** `AssetRef` is written as path plus GUID and "the
  runtime loads by path and never looks at the GUID" (`engine/core/asset/AssetRef.h:60-61`).
- **Several readers go around the pack:** shader `.sdat` files and the shader directory listing
  (`ShaderDataSerializer::readFromFile`, `ShaderPool::getPrecompiledShaderKeys`), `warmup.json`,
  video range reads from a `.jpak` (`ResourcePack::RangeReader` knows only the old pack), audio
  stream sizes, the Lua `File` class, `FileUtils::list`, `MeshSystem`'s `is_regular_file` checks,
  `XMLUtils`, `VertexColorFile`, `ConvexDecomposition`, `WorldImport`.
- **Process-long caches assume the content never changes:** the shader "not precompiled" and
  "failed" sets, `prefabBytes` (by path), `scriptChunks` (by path), and the indexes loaded once:
  `assets/assetmap.bin`, `je-cooked/<family>/index.json`, `je-cooked/models/index.json`,
  `je-imported/index.json`, `je-dataassets.json`, `je-audio-imports.json`, the localization
  manifest.
- **Lua.** One Lua state (5.4) for the whole game and one module cache across scenes. `require`
  is the engine's `moduleLoader` (`engine/core/script/LuaBinding.cpp:1120`), reading `lua://`
  through `Data::open`. Scripts ship as source. `ScopedModuleCache` already swaps the loaded-module
  table for previews.
- **What a build ships.** With Asset Stripping at Ship All (the default) the whole assets and Lua
  roots ship. Referenced Only (`editor/export/AssetStripping.cpp`) seeds from every in-build
  scene and from every Lua, C++ and JSON source, follows the S04 dependency index and the string
  literals in sources. `TextReferences::scanLuaConcatenations` already reads `a .. b` chains with
  the parts a file fixes. `computeReachability` (`editor/cook/Reachability.h`) explains why each
  asset ships, for the Build Report. Build Profiles ship a subset of scenes, but "all project
  prefabs still ship" and the shader list is the union over every in-build scene.
- **Cooked content is per platform:** texture families (desktop, mobile, android_etc2, web),
  one shader backend per prebuilt build (`<key>_<lang>.sdat`), models per family, terrain tiers.
- **Checks at start.** `checkContent` (`engine/core/player/ContentManifest.cpp:109-157`) checks
  the content format major, the player id, the modules, and that the listed files exist. Each
  cooked file checks its own format header.
- **No signature code** is vendored (SHA-256 exists in `engine/core/util`). The crash handler
  keeps a `sessions/<pid>.json` marker while a session runs (`engine/core/diag/CrashHandler.h`).
- **Content is readable.** An APK is a zip with the game's PNG, models and Lua source under
  `assets/game/`; a desktop build has them as loose files or in a `.jpak` whose index lists
  every path. `content-manifest.json` names every file. S30 D6 dropped the old pack's
  obfuscation ("it gave no security"). Lua ships as source, comments included.
- **Release binaries ship stripped** (`docs/shipping.md`: "Release builds of either method
  already ship stripped", symbols split off for the developer). Nothing tests it.
- **The editor signs the APK** (`editor/platform/AndroidPackager.cpp`, `apksigner` with the
  project's keystore, else the debug one with `W-ANDROID-DEBUG-KEY`). The game never looks at
  the certificate it was installed with. Google Play re-signs an app with its own app signing
  key, so the certificate on a device is not always the keystore's.
- **Nothing is named bundle, DLC, add-on or mod** in the engine, the editor, the specs or
  `FOLLOWUPS-LEDGER.md`.

## 4. Approaches

Three ways to build it were considered; the developer picked the first.

1. **Layered packs (picked).** Each bundle is one file, mounted in place. The engine goes from one
   pack to several sources and, when it mounts, builds the table of which source serves each
   path. It fits how the engine already finds everything by path, so cooked scenes, textures and
   Lua keep loading as they do. Cost: what two bundles share is stored twice on the device, and
   updating a bundle downloads it whole.
2. **A store indexed by content hash.** After the download the engine installs the bundle: it
   copies each file into a common store keyed by hash and deletes the bundle. Identical files are
   stored once and a download of only the changed files becomes possible. Cost: an install step
   that copies everything (slow on phones and the web), half-installed states to recover from,
   and partial downloads need the developer's server to serve single files. Not picked now; R9
   keeps a SHA-256 per file in the manifest so it can be added without breaking published bundles.
3. **Isolated bundles with references by id** (Unity AssetBundles). Each bundle is its own
   namespace. Rejected: it works against "the newest version wins across bundles" and would
   change how every cooked scene references assets.

Two earlier shapes of the feature were dropped in the conversation and must not come back:
bundles that hold only what the shipped base lacks (it needs a record of what was published), and
a separate kind of "update bundle". A base update is the `base` bundle exported again.

## 5. Requirements

### Functional: the bundle

- **R1. A bundle is a name, scenes and everything they use.** A bundle has a name (lowercase
  letters, digits, `-` and `_`; unique in the project; it is the bundle's identity on the device),
  one or more scenes, optional Extra Paths (globs relative to the project), an Include In Build
  flag, and Data (string keys to string values the game reads before and after mounting). A scene
  belongs to at most one bundle.
- **R2. The `base` bundle is implicit.** It holds the start scene, the loading scene and every
  scene in Scenes In Build that no bundle names, plus what belongs to the game as a whole:
  `main.lua` and what it reaches, standalone prefabs, and the project's Always Include globs. It
  is always in the build. Its name is reserved. A bundle may only name scenes that are in Scenes
  In Build. The project settings and the files they name travel in every bundle (R9).
- **R3. A bundle is self-contained.** It holds every file in the closure of its scenes and Extra
  Paths, including files that `base` or another bundle also holds. A bundle that mounts needs
  nothing from any other bundle to run its scenes, except the player itself.
- **R4. The closure.** From each scene: its cooked scene and child scenes, the prefabs it places
  and the ones its script properties name, and every edge of the S04 dependency index
  (materials, textures, models, audio, UI documents, stylesheets, fonts, data assets, ...). From
  each Lua script reached: its literal `require`s, every string literal that names an existing
  file (the S98 rule), and the path patterns of R5. Then the same from every file reached, to a
  fixed point. Shader variants are the ones the bundle's scenes need (the existing key
  collection, restricted to those scenes) plus, for `base`, the project's additions and the
  warm-up list.
- **R5. Path patterns in Lua.** A path built in code is turned into a pattern with `*` for each
  part known only at run time: `"Models/Hats/" .. name .. ".glb"` gives `Models/Hats/*.glb`;
  `string.format("Audio/Music/%s.ogg", id)` likewise; a local or module-level constant assigned a
  literal once counts as fixed; `require("games." .. id)` gives `games/*.lua`. The bundle holds
  every existing file a pattern matches. A pattern with no fixed directory and no fixed file name
  part matches nothing and warns `W-BUNDLE-PATH-UNRESOLVED` with the script and line, once per
  place. Which concatenations count as paths at all (and not `"Score: " .. n`) is the builder's
  heuristic; the bar is AC4.
- **R6. Files no bundle reaches** follow Asset Stripping: with Ship All they go to `base`; with
  Referenced Only they ship nowhere. Exclude From Build globs apply to every bundle and win.
- **R7. A project without bundles is unchanged.** With no `.bundle` file and no signing key, a
  build writes what it writes today but for the prefab naming of R12, and the player runs no
  bundle code beyond one check that finds nothing.

- **R48. String Tables belong to scenes.** A scene has a String Tables list (Scene Settings,
  optional, undoable; a new optional field of the scene file). A bundle holds the String Tables
  its scenes list, with their translations, plus every table whose keys the bundle's UI
  documents, Text components and Lua string literals name, as the localization lint resolves
  them (`<namespace>.<key>`, and the Default Table for a key with no namespace). It holds no
  other table: exporting a minigame does not carry the menu's texts. At run time the
  localization manifest is the union of the active bundles' namespaces; a namespace held by
  several bundles comes whole from the newest (R16). The languages, the default language, the
  Default Table and the fonts are project settings and follow R18.

### Functional: export

- **R8. One file per bundle and target.** Exporting a bundle for a platform (and graphics
  backend, where a platform has several) writes `<name>-<platform>[-<backend>].jbundle`. It is a
  `.jpak` v1 pack of the bundle's cooked files under the pack keys a build uses today
  (`assets/...`, `lua/...`, `scenes/...`, `prefabs/...`, `assets/shaders/...`), a manifest entry
  (R9), and a signature trailer (R27). Any bundle can be exported, `base` included. Exporting
  cooks only what the bundle holds.
- **R9. The manifest** (`bundle.json` in the pack, schema versioned) holds: name; build stamp
  (R10); the project's display version; platform, shader language, texture families; content
  format version and the player modules its content needs; the C++ script class names its scenes
  use; scenes (id, name, file, involved, active) and prefabs (GUID, name, file); Data; a copy of
  the project settings a build writes to `game.json` (everything but the scene and prefab lists
  and the start scene, which only `base` carries); per file: pack key, sizes, method and SHA-256
  (R49); per Lua
  file: the lists of R20 and R21. The files those settings name by path (the audio mixer and the
  input actions) are in every bundle's closure, so the settings that win at start (R18) always
  find the files they were exported with. They are whole files and follow R16: the newest copy
  replaces the older one. String Tables are not among them (R48).
- **R10. The build stamp** orders builds. It is the export's UTC time in seconds, the same for
  every file of that export; all bundles written by one player build share one stamp. The CLI's
  `--stamp <n>` and `SOURCE_DATE_EPOCH` set it, for reproducible builds. Two exports of an
  unchanged project with the same stamp give the same bytes.
- **R11. Player builds.** A player build ships `base` and every Include In Build bundle. Their
  files are stored once, in today's layout (loose, or `content.jpak` with Pack Content and on the
  web), with one manifest per bundle beside them (`bundles/<name>.json`). Files only a bundle
  that is not Include In Build holds do not ship. `content-manifest.json` and its checks keep
  covering what ships.
- **R12. Stable prefab identity.** A prefab's identity in cooked content and at registration is
  its GUID; ids are no longer positions in a per-build list. Lua's prefab ids stay handles of the
  running game. There is one scheme, for every project: this changes the cooked output of every
  build once (R47) and lands first, on its own.
- **R13. The export reports** per bundle: bytes, the categories and top files the Build Report
  gives, why each file is in the bundle (the Reachability reasons), which files `base` or another
  bundle also holds and their bytes, and every warning. The Download Budget applies per bundle.
- **R14. Export checks.** Fails, naming the cause and the fix: no signing key; a scene in two
  bundles; a bundle scene not in Scenes In Build; a missing asset reference (the S04 check, for
  the bundle's scenes); a file the bundle needs excluded by Exclude From Build. Warns:
  `W-BUNDLE-PATH-UNRESOLVED`; `W-BUNDLE-CPP-SCRIPT` when a bundle scene uses a C++ script (the
  bundle then mounts only on players that have that class).

- **R49. Compression.** Each file of a bundle is stored compressed with Zstandard (the decoder
  every player already links for textures), one frame per file so each file is read on its own.
  A file is stored as it is when compressing saves less than 5% (cooked textures, Ogg, MP3, PNG
  and video are compressed already) or when it is read in ranges (video, streamed sounds). The
  manifest records, per file, the method, the stored size and the unpacked size; the SHA-256 is
  of the stored bytes. The export compresses at a high level, on worker threads; decoding speed
  does not depend on the level, and the same input gives the same bytes. The export report and
  `Bundles.info` give both sizes: the download and what the game reads. Content inside an APK or
  another store package is not compressed by this: the package is already.

- **R65. The catalog.** Every bundle export writes or updates
  `bundles-<platform>[-<backend>].jcatalog` in the output folder: one entry per bundle exported
  there, replaced when that bundle is exported again, other entries kept (read, changed and
  written through `AtomicFile`). An entry holds what a game needs to decide without downloading
  the bundle: name, build stamp, display version, file name, download size, unpacked size, the
  file's SHA-256, content format version, the player modules and C++ classes it needs, whether
  its key is the project's or its own, and its Data. The catalog is schema versioned and small.
  - It is **signed** with the project's signing key, always, like a bundle (R27).
  - It is **encrypted** with the project's content key when the project has Protect Content
    (R50, R53), never with a bundle's own key: the game must read it before it unlocks anything.
    Without Protect Content there is no content key and the catalog is signed only.
  - `jasperengine-editor bundle info` prints a catalog as it prints a bundle.

### Functional: runtime

- **R15. Sources.** At start the player gathers the embedded bundles (the manifests of R11) and
  the files `*.jbundle` in `data://bundles/`. A file is a candidate when its signature verifies
  (R28), its platform, shader language and content format fit the player (R25), and startup
  protection has not disabled it (R30). For each bundle name, the candidate with the highest
  build stamp is **active**; the others are superseded and not read. An embedded bundle loses to
  a newer file of its name and wins over an older one.
- **R16. Newest wins, per path.** For each pack key held by several active bundles, the copy
  from the bundle with the highest build stamp serves every read (a tie goes to the bundle whose
  name sorts first; copies with equal SHA-256 are the same file). Mount order and download order
  never matter. Lua modules have the one exception of R21.
- **R17. Registration.** Every active bundle's scenes and prefabs are registered:
  `SceneManager.loadScene(name)` works for them as for a scene of the build, with the same
  loading, stack and cleanup behaviour. A scene or prefab held by several bundles comes from the
  newest. Scene names are unique across the project (an export fails otherwise).
- **R18. Settings.** The project settings applied at start are the ones in the active bundle
  with the highest build stamp. The start scene comes from the active `base`.
- **R19. Mounting while the game runs.** `Bundles.mount(path)` verifies and mounts a file of
  `data://bundles/` without a restart. A bundle name that is not active becomes active at once:
  its scenes and prefabs register and the paths only it holds become readable. What happens to
  content the game already has, when the mounted file holds a newer copy of it or is a newer
  build of an active bundle, is the project setting **Apply Updates** (Project Settings > Player
  > Bundles; `Bundles.mount(path, {apply = ...}, callback)` overrides it for one call):
  - **At Next Start** (the default). Nothing already resolved changes: the table keeps serving
    the paths it served, and the newer copies, a newer build of an active bundle and newer
    settings wait for the next start. The new bundle's Lua follows R21 against the table as it
    stands, so a bundle that needs a newer shared module than the running one gets its own copy,
    or `restart_required` when that module is single-copy.
  - **When Mounted.** The table, the Lua views, the merged indexes and the registrations are
    rebuilt at once, at a point between frames with no load in flight, exactly as a start would
    build them (R15 to R18, R21, R22). The running game is then brought to them:
    - every Lua module and attached script whose winning copy changed is hot reloaded through
      `lua_reload` (live instances keep their identity and field values, modules keep their
      tables); a reload that fails keeps the old code of that file and is reported;
    - a file that is not loaded is read from its new copy the next time it loads; an asset in
      use keeps its old copy until nothing uses it, in practice the next scene load (unused pool
      entries of a replaced path are dropped at the mount); a loaded scene is not rebuilt, and
      loading it again gives the new one;
    - the settings that can change in a running game are applied (tags, layers, sorting layers,
      collision matrices, shader globals, input actions); the ones fixed at start (physics
      capacities, the window, the audio device) wait for the next start;
    - a bundle that R22 would now refuse stays as it was for this session and is reported.
  - The result of a mount lists what became active, what was hot reloaded, what failed to reload
    and what still waits for a restart.

- **R66. Comparing with what is installed.** `Bundles.compare(catalog)` takes a catalog file as
  the game got it (its bytes, or a `data://` path), verifies its signature against a public key
  of the embedded content, decrypts it, and returns one row per entry, with no network and no
  file read beyond the catalog and the bundle state. A catalog whose signature fails is refused
  with `bad_signature` and gives no rows; a release player accepts no unsigned catalog (a
  Development Build does with `--allow-unsigned-bundles`, as for bundles). An old catalog
  played back is harmless: its rows say `installed_newer`. The statuses:
  - `not_installed`: no bundle of that name is on the device or in the build;
  - `update_available`: the catalog's build stamp is higher than the one in use (the embedded
    one included);
  - `up_to_date`: the same stamp is in use, or waits for a restart;
  - `installed_newer`: the device has a higher stamp than the catalog;
  - `disabled`: the catalog's build is on the device and startup protection disabled it (R30),
    so the game does not download the same build again in a loop;
  - `incompatible`: this player cannot mount the catalog's build (R25), with `needs_app_update`
    or `wrong_platform` and the reason, so the game does not download what it cannot use.

  Each row carries the name, the file name, the download and unpacked sizes, the SHA-256, the
  Data, the installed and the catalog stamps, and whether the bundle needs its own key. A
  catalog of another platform or a newer schema major is refused with a message.

### Functional: Lua compatibility

- **R20. What each Lua file records.** At export, a C++ analyser reads every Lua file of the
  bundle and writes into the manifest:
  - **uses**: for each module the file requires, the names it reads from it (`M.name`,
    `M:name(...)`, `M["name"]` on a local or global bound to `require("...")`, and
    `require("...").name`);
  - **exports**: the names the file's returned table defines (`function M.name`, `M.name = ...`,
    fields of the returned table constructor), or **open** when the return value is not a table
    the analyser can follow (a function, a table with an `__index` metatable, a value built at
    run time);
  - **compat**: the integer of a `---@compat <n>` line in the file, 0 without one;
  - **single copy**: whether the file has a `---@single_copy` line.

  The analyser never guesses: what it cannot follow adds no use and makes exports open.
- **R21. A break, and the bundle's own copy.** For an active bundle B and a module M that B
  requires, let N be the newest copy of M (R16). B is **broken against N** when a name B uses
  from M is not in N's exports (and N's exports are not open), or B's own copy of M and N have
  different compat numbers. Then B's scripts get B's own copy of M: a second instance of the
  module, loaded from B's file, whose own `require`s resolve the same way for B. Otherwise B
  uses N. A module instance is identified by its path and content hash; `require` from a script
  resolves in the view of the bundle that supplied that script. The check is direction-free: it
  also protects a new bundle from an older module that lacks what it uses.

  A script attached to an entity of a scene is loaded through the view of the scene's bundle
  too. B is broken against the newest copy of an attached script S when their compat numbers
  differ, or when a scene of B sets a property on S that the newest S does not declare with the
  same kind. Then B's scenes instantiate B's copy of S. For this the manifest records, per
  attached script, the properties it declares (name and kind, from the editor's script property
  parser) and, per bundle, the properties its cooked scenes set on each script.
- **R22. Single-copy modules.** When M is single-copy in either copy and B is broken against N,
  B is not mounted: its scenes do not register, and `Bundles` reports `needs_update` for B (or
  `restart_required` in the case of R19) with the module and the missing names. A module that
  keeps state for the whole game (currencies, the audio manager, ads, purchases) is what this is
  for: two instances of it would each hold half the truth.
- **R23. What is not detected** is documented where the developer reads it (the guide and the
  export report): methods called on objects, names built in code, a callback of an attached
  script that was renamed, and a function that kept its name and changed its behaviour. The last
  two are what `---@compat` is for.
- **R24. Assets need no such rule.** A bundle always holds its own copy of every file it uses,
  so a file it needs never goes missing; when another bundle holds a newer copy, the newer one is
  used.

### Functional: engine compatibility

- **R25. A bundle states what it needs and the player checks it** before mounting: the content
  format major must match (a newer minor is accepted, as for a build today); the shader language
  must be the running backend's; at least one of the bundle's texture families must be one the
  device loads; every player module the bundle needs must be in the player; every C++ script
  class it names must be registered. A bundle that fails is not mounted and reports
  `needs_app_update` or `wrong_platform` with the reason. Each cooked file keeps checking its own
  header.
- **R26. Every content read sees the bundles.** Reads of `asset://`, `lua://`, `shader://` and
  `content://` paths, existence checks, sizes, range reads (video, audio streams) and directory
  listings go through the bundle table on every platform, for the readers named in section 3
  included. The indexes loaded once today (the asset map, the cooked texture and model indexes,
  the imported assets, data assets and audio import indexes) are merged over the active bundles,
  the newest entry winning per key, and merged again when a bundle mounts. The localization
  manifest is merged by namespace (R48). Caches that assumed fixed content
  (the shader "not precompiled" set, `prefabBytes`, `scriptChunks`) are keyed or invalidated so a
  mount is seen. A lint or test keeps new code from reading content around the table.

### Functional: signing

- **R27. Signing at export.** The project has a bundle signing key pair (Ed25519). Public keys
  are committed with the project in one versioned file that holds a list (R45), each with an id
  and a creation date; one of them is the signing key. Every listed public key is written into
  every player build. The private key is a file outside the project by default, named by a
  per-user setting or by `JASPER_BUNDLE_SIGNING_KEY`, never written to the project or to a
  build. Every exported bundle
  ends with a trailer holding the signature of its manifest, and the manifest holds the SHA-256
  of every file of the bundle (R9), so the signature vouches for every byte the game will use. Build
  Settings creates a key pair (Create Key) and warns that losing the private key means installed
  games can never accept another bundle. Rotation is: Create Key adds a key and makes it the
  signing one, the old one stays listed so players built since accept both, and Remove drops a
  key from later builds. No more key management than that is in scope.
- **R28. Verification in the player, at every start.** Nothing is trusted from an earlier run.
  At every start, and at every `Bundles.mount`, the player verifies the signature of each file
  of `data://bundles/` against a public key of the **embedded** content; a file that fails is
  not a candidate (`bad_signature`). The player then checks each file of a bundle against the
  SHA-256 in that signed manifest every time it reads it, before decompressing it: no byte is
  used unverified, and a file changed while the game runs is caught too. A file read in ranges
  (a video, a streamed sound) is checked whole at its first open of a session, or chunk by chunk
  against chunk hashes in the manifest (the builder's choice). A read that fails its hash fails
  as a corrupt pack entry does today, names the bundle and marks it `corrupt`. Embedded bundles
  are trusted by the app's own packaging and are not verified. A Development Build accepts
  unsigned bundles when started with `--allow-unsigned-bundles`; a release player never does.
- **R29. The threat covered** is a bundle changed on the server, on the way, or on the device
  after the download. Not covered: someone who can change the game's own files, where the
  public keys are.

### Functional: startup protection

- **R30. A new bundle is on probation** until the game has started with it: the start scene has
  loaded and ten seconds have run without a script error, or the game called
  `Bundles.markHealthy()`. A start with a bundle on probation counts as failed when the session
  ended uncleanly before that (the crash handler's session marker, a crash report) or a Lua
  error was raised during the window. After two failed starts the bundle is **disabled**: it is
  not a candidate, the previous build of that name (an older file, else the embedded one) is
  used again, and `Bundles.list()` shows it with `status = "disabled"`. A quit or a suspend the
  platform reports does not count as a failure. A failed start counts against every bundle on
  probation in it: nothing tries to find the culprit. `Bundles.enable(name)` puts a disabled
  bundle back on probation with its count at zero, so a game can retry them one at a time. A
  bundle mounted while the game runs is not on probation in that session, and a crash in its
  scene then does not count; its probation is the next start, like any new file.
- **R31. Old files.** The engine keeps the previous file of a bundle name until the new one is
  healthy, then deletes the superseded ones. `Bundles.remove(name)` deletes that name's files;
  a mounted bundle stays until the game ends. The bundle state file is written through
  `AtomicFile`.

### Functional: content protection

Everything here is off unless the project sets **Protect Content** (Project Settings > Player >
Build; a Build Profile can override it). It applies to every release build and every exported
bundle of the project, whether or not the project defines bundles. A Development Build is never
protected, so a developer can read what they ship.

- **R50. Everything a build ships is encrypted.** With Protect Content, a player build stores
  its content in one pack (as Pack Content does), and every file of that pack and of every
  exported bundle is encrypted: assets, Lua, cooked scenes and prefabs, shaders, indexes,
  `game.json`, `content-manifest.json` and the bundle manifests. The path of a file, the number
  of files and the list of scenes are not readable without the key. Licence and notice files
  stay readable, as the licences require. `tools/jpak.py` reports such a pack as encrypted and
  lists nothing.
- **R51. The cipher** is a stream cipher with a 256-bit key and a nonce per file (ChaCha20, or
  AES-256-CTR where the builder shows it is faster on every target), so a file read in ranges
  (video, streamed sound) is decrypted from any position. A file is compressed (R49), then
  encrypted; its SHA-256 (R9) is of the encrypted bytes and is checked before anything is
  decrypted (R28). Nonces are derived from the key, the path and the content, so two exports of
  the same input give the same bytes (R10). Integrity is not the cipher's job: a downloaded
  bundle has its signed hashes, embedded content has the package's own signature.
- **R52. A bundle's clear envelope** is the least the player needs before it has a key: the
  bundle's name, its build stamp, its platform and shader language, the id of the key that
  opens it, and the signature. Everything else, the manifest included, is encrypted. The
  signature is over the encrypted manifest, so a bundle is verified before it is decrypted.
- **R53. The content key.** The project has a content key, kept with the signing private key in
  one secret key file outside the project (R27). Every protected build carries it hidden (R59).
  A build can carry several content keys, each with an id, so a key can be replaced by an app
  update while bundles downloaded earlier still open. Losing the key file means installed games
  can open no new bundle: Create Key says so.
- **R54. A key from the game's server, per bundle.** A bundle can be exported with a key of its
  own (Build Settings > Bundles > Key: Project or Own; the export writes the key to a file
  beside the bundle and never into any build). Such a bundle is **locked** on the device:
  it is not mounted at start, and its status is `locked` until the game gives its key with
  `Bundles.unlock(name, key)` (or `Bundles.mount(path, {key = ...}, callback)`), which the game
  has fetched from its own server. A wrong key gives `bad_key`.
  - **Without `remember`** the engine never writes the key to disk: the bundle is locked again
    at the next start and the game asks its server again. This is what a game uses when its
    server must be able to take access back.
  - **With `{remember = true}`** the engine keeps the key in the bundle state file, encrypted
    with the content key of R53, so it rests on the device as protected as the game's own
    content and is in no file as plain bytes. At later starts the bundle is unlocked before the
    table is built, with no network, and takes part in the start like any other bundle (R15 to
    R18). `Bundles.forget(name)` deletes the remembered key; the bundle is locked from the next
    start. A remembered key that no longer opens its bundle (a newer build of the bundle with
    another key) is dropped and the bundle is `locked`.
  - A bundle with its own key cannot hold the start scene: the first start has no key. While
    locked it is not counted when the settings of R18 are chosen; under Apply Updates > When
    Mounted it takes part once unlocked.
  - The platform's secure store (Android Keystore, the Keychain) for remembered keys is not in
    this work.
- **R55. Lua ships as bytecode.** With Protect Content the export compiles every Lua file with
  the player's Lua version and ships the bytecode: no comments, no names of locals or upvalues.
  Line numbers and the script's path stay by default, so errors and crash reports still name
  `path:line`; **Strip Lua Line Numbers** (off by default) removes those too. The analyses of
  R5, R20 and R21 and the `---@` annotations are read from the source before it is compiled.
  The same bytecode loads on every export target (the Lua header check passes on each; a target
  whose number sizes differ gets its own compile). Hot reload (R19) takes bytecode.
- **R56. Bytecode is loaded only from content the player trusts:** embedded content and
  verified bundles. `load`, `loadstring` and `dofile` called by a script accept text only in a
  release player, so no path lets data from the network run as unchecked bytecode.
- **R57. Zero cost when off.** Without Protect Content a build and a bundle are byte for byte
  what R1 to R49 give, and the player takes no decryption path.
- **R58. The docs and the editor say what this does.** Beside the Protect Content setting, in
  `docs/shipping.md` and in the agents' guide: protection makes taking the content need reverse
  engineering instead of an unzip; the key ships inside the game, so someone able to analyse the
  binary or to copy memory while the game runs can still take it; a compiled build hides the key
  better than a prebuilt one (R59), and a bundle with its own key from the server better than
  both (R54). Build Settings shows the level the selected build gets.

### Functional: binary hardening

- **R59. The key and the decryption are hidden in the binary.**
  - **Compile builds:** the editor generates, for each build, the source of the routine that
    rebuilds the content keys: the key is split into shares mixed through a sequence of
    operations chosen at random for that build, inlined at its call sites, with no string or
    constant that equals the key or a share in the binary. Two builds of the same project have
    different routines. This is the stronger level.
  - **Prebuilt builds:** the player binary is the same for every game, so the key travels as a
    transformed block the editor writes into the build and the player's fixed routine rebuilds.
    It stops tools that do not know the engine; someone who reads the engine's source can
    rebuild it. This is the basic level, and Build Settings names it so and offers Compile.
  - Neither level leaves the key in a file, a resource or a string, and neither logs it. The key
    is kept in memory only as long as a read needs it rebuilt, and wiped after.
- **R60. Release binaries have no symbols.** Every release player the project ships and every
  binary a Compile build links (the game, the engine library, on Android every `.so` of the
  package) has no symbol table and no debug sections, exports only what the platform loader
  needs (on Android the JNI entry points), and engine internals have hidden visibility. The
  symbols split off for the developer keep going where they go today. A check fails the build
  and the CI lane when a release binary carries symbols.
- **R61. An Android game does not run from a repackaged APK.** A protected Android build is
  bound to the certificates it may be installed with: the content key can only be rebuilt with
  the digest of the signing certificate of the installed APK, so an APK that was unpacked,
  changed and signed again with another key cannot decrypt its content and stops at start with a
  message ("This copy of the game has been modified"), exit code `EXIT_CONTENT_MISMATCH`.
  - The game reads the certificate from the installed APK file itself (its APK Signing Block),
    not from an API a hook can answer for it.
  - **Allowed Signing Certificates** (Project Settings > Android) lists the SHA-256 digests the
    build accepts. The editor adds the certificate of the keystore it signs with. A project
    that uses Play App Signing must add Google's app signing certificate from the Play Console:
    the Android build warns `W-ANDROID-PLAY-SIGNING-CERT` when the list holds only the upload
    keystore's certificate and the build is an `.aab`, naming where to find the digest. A build
    signed with the debug keystore is not bound (`W-ANDROID-DEBUG-KEY` already says it is not
    for release).
  - There is no branch that compares and can be patched out: a wrong certificate gives a wrong
    key. In a prebuilt build this still stands on the basic level of R59.
  - Other platforms: iOS refuses to install an app Apple did not sign for the device, so nothing
    is added there; a desktop build and a web build have no platform signature to bind to. The
    docs say that those builds are protected by R50 to R60 only.
- **R62. A Development Build has none of R59 to R61's restrictions** and says so in its log at
  start, so a developer can attach tools to it.

### Platform & backends

- **R32.** Works on Windows, Linux, macOS, Android, iOS and HTML5 and on all five backends. On
  Android, embedded bundles are read through the APK's assets and files from the app's internal
  data path. On the web `data://` is the IDBFS mount, so a mounted bundle occupies memory: the
  docs say so and state the budget; nothing else differs.
- **R33.** A bundle's shader variants are the bundle's target backend's. A variant a mounted
  scene needs and no bundle holds follows today's path (runtime compile where the player has the
  module, else the nearest shipped variant with a warning).

### Performance

- **R34.** A player with no bundle manifests and no signing keys does not scan `data://bundles/`,
  allocates nothing for bundles and adds no work per read.
- **R35.** With bundles, a read costs one table lookup more than today. Building the table and
  the Lua views at start is linear in the number of files of the active bundles: under 10 ms for
  20 bundles and 20 000 files on the Linux CI runner, a unit benchmark reported through
  `perfSlack()`.
- **R36.** Verifying a bundle at start is one signature check and the hash of one manifest:
  under 2 ms per bundle on the Linux CI runner; `Bundles.mount` does it off the main thread.
  Checking and unpacking a file on read adds no more than 20% to the time of reading it from an
  uncompressed, FNV-checked pack, measured on the fixture's largest scene; SHA-256 uses the
  CPU's own instructions where the platform has them. Both are unit benchmarks reported through
  `perfSlack()`.
- **R37.** The verification and decryption code adds no more than 60 KiB to a stripped player;
  the number is measured with `tools/players/player_sizes.py` and recorded in the PR.
- **R63.** Decrypting a file on read adds no more than 15% to R36's read time (a stream cipher
  runs at over 500 MB/s on the Linux CI runner; the benchmark records it). Rebuilding the
  content key takes under 1 ms. Loading bytecode is not slower than loading the source.

### Editor UX (human)

- **R38. Build Settings > Bundles.** A list of the project's bundles with `base` first; Add,
  Duplicate, Rename, Delete (every edit undoable). Per bundle: Scenes (picked from Scenes In
  Build; a scene shows the bundle it is in), Extra Paths, Include In Build, Data rows, the
  computed contents (file count, bytes, "also in" other bundles, a list with the reason each
  file is there), warnings, and Build for the selected platform. Scenes In Build shows each
  scene's bundle. Sketch:

  ```
  Bundles
    base           3 scenes               61 MB   in build
    aqua-motor     1 scene, 1 extra path  38 MB   in build      [Build]
    minigame-n     1 scene                21 MB   download only [Build]

    aqua-motor
      Scenes            A
      Extra Paths       assets/Models/Motoagua/extra/**
      Include In Build  [x]
      Data              title = AQUA MOTOR
      Contents          212 files, 38 MB (26 MB also in base)   [Show files]
      Warnings          shared/Cosmetics.lua:120  path cannot be resolved
  ```
- **R39. Signing** row in the same panel: the public key's fingerprint, where the private key is
  read from, Create Key, and the warning of R27.
- **R64. Protection in the editor.** Project Settings > Player > Build has Protect Content and
  Strip Lua Line Numbers; Project Settings > Android has Allowed Signing Certificates; the
  Bundles panel's key rows (R39) show the content key's id, each bundle's Key (Project or Own)
  and Create Key; Build Settings shows the protection level of the selected build (None, Basic,
  Stronger) with the text of R58. Every edit is undoable. No key is ever shown or logged.
- **R40. Play.** In the editor every bundle's content is the project's. `Bundles.list()` reports
  the project's bundles as mounted. A per-bundle **Simulate Not Installed** toggle (per user,
  not saved in the project) makes that bundle's scenes fail to load as they would in a player,
  until the game mounts a `.jbundle` file of that name from its Play data folder; the file is
  verified, the content still comes from the project.
- **R41. Play trace.** While a scene of a bundle runs in Play, the editor records the content
  files opened. After Stop it lists the ones the scene's bundle does not hold, in the Console
  and in the bundle's Warnings with **Add To Extra Paths**. The trace is kept under
  `.jasperengine/`, costs nothing outside editor Play and is never shipped.

### Agent UX (MCP, CLI, Lua)

- **R42. Lua** (`Bundles`, with stubs and guide):

  ```lua
  Bundles.directory                -- "data://bundles/"
  Bundles.list()                   -- every known bundle: name, stamp, version, source
                                   -- ("embedded" | "file"), path, status, data, scenes,
                                   -- privateModules, reason
  Bundles.get(name)                -- one of them, or nil
  Bundles.info(path)               -- a file's manifest without mounting it: name, stamp,
                                   -- version, data, scenes, download and unpacked sizes,
                                   -- plus compatible/reason
  Bundles.compare(catalog)         -- R66: verifies and reads a catalog file (bytes or a
                                   -- data:// path): what to download, per bundle
  Bundles.mount(path, options, callback)
                                   -- options.apply = "next_start" | "when_mounted" (default:
                                   -- the project's Apply Updates); callback(result, err);
                                   -- result lists what became active, was hot reloaded,
                                   -- failed to reload, and waits for a restart
  Bundles.unlock(name, key, options)
                                   -- a locked bundle (R54); key is a string from the server;
                                   -- options.remember keeps it for later starts
  Bundles.forget(name)             -- drops a remembered key
  Bundles.remove(name)
  Bundles.enable(name)             -- a disabled bundle goes back on probation
  Bundles.markHealthy()
  ```

  Status values: `active`, `superseded`, `pending_restart`, `disabled`, `locked`,
  `needs_update`, `needs_app_update`, `wrong_platform`, `bad_signature`, `bad_key`, `corrupt`.
  Of a locked bundle `Bundles.info` gives the envelope of R52 only. Error codes are those plus
  `restart_required` and `not_in_bundle_directory`. Every error carries a message that names the
  fix. The C++ API mirrors it (`jasperengine::Bundles`).
- **R43. CLI.** `jasperengine-editor build --bundle <name|all> --platform <p> [--backend <b>]
  --out <dir> [--stamp <n>]`; `jasperengine-editor bundle info <file> [--extract <dir>]` prints a
  file's manifest, verifies its signature against a project and unpacks it on request (with the
  project's secret key file when it is encrypted; `--key <file>` for a bundle with its own); `bundle check <file>...` runs the runtime's
  resolution over a set of files and prints which bundle serves what and every break, so a
  developer can see the effect of an update before uploading it.
- **R44. MCP.** `build_project` takes `bundle`; a tool edits bundle definitions (extend the build
  profile or build scenes tool if the conventions allow, else `edit_bundle`); `get_build_info`
  lists bundles with their computed contents and warnings; a scene's String Tables list is
  edited where its other scene settings are; Protect Content, Strip Lua Line Numbers and
  Allowed Signing Certificates are settings keys the settings tools read and write, and a build
  result names the protection level it got; `run_build` can place bundle files in
  the run's data folder so an agent can test a mount end to end. Tool text follows
  `docs/mcp/conventions.md` and gets eval cases.

### Data & compatibility

- **R45.** `.bundle` files are versioned YAML under `EditorSettings/Bundles/`, written through
  `AtomicFile`, with unknown keys preserved. The public keys are the versioned YAML list
  `EditorSettings/BundleSigning.yaml` (id, public key, created, which one signs).
  A scene's String Tables list is a new optional key (default: empty); Apply Updates (default:
  At Next Start), Protect Content (default: off), Strip Lua Line Numbers (default: off) and
  Allowed Signing Certificates (default: empty) are new project settings; a bundle's Key
  (default: Project) a new optional key of its file; none with a version bump. The secret key
  file (signing private key, content keys) is one versioned file outside the project. No existing stored key
  changes meaning; old projects load and build as before.
- **R46.** The bundle manifest and the signature trailer carry schema versions; a reader refuses
  a newer major with `needs_app_update`. A `.jbundle` without its trailer is a readable `.jpak`
  v1 of the stored bytes (`tools/jpak.py` lists it). An encrypted pack or bundle (R50) is a new
  pack version: readers from before it refuse it by the version check they already have.
- **R47.** A change to `game.json` or the cooked prefab naming that R11 and R12 need bumps the
  content format as S30 R34 requires; a player from before this feature keeps refusing content
  it cannot read with today's message.

## 6. Design constraints & decisions

Decided in the conversation with the developer (do not reopen):

- **D1.** Bundles are defined by scenes. A bundle is its scenes plus everything they use; the
  base is a bundle like any other; updating the menu is exporting the bundle that holds it.
- **D2.** Bundles add and replace. The newest build wins, by build stamp, never by mount order.
- **D3.** On a detected break an old bundle keeps its own copy of a Lua module; undetected
  changes share the newest. Modules can be marked single-copy, and a break there means the bundle
  is not mounted and reports that it needs an update.
- **D4.** Break detection is C++ analysis of the Lua, compared at run time on the device. No
  step where the developer marks an export as published, and no registry of exports in the
  project. `---@compat` in the script covers behaviour changes.
- **D5.** Bundles are signed and a release player refuses unsigned ones.
- **D6.** Layered packs (section 4, approach 1).
- **D7.** Paths built in Lua code are resolved to patterns by analysis; Extra Paths and the Play
  trace are the safety net, not the normal route.

- **D22.** String Tables belong to scenes, so a bundle carries its own texts (R48).
- **D23.** Whether a mount updates the running game at once is a project setting (R19).
- **D24.** Bundles are verified at every start, not once per file (R28).
- **D25.** Bundles are compressed (R49).
- **D26.** Simulate Not Installed and the Play trace (R40, R41) are part of the work, not
  optional.
- **D27.** Content protection is in this spec, not a separate one: encryption of embedded and
  downloaded content, Lua as bytecode, a key from the server per bundle, the project key hidden
  in the build (R50 to R58), and in the binary: the key and the decryption hidden, no symbols,
  and an Android game that refuses to run from a repackaged APK (R59 to R62). The developer was
  told, and accepted, that this raises the cost of taking the content and does not prevent it,
  and that general C++ obfuscation and heavy Lua obfuscators are out (section 2).

Calls made while writing this (the developer has not confirmed them one by one; each can be
changed without touching D1 to D7, D22 to D27 and D35):

- **D8. The build stamp is the export time,** not a counter in the project: a build writes
  nothing in the project, and a counter would conflict across machines and branches. The cost:
  an export from an old checkout gets a new stamp and wins. The docs say to export from the
  current project state; `bundle check` shows what would win.
- **D9. The analysis runs at export and travels in the manifest;** the device only compares
  lists. Parsing hundreds of scripts at every start on a phone is not acceptable. The analyser
  lives in the editor (it is not needed in a player).
- **D10. What "When Mounted" means** (R19): Lua is hot reloaded with the engine's existing
  `lua_reload`, assets in use change when they are next loaded, and settings fixed at start
  wait. The default is At Next Start because a hot reload can meet state it does not expect.
- **D11. Settings travel in every bundle and the newest apply at start** (R9, R18), so a new
  minigame that needs a new layer or collision pair works on an old APK after a restart.
- **D12. How "verified at every start" is met** (R28): the signed manifest is checked at every
  start and every file against its signed hash at every read. Hashing whole files at start was
  not chosen: with every bundle of a 400 MB game installed it adds seconds to each start, and it
  does not catch a file changed afterwards.
- **D13. Embedded bundles are stored once in today's layout with a manifest each** (R11), not as
  one pack per bundle: several self-contained bundles in one APK would repeat every shared file.
- **D14. Annotation names** `---@compat <n>` and `---@single_copy`, the file extension
  `.jbundle`, the folder `data://bundles/`, the warning names, the status and error codes.
- **D15. Probation rule** of R30 (ten seconds, two failed starts) and the automatic deletion of
  superseded files (R31).
- **D16. Zstandard, one frame per file, recorded in the manifest** (R49): the pack stays a
  `.jpak` v1 of stored bytes, and the player already links the decoder.

- **D17. One prefab identity scheme for every project** (R12): a second cook and registration
  path only for projects without bundles would be code to keep forever. The cost is one content
  format change for everyone.
- **D18. Settings bring their files** (R9): the input actions and the mixer are in every bundle
  and replaced whole. Texts do not: they belong to scenes (D22).
- **D19. Attached scripts are checked by the properties scenes set on them,** as well as by
  `---@compat` (R21): the editor already parses script properties, so the lists cost little.
- **D20. A failed start counts against every bundle on probation,** with `Bundles.enable` to
  retry (R30). Finding the culprit would need every chunk and error tagged with its bundle.
- **D21. Public keys are a list in one file from the start** (R27, R45), so rotation never needs
  a migration.

- **D35.** The catalog is signed and, with Protect Content, encrypted; the player verifies and
  decrypts it before it compares (R65, R66). The developer asked for both.
- **D34. The catalog is written by the export and compared by one call** (R65, R66), per
  platform. The developer asked that finding out whether an installed bundle needs an update
  be easy; the game still chooses when to ask and what to download.
- **D28. Protect Content is a project setting for any project,** not a property of bundles: the
  content inside the APK is what an unzip shows today.
- **D29. Line numbers stay in the bytecode by default** (R55): a crash report without them is
  worth little, and the names are what the developer wanted gone.
- **D30. Repackaging is defeated by binding the key to the certificate, not by a check** (R61),
  with the list of allowed certificates because of Play App Signing.
- **D31. A locked bundle waits for its key and takes no part in the start** (R54): a start
  must never depend on the network. The developer asked that a bundle unlocked once keeps
  working offline: `remember` does that, and the game chooses it per bundle.
- **D32. One secret key file** holds the signing private key and the content keys (R53): one
  thing to back up.
- **D33. A Development Build is never protected** (R50, R62).

Left to the builder:

- The Ed25519 and stream cipher implementation to vendor (one small library can give both;
  permissive licence, a patch ledger, `NOTICE.md`, R37's size), the trailer's and the envelope's
  byte layout, and the layout of the encrypted pack version.
- How the key shares are transformed and generated per build (R59), how several allowed
  certificates each rebuild the same key (R61), and the patch to the vendored Lua that keeps
  line numbers while dropping names (R55), with its entry in `engine/libs/lua/PATCHES.md`.
- How a chunk carries the bundle it came from so `require` resolves in that bundle's view, and
  how error messages and the debugger name a private copy. `ScopedModuleCache` is a precedent.
- How runtime prefab handles are assigned once ids stop being positions (R12).
- The Lua analyser: a parser of its own, or the vendored Lua's lexer and parser; the path
  heuristics of R5; how far constant propagation goes beyond R5's minimum.
- Where the merged indexes live and how each index's entries are keyed (R26).
- The fixture project for the tests, and the order of pull requests. Suggested order: (1) the
  stable prefab identity alone, then the runtime with several sources, manifests, pack-aware
  readers and merged indexes; (2) bundle definitions, the closure with String Tables per scene,
  export with compression, UI, CLI and MCP; (3) signing and verification; (4) Lua and property
  lists, views and single-copy; (5) Apply Updates; (6) startup protection; (7) path patterns,
  Play trace and the Play simulation; (8) encryption, bytecode and keys per bundle; (9) the
  hidden key, the symbol check and the certificate binding; docs with each.

## 7. Acceptance criteria

Each is a test that fails without the feature. The end-to-end ones build the fixture project,
run the real Linux prebuilt player headless with its data folder pointed at a scratch directory
and assert on log lines (the harness of `test_build_profiles.py::test_profile_runs_in_a_real_player`).

- **AC1. Unchanged without bundles.** A fixture with no `.bundle` and no key builds byte-identical
  to the build of the commit that landed R12 (the existing determinism test, with its baseline
  taken there), and a player test asserts no bundle work at start (R7, R34).
- **AC2. Closure.** Editor unit tests on a fixture with two minigame scenes and shared scripts:
  each bundle holds exactly the expected files; a file both use is in both; a file no scene
  reaches follows Asset Stripping (R3, R4, R6).
- **AC3. Export.** `build --bundle` writes a `.jbundle` that `tools/jpak.py` lists, whose
  manifest holds the scenes, prefabs by GUID, settings, per-file SHA-256 and Lua lists; the same
  stamp gives the same bytes; each check of R14 fails with its message (R8 to R10, R12 to R14).
- **AC4. Path patterns.** Unit tests of the analyser on the cases of R5, including the shapes
  found in JasperArcade (`UIKit.sprite("/Textures/...")`, a concatenated directory plus name plus
  extension, `string.format`, a module-level constant), and a path that warns with file and line.
- **AC5. Add.** End to end: a player built with `base` only; a `minigame-n.jbundle` copied into
  the data folder; the game mounts it, loads scene N, N's script requires a shared module and
  loads a texture only the bundle holds; the same passes when the file is there before start
  (R15, R17, R19, R26).
- **AC6. Replace, newest wins.** End to end: two bundles hold different copies of a shared file
  and a shared Lua module with compatible lists; the copy of the newer stamp is used whichever
  file is mounted first; a `base.jbundle` with a newer stamp replaces the embedded menu at the
  next start; an older one is ignored (R15, R16, R18).
- **AC7. Break and private copy.** End to end: an old bundle uses `Shared.oldName`, a newer
  bundle's `Shared` lacks it: the old bundle's scene runs with its own copy and the new one with
  the newest, and `Bundles.list()` names the private module. The same with only `---@compat`
  differing, and with an attached script whose newest copy lost a property the old scene sets.
  With `---@single_copy` the old bundle is not mounted and reports `needs_update`
  with the missing name (R20 to R22). Unit tests cover the analyser's uses, exports and open
  cases.
- **AC8. Engine compatibility.** Unit tests: a manifest with another content major, shader
  language, a missing module or an unknown C++ class is refused with its code and reason (R25).
- **AC9. Readers.** For each reader of section 3 a test reads its content from a mounted bundle
  that is the only holder: a shader variant, a video, a streamed sound, a model with an external
  image, Lua `File` and `FileUtils.list` (R26).
- **AC10. Signing.** Unit tests: a valid file verifies; one flipped byte anywhere, a truncated
  file, a file signed by another key and an unsigned file are refused with `bad_signature`; the
  signature is checked at every start (a file changed between two starts is refused at the
  second); a byte flipped in one file after a good start fails that file's read and marks the
  bundle `corrupt`. End to end: a release player refuses an unsigned bundle; a development
  player takes it only with the flag (R27, R28).
- **AC11. Startup protection.** End to end: a `base.jbundle` whose menu script raises an error
  at start is disabled after two starts and the third start runs the embedded menu;
  `Bundles.list()` shows it disabled; a healthy bundle leaves probation and its superseded file
  is deleted (R30, R31).
- **AC12. Platforms.** The Android packaging test asserts the embedded manifests in the APK and
  a mount from the internal data path on the emulator lane; the web gate mounts a bundle from
  `data://`; iOS and the other backends are covered by the unit tests plus the packaging lanes
  that exist (R32).
- **AC13. Editor and agents.** MCP tests: create a bundle, edit it, undo, read its computed
  contents and warnings through `get_build_info`, build it with `build_project {bundle}`; Play
  with Simulate Not Installed fails to load the scene until a mount; the Play trace lists a file
  opened through a path the analysis could not see. Screenshots of the Bundles panel from an
  editor on a scratch project (R38 to R41, R44).
- **AC14. Budgets.** The benchmarks of R35 and R36 and the player size of R37, measured and
  recorded.
- **AC16. String Tables.** Closure test: a bundle holds the table its scene lists and the one
  its UI document's keys name, and not the menu's. End to end: after mounting it,
  `Localization.get` returns its texts, the menu's namespace still comes from `base`, and a
  namespace two bundles hold comes from the newer (R48).
- **AC17. Compression.** Unit tests: a bundle's Lua and cooked scenes are stored compressed and
  its `.ogg` as it is; every file reads back identical; two exports give the same bytes; the
  report and `Bundles.info` give both sizes. AC5 to AC7 run on compressed bundles (R49).
- **AC18. Apply Updates.** End to end with When Mounted: the game runs the menu and mounts a
  newer `base` whose menu module returns another string and whose settings add a tag; without a
  restart the next call returns the new string, a value the module held survives, the tag
  exists, and loading the menu scene again gives the new scene; a module that fails to compile
  keeps the old code and is reported. The same mount with At Next Start changes nothing until
  the next start (R19).
- **AC19. Nothing readable.** A fixture whose script holds a marker comment, a marker local
  name and a marker string, and whose texture and scene have marker names: a protected Linux
  build, a protected APK (unzipped) and a protected `.jbundle` contain none of the markers as
  bytes anywhere (a byte search over every shipped file), and `tools/jpak.py` lists nothing;
  the same build without Protect Content contains them, and is byte-identical to a build from
  before R50 (R50, R52, R55, R57). The protected build runs AC5 to AC7.
- **AC20. Keys.** Unit tests: a file decrypts from any offset; the same input gives the same
  bytes; a build carrying two content keys opens bundles of both. End to end: a bundle with its
  own key is `locked` at start, `Bundles.info` gives its envelope only, `Bundles.unlock` with
  the key mounts it and its scene plays, a wrong key gives `bad_key`, and the key is in no file
  of the data folder afterwards. With `remember`, a second start with no network has the bundle
  active before the start scene loads and its scene plays; the key is in no file as plain
  bytes; after `Bundles.forget` the next start has it `locked` (R51 to R54).
- **AC21. Bytecode.** A script error in a protected build reports `path:line`; with Strip Lua
  Line Numbers it does not; the bytecode the editor compiles loads on Linux, Android (emulator
  lane) and the web gate; `load` of a binary chunk from a script fails in a release player
  (R55, R56).
- **AC22. Hidden key and symbols.** A test searches a protected prebuilt build and a protected
  compiled build for the content key and for each share as bytes and finds none; two compiled
  builds of one project differ in the key routine; `readelf`/`nm` (and the platform's
  equivalent in the packaging lanes) find no symbol table or debug section in any release
  binary, and the check fails on a binary built with symbols (R59, R60).
- **AC23. Repackaged APK.** Unit tests read the signing certificate digest from fixture APKs
  (v2 and v3 signing blocks). Emulator lane: the protected APK runs; the same APK unpacked,
  repacked and signed with another keystore stops at start with the message and the exit code;
  with that keystore's digest added to Allowed Signing Certificates and rebuilt, both run. The
  `.aab` warning appears with only the upload certificate listed (R61).
- **AC24. Catalog and compare.** Exporting two bundles to one folder writes one catalog with
  both entries; exporting one again replaces its entry and keeps the other; the entry's sizes
  and SHA-256 match the file; with Protect Content the catalog holds no bundle name or Data as
  readable bytes. A catalog with one byte changed, one signed by another key and an unsigned
  one are refused with `bad_signature`. Unit tests of `Bundles.compare` give each status of R66
  from a
  bundle state and a catalog, including an embedded bundle older than the catalog, a disabled
  build and a catalog of another content format major. End to end: a game with bundle N at an
  old stamp compares the new catalog, gets `update_available` for N only, downloads that file,
  mounts it, and compares again to `up_to_date` (R65, R66).
- **AC15. JasperArcade, by hand.** On a scratch copy of the project: define a bundle for scene A,
  build the Linux player without it and the bundle, mount it from a local server through
  `Http.download`, play it; the base build's size drops by about the bundle's exclusive bytes.
  Described in the PR with the numbers.

## 8. Dependencies & conflicts

- Depends on S30 (`.jpak`, `content-manifest.json`, player start), S04 (dependency index), S98
  (Asset Stripping, Reachability, Build Report), build-profiles (scene subsets in a cook).
- A Build Profile and bundles together: a profile's exclusions and scene list apply first; a
  bundle scene the profile leaves out is not exported for that profile. Bundles are exported per
  platform, with a profile when one is named.
- Merge hotspots: `engine/core/io/ResourcePack.*` and `Data.cpp`, `engine/player/PlayerMain.cpp`,
  `engine/core/player/GameRunner.cpp` and `PlayerConfig.*`, `engine/core/script/LuaBinding.cpp`,
  `engine/core/pool/ShaderPool.cpp`, `editor/Exporter*.cpp`, `editor/cook/SceneCooker.cpp`,
  `editor/export/AssetStripping.cpp`, `editor/asset/TextReferences.*`,
  `editor/window/dialog/ExportWindow*.cpp`, `editor/mcp/tools/BuildTools.cpp`,
  `editor/platform/AndroidPackager.cpp`, `engine/platform/emscripten/`.
- Compile-method games read the same cooked content, so bundles work for them; their C++ script
  classes are what R25 checks.
- Protect Content supersedes S30 D6's "obfuscation is dropped" for projects that turn it on, and
  changes what `docs/shipping.md` says a build folder holds. Patch And Run and `--verify-content`
  are Development Build tools and keep working on unprotected content only. More hotspots:
  `engine/core/io/JPak.*`, `engine/libs/lua` (a patch), `engine/platform/android`,
  `editor/cook/JPakWriter.*`, `editor/Generator*` (the generated key routine), the release and
  packaging CI lanes.

## 9. Risks & defaults

- **Two instances of a module with state.** A private copy of a module that keeps state splits
  it. Default: the guide tells developers to mark such modules `---@single_copy`; the export
  report lists every module a bundle would get privately against the other bundles of the same
  export.
- **A hot reload meets state it does not expect** (When Mounted). Default: At Next Start is the
  default; a failed reload keeps the old code and is reported; the guide says what a module must
  do to survive a reload (`onReload`), as it does for the editor's Play.
- **An undetected break** reaches an old bundle (R23). Default: accepted by the developer (D3);
  `---@compat` and `bundle check` are the tools; startup protection covers the base.
- **Export from an old checkout wins** (D8). Default: documented; `bundle check` shows it.
- **Bundle size.** Patterns include more than is used, and shared files repeat. Default: the
  export report shows "also in" bytes and the reason for each file; approach 2 stays possible.
- **A newer editor exporting for an older installed player.** The content format major must
  match; a bundle exported by an editor with a newer major is refused by old players with
  `needs_app_update`. Default: the docs tell developers to keep exporting bundles with an editor
  of the shipped player's content major and to gate bundles by app version on their server;
  `Bundles.info` gives the game what it needs to decide before downloading.
- **Losing the private key.** Default: the Create Key dialog and the docs say to back it up; key
  rotation needs an app update (R27).
- **Protection is taken for security.** Default: R58's texts, the level shown in Build
  Settings, and no claim anywhere that content cannot be taken.
- **Play App Signing locks every player out** when Google's certificate is missing from the
  list (R61). Default: the `.aab` warning, the docs' release checklist, and AC23's third case.
- **Bytecode across targets.** Lua 5.4 bytecode depends on the sizes of its number types.
  Default: the export checks the header against each target and compiles per target where they
  differ; AC21 loads it on three targets.
- **A lost secret key file** stops both signing and opening new bundles. Default: Create Key
  and the docs say to back it up; replacing keys needs an app update (R27, R53).
- **Web memory** for mounted bundles (R32). Default: documented with a budget; persistent large
  storage on the web is a follow-up.
- **Store rules.** Both stores allow downloading interpreted code that does not change what the
  app is. Default: the docs say so in one line and say the developer answers for their own use.

## Deviations

- **One pack format for every bundle (R8, R46).** A `.jbundle` is always the new pack version
  (version 2), clear or encrypted, and so is a protected build's content pack; it is not a
  `.jpak` v1 with a trailer. Version 2's index carries, per entry, the stored and unpacked sizes,
  the method, the nonce and the SHA-256, so one reader serves compression, verification and
  encryption, and the signature covers the header, the envelope and the index (which holds the
  SHA-256 of every file, the manifest included): the guarantee of R27 and R28 with one small
  hash at each start. `tools/jpak.py` lists a clear version 2 pack. Unprotected builds keep
  writing `content.jpak` as version 1.
- **`base` is never refused because of another bundle's module (R22).** As written, a minigame
  that ships a newer, incompatible copy of a single-copy module would get `base` refused, and the
  game would have no start scene. When `base` would be broken against the newest copy of a
  single-copy module that another bundle supplies, the bundle that supplies it is refused instead
  (`needs_update`, naming `base`, the module and what is missing). A newer build of `base` itself
  that carries the breaking module still refuses the older bundles, as R22 says.
- **The certificate a repackaged-APK check binds to (R61).** The game does not verify the APK's
  signatures itself (Android did at install); it reads the signing block. So the key is rebuilt
  from the signer Android verified on this device's API level (`apkSignerForApiLevel`), not from
  any certificate found in the file: otherwise a repackager could add a block that older devices
  ignore, carrying the real certificate.
- **Cipher speed (R63).** The vendored XChaCha20 is the portable implementation: 449 MB/s on the
  build machine, under the "over 500 MB/s" R63 mentions in passing. The requirement stays R63's
  bound on read time (no more than 15% over R36), which the end-to-end benchmark decides.
- **What `base` holds (R2, R6).** A child scene that belongs to a bundle scene's stack goes with
  that bundle, also when it is in Scenes In Build. Under Referenced Only, files no bundle reaches
  whose type is never stripped today (Lua, data) stay in `base`, as they ship today.
- **Duplicate (R38).** Duplicating a bundle copies every field but its scenes: a scene belongs
  to one bundle (R1).
- **One bytecode for every target (R55).** 32-bit Android built Lua with 32-bit integers, alone
  among the targets, and would have refused the editor's bytecode. Lua integers are now 64-bit on
  every Android ABI (`engine/libs/lua/PATCHES.md` 5, asserted at compile time), so R55's "a target
  whose number sizes differ gets its own compile" has no case left. Not run on a 32-bit device:
  no lane has one.
- **Where a prebuilt build's key block lives (R59).** In the clear part of the protected content pack:
  a block after the envelope (`BundlePack::clearBlock`, never in a signed pack), so it travels with
  the pack on every platform (beside the executable, in the APK's assets, in the app's Content, in
  the web's fetched pack) with no file of its own. The vault mixes in the player's runtime id and the
  pack's stamp and key id, and, on a bound Android build, the certificate digest.
- **A key of its own (R54) does not need Protect Content.** A bundle whose Key is Own is encrypted
  whether or not the project protects its content; its key is derived from the project's signing
  secret, the bundle's name and the stamp, so an export of the same stamp gives the same bytes.
- **Protected Compile builds (R50, R59).** Every Compile build of a player (desktop, the web,
  Android) compiles its generated key routine and packs its content: the desktop's beside the
  executable, Android's at the assets root its library reads, the web's preloaded into its data at
  `/content.jpak`. The Export window's older Desktop and Web exports, which are not player builds,
  refuse a project with Protect Content and name the player build that protects it. Verified: a
  protected Linux Compile build built and run end to end. The Android and web Compile routes are
  implemented, but no protected Android or web Compile package has been built in any test or lane,
  and AC23's emulator case (a repackaged APK stopping at start) has not run: the certificate
  reading is covered by unit tests on fixture APKs only.
- **What stays out of a protected build's folder (R50).** Its `build-report.json`, which names every
  shipped path, is written to the build cache instead; `content-manifest.json` is inside the pack.
  `icon.png` is packed as Pack Content packs it.
- **One more error code (R42).** Besides the statuses, `restart_required` and
  `not_in_bundle_directory`, a call answers `not_available` when the game has no bundles (it was
  built without a signing key, so its build has no `bundles/index.json`), when its player was built
  without the `bundles` module, when a remembered key cannot be kept (a build without Protect
  Content has no content key to seal it with), and for `Bundles.enable` in the editor's Play. The
  message names which.
- **What the bundles' settings can change (R18).** The bundles mount in `runGame`, after the
  player has read the build's own `game.json` to open its window. So the window (mode, size,
  title, icon), the app's identity and storage folder, logging and crash reporting always come
  from the build; the settings `runGame` applies (tags, layers, physics, audio, input, the scene
  and prefab lists, the start scene of the active `base`) come from the newest active bundle.
  Bundles mount only for a build's own content (`content://`), not for a project's CMake build that
  reads the editor's cooked folder.
- **An older content major is `needs_update` (R25).** A bundle whose content format major is older
  than the player's is refused with `needs_update` ("export the bundle again with the editor of
  this player's version"): the fix is a new export, not an app update. A newer major stays
  `needs_app_update`.
- **The catalog's signature (R65).** A `.jcatalog` is not a pack with a trailer: it is a 116-byte
  envelope (`JCAT`, version, flags, signer key id, Ed25519 signature, nonce, payload size) and the
  catalog's JSON, encrypted with Protect Content. The signature covers every byte of the file but
  the signature itself, flags and nonce included, and is checked before anything is decrypted or
  parsed (`engine/core/bundle/BundleCatalogFile.h`). An output folder whose catalog the project's
  keys do not verify gets a new one (`W-BUNDLE-CATALOG-REPLACED`).
- **A superseded embedded bundle's scene list (R15, R16).** The files only an embedded bundle that
  is not active holds are hidden, as a superseded file's are. The scenes and prefabs the build's
  `game.json` lists stay registered, though: a scene only the superseded embedded build had (deleted
  in the newer export) is still known by name, and loading it fails on its hidden file.
- **The stamp of a player build (R10).** `--stamp` goes with `--bundle` only; the stamp of the
  bundles a player build embeds follows `SOURCE_DATE_EPOCH`, else the build's time.
- **Compare rows (R66, R31).** Every row also gives `path`, the file to download to
  (`data://bundles/<name>-<stamp>.jbundle`, one file per build, so the build in use is never
  overwritten and stays as the fallback of R30), and `installedStatus`, the status of the device's
  build of that name. A build that is on the device and refused there gives the new status
  `installed_unusable` (with `code`, its status, and `reason`), and a build on the device waiting
  for its own key gives `up_to_date`: `compare` never offers a build the device already has.
- **Shader language in embedded manifests (R9, R25).** When a compiled game or a source export
  embeds shaders in the binary, the manifest leaves the language empty and the player skips the
  language check. Android Compile builds ship `.sdat` files in the game content, inside
  `content.jpak` when protected. Their embedded manifests name the shader language and hash the
  shipped files, as prebuilt builds do. Exported `.jbundle` files name their backend's language.
- **A bundle that stops being active (R19).** When a When Mounted mount makes a running bundle stop
  being active, its scenes are unregistered (a running one keeps running) but its prefabs stay
  registered. Applying a When Mounted update drops every pool entry nothing uses, not only the
  replaced paths' (the pools cannot tell one path's entry from another's).
- **Removing a mounted file (R31).** `Bundles.remove` deletes a mounted bundle's file at once where
  an open file can be deleted (its reads go on, the bundle stays in use until the game ends); on
  Windows a mounted file is deleted when the game ends. Bundle files are opened shared for deletion
  on Windows, so a file not mounted is deleted at once there too. A deletion left for later deletes
  only the build it was asked for.
- **Content bundles are a player module, `bundles` (R7, R34, R37).** The bundle runtime, the pack
  version 2 reader, the content key vault and Monocypher are the S34 module `bundles`
  (`JASPERENGINE_BUNDLES`): a project needs it with a bundle signing key or Protect Content. The
  `full`, `ui` and `core` players carry it, `lite2d` and `lite3d` do not, so a 2D game with bundles
  takes `core` (50,873,224 bytes on the Linux glcore release player) instead of `lite2d`
  (36,556,792). A player without the module answers every `Bundles` call with `not_available`
  (`engine/core/bundle/BundlesOff.cpp`).
- **R37 as measured.** On the Linux glcore release player (stripped; S34 deviation (m)): the
  verification and decryption code (the pack reader, signatures, cipher and key vault, 44,374
  bytes of symbols, and Monocypher, 33,740) is about 76 KiB, over R37's 60 KiB; the whole module
  costs 699,488 bytes (about 683 KiB) in a player that carries it. A player without the module
  still carries 56,064 bytes (about 55 KiB) over the base: the readers' merged-index and
  content-layer hooks and the `Bundles` stubs.
- **What a bundle's code names (R4, R5), from JasperArcade (AC15).** Besides R4's references and R5's
  literals and patterns, a bundle holds the Lua module or file a String property of its scenes' and
  prefabs' scripts names (the game's minigame shell takes its config module by name), and the module
  a dotted string literal names when one exists (module names kept as data and required later). The
  closure also lists the files under the assets and Lua roots that the asset database does not index
  (an OBJ's `.mtl`, a README): they follow R6 as any unreached file does, where they had been left
  out of `base` (a build with a signing key shipped fewer files than one without).
- **Shared Script Modules with bundles (R21).** Main's Shared Script Modules (an attached script and
  require() of its file share one module, when the project turns it on) came after this spec. With
  the Lua views installed it applies per copy: the attached scripts of a view and a require() of the
  same copy (one identity, path and content hash) share one module, run once, and two copies of a
  path are two modules; a file no bundle holds keeps the path's one module. A When Mounted reload
  moves a script's instances to the new copy's module (the one a view made already, else the new
  code's); a module copy reloaded in place stays the shared module of its new identity.
