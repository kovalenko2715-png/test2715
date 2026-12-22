# S103 — Android builds with native code from the editor, and drop-in native plugins

**Status.** Proposal for review, the companion of S102 (draft PR #628). Nothing here is implemented.
**Decisions.**
- **Round 1.** The user decided on 2026-11-29 (S102 open question 4): "we need it right from the editor, we need the users to
  stop relying on android studio". S102 R9's follow-up became this spec.
- **Round 2.** The same day, the user asked that Maven dependencies, Kotlin and manifest merging be covered too, with
  "Export as project" kept. Users must never install Android Studio or Gradle themselves. D1 records the design chosen: a
  fast path without Gradle, plus a pinned Gradle run headless by the editor.
- **Round 3.** The user approved a refinement: Gradle runs only when the project's Android dependency set changes. It then
  produces a cached, project-specific player template, and every other build repacks that template without Gradle
  (R7-R11, D5). Ready-made bridges for popular SDKs are out of scope.
- **Round 4.** The user approved drop-in native plugins, like Unity packages. A plugin is one folder with its own
  `plugin.yaml`: its Android and Apple dependencies, manifest and plist entries, and the per-project values it needs. It is
  merged with the project-wide settings at build time (R19-R26, D6). It covers every target that has native plugins, not
  only Android. The mechanism is in scope; wrappers themselves are not.

**Depends on.**
- S102: the Android engine library archive, the pinned NDK r28c, the fingerprint and the fallback rules.
- S30 R13: the APK/AAB repack without Gradle, its template, signing and validator.
- S34: modules and variants.
- `editor/util/NativeNeeds.cpp`: the Android compile reasons.
- The exported Android Studio project (`engine/workspaces/androidstudio/`).

**Reference.** Unity's Android build, from Unity's manual (§4), and Android's documented command-line tools. No Unity code
or file is taken.

## 1. Goal

Every Android game builds in the editor, with Build or Build And Run, into an APK or AAB. That includes games with C++
scripts, C++ native plugins, Java or Kotlin plugins, AARs, Maven dependencies and manifest merge rules. Nobody installs
Android Studio, Gradle, a JDK, the SDK or the NDK by hand: the editor installs pinned versions on demand. There are two
routes:
- **The common case** (C++ native code, no Java-side changes) takes the fast route. The editor compiles the game's native
  library with the pinned NDK, links it with S102's prebuilt engine library, and repacks the player template as S30 R13
  does, without Gradle.
- **A project with Android SDKs** (Maven dependencies, Gradle plugins such as google-services, AARs, Java or Kotlin plugins,
  manifest rules) runs a pinned Gradle headless, once, whenever its Android dependency set changes. That run produces a
  project-specific player template: our player plus the SDKs, compiled and dexed, with the manifest and resources merged.
  Every other build of that project (scenes, assets, Lua, C++) repacks that template as the fast route does. A Firebase +
  AdMob + RevenueCat game therefore iterates at fast-route speed, and only an SDK change pays for Gradle.

**Export as project** keeps producing the Android Studio project for those who want it.

**Drop-in native plugins.** An SDK wrapper, such as an AdMob wrapper written by a user or a third party, is shared as one
folder, `plugins/native/<Name>/`. Its sources, its SDK dependencies on Android and Apple, its manifest and Info.plist
entries, and the values each project fills in (an app ID) all live inside it. Dropping the folder in adds all of it to
every build; deleting it takes all of it away. Today's flat `plugins/native/` layout and project-wide settings keep working
unchanged.

## 2. Scope

**In scope**
- **The fast route:** the native library per ABI (C++ scripts, C++ native plugins, `ProjectBuild.cmake`), on S102's archive or
  a local engine tree, then S30 R13's repack. Signing, Build And Run, CLI and MCP.
- **The template route:** Java and Kotlin plugin sources, local `.aar`/`.jar` libraries, Maven dependencies and repositories,
  Gradle plugins and their config files, Gradle properties, and manifest merge rules (`tools:`). An editor-managed Gradle
  and JDK build a project template once per dependency-set fingerprint. Each build then repacks the template with the
  native libraries from the fast route's step and the game's content.
- **Managed tools:** the editor installs the Android SDK command-line tools, build-tools, platform, NDK, CMake, a JDK and
  Gradle, each pinned and verified.
- **Export as project:** today's Android Studio project, unchanged.
- **Drop-in native plugins** (all targets with native plugins: Android, iOS, macOS, web, C++): the folder layout, the
  `plugin.yaml` format, per-project values, the build-time merge with its conflict rules, Project Settings, MCP and the
  native-bridge guide.

**Out of scope**
- A Gradle or Maven resolver written by us (D1).
- Ready-made bridges for popular SDKs (Firebase, AdMob, RevenueCat and the like): Lua or C++ bindings that we would write
  and maintain per SDK. The general plugin mechanism (Java/Kotlin plugins, the native bridge, C++ native plugins) stays,
  and is what a project uses to call an SDK. Drop-in plugins (R19-R26) make such wrappers shareable; we ship none.
- A plugin registry, store or download command. A plugin arrives as a folder, by copy, git submodule or any other means.
- R8/ProGuard on the fast route. The template's dex is already shrunk; a template build runs R8 as the template
  configures it.
- A Debug build type for the native library. S102 R5(c) applies: it uses the shared tree, still in the editor.

## 3. Current state (read on `main` ca21606a68)

- `Exporter::runPlayerBuild` refuses a Compile build for any target that is not the host desktop or the web. The message
  sends Android users to "File > Build Settings > Export source, then Android Studio" (`editor/ExporterPrebuilt.cpp:310-322`).
- **The exported project** (`engine/workspaces/androidstudio/`):
  - Gradle 9.6.0 through the wrapper (`gradle/wrapper/gradle-wrapper.properties`, with no `distributionSha256Sum`), and AGP
    9.4.1 (`build.gradle`);
  - `ndkVersion` 28.2.13676358 and `-DANDROID_STL=c++_shared` (`app/build.gradle`);
  - GameActivity and Swappy from their AARs' prefab packages (`androidx.games:games-activity:3.0.5`,
    `games-frame-pacing:2.0.0`, used at `engine/CMakeLists.txt:506-516`).
- The Android build image uses Temurin JDK 21 (`docker/android.Dockerfile`).
- S30 R13 already repacks the player template without Gradle: dex, `res-flat.zip`, stable ids, the manifest written from
  `AndroidProjectSettings`, `aapt2 link`, zipalign, apksigner, and bundletool for an AAB. S30 R28 budgets a prebuilt build
  at ≤ 20 s.
- S30 R13 asks the user to have a JDK 17+ and Android SDK build-tools 35+ and a platform installed. Nothing installs them
  for the user.
- **Native plugins today** (`editor/util/NativePlugins.h`, `docs/mcp/guide/native-bridge.md` §8-10):
  - `plugins/native/` holds flat platform folders: `android/` (`.java`/`.kt` in any layout, `libs/*.aar *.jar`, `res/**`,
    `AndroidManifest.xml`, `proguard-rules.pro`), `apple/`, `ios/`, `macos/`, `web/`, `cpp/`.
  - The SDK dependencies and their entries are project-wide Project Settings only: `android.gradle_dependencies`,
    `gradle_repositories`, `gradle_properties`, `extra_permissions`, `manifest_xml`, `manifest_application_xml`;
    `ios.cocoapods`, `ios.swift_packages`, `ios/macos.frameworks`, `ios/macos.plist_entries`, `ios.plist_xml`,
    `ios.entitlements_xml`; `apple.privacy_*`; `web.script_urls`.
  - So a wrapper cannot be shared as one folder: the AdMob example of guide §10 asks the user to copy its dependencies,
    its app ID meta-data and its plist entries into Project Settings by hand.
  - The Android export writes one `nativeplugins` Gradle module (`editor/util/NativeExportAndroid.*`).
  - `native_plugins {action: list|create|privacy_manifest}` lists the plugins and settings
    (`editor/mcp/tools/ProjectTools.cpp`).
- `NativeNeeds.cpp` (lines 89-121) lists the Android reasons: C++ native plugins, Java/Kotlin plugins, plugin libraries,
  resources and R8 rules, Gradle dependencies, repositories and properties, and `tools:` manifest rules.

## 4. Reference (Unity, from its manual)

- "Unity uses Gradle for all Android builds. You can either build the output package .apk, or .aab file in Unity or export a
  Gradle project from Unity and build it with an external tool such as Android Studio"
  ([Gradle for Android](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/android/introducing/gradle-overview)).
  Each Unity version pins its Gradle and AGP; for example 6000.0.85f1+ uses Gradle 9.3.1 with AGP 9.1.1
  ([version compatibility](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/android/introducing/gradle-overview/version-compatibility)).
- The SDK, NDK and JDK are Hub modules: "The three modules to install are: Android Build Support, Android SDK & NDK Tools,
  OpenJDK", installed under the editor's `PlaybackEngines/AndroidPlayer/`
  ([Install dependencies](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/android/getting-started/sdksetup/install-dependencies)).
- External Tools lists "JDK, SDK, NDK, and Gradle", each with an "Installed with Unity (recommended)" choice, and "Unity
  only supports versions of the OpenJDK, SDK, or NDK provided through the Unity Hub"
  ([Customize dependencies](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/android/getting-started/sdksetup/customize-dependencies)).
- "Export Project" writes a Gradle project to "import that into Android Studio"
  ([Export an Android project](https://docs.unity.com/en-us/engine/6000.0/manual/platform-specific/android/building-and-delivering/export-process)).
- Dependencies are declared in XML files and resolved by Gradle. Unity's External Dependency Manager (2026-09-29) "is built on
  a fork of EDM4U" and makes libraries "resolved by the relevant system (Gradle, CocoaPods, or Swift Package Manager)"
  ([Unity's announcement](https://unity.com/blog/external-dependency-manager)).

**Verified:** Unity runs Gradle for every Android build; it installs and pins the JDK, SDK, NDK and Gradle; it offers Export
Project; it resolves dependencies through Gradle. **What we take:** the editor-managed, pinned toolset and the Export option.
**What differs:** we keep S30's Gradle-free repack for the common case, because it is already built and much faster (D1).

## 5. Requirements

### Functional — tools

- **R1. Managed Android tools.** The editor installs each tool the first time a build needs it, under
  `<user-data>/jasperengine/toolchains/android/`. Each is a pinned version verified by its sha256, shown with its size, and
  installed after the user agrees in a dialog. Pins live in one description file, `tools/toolchains/android.json` (new),
  which CI and the Android image read too:
  - **SDK command-line tools,** Google's `commandlinetools-<os>` zip at its pinned revision. The user accepts the SDK licences
    in the editor's dialog, which runs `sdkmanager --licenses` with the user's answers and never answers for the user.
  - **Through `sdkmanager`:** `build-tools;35.0.0`, `platforms;android-<targetSdk>`, `ndk;28.2.13676358`, `cmake;3.22.1`.
  - **JDK:** Temurin 21, matching `docker/android.Dockerfile`, from Adoptium's release with its published sha256.
  - **Gradle:** 9.6.0, the wrapper's version. The wrapper gains `distributionSha256Sum`, and the editor runs it with
    `GRADLE_USER_HOME` in its cache. This one is needed only to build a template (R8).

  A user's own SDK, JDK or Gradle is used only when chosen in Preferences > External Tools, as Unity's "Installed with
  Unity" choice. The build then says that it is unpinned.
- **R2. Route.** `chooseBuildMethod` (S30 R5) classifies the NativeNeeds reasons:
  - **Fast route:** C++ scripts, C++ native plugins, `ProjectBuild.cmake`, forced Compile.
  - **Template route:** Java/Kotlin plugins, plugin libraries, plugin resources and R8 rules, Gradle dependencies,
    repositories, plugins and properties, Gradle plugin config files, `tools:` manifest rules.

  A project with any template-route reason takes the template route. No Android reason sends a user to Android Studio any more.
  Build Settings shows the route and its reasons.

### Functional — the native library (both routes)

- **R3. Native build per ABI.** For each ABI in Project Settings, the editor configures `engine/CMakeLists.txt` with the NDK's
  `android.toolchain.cmake`, `ANDROID_ABI`, `ANDROID_PLATFORM=android-<minSdk>` and `ANDROID_STL=c++_shared`
  ([NDK CMake guide](https://developer.android.com/ndk/guides/cmake), "Command Line"). These are the arguments the Gradle
  template passes. Then:
  - with S102's archive for that ABI, it configures in S102 R7's prebuilt mode and compiles only the game's units;
  - otherwise, it uses a shared compile tree per ABI under `<cache>/jasperengine/compile-builds/`, whose S33 key gains the
    ABI, the NDK revision and `minSdk`.

  Each ABI yields `libjasperengine-android.so` with S30's release link: export map, ThinLTO, `--icf=safe`, 16 KB pages on
  the 64-bit ABIs.
- **R4. Prefab dependencies.** GameActivity's and Swappy's native static libraries and headers come from S102's Android
  archive. The archive build takes them from the AAR versions the template pins, and records their versions and sha256 in
  `enginelib-info.json`. Their notices are staged as today (S30 R27).
- **R5. Symbols.** Each library is stripped into the package, with the NDK's `llvm-strip` and the flags of AGP's own strip
  task, so a repacked library equals the one a Gradle build packages (S103 AC7). Its unstripped copy goes into the build's symbols (S30 R23),
  and a release AAB carries the native debug metadata Play accepts.

### Functional — the fast route

- **R6. Package.** The editor runs S30 R13's steps on the player template of the build's variant. The one difference: each
  `lib/<abi>/libjasperengine-android.so` is the one R3 built, beside the NDK's `libc++_shared.so`. Everything else is
  unchanged: package formats, signing, alignment, the payload validator and the atomic output (S30 R7).

### Functional — the template route

- **R7. The dependency-set fingerprint.** It is the sha256 of a canonical JSON document, `android-deps.json`, which the editor
  writes and shows ("Android SDKs" in Build Settings). Each input carries its value or the sha256 of its file:
  - Maven coordinates and versions (`android.gradle_dependencies`) and repositories (`android.gradle_repositories`);
  - Gradle plugins, a new optional key `android.gradle_plugins` (for example `com.google.gms.google-services:4.4.x`), and
    Gradle properties (`android.gradle_properties`);
  - Gradle plugin config files in the Android plugin folder (`google-services.json`, `agconnect-services.json`, and any file
    a listed plugin declares);
  - AARs, JARs, Java and Kotlin sources, plugin resources, `proguard-rules.pro` and `AndroidManifest.xml` in the Android
    plugin folder;
  - the extra manifest entries and merge rules (`android.manifest_xml`, `android.manifest_application_xml`);
  - the drop-in plugins' merged Android result (R23): every plugin folder's Android files, its `plugin.yaml`, and the
    per-project values it uses;
  - the per-build settings that act inside Gradle (R10): the application id, `minSdk`, `targetSdk`, permissions and
    features, and the build type (release or Development);
  - the pinned toolchain versions (R1: JDK, Gradle, AGP, build-tools, platform);
  - the engine player version: the editor version, whose player template supplies our own Java classes and resources.

  Nothing else is an input. Scenes, assets, Lua, C++ sources, the native libraries, icons, the label, the version code and
  name, orientation and the ABI selection change no template.
- **R8. Building a template.** When no cached template matches the fingerprint, the editor writes a Gradle project into a
  temporary folder. It is the Export-as-project template, with the project's SDK inputs written in as `NativeExportAndroid`
  writes them today, and with four differences:
  - the `app` module takes stub native libraries as `jniLibs` instead of `externalNativeBuild`. Per ABI, these are a minimal
    `libjasperengine-android.so` (a valid shared library shipped in S102's Android archive, so AGP's strip and packaging
    tasks accept it) and the NDK's `libc++_shared.so`. Gradle then resolves native library name clashes with the
    SDKs' own libraries (`packaging.jniLibs`), and records which entries are ours to replace;
  - the game content is empty, and the install-time asset pack holds one placeholder file;
  - the per-build manifest attributes carry sentinel values (R10);
  - a task, `jasperTemplate`, runs after the variant's resource merge, manifest merge, dex and bundle tasks. It copies their
    outputs into the template, and runs `aapt2` with `--emit-ids` so the template records every resource id. The task is
    written against the pinned AGP 9.4.1. An AGP bump is a toolchain change: it changes the fingerprint, and must pass AC7
    again.

  Gradle runs headless with R1's JDK and Gradle, `--no-daemon`, `GRADLE_USER_HOME` in the editor's cache, the build's own
  cancel, and its output in the Console. Its errors go into the build result with file and line where Gradle gives them. The
  first template build downloads the declared dependencies; later ones use Gradle's cache, and a template build offline
  with everything cached succeeds. A dependency that cannot be fetched fails with its coordinates and the repository
  tried.
- **R9. What a template holds** (`template.json` lists every file with its sha256):
  - **`manifest/AndroidManifest.xml`:** the merged manifest, with the R10 sentinels where the per-build values go.
  - **`res/`:** the merged resources compiled by `aapt2 compile` (`.flat`), `stable-ids.txt` from `--emit-ids`, and `R.txt`.
  - **`dex/classes.dex`, `classes2.dex`, …:** the app's dex files as Gradle wrote them: R8's output for release, D8's for
    Development, which include every R class and the SDKs. Plus R8's `mapping.txt`.
  - **`javares/`:** the Java resources Gradle merged from the SDK jars (`META-INF/*.version`, service files, properties).
  - **`lib/<abi>/`:** every native library the SDKs ship, after Gradle's clash resolution, and the list of our injection slots
    (`libjasperengine-android.so`, `libc++_shared.so`).
  - **`assets/`:** the assets the SDKs ship (models, configuration).
  - **`bundle/`:** `BundleConfig.pb`, and the metadata AGP adds to an AAB's `BUNDLE-METADATA/` (the dependency report Play's
    SDK index reads, the R8 mapping). Plus the asset pack module's manifest.
  - **`template.json`:** the fingerprint, `android-deps.json`, the toolchain and player versions, the build type, the
    sentinels and slots, and the sha256 values.
- **R10. Per-build values.**
  - **Applied without Gradle, by the repack:**
    - the version code and name, with `aapt2 link --version-code/--version-name`;
    - the label, the orientation and the keep-screen-on and fullscreen attributes, written into the merged manifest where
      the sentinels are;
    - the launcher and adaptive icons, compiled per build and linked beside the template's `.flat` files. Icons are
      referenced only by the manifest, never by dex, so their new ids are harmless;
    - the ABI selection, the package format and the signing;
    - the game content and the native libraries.
  - **Forcing a template rebuild, so part of R7's fingerprint:**
    - **the application id:** a merge resolves `${applicationId}` in the SDKs' manifests (provider authorities, for
      example), and google-services picks its client by package name and generates resources from it;
    - **`minSdk` and `targetSdk`:** the merger checks them against every SDK, they change merged attributes, and `minSdk`
      changes D8/R8's desugaring;
    - **permissions and features:** an SDK's `tools:node="remove"` rules act on them;
    - **the build type:** R8 against D8, `debuggable`.
  - **Sentinels.** The template build sets each repack-applied manifest value to a sentinel (`@@JE_LABEL@@`, …). After the
    merge, `jasperTemplate` checks that every sentinel is still where the editor writes it. A sentinel that a merge rule
    replaced or removed (an SDK manifest that sets the game activity's `android:screenOrientation`, for example) moves
    that setting into this project's fingerprint. Build Settings names the rule. So no SDK rule is ever silently
    overridden. (A library's `tools:replace` on the app's own `<application>` attributes, such as `android:label`, is not
    such a case: Gradle's merger rejects it, because a library's rules only act on lower-priority manifests.)
- **R11. The repack from a template.** Every build of a template-route project runs these steps, without Gradle:
  1. R3's native libraries go into the template's injection slots, per selected ABI.
  2. `aapt2 link` runs with the template's `.flat` files, the per-build icons, `--stable-ids stable-ids.txt`, the manifest
     with the R10 values written in, `--version-code` and `--version-name`, and `-A` the staged game assets on top of the
     SDK assets. With `--proto-format` it makes an AAB's base module. Stable ids give every template resource the id that
     Gradle's link gave it, so the R constants compiled into the template's dex stay right; AC7 checks this.
  3. The template's dex files are added unchanged and in order. Multidex is native from API 21, the floor of NDK r28, so no
     main-dex list applies. The repack never adds, removes or renumbers a dex file.
  4. The Java resources and the native libraries of the selected ABIs are added, packed as S30 R13 packs them.
  5. **APK:** zipalign `-P 16 -f 4`, then apksigner (v1+v2+v3 below `minSdk` 24), as S30 R13.
  6. **AAB:** the base module zip (`manifest/`, `res/`, `resources.pb`, `dex/`, `lib/`, `root/`, `assets/`) and the asset
     pack modules go to `bundletool build-bundle` with the template's `BundleConfig.pb` and `--metadata-file` for each
     `BUNDLE-METADATA/` entry, then `jarsigner`.
  7. The payload validator, the atomic swap (S30 R7) and Build And Run, as on the fast route.
- **R12. The cache.**
  - **Where:** templates live in `<project>/.jasperengine/android-templates/<fingerprint>/`, next to the project's other
    export caches, so a project's templates never serve another project. The 3 newest are kept; each is estimated at
    20-80 MB.
  - **Invalidation:** a fingerprint change selects or builds another template. Before each use, `template.json`'s sha256
    values are checked, and a mismatch rebuilds the template. An editor update changes the player version input, so it
    rebuilds once.
  - **By hand:** **Rebuild Android Template** in Build Settings, and `build --rebuild-android-template`.
  - **Writes:** a template is written to a temporary folder and renamed into place complete (S03 `renameWithRetry`). A
    failed or cancelled template build leaves the previous template in place, and the build fails with Gradle's error.

### Functional — drop-in native plugins (every target)

- **R19. Layout.** A folder directly under `plugins/native/` that holds a `plugin.yaml` is a **plugin folder**:

  ```
  plugins/native/
    android/ apple/ ios/ macos/ web/ cpp/     today's flat layout, unchanged (the "project" plugin)
    AdMob/
      plugin.yaml                             required: makes the folder a plugin
      android/ apple/ ios/ macos/ web/ cpp/   the same platform folders, the same rules as the flat ones
      mocks/*.lua                             optional Lua mocks, used in the editor as lua/native_mocks/ ones are
  ```

  - The six platform names stay reserved at the top, so no existing project changes meaning.
  - A folder without `plugin.yaml` is ignored, with one warning naming it. Today it is ignored silently.
  - Plugin names match `[A-Za-z][A-Za-z0-9_-]*`, and folder names compare case-insensitively, as on Windows and macOS.
  - The editor's scan (`NativePlugins::scan`) returns the flat root and each plugin folder. Every file it lists keeps its
    path below `plugins/native/`, so messages name the plugin (`AdMob/android/AdsPlugin.kt`).
- **R20. `plugin.yaml`** (schema v1; the reader refuses a newer major and names the editor version needed, S30 R34):

  ```yaml
  schemaVersion: 1
  name: AdMob                      # must equal the folder name
  version: 1.2.0                   # the plugin's own version, shown and reported
  description: Google Mobile Ads interstitials and rewarded ads
  values:                          # per-project values the project fills in (R21)
    - {name: ADMOB_ANDROID_APP_ID, required: true, platforms: [android], description: "AdMob app ID (Android)"}
    - {name: ADMOB_IOS_APP_ID, required: true, platforms: [ios], description: "AdMob app ID (iOS)"}
  android:
    gradle_dependencies: ["com.google.android.gms:play-services-ads:24.x.y"]
    gradle_repositories: []
    gradle_plugins: []             # S103 R7's android.gradle_plugins, per plugin
    gradle_properties: []
    permissions: ["com.google.android.gms.permission.AD_ID"]
    manifest_xml: ""
    manifest_application_xml: |
      <meta-data android:name="com.google.android.gms.ads.APPLICATION_ID" android:value="${ADMOB_ANDROID_APP_ID}"/>
  ios:
    cocoapods: [{name: Google-Mobile-Ads-SDK, version: "12.x"}]
    swift_packages: []
    frameworks: []
    plist_entries: {GADApplicationIdentifier: "${ADMOB_IOS_APP_ID}", NSUserTrackingUsageDescription: "..."}
    plist_xml: ""                  # SKAdNetworkItems and other dictionaries
    entitlements_xml: ""
  macos: {frameworks: [], plist_entries: {}}
  apple:
    privacy: {tracking: true, tracking_domains: [], collected_data: [], required_reason_apis: []}
  web:
    script_urls: []
  ```

  - Every key is optional, and each has the meaning of the project-wide setting of the same name (guide §9).
  - An unknown key is a warning that names the file and line, so a newer plugin still loads in an older editor.
  - XML fragments are checked as the project-wide ones are (`NativePlugins::xmlFragmentError`), and a bad one fails the
    build naming the plugin.
- **R21. Per-project values.**
  - A plugin declares values: a name, `required`, an optional `default`, the platforms it applies to, and a description.
    Its entries use them as `${NAME}`.
  - The project fills them in Project Settings > Native Plugins > *<plugin>*. They are stored in `project.yaml` under
    `native_plugins.<Name>.<VALUE>` (new optional keys, no version bump), and set from MCP with `set_project_settings`.
  - At build time, every `${NAME}` in that plugin's entries is substituted. `${applicationId}` and other names the plugin
    does not declare are left for Gradle and the manifest merger.
  - A required value with no setting and no default fails the build for the platforms it applies to: "Plugin AdMob needs
    ADMOB_ANDROID_APP_ID: set it in Project Settings > Native Plugins > AdMob". The CLI and MCP give the same text, with
    the `set_project_settings` call in `next`.
  - Values are project data, committed with the project. They are not for secrets, and the guide says so.
  - The values of a plugin that is no longer present stay in `project.yaml`. Project Settings shows them greyed, with
    Remove, and no build applies them.
- **R22. Merge.** Each build computes the effective native settings: the project-wide settings (the "project" plugin) united
  with every plugin folder's entries, in plugin-name order. The result has the shape of today's settings, so every consumer
  reads it unchanged: `NativeExportAndroid`, the Xcode export, `NativeNeeds`, the prebuilt carry of S30, and S103 R7's
  fingerprint. Each item records the plugins it came from. The rules:
  - **Lists of names** (permissions, frameworks, repositories, script URLs, privacy domains and APIs): union, with
    duplicates removed.
  - **Maven coordinates** (`group:name:version`), **pods** (by name) and **Swift packages** (by URL):
    - the same coordinate and version from several plugins is one entry;
    - **different versions from two plugins are an error that names both plugins and both versions:** "AdMob wants
      com.google.android.gms:play-services-ads:24.1.0, Mediation wants 23.6.0";
    - a project-wide entry for the same coordinate wins over every plugin, and resolves the conflict. The build notes the
      override.
  - **A non-coordinate dependency line** (a `platform(...)` BOM, free text) is kept verbatim, and duplicates are removed by
    exact text.
  - **Keyed entries** (`gradle_properties`, `plist_entries`): equal values merge. Different values from two plugins are an
    error naming both. A project-wide value wins over every plugin, with a note.
  - **XML fragments** (`manifest_xml`, `manifest_application_xml`, `plist_xml`, `entitlements_xml`): concatenated in
    plugin-name order, after the project-wide fragment. Two fragments declaring the same `<meta-data android:name>`,
    permission or plist key with different values are an error naming both plugins. The manifest merger and Xcode still
    check everything else, as today.
  - **Gradle plugin config files** (`google-services.json` and the like): one per file name. The same file name in two
    plugins, or in a plugin and the flat folder, is an error naming both.
  - **Sources, resources and libraries:**
    - On Android, each plugin folder becomes its own Gradle library module, `np-<name>`, with its own manifest, `res/`,
      `libs/` and consumer keep rules. The flat folder stays the `nativeplugins` module. The manifest merger and Gradle
      then attribute every conflict to a plugin.
    - On Apple, each plugin's sources and SDKs join the targets as the flat ones do.
    - On the web, each plugin's scripts load after the flat ones, in plugin-name order.
    - In C++, each `cpp/` is a source root.
    - The bridge's registry spans every plugin. Two classes or plugins of the same name across plugins are an error naming
      both files, as `collectClasses` already does for one folder.
  - **Removal is by construction.** Nothing a plugin contributes is ever written into the project's own settings. Deleting
    its folder removes its contributions from the next build, and changes S103 R7's fingerprint when it had Android
    entries.
- **R23. The template fingerprint** (S103 R7) includes the merged Android result: the effective settings after R22, and every
  plugin folder's Android files, `plugin.yaml` and substituted values. Adding, changing or removing a plugin with Android
  entries therefore rebuilds the Android template once. A plugin with only Apple or web entries leaves it alone.
- **R24. Editor UI.** Project Settings > Native Plugins:
  - lists the "project" plugin and each plugin folder, with its version, description and platforms;
  - per plugin, shows what it contributes: dependencies, permissions, manifest and plist entries, privacy entries;
  - edits its per-project values, as undoable settings commands, with required ones marked and missing ones in red;
  - shows the merged result with each item's source plugins;
  - shows conflicts, each naming both plugins and the fix (a project-wide pin, or removing a plugin);
  - **New Plugin Folder…** creates `plugins/native/<Name>/` with a commented `plugin.yaml` and empty platform folders.
- **R25. MCP and CLI.**
  - `native_plugins {action: "list"}` adds, in its result:
    - `plugins[]` with `{name, layout: "folder" | "flat", version, platforms, values[{name, required, set}], contributes}`;
    - `merged`: the effective settings, each item with `from: [plugin names]`;
    - `conflicts[]` and `missing_values[]`.
  - `create` gains a `folder: true` argument for R19's layout. That is a schema change, so it needs an eval case in
    `tools/mcp/eval/cases.py` and a `tools/mcp/budget.json` check (`docs/mcp/conventions.md`).
  - `build_project` and `get_build_info` report conflicts and missing values as errors with the fix in their text.
  - CLI `build` prints the same lines.
- **R26. Docs.** `docs/mcp/guide/native-bridge.md` gains:
  - the folder layout in §8;
  - the `plugin.yaml` reference and the merge rules in §9;
  - §10's AdMob example rewritten as one drop-in folder with `plugin.yaml` and its two app-ID values.

  The guide is embedded in the editor, so this needs a rebuild to show (AGENTS.md).

### Functional — Export as project

- **R13. Export as project** (Build Settings, CLI `export`, MCP `build_project mode: source`) keeps writing today's Android
  Studio project, with `externalNativeBuild` compiling the engine. When S102's rules hold, it links the archive instead.

### Editor UX

- **R14.** Build Settings for Android shows a Build Method row: "Prebuilt player", "Compile in the editor" or "Compile in the
  editor with Android SDKs: <reason>". It sits next to S102's Engine Library row and an **Export as project** button. An
  **Android SDKs** foldout lists R7's inputs, the cached template's state ("Up to date", or "Rebuilds on next build:
  <changed input>") and Rebuild Android Template. The tool checklist lists each R1 tool with Installed, or Install (size).

### Agent UX

- **R15.** `build --platform android` prints `method: compile`, `android_route: repack|template`, `android_template: cached|built <fingerprint>`, `engine_library: ...` and the
  ABIs built. MCP `build_project` returns the same keys in `structuredContent`. When a tool is missing, its `next` names the
  CLI command that installs it, `jasperengine-editor toolchains install android` (new, shared with S102's toolchains). Any
  new MCP tool or parameter follows `docs/mcp/conventions.md`, an eval case and `tools/mcp/budget.json`.

### Performance

- **R16. Fast route.** With S102's archive installed, an arm64-v8a release build of `tools/fixtures/prefab-runtime` takes at
  most 3 min on 8 cores, the first ThinLTO link included (estimated; measured in AC6). A rebuild after a script edit takes at
  most 60 s.
- **R17. Template route.** A build whose template is cached takes at most 10 s more than the fast route on the same
  project. A template build is reported separately, with its dependency download (AC6).

### Data & compatibility

- **R18.** New keys: `android.gradle_plugins` and `native_plugins.<Name>.<VALUE>` in `project.yaml` (optional, default
  empty; no version bump). `plugin.yaml` is a new file kind (schema v1, R20). A project with only the flat layout and
  project-wide settings loads and builds exactly as before (AC12). `tools/toolchains/android.json` (new) and the wrapper's
  `distributionSha256Sum` are repository files. Old projects build as before, now in the editor.

## 6. Design constraints & decisions

- **D1. A Gradle-free fast route plus a managed Gradle** (option (a) of the round 2 question).
  - **Why keep the repack.** It exists (S30 R13), CI tests it (S30 AC7), and it needs no JVM build. S30 budgets a prebuilt
    Android build at ≤ 20 s, against minutes for a Gradle build that configures the project, starts a JVM and resolves
    plugins. Most C++ games change nothing on the Java side, so they keep that speed.
  - **Why Gradle for the rest.** Maven resolution, Kotlin compilation and the manifest merger are Gradle's and AGP's
    specialities. Reimplementing them is how a build drifts from what Android Studio would produce. Unity, which always
    runs Gradle, shows that a pinned, editor-managed Gradle works for users who never open Android Studio.
  - **Why not always Gradle** (option (b)). It would be one route, but every C++ build would pay Gradle's start-up and the
    JVM. Option (a)'s cost is two routes. That cost is bounded: both share R3's native step and the packaging checks, and
    AC3 compares their outputs.
  - **Round 3 narrows Gradle further** (D5): even a project with SDKs repacks on every build, and only an SDK change runs
    Gradle.
- **D2. The same CMake call as the template.** The ABI list, the STL and `minSdk` come from one source that `build.gradle` and
  the editor both read (R3, §8). The exported project, the fast route and the template route compile the same native code.
- **D3. Prefab without the prefab tool.** We consume two fixed AAR versions. Extracting their static libraries into S102's
  archive at CI time is simpler than running Google's prefab CLI on the user's machine.
- **D4. Everything pinned, nothing silently picked up.** This is S102 R5's rule for toolchain reasons: a missing or
  wrong-version tool is offered for install, and the build never quietly takes another tool from PATH. A user's own tool
  is used only when chosen in Preferences (R1).
- **D5. A cached template, not a Gradle build per build** (the user's round 3 refinement).
  - The SDK side of an Android app changes rarely; scenes, Lua and C++ change all day.
  - Splitting the build at the dependency set gives SDK projects the fast route's speed, and keeps Gradle as the one
    implementation of Maven, Kotlin and manifest merging (D1).
  - The split is safe because:
    - the per-build values are only those the repack can apply exactly (R10);
    - the sentinels catch any SDK rule that would interfere;
    - stable ids keep the dex's R constants right;
    - AC7 holds the repack to a full Gradle build, byte for byte where bytes can match.
  - The template is harvested from AGP's task outputs, an internal layout. Pinning AGP (R1) and testing every pin with AC7
    is the price.
- **D6. Drop-in plugins are merged at build time, never copied into the project's settings** (round 4).
  - Merging per build is what makes removal complete: there is nothing to undo when a folder goes.
  - The merged result keeps the shape of today's settings, so the exports, the prebuilt carry, NativeNeeds and the template
    fingerprint need no second code path.
  - **The version-conflict rule: an error naming both plugins, resolved by a project-wide pin.** "Highest version with a
    warning" was considered and rejected:
    - SDK wrappers are often written against one SDK version (AdMob mediation adapters pin exact SDK versions). Silently
      raising a dependency under another plugin breaks it at run time, on a device, where nobody connects the failure to
      the build.
    - Gradle already picks the highest version for transitive dependencies, so our layer would add nothing there but
      noise. CocoaPods refuses incompatible requirements anyway, and the error rule matches it.
    - A project-wide pin is one line, visible in Project Settings, and it is the user's explicit decision.
  - A per-plugin Gradle module (R22) keeps the manifest merger's and Gradle's own messages pointing at the plugin.

## 7. Acceptance criteria

- **AC1. Fast route, no Gradle.** A CI job (`tools/ci/android_ac7.sh`'s approach) runs with a Gradle stand-in that fails if
  run, and with the tools the editor installed from `android.json` into an empty home. It builds
  `tools/fixtures/prefab-runtime` with `--platform android` in each package format, and the Gradle stand-in never runs.
  Then:
  - `apksigner verify`, `zipalign -c -P 16 4` and `bundletool validate` pass;
  - `unzip -l` shows the selected ABIs;
  - the game's library is 16 KB aligned on the 64-bit ABIs.
- **AC2. Prebuilt and local.** The AC1 build runs once with S102's Android archive (Ninja's log shows only the game's units)
  and once with `--engine-library local`. Both pass AC1.
- **AC3. Behaviour and parity.** For each AC2 build, and for a template-route build of the same fixture, the x86_64 APK passes
  the emulator check with `--relaunch` (`tools/android-emulator-test.sh --forbid E/JasperEngine`). Its frames match the
  Export-as-project build of the same commit (built by CI with `gradlew`), at S30 AC5's bar.
- **AC4. Template route, nothing preinstalled.** The job runs in a container with no system JDK, Gradle, Android Studio or SDK
  (`! command -v java gradle sdkmanager`). It builds a fixture that has:
  - a Kotlin plugin class and a Java plugin class;
  - a local `.aar` with a resource and a `jni/arm64-v8a` library;
  - one Maven dependency;
  - a manifest with a `tools:replace` rule.

  It also has a `google-services.json` with the google-services plugin. The editor installs R1's tools, Gradle builds the
  template once, and the repack makes an AAB and an APK. Then:
  - on the emulator, the Kotlin and Java plugins are called through the native bridge and log their results;
  - a second build after a Lua and a C++ edit runs no Gradle (a stand-in on PATH would fail) and reuses the template;
  - changing the version code, the label or the icon runs no Gradle;
  - changing the application id, `minSdk` or a Maven version rebuilds the template;
  - with the network off, a rebuild of the same fingerprint succeeds from Gradle's cache;
  - an unresolvable dependency fails with its coordinates.
- **AC5. Routes and refusals.** `BuildMethod.*` editor tests and `test_build_method.py`:
  - every NativeNeeds Android reason maps to its route (R2);
  - no reason produces the Android Studio message;
  - a missing tool produces its install action;
  - a tool of another version is not used unless chosen in Preferences;
  - a tampered tool archive is refused, with no partial install.
- **AC6. Payoff.** `tools/perf/build-bench.sh` scenario `android-compile` on server F records:
  - R16's times;
  - R17's cached-template build time;
  - the template build, with its download;

  all against the Export-as-project `gradlew` build of the same fixture.
- **AC7. Template parity.** For AC4's fixture, in release and Development, the same native libraries and content are built
  two ways:
  - template plus repack (R11);
  - a full Gradle build of the same project: requirement R8's Gradle project with the real libraries as `jniLibs`, the real content,
    and the per-build values set in Gradle, signed with the same key.

  Then, for the APK:
  - the entry lists are equal, signature files aside;
  - `classes*.dex`, `lib/**`, `assets/**` and the Java resources are byte-identical;
  - `aapt2 dump resources` and `aapt2 dump xmltree AndroidManifest.xml` print the same text, so every resource id, value
    and manifest attribute is equal;
  - `apksigner verify` passes on both.

  For the AAB:
  - `bundletool dump manifest`, `dump resources` and `dump config` print the same text;
  - the module entry lists, the dex, `lib/`, `assets/`, `root/` and every `BUNDLE-METADATA/` file are byte-identical;
  - `bundletool build-apks --mode=universal` of each gives APKs that pass the APK comparison above.

  A sentinel test adds an SDK manifest that declares the game activity with `android:screenOrientation="portrait"`, with
  the fixture's own orientation set to portrait. The orientation then moves into the fingerprint, as R10 says, and parity
  still holds.

- **AC8. Drop in, and it builds.** A fixture plugin folder, `plugins/native/TestAds/`, holds:
  - a Kotlin class;
  - a `plugin.yaml` with one Maven dependency, one permission, one `<meta-data>` using `${TEST_APP_ID}`, one CocoaPod and
    one plist entry;
  - a value `TEST_APP_ID`.

  Dropped into `tools/fixtures/prefab-runtime` with the value set, the build includes all of it:
  - the Android APK's merged manifest (`aapt2 dump xmltree`) has the permission and the meta-data with the substituted ID;
  - the dependency's classes are in the dex;
  - the exported Xcode project's Podfile and Info.plist have the pod and the entry;
  - `native_plugins list` shows each item with `from: ["TestAds"]`;
  - the Android template was rebuilt once (S103 R12).
- **AC9. Delete, and it is gone.** After the folder is deleted, the next build has none of AC8's items in its manifest, dex,
  Podfile or Info.plist. The template is rebuilt, and the project's own settings are byte-identical to before AC8 (the
  value stays, greyed).
- **AC10. Conflicts.** `NativePluginMerge.*` editor tests:
  - two plugins with the same Maven coordinate and different versions fail, naming both plugins and versions;
  - a project-wide entry for that coordinate resolves it, with the override noted;
  - the same coordinate and version from two plugins gives one entry;
  - conflicting `gradle_properties`, plist keys, `<meta-data>` names, pods, Swift package versions and a duplicate
    `google-services.json` each fail naming both plugins;
  - two plugins declaring the same Android class name fail naming both files.
- **AC11. A missing value.** With `TEST_APP_ID` unset and no default, an Android build fails with exactly "Plugin TestAds
  needs TEST_APP_ID: set it in Project Settings > Native Plugins > TestAds" (CLI, MCP error text, Build Settings). A web
  build, where the value does not apply, passes.
- **AC12. Old projects unchanged.** `tools/fixtures` projects with the flat layout and project-wide settings, and BF10's
  upgrade fixture, export byte-identical Android and Xcode projects before and after (the re-export determinism check of
  guide §8). Their builds pass as before. A folder without `plugin.yaml` under `plugins/native/` gives one warning and
  changes nothing.
- **AC13. Visibility.** An MCP test (`tools/mcp/tests/test_native_bridge.py`, extended) checks `native_plugins list` for AC8's fixture:
  `plugins[]`, `merged` with `from`, `missing_values`, `conflicts`. The `create {folder: true}` eval case passes. Project
  Settings shows the plugin's contributions and its value (an editor screenshot in the implementation PR).

## 8. Dependencies & conflicts

- Depends on S102 (the Android archive with the prefab libraries, R4; S102 R5's toolchain rule) and S30 R13.
- Merge hotspots:
  - `editor/ExporterPrebuilt.cpp` (method and route);
  - `editor/Exporter.cpp` (the key, `NativeExportAndroid`);
  - `editor/util/NativeNeeds.cpp`;
  - `engine/workspaces/androidstudio/` (the wrapper checksum, the shared CMake arguments file);
  - `docker/android.Dockerfile` (reads `android.json`);
  - `tools/ci/android_ac7.sh` and the Android player jobs;
  - for drop-in plugins: `editor/util/NativePlugins.*` (the scan), `editor/util/NativeExportAndroid.*` (one module per
    plugin), the Xcode export, `editor/ExporterPrebuilt.cpp` (the carry), `editor/mcp/tools/ProjectTools.cpp`
    (`native_plugins`), `editor/window/dialog/ProjectSettingsWindow.cpp` and `docs/mcp/guide/native-bridge.md`.

## 9. Risks & defaults

- **Two routes drift apart** (D1). Default: R3's native step and the packaging checks are shared. AC3 compares the fast
  route, the template route and the exported project on the same frames, and AC7 holds the template route to a full
  Gradle build.
- **The template's CMake call and the editor's drift apart** (D2). Default: one new file,
  `engine/workspaces/androidstudio/cmake-args.txt`, that `build.gradle` and the editor both read.
- **Build time for four ABIs.** Each ABI links with ThinLTO. Default: Build Settings shows the ABIs and their cost, and a
  Development Build defaults to one ABI (the device's, or arm64-v8a).
- **Template-build network failures** (Maven outages, corporate proxies). Defaults:
  - the proxy settings of Preferences pass to Gradle;
  - the error names the coordinates and repository;
  - cached dependencies keep offline builds working.
- **AGP's internal task outputs move** (R8, D5). Default: AGP is pinned; an AGP bump changes every fingerprint and must pass
  AC7 before it ships.
- **A template no longer matches what Gradle would build** (an input R7 misses). Defaults:
  - AC7 runs on every nightly;
  - an input found missing is added to R7, which changes every fingerprint and rebuilds every template once;
  - Rebuild Android Template is always available.
- **A plugin's `plugin.yaml` grows keys faster than editors** (a plugin written for a newer editor). Default: unknown keys warn
  and are ignored (R20). A newer schema major is refused, naming the editor version needed.
- **Plugins that bring their own copies of the same AAR or framework** (not as Maven coordinates). Default: Gradle's and
  Xcode's duplicate-class and duplicate-symbol errors surface, and R22's per-plugin modules make them name the plugin.
  Plugin authors are told in the guide to declare SDKs as coordinates, not as bundled copies.
- **Licence acceptance.** The Android SDK licences are accepted by the user in the editor's dialog, never by the editor on
  the user's behalf. CI accepts them in its own image, as it does today.
- **Tool download size** (estimated): command-line tools about 0.15 GB, the NDK about 0.7 GB, Temurin 21 about 0.2 GB,
  Gradle 9.6.0 about 0.2 GB plus its caches. Default: each on demand, with its size shown, and Gradle only when a template
  is built.

## Deviations

- **(a) S30 R13's "Requirements on the user's machine" become editor-installed tools** (R1). A JDK, build-tools and the platform
  are no longer something the user installs.
- **(b) The first draft's phase 2 (our own `javac` and `d8` route for Java plugins and local AARs) is dropped.** The template
  route covers it, with Kotlin, Maven and manifest merging, as the user asked in round 2.
- **(c) Round 2's "Gradle builds every SDK project's APK" becomes a template built once per dependency set** (round 3, D5).
  Gradle produces a template, not the shipped package.
- **(d) The Android export writes one Gradle module per plugin folder** (R22), beside today's single `nativeplugins` module,
  which the flat layout keeps.
- **(e) A folder under `plugins/native/` that is neither a platform folder nor a plugin now warns** (R19). Before, it was
  ignored silently.
- **(f) The editor downloads the SDK packages itself, and the licence dialog records the answer itself** (R1, found while
  implementing).
  - The pinned command-line tools (23.0, cmdline-tools;latest on 2026-11-29) deprecate `sdkmanager`: `sdkmanager --licenses`
    prints "The --licenses option is no longer needed" and asks nothing, and `sdkmanager --install` accepts the licence on
    its own. Running it could no longer let the user answer.
  - So the editor shows each licence of the packages (its text from Google's repository XML, compiled in) in its own
    dialog, or on the terminal for `toolchains install`, and on Accept writes the line `<sdk>/licenses/<id>` holds, the one
    `sdkmanager` writes. A decline installs nothing of the SDK. The editor never answers.
  - Each package is downloaded by the editor from the URL in Google's repository XML and checked against the SHA-256
    compiled into it (`tools/toolchains/android.json` records Google's SHA-1, which the generator checked). It is
    unpacked as `sdkmanager` lays it out, with the `package.xml` `sdkmanager` writes, into a temporary folder renamed
    into place, so `sdkmanager --list_installed` and AGP see it installed.
  - Platforms are pinned for API levels 34, 35 and 36. Another `targetSdk` is refused, naming them.
- **(g) GameActivity and Swappy in the shared tree** (R4). With no engine library archive (`--engine-library local`, or a fallback),
  the editor takes their static libraries from the two AARs the template pins, downloaded once from Google's Maven with
  their sha256 compiled in (`editor/export/AndroidNativeBuild.cpp`), and writes the CMake packages their prefab folders
  describe. R4 names only the archive, which a local build does not have.
- **(h) One Android compile tree per NDK revision and `minSdk`, with a build folder per ABI** (R3). The generated sources
  and the engine copy are the same for every ABI, so they are kept once; each `build-android-<abi>` folder is that ABI's
  tree, and a change of ABI, NDK or `minSdk` starts its folder again.
- **(i) The fast route's content sits at the assets root** (R6), where a Gradle-built game's library reads it, not under
  `assets/game` as the prebuilt player's. The payload validator finds it in either place.
- **(j) `native_plugins list` keeps its old per-class listing as `classes`** (R25). R25's `plugins[]` (the plugin folders and the
  "project" plugin) takes the key that listed the bridge's classes, so those moved to `classes[]`, with the same entries.
- **(k) The per-project values are stored as `nativePlugins: {<Name>: {<VALUE>: ...}}` and the Gradle plugins as
  `android.gradlePlugins` in `project.yaml`** (R18, R21), the camelCase of the other stored keys; `native_plugins.<Name>.<VALUE>`
  and `android.gradle_plugins` are their `set_project_settings` keys.
- **(l) Gradle plugin config files are the top-level `*.json` files of an `android/` folder** (R7, R22), flat or in a plugin
  folder, copied into the exported app module. plugin.yaml has no key that declares another file.
- **(m) The template build's engine libraries are the build's own, not a stub from S102's archive** (R8). They only hold
  the injection slots, which the repack fills; AGP packages them as they are (`keepDebugSymbols`), so any valid shared
  library serves, and the archive needs no extra file.
- **(n) A template keeps the APK's Java resources (`javares/`) and the bundle's `root/` apart** (R9): AGP puts its app
  metadata at the APK's root and in the bundle's `BUNDLE-METADATA/`, so the two lists differ. Its compiled resources
  are kept as the layers of AGP's link (`res/layers/<n>/`), in overlay order.
