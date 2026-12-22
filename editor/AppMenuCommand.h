// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace jasperengine::editor {

    // The main menu's commands (PlatformMenuCommand::id), run by App::executeMenuCommand. The
    // command catalog (shortcuts/DefaultCommands.cpp) names each one with a stable id.
    enum class AppMenuCommand : uint32_t {
        NewProject = 1,
        NewScene3D,
        NewScene2D,
        NewSceneUI,
        OpenProject,
        OpenRecentProject,
        ClearRecentProjects,
        SaveProjectAs,
        Save,
        SaveAll,
        ExportProject,
        EditorSettings,
        Exit,
        Undo,
        Redo,
        SelectAll,
        CutSelection,
        CopySelection,
        PasteSelection,
        PasteAsChild,
        DuplicateSelection,
        DeleteSelection,
        RenameSelection,
        FrameSelected,
        ToggleHierarchy,
        ToggleInspector,
        ToggleProject,
        ToggleConsole,
        ToggleAnimation,
        ToggleTerrain,
        ToggleVoxelVolume,
        ToggleVoxelSlice,
        ToggleTextureSynthesis,
        ToggleSpriteNormals,
        ToggleTitleDesigner,
        TogglePhysicsPlacement,
        ToggleMcpActivity,
        ToggleSystems,
        ToggleMissingAssets,
        MigrateAssetReferences,
        ToggleAssetReferences,
        ToggleJobsMemory,
        ToggleMeshAudit,
        ToggleBuildReport,
        ToggleCrashReports,
        ToggleAnimationStatistics,
        ToggleProfiler,
        ToggleFrameDebugger,
        ToggleUndoHistory,
        ToggleInputActions,
        ToggleNavigation,
        TogglePlayModeChanges,
        FocusScene,
        FocusGame,
        StepFrame,
        ToggleDetachableWindows,
        ResetLayout,
        ProjectSettings,
        ClearUserSettings,
        ProjectScenes,
        ProjectPrefabs,
        ClearTrash,
        TogglePlay,
        TogglePause,
        StopScene,
        RemoveScene,
        CreateGameObject,     // payload: index into HierarchyWindow::getCreateMenuEntries()
        CreateEmptyChild,
        AddComponent,
        AssetsCreateFolder,
        AssetsCreateLuaScript,
        AssetsCreateHtmlDocument,
        AssetsCreateCppScript,
        AssetsShowInFileManager,
        AssetsOpen,
        AssetsRename,
        AssetsDelete,
        AssetsImport,
        AssetsRefresh,
        AssetsReimportTextures,    // S14: every texture cooked again (assets.reimportTextures)
        About,
        Documentation,
        KeyboardShortcuts,
        ReportIssue,
        ScriptsReload,        // S23 commands: scripts.reload, scripts.rebuildCpp, scripts.cancelBuild
        ScriptsRebuildCpp,
        ScriptsCancelBuild,
        ScriptMenu,           // payload: an editor script's menu item id (EditorScripts)
        SearchAll,            // S25: Edit > Search All... (the Search palette)
        Shortcuts,            // Edit > Shortcuts...
        ToggleBookmarks,      // Window > General > Bookmarks
        ToggleSceneCheck,     // Window > General > Scene Check (scene-check-presets-build-content R23)
        ToggleLocalizationTables,   // Window > Localization Tables (game-ui-localization.md R28)
        ToggleSavedData,      // Window > General > Saved Data
        ToggleDialogue,             // Window > Dialogue (dialogue-graphs.md R19)
        LayoutApply,          // payload: the preset's name (Window > Layouts)
        LayoutSave,
        LayoutRename,         // payload: the preset's name
        LayoutDelete,         // payload: the preset's name
        LayoutSaveToFile,
        LayoutLoadFromFile,
        TogglePoseAnimation,          // Window > Animation > Pose Animation
        ToggleVertexAnimationBaker,   // Window > Animation > Vertex Animation Baker
        AssetsCreatePoseAnimation,
        AssetsCreateAnimationClip,    // shown only once AnimationClipAppHooks::createClipAsset is set
        // S29: Assets > Version Control (the Project window's selection) and Window > Version Control
        VcsCommit,
        VcsRevert,
        VcsLock,
        VcsUnlock,
        VcsShowHistory,
        VcsDiffAgainstBaseline,
        VcsRefresh,
        ToggleVcsCommit,
        ToggleVcsHistory,
        ToggleVcsSceneDiff,
        ToggleVcsConflicts,
        ToggleAnimator,               // Window > Animation > Animator
        AssetsCreateAnimatorController,
        AssetsCreateAvatarMask,
        AssetsCreateAnimationMontage,
        // S27: File > Project Hub... and Save Project as Template..., Window > General > Color
        // Picker and Recorder, and the recording itself (F10)
        ProjectHub,
        SaveProjectAsTemplate,
        ToggleColorPicker,
        ToggleRecorder,
        ToggleRecording,
        // upstream (audio-mixer, native-bridge, camera-shake): after S27's
        ToggleAudioMixer,             // Window > Audio > Audio Mixer
        ToggleSoundBrowser,           // Window > Audio > Sound Browser
        ToggleAudioCaptures,          // Window > Audio > Captures
        ResetLoudness,                // Audio Mixer > Master strip
        AssetsCreateAudioMixer,
        AssetsCreateSoundEvent,
        AssetsCreateSoundEventFromClips,
        AssetsImportSoundEssentials,   // S36
        AssetsCreatePlaceholderSound,  // S36
        AssetsReanalyzeAudio,          // S36: the Project selection's cached measurements dropped
        AssetsCreateNativePlugin,
        AssetsCreateShakePreset,
        AssetsCreateProceduralMaterial,
        AddCameraShakerToMainCamera,  // GameObject > Add Camera Shaker to Main Camera
        // T2 R55, R62
        ToggleNoiseGraph,             // Window > Terrain > Noise Graph
        AssetsCreateNoiseGraph,
        // the Doriax catch-up's project-window: the one Create list, Duplicate, Maximize On Play
        AssetsCreateCppSource,
        AssetsCreateCppHeader,
        AssetsCreatePhysicsMaterial,
        AssetsCreatePhysicsMaterial2D,
        AssetsDuplicate,
        ToggleMaximizeOnPlay,
        ToggleParticleEffect,         // Window > Visual Effects > Particle Effect (S91)
        ToggleGraphEditor,            // Window > Assets > Graph Editor (S90)
        ToggleSpritePreview,          // Window > 2D > Sprite Preview (S44)
        ToggleSkinningEditor,         // Window > 2D > Skinning Editor (S94 F49)
        // S43: Window > 2D > Palette (payload: a .palette to open), Assets > Create > Palette
        TogglePalette,
        AssetsCreatePalette,
        // S45: Assets > Create > 2D > Sprite Atlas (and from the selection), Assets > Convert Inline Sprite Frames...
        AssetsCreateSpriteAtlas,
        AssetsCreateSpriteAtlasFromSelection,
        AssetsConvertInlineSpriteFrames,
        // S42: Window > 2D > Pixel Art Check
        TogglePixelArtCheck,
        TogglePixelArtCleanup,
        // S50: Window > 2D > Tile Palette, Tileset Editor, Assets > Create > 2D > Tileset
        ToggleTilePalette,
        ToggleTilesetEditor,
        AssetsCreateTileset,
        AssetsCreateTitleArt,         // Assets > Create > Title Art (S80)
        TitleArtBakeAll,              // the command palette's "Title Art: Bake All" (S80 §6.13)
        AssetsCreateDataAsset,        // Assets > Create > Data Asset > <class> (S95; payload: the class)
        ToggleTestRunner,             // Window > General > Test Runner (project-test-runner R38)
        ToggleVertexPaint,            // Window > Vertex Paint (V1 R101)
        AssetsCreateFogProfile,       // Assets > Create > Fog Profile (docs/specs/S101-vapor.md R26)
        ToggleLighting,               // Window > Rendering > Lighting (docs/specs/S105-baked-dynamic-lighting.md R66)
        GenerateLighting,             // the Lighting window's Generate Lighting, from the palette (S105 R66)
        RunCatalogCommand,            // a catalog command with no menu command of its own (payload: its id)
        AssetsCreateTileRules,        // Assets > Create > 2D > Tile Rules (S106 R117)
        ToggleTileRules,              // Window > 2D > Tile Rules (S106 R105; payload: a .tilerules to open)
        AssetsCreateVisualEffect,     // Assets > Create > Visual Effect (docs/specs/VFX-visual-effects.md R59)
        ToggleVisualEffectDesigner,   // Window > Visual Effects > Visual Effect Designer (VFX R78)
        AssetsCreatePostProcessingProfile // Assets > Create > Post-processing Profile (docs/specs/scene-rendering-controls.md R10)
    };

}
