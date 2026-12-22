// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// game.json v1 (docs/specs/S30-shipping.md D4, S98 D1): what a game knows of itself, the prebuilt
// player's and a Compile build's alike: the scenes and prefabs, the window, the canvas and
// everything else Project Settings set at start. The editor fills one from the project
// (cook::makeGameConfig) and writes toJson(); a game reads it with fromJson() and runs it
// (GameRunner.h). One schema for both.

#include "Export.h"
#include "Engine.h"
#include "navigation/NavTypes.h"
#include "registry/PhysicsLayers.h"
#include "registry/SortingLayers.h"
#include "render/AtmosphereQuality.h"
#include "render/LightingTiers.h"
#include "render/shadow/ShadowTiers.h"
#include "texture/MaterialPbr.h"
#include "device/DeviceSettings.h"
#include "pixelart/ScreenTransition.h"
#include "debug/DebugOverlay.h"
#include "render/GpuCreation.h"
#include "shader/ShaderGlobals.h"
#include "util/CanvasScaler.h"
#include "Log.h"
#include "System.h"
#include "save/SaveGameStore.h"
#include "subsystem/GamepadCursor.h"

#include "json.hpp"

#include <array>
#include <map>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::player {

    struct GameScene {
        uint32_t id = 0;
        std::string name;
        std::string file;                  // "scenes/<id>.jscn"
        std::vector<uint32_t> involved;    // the stack's scenes (made with it)
        std::vector<uint32_t> active;      // the ones drawn: the scene itself first, then its layers
    };

    // A prefab is known by its asset GUID (content-bundles R12): the same in every build of the
    // project, so content exported apart names it as the base game does. Its runtime id is the
    // handle PrefabManager::registerPrefab hands out.
    struct GamePrefab {
        std::string guid;
        std::string name;                  // its path without the extension
        std::string file;                  // "prefabs/<guid>.jpfb"
    };

    struct JASPERENGINE_API PlayerConfig {
        // 2: prefabs by GUID, without the id of schema 1 (a position in a per-build list). A player
        // of schema 1 refuses a game.json of 2 by its schema check; this one refuses 1, whose
        // content an editor of its version never writes.
        static constexpr int SCHEMA_VERSION = 2;

        std::string name;
        std::string appId;
        std::string version;
        uint32_t startScene = 0;
        std::vector<GameScene> scenes;
        std::vector<GamePrefab> prefabs;

        // window
        int windowMode = 0;                // 0 windowed, 1 maximized, 2 fullscreen
        int windowWidth = 960;
        int windowHeight = 540;
        bool resizable = true;
        std::string title;
        bool vsync = true;
        // Project Settings > Graphics > Dynamic Batching
        bool dynamicBatching = true;
        // Player > Pause On Focus Loss
        bool pauseOnFocusLoss = false;
        std::string icon;                  // content-relative PNG ("icon.png"), the window icon
        std::string storageId;

        // canvas
        unsigned int canvasWidth = 1000;
        unsigned int canvasHeight = 480;
        Scaling scaling = Scaling::FITWIDTH;
        TextureStrategy textureStrategy = TextureStrategy::NONE;
        // Project Settings > Graphics > Pixels Per Unit (S41)
        int pixelsPerUnit = 1;
        // Project Settings > Graphics > Default Filter Mode is Point (S42 R3)
        bool defaultFilterPoint = false;
        // Project Settings > Graphics > Bitmap Text Cache (S51), 0 = the platform's default
        int bitmapTextCacheMiB = 0;
        // Project Settings > UI > Default Font (#984): assets-relative, "" the engine font
        std::string uiDefaultFont;

        // loading
        uint32_t loadingScene = 0;         // 0: none
        float loadingDelay = 0.0f;
        float loadingTimeout = 5.0f;
        bool asyncLoading = false;

        ThreadingSettings threading;
        uint32_t particleWorldBudget = 0;   // 0: the platform's default
        uint32_t maxDecals = 256;           // Project Settings > Graphics > Decals > Max Decals (RuntimeDecals)
        std::array<AtmosphereQuality, 3> atmosphereQuality = {AtmosphereQuality::HIGH, AtmosphereQuality::MEDIUM, AtmosphereQuality::LOW};
        std::array<FoliageQuality, 3> foliageQuality = {FoliageQuality::HIGH, FoliageQuality::HIGH, FoliageQuality::HIGH};
        bool foliageQualityUncapped = true;
        // Quality > Foliage Distance (desktop, mobile, web)
        std::array<float, 3> foliageDistanceScale = {1.0f, 1.0f, 1.0f};
        float inputDeadzone = 0.15f;
        // Project Settings > Graphics > Visual Effects > Reduce Flashing (VFX R35): what
        // VisualEffect.reduceFlashing starts from; "vfx" written only when below 1
        float vfxReduceFlashing = 1.0f;
        std::string inputActions;
        // Input > Simulate Touch From Mouse (Engine::callTouchInMouseEvent)
        bool simulateTouchFromMouse = false;
        // Project Settings > Time, seconds: the fixed step and the frame delta cap
        double fixedTimestep = 1.0 / 60.0;
        double maximumDeltaTime = 0.25;
        // Smooth Start Frames (Time.smoothStartFrames): 0 off
        int smoothStartFrames = 0;
        // Project Settings > Scripting > Shared Script Modules (#565, LuaBinding::setSharedScriptModules);
        // "scripting" written only when on
        bool sharedScriptModules = false;
        // the String Tables' manifest ("l10n/manifest.json") when the game has any (game-ui-localization.md D5)
        std::string localization;
        // the project's assets directory, project-relative ("assets"; empty: the project root),
        // below which a shader fork named relative to it is read (ShaderManifests::setForkAssetsDir)
        std::string shaderForkAssetsDir;
        GamepadCursorSettings gamepadCursor;
        nav::NavigationSettings navigation;
        // Project Settings > Voxels (T6 R7): what the project lowers of the platform's limits, 0: nothing
        int voxelMaxDimension = 0;
        int voxelCpuBudgetMB = 0;
        int voxelMeshBudgetMB = 0;
        std::array<Engine::TexturePlatformDefaults, 3> textureDefaults;
        int htmlUiMsaa = 0;   // HTML UI MSAA samples, 0 = Auto (1 on phones and the web, 4 on desktop)
        int glyphAtlasMiB = 0;
        int imageCacheMiB = -1;   // S93: -1 the platform's default
        bool sdfPrimitives = true;
        bool transformAwareText = true;
        PbrTier mobilePbrTier = PbrTier::REDUCED;
        // Project Settings > Graphics > Light Mode
        LightMode lightMode = LightMode::AUTOMATIC;
        // Project Settings > Graphics > Screen Transitions (S48): "transitions", written when not the defaults
        pixelart::TransitionDefaults transitions;
        // per ShadowTiers platform
        std::array<ShadowTier, ShadowTiers::PLATFORM_COUNT> shadowTiers{};
        // Project Settings > Quality > Device Tiers, the LOD biases, Thermal Response and the
        // upload budget (spec S56): "device", what differs from the defaults
        DeviceSettings device;
        // T3 R2, R34: terraincore::TerrainQuality by Engine::Platform (absent: High), and the tiers the
        // build ships, which the tier a terrain asks for clamps to
        std::array<int, 6> terrainQualityTiers{};
        uint32_t terrainShippedTiers = 7;
        std::vector<std::string> tags;
        std::vector<std::string> layerNames;
        // Sorting Layers and Graphics > Transparency Sort (spec S52 R40); empty: Default alone
        std::vector<SortingLayerInfo> sortingLayers;
        TransparencySortMode transparencySortMode = TransparencySortMode::DEFAULT;
        Vector3 transparencySortAxis = Vector3(0.0f, 1.0f, 0.0f);
        std::array<uint32_t, MAX_LAYERS> collision3D{};
        std::array<uint32_t, MAX_LAYERS> collision2D{};
        // Project Settings > Physics / Physics 2D > Queries Hit Triggers (absent: true)
        bool queriesHitTriggers3D = true;
        bool queriesHitTriggers2D = true;
        // Project Settings > Physics 2D > New Scenes: what a scene made at runtime starts with (absent: off)
        bool newSceneContinuousChains = false;
        bool newSceneContinuousPairs = false;

        // Player > Logging and Crash Handling (a Compile build's macros)
        std::string logLevel;
        bool logFile = true;
        bool logBacktrace = false;
        bool crashHandler = true;
        bool crashLogTail = true;
        bool crashDumpWithHeap = false;
        bool hangWatchdog = true;
        int hangMs = 5000;
        bool crashWebOverlay = true;
        int crashJournalBytes = 32 << 10;
        bool crashJournalEngineEvents = true;

        // Project Settings > Debug > Console Commands (development, always or never): whether
        // --command, agents and the console field may run commands (console::setCommandsEnabled)
        std::string consoleCommands = "development";

        // Project Settings > Audio (a Compile build's generated AudioSystem::configure and
        // AudioMixer::load): the defaults are AudioConfig's, the mixer asset-relative ("" = none)
        std::string audioMixer;
        int audioMaxRealVoices = 32;
        int audioMaxVoices = 256;
        int audioSeed = 1;
        int audioSampleRate = 0;
        std::string audioOutputStage = "roundoff";
        std::string audioIosSession = "default";
        // the group music plays through when nothing names one ("" = Master)
        std::string audioMusicGroup;
        // MiB unused clips stay cached (SoundPool::setUnusedBudget)
        int audioUnusedClipCacheMb = 16;
        // Project Settings > Player > Microphone Usage Description is set: the game may use the
        // microphone (Microphone::setDeclared); false answers every Microphone call not_declared
        bool audioMicrophone = false;

        // the project's native plugins with code for other platforms only (NativeBridge::
        // setPlatformOnlyPlugins): a call to one fails with "unavailable", and its Lua mock
        // answering logs a warning. A prebuilt build's are its platform's; a source export runs
        // on several (an Xcode project builds iOS and macOS), so it names them per target
        // ("android", "ios", "macos", "macos-cmake", "web", "desktop"), used when the first is empty
        std::map<std::string, std::string> nativePlatformOnly;
        std::map<std::string, std::map<std::string, std::string>> nativePlatformOnlyByTarget;

        // "player": Player > Resolution and Presentation and Other Settings. A game.json without it
        // (an older editor's) leaves the engine's defaults
        bool hasPlayerSettings = false;
        int targetFrameRate = -1;
        std::string defaultLanguage = "en";
        ScreenOrientation defaultOrientation = ScreenOrientation::AutoRotation;
        uint8_t allowedOrientations = (1u << 1) | (1u << 3) | (1u << 4);
        bool keepScreenOn = true;
        bool allowInsecureHttp = false;
        // what System.getAppName... return where no package says (desktops, the web)
        ApplicationInfo linuxApp, windowsApp, macosApp, webApp;

        // Project Settings > Graphics > Shader Creation (S32), GPU Instancing (S55) and Shader
        // Globals; the UI's Canvas Scaler default
        ShaderCreationSettings shaderCreation;
        bool gpuInstancing = true;
        std::vector<ShaderGlobalDecl> shaderGlobals;
        CanvasScalerSettings canvasScaler;

        // "physics3D": the 3D world's capacity, before any scene makes its world (absent: the engine's)
        bool hasPhysics3DCapacity = false;
        unsigned int maxBodies3D = 8192;
        unsigned int maxBodyPairs3D = 8192;
        unsigned int maxContactConstraints3D = 8192;

        // "debug": Project Settings > Debug (absent: the overlay is not configured). The overlay
        // and its Lua command are on never, in Development Builds or always
        enum class BuildMode { Never, Development, Always };
        bool hasDebugSettings = false;
        BuildMode debugOverlayMode = BuildMode::Development;
        BuildMode debugAllowLuaMode = BuildMode::Development;
        // Debug Draw (Debug.draw*) and the `events` log category at start (script-debugging R16)
        BuildMode debugDrawMode = BuildMode::Development;
        bool logEvents = false;
        DebugOverlaySettings debugOverlay;     // its enabled and allowLua follow the modes
        unsigned int logBufferSize = 500;
        LogStackTraces logStackTraces = LogStackTraces::Warnings;

        // the Build Profile the game was built with and its Scripting Define Symbols (System.isDefined);
        // both absent without a profile
        std::string buildProfile;
        std::vector<std::string> defines;
        // Player > Saved Data (savegame::configure before the first scene; written only away from the defaults)
        savegame::SaveSettings saveGame;
        // Player > Bundles > Apply Updates (content-bundles R19): what a bundle mounted while the game
        // runs does to content it already has, unless the mount says. "bundles" is written only for
        // When Mounted, so a game.json without it (every one before) keeps At Next Start
        enum class ApplyUpdates { NextStart, WhenMounted };
        ApplyUpdates applyUpdates = ApplyUpdates::NextStart;

        PlayerConfig();

        nlohmann::json toJson() const;
        // false (with a message saying what to do) when it is not a game.json this player reads
        static bool fromJson(const nlohmann::json& json, PlayerConfig& out, std::string& error);
        static bool parse(const std::string& text, PlayerConfig& out, std::string& error);

        const GameScene* findScene(uint32_t id) const;
        const GameScene* findScene(const std::string& nameOrId) const;
    };

    // The player's audio as Play and a Compile build have it: the voices and sample rate, then the
    // project's mixer (before the first scene loads)
    JASPERENGINE_API void applyAudio(const PlayerConfig& game);

}
