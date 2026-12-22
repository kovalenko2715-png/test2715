// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "util/NumericExpression.h"

#include "Project.h"
#include "render/Render.h"
#include "shader/ShaderManifest.h"
#include "render/AtmospherePresets.h"
#include "render/preview/MeshPreviewRender.h"
#include "render/preview/DirectionRender.h"
#include "render/preview/ParticlePreviewRender.h"
#include "util/PrimitiveParameters.h"
#include "lattice/LatticePresets.h"
#include "window/dialog/ScriptCreateDialog.h"
#include "util/ScriptAttach.h"
#include "window/dialog/ShaderForkDialog.h"
#include "window/AsepriteImporterView.h"
#include "window/SheetPreviewTextures.h"
#include "window/TextureImporterView.h"
#include "window/ModelImporterView.h"
#include "window/dialog/ComponentAddDialog.h"
#include "window/RotationHints.h"
#include "window/dialog/TextureSlicerToolDialog.h"
#include "vcs/scene/SceneDiff.h"
#include "animation/ClipRecordHooks.h"

#include "imgui.h"
#include "yaml-cpp/yaml.h"
#include "animation/ActionPreviewSnapshot.h"
#include "ecs/Signature.h"
#include "subsystem/PhysicsSystem.h"
#include "soloud.h"
#include "soloud_wav.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include "render/preview/MaterialRender.h"
#include "component/AudioSourceComponent.h"
#include "component/TextComponent.h"
#include "io/watch/FileIdentity.h"
#include "render/ShaderRender.h"

namespace jasperengine{
    struct ImageComponent;
    struct MeshComponent;
    class MeshSystem;
    class RenderSystem;
    enum class FogField : uint8_t;
}

namespace jasperengine::particles {
    struct ParticleEffectDocument;
}

namespace jasperengine::anim {
    struct AnimatorDebugSnapshot;
}
#include <tuple>

namespace jasperengine::editor{

    class BitmapFontInspector;

    namespace reflect {
        struct EnumDesc;
        struct FieldDesc;
    }


    class SceneWindow;
    class CommandHistory;
    struct PostProcessingPreset;
    class ForkShaderCmd;
    class MultiPropertyCmd;
    class AnimationClipDocument;
    class AnimatorAssetDocument;
    class SpriteAtlasInspector;
    namespace recordinput { class InputRecordingInspector; }
    struct InspectorClipState;
    struct InspectorClipStateDeleter{
        void operator()(InspectorClipState* state) const;
    };
    // the Animation Player layers' Inspector state (InspectorWindowAnimLayers.cpp)
    struct InspectorLayerState;
    struct InspectorLayerStateDeleter{
        void operator()(InspectorLayerState* state) const;
    };

    // the Fog and Fog Zone inspectors' profile state (InspectorFogProfiles.cpp)
    struct InspectorFogState;
    // the Post-processing Volume inspectors' state (InspectorPostProcessingVolumes.cpp)
    struct InspectorPostVolumeState;

    struct InspectorVatState;
    struct InspectorVatStateDeleter{
        void operator()(InspectorVatState* state) const;
    };

    enum class RowPropertyType{
        Label,
        Bool,
        String,
        MultilineString,
        Float,
        Double,
        FloatPositive,
        DoublePositive,
        Float_0_1,
        Vector2,
        Vector3,
        Vector4,
        Quat,
        Color3L,
        Color4L,
        Int,
        UInt,
        Material,
        Texture,
        TextureCube,
        HalfCone,
        UIntSlider,
        IntSlider,
        Direction,
        Enum,
        Ease,
        Custom,
        LocalEntity,
        ExternalEntity,
        Font,
        Asset,      // an asset file reference (AssetRef): path, drop target, missing state
        LayerMask,  // unsigned int culling mask: Unity's Nothing / Everything / per-layer dropdown
        Curve,      // an animation curve: the Curve field (S27, widget/CurveField.h)
        Gradient,   // a colour gradient: the Gradient field (S27, widget/GradientField.h)
        StringSet   // a list of strings picked from RowSettings::stringChoices (checkboxes in a dropdown)
    };

    struct EnumEntry {
        int value;
        const char* name;
    };

    struct RowSettings{
        float stepSize = 0.1f;
        float secondColSize = -1;
        // Inclusive clamp for RowPropertyType::Int (drag and typed entry). Left at
        // 0/0 (min >= max) the field stays unbounded, preserving existing rows.
        int intMin = 0;
        int intMax = 0;
        // A clamped slider for the float rows (Float, FloatPositive, Float_0_1) instead of the
        // drag field: used when floatMin < floatMax (drag and typed entry stay in range);
        // logarithmic for a range across magnitudes (e.g. Stochastic Tiling's Cell Size 0.25-4)
        float floatMin = 0.0f;
        float floatMax = 0.0f;
        bool logarithmic = false;
        bool child = false;
        // the label indented one step: a setting that belongs to the row above it
        bool indent = false;
        std::string help = "";
        const char *format = "%.2f";
        // MinMaxCurve rows: what the numbers show is the stored value times this (57.29578:
        // degrees of a value stored in radians)
        float displayScale = 1.0f;
        bool showColors = true;
        // Color3L / Color4L (S27 R1): HDR (an Intensity in the Color window), and a colour stored
        // as shown (S08 ColorSRGB) instead of linear
        bool colorHdr = false;
        bool colorSrgb = false;
        // Curve: the field's view of values (time 0 to 1)
        float curveValueMin = 0.0f;
        float curveValueMax = 1.0f;
        std::vector<EnumEntry>* enumEntries = nullptr;
        // Enum rows: one more item after a separator that runs this instead of choosing a value
        // (the Sorting Layer's "Add Sorting Layer...", which opens Tags and Layers)
        const char* enumExtraLabel = nullptr;
        std::function<void()> enumExtraAction = nullptr;
        std::vector<int>* sliderValues = nullptr;
        std::function<void()> onValueChanged = nullptr;
        // Some texture properties only accept file/data-backed images.
        bool allowCameraTexture = true;
        // Hide sampler controls when the consumer owns its filtering and wrapping.
        bool allowTextureSettings = true;
        // Optional filter for LocalEntity picker: only show entities matching all bits
        Signature entityFilter;
        // Entities hidden from the LocalEntity picker and rejected on drag-drop
        // (e.g. to prevent self-references)
        std::vector<Entity> excludeEntities;
        // LocalEntity rows: why a GameObject cannot be the value for one of the edited GameObjects
        // ("" when it can): a refused pick or drop changes nothing and the reason is shown
        std::function<std::string(Entity edited, Entity value)> entityRefusal = nullptr;
        // Texture rows: one more square button after the row's own (the Normal Texture's
        // Sprite Normal Map wand), drawn with the rows' button size
        std::function<void(const ImVec2&)> extraButton = nullptr;
        // String rows: a dropdown of these values beside the field (free text still allowed),
        // e.g. the project's Input actions
        const std::vector<std::string>* stringSuggestions = nullptr;
        // String: a dropdown of these (value, label) instead of free text; StringSet: its items
        const std::vector<std::pair<std::string, std::string>>* stringChoices = nullptr;
        const char* suggestionsEmpty = nullptr;   // shown in the dropdown when there are none
        // What a number typed into the row's fields is in (25cm on a Meters field), S23 R25
        NumericUnit unit = NumericUnit::None;
        // Asset rows: why `asset` may not be assigned to `entity` now ("" when it may); a refused
        // assignment writes nothing and logs the reason with its fix (S106 R134's Tile Rules)
        std::function<std::string(Entity entity, const AssetRef& asset)> assetRefusal = nullptr;
    };

    // One row the Inspector drew (get_inspector_layout, docs/specs/S08-reflection.md R28): the
    // property it edits, its label and widget, the group heading it sits under, whether the
    // selection's values differ, and whether it is read-only (drawn disabled) or hidden
    struct InspectorLayoutRow{
        ComponentType component = ComponentType::Transform;
        std::string path;
        std::string label;
        std::string kind;
        std::string group;
        bool mixed = false;
        bool readOnly = false;
        bool visible = true;
    };

    // What one frame of the Inspector drew for the selection
    struct InspectorLayout{
        int frame = -1;     // ImGui frame count
        uint32_t sceneId = 0;
        std::vector<Entity> entities;
        std::vector<InspectorLayoutRow> rows;
    };

    class InspectorWindow{
    private:
        // the Project window's texture files: their import settings (S14)
        std::unique_ptr<TextureImporterView> textureImporter;
        // and its model files (S53)
        std::unique_ptr<ModelImporterView> modelImporter;
        std::unique_ptr<AsepriteImporterView> asepriteImporter;
        // .bitmapfont, .fnt and TTF/OTF files (S51 R23; shared_ptr: declared, not defined, here)
        std::shared_ptr<BitmapFontInspector> bitmapFontInspector;
        // (shared: the type stays out of this header, which App.h includes; its sprite:: names would
        // make `sprite` a namespace in every source that includes App.h)
        std::shared_ptr<SpriteAtlasInspector> spriteAtlasInspector;
        // a .input.json (input-recorder-and-input-scripts R39)
        std::shared_ptr<recordinput::InputRecordingInspector> inputRecordingInspector;
        Project* project;
        SceneWindow* sceneWindow;
        Command* cmd;
        // the split bar drag's undo step, merged while the handle is held
        Command* splitBarCmd = nullptr;
        // why the last Fit To Skeleton failed, and on which GameObject (cleared by the next fit)
        std::string capsuleFitError;
        Entity capsuleFitErrorEntity = NULL_ENTITY;
        // Commands that can run scripts at once while playing (a GameObject's Active and a
        // script's enabled checkbox: onEnable / onDisable, which may instantiate or destroy and
        // move the component arrays): run at the start of the next show(), when the Inspector
        // holds no reference into the scene
        std::vector<std::function<void()>> deferredCommands;
        void runDeferredCommands();

        bool windowOpen;
        bool focusRequested;
        int nameFocusFrames = 0;   // visible frames left for focusNameInput() to take
        // the Skybox's Extract Sun (S99 R28): its Remove Sun Disc option and what the last run said
        bool extractSunRemoveDisc = true;
        std::string extractSunMessage;
        bool extractSunFailed = false;
        bool finishProperty;

        std::set<std::string> usedPreviewIds;

        std::map<std::string, MaterialRender> materialRenders;
        // the inspected .material: its values on a mesh no scene list holds, so the rows work on
        // it as on any mesh, made on first use
        struct MaterialAssetView {
            SceneProject host;
            Entity entity = NULL_ENTITY;
            std::filesystem::path path;
            std::filesystem::file_time_type time;
            std::uintmax_t size = 0;
            std::string error;
            Material inFile;        // as the file holds it
            Material inLinked;      // as the linked submeshes hold it
            // each scene's unsaved mark before the edit reached the linked submeshes
            std::map<uint32_t, bool> scenesModified;
            Project* project = nullptr;
            ~MaterialAssetView();
        };
        std::unique_ptr<MaterialAssetView> materialAsset;
        int materialAssetFrame = -10;
        int particleAssetFrame = -10;
        std::map<std::string, DirectionRender> directionRenders;

        MeshPreviewRender shapePreviewRender;

        // for drag and drop textures
        std::set<std::string> hasTextureDrag;
        std::map<std::string, std::map<Entity, Texture>> originalTex;

        // for drag and drop fonts, keyed by property id and slot
        std::set<std::string> hasFontDrag;
        std::map<std::string, std::map<Entity, FontArray>> originalFont;

        std::map<std::string, bool> materialButtonGroups;
        std::map<std::string, bool> spriteFramesButtonGroups;
        bool spriteFramesExpanded = false;

        std::map<std::string, bool> tilemapRectsButtonGroups;
        bool tilemapRectsExpanded = true;

        std::map<std::string, bool> tilemapTilesButtonGroups;
        bool tilemapTilesExpanded = false;
        std::map<std::string, bool> spriteAnimationFramesButtonGroups;
        bool spriteAnimationFramesExpanded = false;
        std::map<std::string, bool> trackValuesExpanded;
        bool keyframeEasingsExpanded = false;
        bool instancesExpanded = false;
        std::map<std::string, bool> instancesButtonGroups;
        bool pointsExpanded = false;
        std::map<std::string, bool> pointsButtonGroups;
        bool linesExpanded = false;
        std::map<std::string, bool> linesButtonGroups;
        bool polygonExpanded = false;
        std::map<std::string, bool> polygonButtonGroups;
        bool meshPolygonExpanded = false;
        std::map<std::string, bool> meshPolygonButtonGroups;

        std::map<std::string, bool> textureCubeSingleMode;

        // the scene whose history a Blend Shapes slider drag merges into (finishMorphEdit marks
        // it: no command pointer is kept across frames), 0 when none
        uint32_t morphEditScene = 0;

        // Lattice inspector state (edits apply through LatticeEditorOps when a field is let go)
        int latticeResolutionPending[3] = {3, 3, 3};
        int latticeResolutionAxis = -1;      // axis field being edited, -1 none
        Vector3 latticeOffsetPending;
        bool latticeOffsetEditing = false;
        lattice::PresetParams latticePreset;
        char latticePoseName[128] = "";
        std::string latticePoseRenaming;     // pose whose Rename popup is open
        bool latticePosesExpanded = true;
        bool latticeBindingsExpanded = true;
        // folded cells of the shown lattice, kept while its points and settings stay the same
        struct LatticeFoldCache {
            uint32_t sceneId = 0;
            Entity entity = NULL_ENTITY;
            uint64_t key = 0;
            std::vector<std::array<int, 3>> cells;
        };
        LatticeFoldCache latticeFoldCache;

        std::unordered_map<std::string, Texture> thumbnailTextures;

        // Dirty material deferred-write state
        enum class ScenePropertyInputType {
            Checkbox,
            DragFloat,
            DragInt,
            SliderFloat,
            ColorRGB,
            ColorRGBA,
            Combo,
            LayerMask,   // a uint32_t layer mask: Unity's mask field
            SampleCount  // an int MSAA sample count: 0 (Project Default), 1 (Disabled), 2, 4, 8
        };

        struct DirtyMaterialEntry {
            unsigned int sceneId;
            Entity entity;
            int submeshIndex;
            std::string relativePath;
            float timer;
        };

        static std::vector<DirtyMaterialEntry> dirtyMaterials;
        static constexpr float materialWriteDelaySec = 0.3f;

        // Sound preview state
        struct SoundPreviewRuntime {
            SoLoud::Wav sample;
            bool loaded = false;
            bool active = false;
            bool playing = false;
            Entity entity = NULL_ENTITY;
            uint32_t sceneId = 0;
            unsigned int handle = 0;
            std::string filename;
            std::string error;
            double length = 0.0;
            double time = 0.0;
        };

        SoundPreviewRuntime soundPreviewRuntime;

        // Action preview state
        bool actionPreviewPlaying = false;
        bool actionPreviewing = false;
        Entity actionPreviewEntity = 0;
        uint32_t actionPreviewSceneId = 0;
        // the authored state of what the action preview writes; values commands write meanwhile
        // are kept (runtime-core spec 6.6)
        ActionPreviewSnapshot actionPreviewSnapshot;

        // PreviewOwner tokens of the action preview's roots (animation clips 9.R7): acquiring them
        // stops the Animation window or Pose window preview of the same model first
        std::vector<int> actionPreviewOwners;
        void releaseActionPreviewOwners();

        void startActionPreview(Entity entity, Scene* scene, SceneProject* sceneProject);
        void stopActionPreview(Scene* scene, SceneProject* sceneProject);
        void stopActionPreviewIfActive();

        // ---- animation clips (InspectorWindowClips.cpp; spec 4.2, 9.R30) ----
        // caches, popup state and error lines of the clip sections (defined in
        // InspectorWindowClips.cpp, so this header needs none of the clip headers)
        std::unique_ptr<InspectorClipState, InspectorClipStateDeleter> clipStatePtr;
        InspectorClipState& clipState();
        // Unity's activeObject: a programmatic selection change (MCP, undo) after the Project
        // window set an asset shows the selection again; user clicks clear it at their sites
        void trackInspectedObject();
        // ProjectWindow::revealAsset (InspectorWindow.cpp, which has the App)
        void revealAssetInProject(const std::filesystem::path& absolutePath);

        void setPlayerClipEntry(ComponentType cpType, SceneProject* sceneProject, Entity entity, size_t index, const std::string& stored);
        void removePlayerClipEntry(ComponentType cpType, SceneProject* sceneProject, Entity entity, size_t index);
        bool usePlayerClipFiles(ComponentType cpType, SceneProject* sceneProject, Entity entity, size_t index, const std::vector<std::string>& files);
        void drawAnimationPlayerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawAnimatorComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawAnimatorLive(const anim::AnimatorDebugSnapshot& snapshot);
        void drawAnimationPlayerClips(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        void drawPlayerClipNameRow(ComponentType cpType, SceneProject* sceneProject, Entity entity, size_t index);
        void drawPlayerDefaultClipRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawAnimationPlayerBindings(SceneProject* sceneProject, Entity entity);
        void drawAnimationPlayerStates(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        // the inspected .anim (or model with clips): true when it drew the window's contents
        bool drawInspectedAsset();
        void drawAssetHeader(const char* icon, const std::filesystem::path& asset, const char* kind);
        void drawClipAsset(const std::filesystem::path& asset, const std::string& reference);
        // the Animator assets (InspectorAnimator.cpp): .controller, .mask, .montage
        bool drawAnimatorAsset(const std::filesystem::path& asset);
        void drawControllerAsset(const std::shared_ptr<AnimatorAssetDocument>& document);
        void drawMaskAsset(const std::shared_ptr<AnimatorAssetDocument>& document);
        void drawMontageAsset(const std::shared_ptr<AnimatorAssetDocument>& document);
        void drawModelClipsAsset(const std::filesystem::path& asset, const std::string& model);
        void drawClipDocument(AnimationClipDocument& document, const std::string& reference);
        // the Model section: the clip buttons of an entity animation row that stands for a
        // sub-clip, and the rows of the sub-clips no entity row shows
        float modelRowClipButtonsWidth() const;
        void drawModelRowClipButtons(SceneProject* sceneProject, Entity model, const std::string& subClip, const std::string& entityName);
        void drawModelClipRows(ComponentType cpType, SceneProject* sceneProject, Entity entity, const std::vector<std::string>& shownInRows);
        std::vector<std::string> modelSubClipNames(const std::string& model);
        void drawAnimationClipButtons(SceneProject* sceneProject, Entity entity);

        // ---- Animation Player layers (InspectorWindowAnimLayers.cpp; upstream anim layers spec 9,
        // docs/specs/S21-animation.md "Upstream absorption") ----
        std::unique_ptr<InspectorLayerState, InspectorLayerStateDeleter> layerStatePtr;
        InspectorLayerState& layerState();
        // the player's Animator Controller row: Create Animator Controller from Clips (an
        // Animator plays it, the player hands over), or what a handing-over player plays
        void drawAnimationPlayerController(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        // the Layers table (one scene step per edit, PlayerLayerActions)
        void drawAnimationPlayerLayers(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        void setPlayerLayerMask(SceneProject* sceneProject, Entity entity, int layer, const std::string& mask);
        // a clip entry's Layer combo
        void drawPlayerClipLayerRow(ComponentType cpType, SceneProject* sceneProject, Entity entity, size_t index);
        // Bindings: "mask: N/M bound entities covered" per masked layer, the masks' warnings
        void drawPlayerMaskCoverage(SceneProject* sceneProject, Entity entity);
        // play mode: a layer's header in the States panel (live weight slider)
        void drawPlayerLayerStatesHeader(SceneProject* sceneProject, Entity entity, int layer);
        // the mask asset view's Users (players' and controllers' layers) and a controller's
        // Users (Animators), cached per path
        void drawAnimatorAssetUsers(const std::string& projectPath, bool mask);

        // ---- vertex animation (InspectorWindowVat.cpp; vertex animation spec 3.6, 5.2, 5.4) ----
        std::unique_ptr<InspectorVatState, InspectorVatStateDeleter> vatStatePtr;
        InspectorVatState& vatState();
        void drawVertexAnimatorComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the Animation field: a .vat (or its .vat.glb) as the component's path + GUID, one step
        // the Vertex Animator's Animation of `entities` (one undo step): the path and its GUID
        void setVertexAnimatorFile(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& file);
        void drawVertexAnimatorFileField(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& animation,
                                         bool mixed, bool stopped);
        // Preview: the GameObject plays in edit mode (PreviewOwner); one at a time
        void startVertexAnimatorPreview(SceneProject* sceneProject, Entity entity);
        void stopVertexAnimatorPreview();
        void syncVertexAnimatorPreview(SceneProject* shown, const std::vector<Entity>& selection);
        // a closed scene: its preview is forgotten (the scene is gone, nothing to put back)
        void clearVertexAnimatorPreviewScene(uint32_t sceneId);
        // the inspected .vat (Project window click)
        void drawVatAsset(const std::filesystem::path& asset);
        // the inspected .titleart (InspectorWindowTitleArt.cpp)
        void drawTitleArtAsset(const std::filesystem::path& asset);
        // an inspected font file: what Title Art reads of it and its embedding acknowledgement
        // (InspectorWindowTitleArtFont.cpp, S81 R56)
        void drawFontAsset(const std::filesystem::path& asset);
        // InspectorWindowCamera.cpp (camera shake spec 9)
        void drawCameraShakerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawCameraFollowComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawShakePresetAsset(const std::filesystem::path& asset);
        // the Test strip's edit-mode preview stops once its GameObject (or .shake) is not shown
        void syncCameraShakePreview(SceneProject* shown, const std::vector<Entity>& selection);
        // InspectorSpriteFx.cpp (S48 R37): a library:sprite feature row's 40 x 40 thumbnail, an
        // animated amount's Preview row, and the preview stopping once its GameObject is not shown
        void drawSpriteFxThumbnail(SceneProject* sceneProject, Entity entity, ComponentType cpType, const std::string& paramsProperty,
                                   const std::string& define);
        void drawSpriteFxPreviewRow(SceneProject* sceneProject, Entity entity, ComponentType cpType, const std::string& paramsProperty,
                                    const ShaderManifestProperty& property);
        void syncSpriteFxPreview(SceneProject* shown, const std::vector<Entity>& selection);
        void stopSpriteFxPreview();
        void forgetSpriteFxScene(uint32_t sceneId);
        // a selected .mixer: groups, exposed parameters, snapshots; Use as Project Mixer, Open in Audio Mixer
        void drawAudioMixerAsset(const std::filesystem::path& asset);
        // a selected .ies: its polar plot and metadata (InspectorIesProfile.cpp, S99 R37)
        void drawIesProfileAsset(const std::filesystem::path& asset);
        // a selected .soundevent: its editor, problems, Match Levels and Audition (InspectorSoundEvent.cpp)
        void drawSoundEventAsset(const std::filesystem::path& asset);
        // a selected .dataasset: its class's fields, undoable, and its problems (InspectorDataAsset.cpp)
        void drawDataAssetAsset(const std::filesystem::path& asset);
        // AudioSource: the Event, Play On, impact and Variation rows and their warnings
        void drawAudioEventRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // AudioSource: its own effects, Add Effect, reorder and remove (S97 REQ-38; InspectorAudioEffects.cpp)
        void drawAudioEffectRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // an audio file: its measurements, import settings, provenance and audition (InspectorAudioClip.cpp)
        void drawAudioClipAsset(const std::filesystem::path& asset);
        // a .physicsmaterial: friction, bounciness and their combine modes (InspectorPhysics2D.cpp)
        void drawPhysicsMaterialAsset(const std::filesystem::path& asset);
        // A .material as the Project window's selection (InspectorMaterialPbr.cpp): the rows of a
        // submesh's material, on a mesh of a scene of its own. An edit reaches the linked submeshes
        // as it is made and the file once its gesture ends, as one project undo step
        void drawMaterialAsset(const std::filesystem::path& asset);
        void readMaterialAsset(const std::filesystem::path& asset);
        void writeMaterialAsset();
        // the view stops: an edit still held goes to the file, nothing is held for later
        void leaveMaterialAsset();
        // a .physicsmaterial path field (drop from the Project window, pick, clear) with undo
        // the material field of physicsMaterialRow over any value: drop, pick, clear call `set` (one undo step each)
        bool physicsMaterialField(const std::string& id, const std::string& label, const std::string& help, const std::string& current, bool mixed,
                                  const std::function<void(const std::string&)>& set);
        bool physicsMaterialRow(ComponentType cpType, const std::string& property, const std::string& label,
                                SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& help = "");
        void drawCreateCrowdDialog();
        // Sprite normals (InspectorWindowSpriteNormals.cpp): a generated normal map (or its source
        // image) clicked in the Project window; false for any other image (the scene selection
        // stays). The Normal Texture rows' settings with the Sprite Normal Map wand added when the
        // submesh's Base Texture is an image file.
        bool drawSpriteNormalsAsset(const std::filesystem::path& asset);
        RowSettings normalTextureRowSettings(const RowSettings& base, SceneProject* sceneProject, const std::vector<Entity>& entities, unsigned int submesh);
        void updateParticlePreviewSnapshot(YAML::Node& components, const ParticleSystemComponent& particles);

        // Dirty material helpers
        void markMaterialDirty(unsigned int sceneId, Entity entity, int submeshIndex, const std::string& relativePath);
        void flushDirtyMaterials(float deltaTime);
        void writeDirtyMaterial(const DirtyMaterialEntry& entry);
        template<typename T>
        void drawScenePropertyRow(SceneProject* sceneProject, const std::string& propertyName, const char* label, ScenePropertyInputType inputType, float inputWidth = -1.0f, float minValue = 0.0f, float maxValue = 1.0f, const std::string& help = "");
        // the Planar Reflections section of the scene settings (water-reflections)
        void drawScenePlanarReflections(SceneProject* sceneProject, ImGuiTableFlags tableFlags);
        // the scene's Water Wakes map: resolution, area, fade
        void drawSceneWaterWakes(SceneProject* sceneProject, ImGuiTableFlags tableFlags);
        void drawSceneSSAO(SceneProject* sceneProject, ImGuiTableFlags tableFlags);
        void drawSceneSSAOPreview(SceneProject& host, const SceneProject& rendered);
        void stopSSAOCompare();
        bool ssaoSecondary = false;
        struct SSAOCompare {
            std::weak_ptr<RenderSystem> renderer;
            uint32_t sceneId = NULL_PROJECT_SCENE;
            uint32_t tag = 0;
            Entity camera = NULL_ENTITY;
            bool game = false;
            int frame = -1;
        } ssaoCompare;
        // S92: Render Mode and Anti-aliasing (MSAA) of the scene's screen HTML UI documents
        void drawSceneHtmlUi(SceneProject* sceneProject, ImGuiTableFlags tableFlags);
    public:
        // Unity's mask field label: Nothing, Everything, the one layer's name, or Mixed...
        static std::string sceneLayerMaskLabel(uint32_t mask);
    private:

        // Sound preview helpers
        bool ensureSoundPreviewInitialized();
        void stopSoundPreview(bool unload = false);
        void applySoundPreviewSettings(const AudioSourceComponent& audio);
        bool loadSoundPreview(SceneProject* sceneProject, Entity entity, const AudioSourceComponent& audio);
        bool startSoundPreview(SceneProject* sceneProject, Entity entity, const AudioSourceComponent& audio);
        void pauseSoundPreview();
        bool seekSoundPreview(SceneProject* sceneProject, Entity entity, const AudioSourceComponent& audio, double time);
        void updateSoundPreview(const AudioSourceComponent& audio);

        // Property label formatting
        std::string formatPropertyLabelValue(const PropertyData& prop);

        // For entity picker popup
        char entityPickerSearchBuffer[128] = {};

        // Dialogs
        ScriptCreateDialog scriptCreateDialog;
        // the Add Script picker's list (read when it opens) and search text
        std::vector<ScriptCandidate> addScriptCandidates;
        char addScriptSearch[128] = {};
        ShaderForkDialog shaderForkDialog;
        ComponentAddDialog componentAddDialog;
        // the rotation fields' Euler angles as last edited (#108)
        RotationHints rotationHints;
        TextureSlicerToolDialog textureSlicerToolDialog;

        static RowPropertyType scriptPropertyTypeToRowPropertyType(ScriptPropertyType scriptType);

        Vector3 roundZero(const Vector3& val, const float threshold) const;
        float snapDisplayedAngle(float angle, float threshold) const;
        Vector3 getDisplayedEulerAngles(const Quaternion& value, const RotationOrder& order, float zeroThreshold) const;

        bool compareVectorFloat(const float* a, const float* b, size_t elements, const float threshold);

        float getLabelSize(std::string label, bool addRotateIconSpace = true);
        // the last component header row was clicked (not its checkbox or buttons)
        static bool lastHeaderRowClicked();
        static bool drawSummaryAddButton(const std::string& label, float trailingReservedWidth = 0.0f, bool enabled = true, const char* disabledTooltip = nullptr);

        void helpMarker(std::string desc);

        Texture* findThumbnail(const std::string& path);
        void drawImageWithBorderAndRounding(Texture* texture, const ImVec2& size, float rounding = 4.0f, ImU32 border_col = IM_COL32(0, 0, 0, 255), float border_thickness = 1.0f, bool flipY = false);
        void dragDropResourcesFont(ComponentType cpType, std::string id, size_t slot, SceneProject* sceneProject, std::vector<Entity> entities);
        void setFontSlot(ComponentType cpType, const std::string& id, size_t slot, const std::string& path, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged);
        // one slot of a font property: file name frame, file picker, clear button and drag-drop.
        // width covers the buttons too, -1 fills the table cell; extraButton adds one more
        void drawFontSlot(ComponentType cpType, const std::string& id, size_t slot, bool dif, const FontArray& value, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged, float width = -1.0f, const std::function<void(const ImVec2&)>& extraButton = nullptr);
        // fallback slots of a font property, opened by the Font row
        void drawFontFallbacksPopup(const char* popupId, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged);
        void dragDropResourcesTexture(ComponentType cpType, std::string id, SceneProject* sceneProject, std::vector<Entity> entities);
        void applyCameraTexture(Entity cameraEntity, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged);
        // a texture slot showing a FluidSimulation's output ("fluid|<entity>", FluidTextureLink)
        void applyFluidTexture(Entity fluidEntity, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged);
        void applyVideoTexture(Entity videoEntity, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged);
        void drawTextureSettingsPopup(const char* popupId, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged);
        void dragDropResourcesTextureCube(ComponentType cpType, const std::string& id, const ImVec2& rectMin, const ImVec2& rectMax, SceneProject* sceneProject, const std::vector<Entity>& entities, int faceIndex = -1);

        // popupId: opened by the header's right click or its kebab button
        void handleComponentMenu(const char* popupId, SceneProject* sceneProject, std::vector<Entity> entities, ComponentType cpType, bool isPrefab, bool& headerOpen, bool readOnly);

        // Unity Inspector header: active checkbox, icon and name, then Tag and Layer
        void drawGameObjectHeader(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& names, bool readOnly);
        // Unity's Prefab bar of the GameObject header (InspectorPrefabBar.cpp), when every
        // selected GameObject is in a prefab instance; gap is the header's column gap
        void drawPrefabBar(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, float gap);
        // Unity's Overrides dropdown of the prefab bar, for the instance rooted at root
        void drawPrefabOverridesPopup(SceneProject* sceneProject, Entity root, bool readOnly);

        // ---- Prefab overrides in the Inspector (InspectorPrefabBar.cpp) ----
        // Unity: an overridden value has a bold label and a blue bar in the margin; a right
        // click on it (or on a component header, or the GameObject's name, active state, tag
        // or layer) offers Apply to the prefab(s) and Revert.
        struct PrefabRowContext{
            SceneProject* sceneProject = nullptr;
            std::vector<Entity> entities;       // the selection
            ComponentType type = ComponentType::Transform;
            bool active = false;                // some of them are GameObjects of prefab instances
            bool readOnly = false;
            // their overrides, read once per component drawn
            std::map<Entity, Prefab::ObjectOverrides> overrides;
        };
        PrefabRowContext prefabRow;
        // The property the next propertyHeader draws (propertyRow sets it), cleared by it
        std::string prefabRowProperty;
        // The Overrides dropdown's selected item and the root it belongs to
        std::string prefabOverridesSelection;
        Entity prefabOverridesRoot = NULL_ENTITY;

        void beginPrefabComponent(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType type, bool readOnly);
        void endPrefabComponent();
    public:
        // The overridden names matching a property row (exact, "*", or nested in it), per entity:
        // as stored (a script property by class), for the row's name (by index)
        std::vector<std::string> prefabOverridesOf(SceneProject* sceneProject, Entity entity, ComponentType type, const std::string& property) const;
        // whether the Mesh rows offer Add Submesh for these GameObjects: not when a component sets
        // one's submesh count at every build (Stream::generatorSetsSubmeshes: what was added would be
        // dropped), at any count, nor when a counted submesh is generated (a Terrain's half resolution one)
        static bool offersAddSubmesh(Scene* scene, const std::vector<Entity>& entities);
        // a component drawn inside another's section instead of under a header of its own: the
        // renderer of GameObjects that are all Text Meshes
        static bool isFoldedIntoTextMesh(Scene* scene, const std::vector<Entity>& entities, ComponentType cpType);
        // the Audio Source's warning about its UI triggers (Click, Press, Hover) on this GameObject,
        // empty when they can play
        static std::string uiTriggerWarning(Scene* scene, Entity entity, uint32_t playOn);
        // Create Primitive > Apply: every selected Mesh gets the primitive's geometry, one undo step
        void applyPrimitive(SceneProject* sceneProject, const std::vector<Entity>& entities, const PrimitiveParameters& shapeParams);
        // The overridden property names a row's Apply/Revert covers: the row's property, the
        // ones inside it ("clips[0]" covers "clips[0].clip" and its "clips[0].guid") and the one it
        // is part of
        static std::vector<std::string> matchingPrefabOverrides(const std::set<std::string>& names, const std::string& property);
    private:
        bool isPrefabPropertyOverridden(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType type, const std::string& property) const;
        // Unity's blue bar at the Inspector's left margin, from y0 to y1
        void drawPrefabOverrideBar(float y0, float y1);
        // The Apply / Revert entries for a property, a component or GameObject state, into the
        // menu being drawn; stateBits for state (type ignored), property empty for a whole component
        void drawPrefabApplyRevertItems(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType type,
            const std::string& property, uint8_t stateBits, bool readOnly);
        // A property row's label: bold with the bar when overridden, right click for the menu
        void drawPrefabPropertyLabel(const std::string& label);
        // S29 (InspectorVcs.cpp): the scene diff's markers on property rows and component menus,
        // and the lock banner (true: read only, someone else holds the lock)
        std::string vcsDiffPathOfRow(const vcs::scene::ComponentDiff& component, const std::string& rowId) const;
        const vcs::scene::PropertyDiff* findVcsPropertyDiff(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType type,
                                                            const std::string& rowId, const vcs::scene::ObjectDiff** object,
                                                            const vcs::scene::ComponentDiff** component) const;
        void drawVcsBaselineItems(SceneProject* sceneProject, const vcs::scene::ObjectDiff& object, const vcs::scene::ComponentDiff* component,
                                  const vcs::scene::PropertyDiff* property, bool readOnly);
        bool drawVcsPropertyMarker(const std::string& rowId, const ImVec2& cellMin, const ImVec2& cellMax, bool openMenu);
        void drawVcsComponentMenuItems(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType type, bool readOnly);
        bool drawVcsLockBanner(const std::vector<std::filesystem::path>& files);
        // Context menu of a GameObject header field (name, active, tag, layer) under the last item
        void prefabStateContext(SceneProject* sceneProject, const std::vector<Entity>& entities, uint8_t stateBit, bool readOnly,
            float barTop, float barBottom);
        // Unity's "(Removed)" component entries after the components
        void drawRemovedPrefabComponents(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly);
        // The Overrides dropdown's comparison of one item (Prefab Source | Override)
        void drawPrefabComparison(SceneProject* sceneProject, const PrefabOverrideEntry& entry, bool locked);
        std::string formatPrefabValue(EntityRegistry* registry, const PropertyData& prop);
        void drawTagCombo(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, float width);
        void drawLayerCombo(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, float width);
        // Unity component header: foldout, icon, enable checkbox, name and a kebab menu; true when open
        bool drawComponentHeader(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType cpType, bool isPrefab, bool readOnly);
        // centered button after the last component, opening the Add Component popup
        void drawAddComponentButton(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, bool forceOpen);
        // the further Audio Sources of a GameObject (S97 REQ-26): an Audio Source section each
        void drawAudioSourceSlots(SceneProject* sceneProject, Entity owner, bool readOnly);
        // New Script (or, existing: Existing Script) dialog; what it makes goes on the entities
        void openNewScriptDialog(SceneProject* sceneProject, const std::vector<Entity>& entities, bool existing);
        // a script file onto the entities (ScriptAttach), problems to the Console
        void attachScriptFile(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::filesystem::path& file);
        // the Scripts header's Add Script picker: the project's scripts, New Script..., Browse...
        void drawAddScriptPopup(SceneProject* sceneProject, const std::vector<Entity>& entities);
        // every one of the entities runs the candidate's file already
        bool scriptOnAll(SceneProject* sceneProject, const std::vector<Entity>& entities, const ScriptCandidate& candidate) const;
        // Add Tag... / Add Layer... asked for Project Settings > Tags and Layers
        bool tagsAndLayersRequested = false;
        // a parameter row's link popup asked for Project Settings > Graphics (Shader Globals)
        bool shaderGlobalsRequested = false;
        // layer picked for GameObjects with children, waiting for the Change Layer answer
        uint32_t pendingLayerSceneId = NULL_PROJECT_SCENE;
        std::vector<Entity> pendingLayerEntities;
        int pendingLayer = 0;

        bool canAddComponent(SceneProject* sceneProject, Entity entity, ComponentType cpType);
        void addComponents(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType cpType);

        // meshShader: what the material draws with when it names no shader (the mesh's or the scene's)
        Texture getMaterialPreview(const Material& material, const std::string id, bool receiveIBL = true,
                                   const std::string& meshShader = std::string());
        Texture getDirectionPreview(const Vector3& direction, const std::string id);
        bool drawSpriteFramePreview(Texture* texture, const Rect& rect, const ImVec2& size, const char* itemId);

        void updateShapePreview(const PrimitiveParameters& shapeParams);
        void updateMeshShape(MeshComponent& meshComp, MeshSystem* meshSys, const PrimitiveParameters& shapeParams);

        void drawNinePatchesPreview(const ImageComponent& img, Texture* texture, Texture* thumbTexture, const ImVec2& size = ImVec2(0, 0));

        struct EntityPickerResult {
            bool chosen = false;
            Entity entity = NULL_ENTITY;
            uint32_t sceneId = 0;
        };

        EntityPickerResult drawEntityPickerPopup(const std::string& popupId, const Signature& filter, SceneProject* owningScene, bool includeRelatedScenes, Entity currentValue, uint32_t currentValueSceneId = 0, const std::vector<Entity>& excludeEntities = {});
        void syncSubSelection(SceneProject* sceneProject, Entity entity, int tileIndex, int instanceIndex);

        // widthKey: part of the table's id, so a saved (resized) column width lasts only as long as
        // the rows it was made for (a hash of a uniform table's member names; 0 for none)
        void beginTable(ComponentType cpType, float firstColSize, std::string nameAddon = "", uint64_t widthKey = 0);
        void endTable();
        bool propertyHeader(std::string label, float secondColSize = -1, bool defChanged = false, bool child = false, bool indent = false);
        bool propertyRow(RowPropertyType type, ComponentType cpType, std::string id, std::string label, SceneProject* sceneProject, std::vector<Entity> entities, RowSettings settings = RowSettings());
        // propertyRow keeps the edit and undo scope around the fields drawn in InspectorWindowPropertyRow.cpp.
        void propertyRowVector2(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold);
        void propertyRowVector3(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold);
        void propertyRowVector4(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold);
        void propertyRowQuat(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold, float zeroThreshold);
        void propertyRowAsset(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowString(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowStringSet(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowBool(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowFloat(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowDouble(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowLayerMask(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowUInt(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowInt(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowColor3L(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold);
        void propertyRowCurve(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowColor4L(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold);
        void propertyRowIntSlider(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowEnum(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowEase(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowGradient(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowFont(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowTexture(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowTextureCube(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowLocalEntity(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        void propertyRowExternalEntity(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings);
        // Play mode, under a Rigidbody (2D): the pairs it touches and the contact callbacks its
        // scripts define (physics-contacts 6.3)
        void drawPhysicsContacts(SceneProject* sceneProject, Entity entity, bool is2D);
        struct PhysicsContactsView{
            double readAt = -1.0;
            std::vector<ContactSummary> contacts;
            std::vector<std::string> callbacks;
        };
        std::map<std::tuple<uint32_t, Entity, bool>, PhysicsContactsView> physicsContactsViews;
        bool propertyRowWithAutoButton(RowPropertyType propType, ComponentType cpType, std::string id, std::string label, std::string autoId, std::string autoLabel, SceneProject* sceneProject, std::vector<Entity> entities, RowSettings settings = RowSettings());
        // Shared "Shader" row for components that support forking a built-in shader
        // (Mesh/UI/Points/Lines/Sky): fork, edit files, open .vert/.frag, reset to built-in,
        // plus .vert/.frag drag-drop. The .vert/.frag entry points may share a base name or
        // live in separate files (see Util::resolveCustomShaderPaths).
        void drawCustomShaderRow(ComponentType cpType, ShaderType shaderType, SceneProject* sceneProject, std::vector<Entity> entities);
        // one shader property of that row (customShader, or a mesh's customDepthShader)
        void drawComponentShaderRow(ComponentType cpType, ShaderType shaderType, SceneProject* sceneProject, Entity entity, const char* propertyName, const std::string& idSuffix);
        // Custom block members of the component's loaded shader (own or scene default
        // fork), one per name with the vertex declaration first.
        struct ShaderUniformRows {
            std::vector<ShaderUniform> members;
            std::vector<std::string> warnings;
            bool buildFailed = false; // the fork failed and the built-in is rendering
        };
        ShaderUniformRows resolveShaderUniformRows(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        // the rows of the properties table under the Shader rows, stored by name in shaderUniforms
        void drawShaderUniformRows(ComponentType cpType, SceneProject* sceneProject, Entity entity, const ShaderUniformRows& rows);
        // one member row: a label for engine-written and non-editable members, else a
        // drag field; true with newValue when it changed
        // reserveRight: room left after the field (a link button drawn on the same line)
        // chain: the value shown while the member has none of its own (ShaderUniforms::resolve);
        // revertTooltip: an own value gets a revert arrow with that tooltip, which sets *revert
        bool drawShaderUniformRow(const ShaderUniform& uniform, const ShaderUniformValues& values, const std::string& idPrefix, Vector4& newValue,
                                  float reserveRight = 0.0f, const UniformChain* chain = nullptr, bool* revert = nullptr,
                                  const char* revertTooltip = nullptr);
        // the label column of a properties table: its widest member name (or manifest label)
        float getShaderPropertiesLabelSize(const std::vector<ShaderUniform>& members, const ShaderManifest* manifest);
        // the hash of a table's member names (beginTable's widthKey)
        static uint64_t shaderMembersKey(const std::vector<ShaderUniform>& members, const ShaderManifest* manifest);
        // Under a Stochastic Tiling Rotation row (a material's, a terrain layer's): when the rotation is
        // on and the normal map's average normal leans (util/NormalMapTilt), a warning and a button that
        // sets rotationProperty to 0 on every entity in one undo step
        void drawStochasticRotationWarning(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                           const std::string& rotationProperty, float rotation, const Texture& normalTexture,
                                           const std::function<void()>& onValueChanged);
        void drawShaderUniformWarnings(const std::vector<std::string>& warnings);
        // ---- global shader values (shader globals spec 6.6, InspectorShaderLibrary.cpp) ----
        // The link button closing a shader parameter row's value cell (on the same line, after
        // it): its popup binds the member to a global of its kind (components: the member's, 1-4; a
        // colour and a vector4 take each other) or unbinds it, through `set` (one undo step)
        void drawGlobalLinkButton(const std::string& member, int components, const ShaderGlobalBindings& bindings,
                                  const std::function<void(const ShaderGlobalBindings&)>& set);
        // The value cell of a bound row: @Global and the global's current value, read-only, in
        // `width` (the cell less the link button)
        void drawBoundGlobalValue(const std::string& global, int components, bool color, float width);
        float getGlobalLinkButtonWidth() const;
        // ---- shader library (InspectorShaderLibrary.cpp) ----
        // The Shader picker: the built-in shader, the library shaders of `type` grouped by
        // @category (with @description tooltips) and "Custom file..." (the Edit Shader Files
        // popup named popupName, which the caller draws)
        // builtInLabel names the empty entry instead ("None" for an extra pass)
        // onForkLibrary, when given: a "Fork" item while a library shader is picked, called with it
        void drawLibraryShaderCombo(const std::string& currentShader, ShaderType type,
                                    const std::function<void(const std::string&)>& setShader, const std::string& popupName,
                                    const char* builtInLabel = nullptr,
                                    const std::function<void(const std::string&)>& onForkLibrary = nullptr);
        // The manifest rows of `shader` for one GameObject, into the current table: feature
        // checkboxes, keyword combos, parameters (colour pickers editing sRGB, sliders for
        // ranges, checkboxes for toggles, drag fields) and texture slots, hiding the ones
        // behind a feature that is off; each resets to the manifest default. They edit the
        // collection properties given. False when the shader has no manifest.
        bool drawShaderManifestRows(ComponentType cpType, SceneProject* sceneProject, Entity entity, const std::string& shader,
                                    const std::string& paramsProperty, const std::string& texturesProperty,
                                    const std::string& featuresProperty, const std::function<void()>& onValueChanged);
        // The value widget of one manifest parameter (@property) at `value`, full width: colour
        // pickers editing sRGB (stored linear), sliders for ranges, checkboxes for toggles, drag
        // fields. True with `edited` when it changed; `continuous` false for a one-click change
        // (its own undo step) and true while dragging (merged until released)
        bool drawShaderPropertyValue(const ShaderManifestProperty& property, const std::string& id, const Vector4& value,
                                     Vector4& edited, bool& continuous, float itemWidth = -1.0f);
        // A material's Palette Swap rows (S43 R35, under the manifest rows of materialPrefix
        // "submeshes[N].material."), for each @palette slot that is on: Source Palette with
        // Detect, Use Variants, Extra Targets, Active Palette (paletteRow), Cycling Speed
        // (paletteCycleSpeed), and the warnings (the binding's build errors, a lossy texture with
        // its Fix, the colours that will not swap with Show)
        void drawShaderPaletteRows(ComponentType cpType, SceneProject* sceneProject, Entity entity, const std::string& shader,
                                   const ShaderManifest& manifest, const std::string& materialPrefix,
                                   const std::vector<std::string>& features, const ShaderUniformValues& params,
                                   const std::function<void()>& onValueChanged);
        // A submesh material's Shader row and manifest rows; true when the built-in PBR rows
        // apply (built-in Lit or a fork)
        bool drawMaterialShaderRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                    unsigned int submesh, const RowSettings& settingsMaterial);
        // A Light's Intensity row with its unit (Engine, Lux, Candela, Lumen by type; a change
        // converts the value so the light stays as bright), and its colour temperature rows (Use
        // Color Temperature, Temperature with the black body gradient and Unity's presets)
        void drawLightIntensityRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                    const RowSettings& settingsFloat);
        void drawLightTemperatureRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // The scene's Physical Light Exposure (EV100) row and its presets (Lighting settings)
        void drawPhysicalLightExposureRow(SceneProject* sceneProject);
        // A built-in Lit material's Advanced Surface rows (InspectorMaterialPbr.cpp): a header per
        // extended lobe with its checkbox, its values and maps, and the variant footer (its
        // codes, Compiling/Ready, extension maps n / 3, the maps left out)
        void drawMaterialAdvancedSurfaceRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                             unsigned int submesh, const RowSettings& settingsMaterial);
        // the value and map rows of one extended lobe under prefix ("submeshes[N].material.pbr."), into the current table
        void drawMaterialPbrLobeRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                     const std::string& prefix, PbrLobe lobe, const RowSettings& settingsMaterial);
        // A built-in Lit material's Vertex Color section (V1 R70): Use (Tint, Masks, Off), Tint's Alpha
        // Multiplies Opacity, the input each channel masks in Masks
        void drawMaterialVertexColorRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                         unsigned int submesh, const RowSettings& settingsMaterial);
        // the built-in Lit's Shading Model row (Standard / Hair: the hair lobe's enabled flag, one
        // undo step) and the hair rows while it is Hair, into the current table
        void drawMaterialShadingModelRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                          unsigned int submesh, const RowSettings& settingsMaterial);
        // A submesh material's Surface (blend, cull, depth write and test, depth offset, sort
        // priority) and Lighting rows; Auto shows what it resolves to
        // (and, with litRows, the built-in Lit's Shading Model)
        void drawMaterialSurfaceRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                     unsigned int submesh, const RowSettings& settingsMaterial, bool litRows);
        // UI/Points/LineRenderer blend mode, depth write, stencil and colour write rows, into the current table
        void drawComponentStateRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // ---- shader library phase 2 (docs/superpowers/specs/2026-10-10-shader-library-phase2-design.md)
        // The Stencil rows (the test, with Auto naming the rule it resolves to; ref, masks and
        // ops while it is explicit) and the Color Write row (Auto, or RGBA checkboxes) of a
        // material (prefix "submeshes[N].material."), its extra pass ("...extraPass.") or a
        // component (""), into the current table. resolveAuto: an entity's state with both on
        // Auto. An edit changes only what it names on each selected GameObject.
        // A Mesh's Property Overrides foldout (S94 F7, Unity's MaterialPropertyBlock): the
        // properties and textures of the shader its submesh draws with (the built-in Lit's Base
        // Color, Emission and Base Map), each with an Override toggle; the Mesh's (submesh -1,
        // read against submesh 0's shader) or one submesh's. Edits the first GameObject.
        void drawPropertyOverridesRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities, int submesh);
        // Blend Mode Custom's Src/Dst factor and Blend Op rows of a material or its extra pass
        // (prefix ends in '.'), shown while the first entity's blend mode is Custom
        void drawBlendFactorRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                 const std::string& prefix, bool custom, const RowSettings& settings);
        void drawStencilColorWriteRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                       const std::string& prefix, const std::function<RenderState(Entity)>& resolveAuto,
                                       const RowSettings& settings);
        // A submesh material's Extra pass section: its shader picker ("None" = no pass), its
        // manifest rows, order, render state, stencil and colour write
        void drawMaterialExtraPassRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                       unsigned int submesh, const RowSettings& settingsMaterial);
        // The Preset row of a submesh material: a menu of getMaterialPresets(), one applied to
        // every selected submesh as one undo step
        void drawMaterialPresetRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                   unsigned int submesh, const RowSettings& settingsMaterial);
        // Every row of a submesh's material (the Mesh component's, and a .material's in
        // drawMaterialAsset); onValueChanged runs after each edit
        void drawSubmeshMaterialRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                     int s, const std::function<void()>& onValueChanged);

        // Scene-level variant: edits a scene default shader property (e.g. "default_mesh_shader"),
        // used by every component of that type whose customShader is empty.
        void drawSceneShaderRow(SceneProject* sceneProject, ShaderType shaderType, const char* scenePropertyName, const char* label);
        // One default shader's table (its Shader row and status) and, when it is set, its
        // "<Shader> Properties" table of the scene's values every object using it inherits
        void drawSceneDefaultShader(SceneProject* sceneProject, ShaderType shaderType, const char* scenePropertyName, const char* label);

        // Ordered user post-process chain: per-pass enable, shader fork/pick, reorder
        // and remove. Uniform rows come from the fork's own u_fs_postParams block.
        void drawScenePostProcess(SceneProject* sceneProject);
        // A pass's resolved shader. The pool lookup takes a lock, so it is done once per
        // pass per frame and shared by the label column and the uniform rows.
        struct PostProcessShader {
            std::shared_ptr<ShaderRender> shader;
            CustomUniformBlock block; // u_fs_postParams, slot -1 when not declared
            bool buildFailed = false;
            // the shader's manifest (library shaders, forks keeping theirs): the members it
            // declares as @property rows show its labels, ranges and defaults
            std::shared_ptr<const ShaderManifest> manifest;
        };
        PostProcessShader resolvePostProcessShader(const PostProcessPass& pass);
        float getPostProcessLabelSize(const PostProcessShader& resolved, const PostProcessPass& pass);
        void drawPostProcessUniforms(uint32_t sceneId, const std::vector<PostProcessPass>& passes, size_t index,
                                     const PostProcessShader& resolved);
        // the user pass's own fields beyond shader, enabled and uniforms (InspectorPostProcessing.cpp)
        void drawPostProcessPassFields(SceneProject* sceneProject, const std::vector<PostProcessPass>& passes, size_t index);

        // The engine's post-processing (PostProcessingSettings, InspectorPostProcessing.cpp): effects
        // by group with enable checkboxes and cost tiers, presets, the estimated cost readout
        void drawScenePostProcessing(SceneProject* sceneProject);
        void drawPostProcessingFieldRow(SceneProject* sceneProject, const PostProcessingSettings& settings,
                                        const PostProcessingSettings::Field& field, const char* label,
                                        const std::string& help, bool indent);
        void drawPostProcessingCost(SceneProject* sceneProject, const PostProcessingSettings& settings);
        // Palette Quantize's Palette cell (S43 R36): the palette field (a built-in is copied into
        // the project), its swatches, "Baking..." while the renderer bakes its table, and the
        // warning when the effect is on without a palette
        void drawPostProcessingPaletteField(SceneProject* sceneProject, const PostProcessingSettings& settings);
        // Applies a preset as one undo step (a built-in palette it names copied in with it)
        void applyPostProcessingPreset(SceneProject* sceneProject, const PostProcessingPreset& preset);

        // ---- Fluid Simulation (InspectorFluid.cpp): Post-processing-style groups, presets, the
        // preview bar (FluidSystem::setPreview), the Scene view's Paint Dye toggle and the stats
        // readOnly: the property rows disabled, the preview bar and the stats still work
        void drawFluidSimulationComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities, bool readOnly);
        // InspectorVideo.cpp: the Video Player (Unity's order), its codec support per platform and
        // its playback in Play; the asset view of a video file (probe, platform matrix, fast start,
        // a preview)
        void drawVideoPlayerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities, bool readOnly);
        void drawVideoAsset(const std::filesystem::path& asset);
        // the asset preview's decoder goes once the asset is not shown any more
        void closeIdleVideoPreview();
        // why the fluid draws nothing (device, simulator error, no surface for Material)
        void drawFluidStatus(SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawFluidPreviewBar(SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawFluidStats(SceneProject* sceneProject, const std::vector<Entity>& entities);
        // a fluid row's label cell (prefab override marker, help tooltip, reset arrow; true when
        // the arrow is clicked), leaving the value cell current at full width
        bool fluidRowHeader(const std::string& property, const std::string& label, const std::string& help, bool defChanged, bool indent);
        // a value for every selected fluid: merged while the widget is held, else one step
        template<typename T>
        void commitFluidProperty(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& property,
                                 const T& value, bool merge);
        // a FluidPreset's fields on every selected fluid, one undo step
        void applyFluidPreset(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& presetId);

        // Commits a planned fork as one undoable step and opens the new .vert/.frag in the
        // code editor. Alerts instead when the plan is invalid or the files cannot be written.
        void commitShaderFork(uint32_t sceneId, std::unique_ptr<ForkShaderCmd> forkCmd);

        // Interaction core shared by the entity and scene shader rows; draws into the current
        // table value cell. setShader issues the undoable command; onFork opens the modal
        // that selects the destination and exact shader name before files are written.
        // idSuffix uniquifies ImGui IDs and the edit-files popup within the window.
        void drawShaderRowContents(const std::string& currentShader,
                                   const std::function<void(const std::string&)>& setShader,
                                   const std::function<void()>& onFork,
                                   const std::string& idSuffix);
        void drawShaderFilesPopup(const std::string& popupName, const std::function<void(const std::string&)>& setShader, const std::string& currentVert, const std::string& currentFrag);
        // ---- the default Inspector (InspectorWindow/InspectorDefault.cpp, docs/specs/S08-reflection.md R10)
        // A component's own drawer, null when its reflection table draws it
        using ComponentDrawer = void (InspectorWindow::*)(ComponentType, SceneProject*, std::vector<Entity>);
        static ComponentDrawer componentDrawer(ComponentType cpType);
        // the rows of a component's table in its Inspector order, groups under their headings
        void drawDefaultComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // a struct field as a foldout of its members; an array field as a foldout of its elements
        // with move, remove and add buttons (ReflectedValueCmd)
        void drawDefaultStruct(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                               const reflect::FieldDesc& field, const std::string& path, const RowSettings& base);
        void drawDefaultArray(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                              const reflect::FieldDesc& field, const std::string& path, const RowSettings& base);
        // what a component drawn by default shows after its rows (a warning)
        void drawDefaultComponentNotes(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // Launch Pads and effectors (InspectorPhysicsVolumes.cpp, docs/specs/physics-gameplay-volumes.md R27)
        void drawPhysicsVolumeNotes(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);

        void drawTransform(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawMeshComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawMeshComponentFields(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the morph target weights of a mesh with blend shapes (names from its model)
        void drawBlendShapes(SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawModelComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the Model's Rig foldout (anim-retarget 9): Animation Type, the Avatar's status, Configure
        // Avatar..., human scale (InspectorModelRig.cpp)
        void drawModelRig(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        void drawUIComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the Text Mesh section (S107 R19): its box and scale, the world size in metres, and the rows of
        // its renderer, which has no Canvas Renderer header of its own on a Text Mesh (D1a T14)
        void drawTextMeshComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawInputFieldComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawOnScreenStickComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawOnScreenButtonComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // Unity's Button: Interactable, then the reflected rows by transition and navigation mode,
        // Visualize and the state while playing (InspectorButton.cpp)
        void drawButtonComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawTouchAreaComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawTextEffectComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the Title Art Renderer (InspectorTitleArtRenderer.cpp, S81 R60-R62, §6.4)
        void drawTitleArtRendererComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // S94 F49: InspectorSpriteSkin.cpp
        void drawSpriteSkinComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSpringBonesNotes(SceneProject* sceneProject, Entity entity);
        void drawLayoutGroupComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawCanvasGroupComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the Pixel Perfect Camera (InspectorPixelArt.cpp, S41)
        void drawPixelPerfectCameraComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // 2D sorting and Sprite Batch (InspectorSorting.cpp, S52 R31-R33): a renderer's "Sorting
        // Layer" (the project's layers, then Add Sorting Layer...) and "Order in Layer" rows, inside
        // a table begun by the caller; cpType is the component holding the two fields
        void drawSortingRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawSortingGroupComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSpriteBatchComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // S106 R123 (InspectorLevelCheck.cpp): the Check Level button of the Level, Level World and
        // Grid Inspectors (the default rules, findings in the Console)
        void drawLevelCheckButton(SceneProject* sceneProject, const std::vector<Entity>& entities);
        std::vector<std::string> sortingLayerNames;
        std::vector<EnumEntry> sortingLayerEntries;
        // S48 (InspectorPixelFx.cpp): Pose Frame Rate's combo row (inside a table) and the Camera
        // Shaker's Pixel Snap and Tick Rate rows
        void drawPoseFrameRateRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities, float current);
        void drawShakerPixelRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // "Inherited alpha 0.25 · not interactable · click-through (Canvas Group: Panel)" and a
        // Select button, when the entity is under a Canvas Group
        void drawCanvasGroupInheritedLine(SceneProject* sceneProject, Entity entity);
        void drawSafeAreaComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawAudioSnapshotComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawImageComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // a sheet sprite's frame, Open in Aseprite, slice colliders, sprite properties (S44)
        void drawSheetSpriteSection(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        // S45 (InspectorSpriteSheet.cpp): the frame picker, Native Size, the Slicer writing a
        // texture's Sprite Mode, the legacy frames' Convert to Sprite Sheet
        void drawSheetFramePicker(ComponentType cpType, SceneProject* sceneProject, Entity entity, const SpriteSheetData& sheet);
        void drawSpriteNativeSize(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        void openSpriteSlicer(ComponentType cpType, SceneProject* sceneProject, Entity entity, const std::string& texture);
        void drawLegacyFramesHeader(ComponentType cpType, SceneProject* sceneProject, Entity entity);
        SheetPreviewTextures sheetThumbnails;
        char sheetFrameSearch[96] = "";
        std::string legacyConvertError;
        void drawSpriteComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawTilemapComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawTerrainQualitySection(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // grid tilemaps (S50), at the end of InspectorWindow.cpp: a unit of their own would include the Mesh component once more
        void drawGridComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawTilemapLayerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // S106 R111 (InspectorTilemapRules.cpp): Tile Rules, Rule Layer, Value Source, Enabled Groups,
        // Runtime Rules and Generated Tiles, the rows that apply to the layer's kind, in its table;
        // then (one layer) the Edit Rules and Refresh buttons
        void drawTilemapLayerRulesRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities, const RowSettings& base);
        void drawTilemapLayerRulesButtons(SceneProject* sceneProject, Entity layer);
        void drawTilemapConvertSection(SceneProject* sceneProject, Entity entity);
        void drawTerrainComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // S106 Levels (InspectorLevels.cpp): the reflected rows, then the neighbours and Create Level
        void drawLevelComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLevelWorldComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // T6 R65 (InspectorVoxels.cpp)
        void drawVoxelVolumeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // V1 R100 (vertexcolor/VertexColorInspector.cpp): the component, and the Paint Vertex Colors
        // entry of the Model and Mesh Inspectors
        void drawVertexColorsComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawPaintVertexColorsButton(SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawLightComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the light's Shadows section (InspectorShadows.cpp), and its pieces
        void drawLightShadows(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // S105 (InspectorLighting.cpp): a Mixed light's bake status line and its Bake button (R65), and a
        // contributor's lightmap UV help box with its Fix (R67)
        void drawLightBakeStatus(SceneProject* sceneProject, Entity entity);
        void drawMeshLightmapHelp(SceneProject* sceneProject, Entity entity);
        // docs/specs/baked-probes-and-indirect.md R50: a Baked Reflection Probe's status and its Bake
        void drawBakedReflectionProbeStatus(SceneProject* sceneProject, Entity entity);
        void drawShadowSplitBar(SceneProject* sceneProject, std::vector<Entity> entities, const LightComponent& light);
        // the scene's Shadows settings (Quality, distance, fade, blend, the effective tier)
        void drawSceneShadows(SceneProject* sceneProject);
        void drawShadowCaster2DComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // Cast Shadows, the capsule list (up to 8) and Fit To Skeleton, each an undo step
        void drawCapsuleShadowCasterComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawFogComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // ---- Fog Profiles (InspectorFogProfiles.cpp, docs/specs/S101-vapor.md R23-R27)
        // (shared: the state's type stays out of this header)
        std::shared_ptr<InspectorFogState> fogState;
        InspectorFogState& fogProfileState();
        // the Profile row of a Fog or Fog Zone: the asset field and its menu (built-ins, the
        // project's profiles, None), Used by N, New, Duplicate and Unlink; then, on a Fog, the
        // Effective look line (R25)
        void drawFogProfileRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // which profile the Fog rows that follow route to (ticked rows edit it, R24), read
        // once per Fog drawn
        void beginFogLookRows(SceneProject* sceneProject, const std::vector<Entity>& entities);
        // a look row of a Fog: the Fog's own value (propertyRow), or while linked a leading
        // "Set by profile" checkbox and, ticked, the profile's value; the effective value in its
        // tooltip when another layer changes it (R25)
        void fogLookRow(FogField field, RowPropertyType type, const std::string& label, SceneProject* sceneProject,
                        const std::vector<Entity>& entities, RowSettings settings = RowSettings());
        // the All / None buttons for the look rows drawn since the last call, while linked
        void drawFogLookSectionButtons(SceneProject* sceneProject, const char* id);
        // a Fog Zone: its shape rows, the Profile row, its profile's set fields and Add Field (R27)
        void drawFogZoneComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // a .fogprofile picked in the Project window (R26)
        void drawFogProfileAsset(const std::filesystem::path& asset);
        // ---- Presets (InspectorPresets.cpp, docs/specs/scene-check-presets-build-content.md R24)
        // the component header's Presets popup: the type's presets (a click applies one, one undo
        // step), Save Current To..., Add to Default
        void drawComponentPresetsPopup(const char* popupId, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                       ComponentType cpType, bool readOnly);
        // a .preset picked in the Project window: its component, an Include box per property (one
        // undo step each), Apply to Selection, Update From Selection, Set as Default
        void drawPresetAsset(const std::filesystem::path& asset);
        char presetSaveName[128] = {};
        std::string presetNotice;
        // a profile edit's undo step, merging until the edit ends
        void pushFogProfileCommand(CommandHistory* history, Command* command, bool commit);
        Command* fogProfileEditCmd = nullptr;
        // ---- Post-processing Volumes (InspectorPostProcessingVolumes.cpp, docs/specs/scene-rendering-controls.md R9, R10)
        std::shared_ptr<InspectorPostVolumeState> postState;
        InspectorPostVolumeState& postVolumeState();
        // Mode, Size, Blend Distance, Priority, Weight, the Profile row, the profile's ticked
        // fields and Add Field, the R3 / R6 warnings and the weight now (R9)
        void drawPostProcessingVolumeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the asset field and its menu (presets, Looks, the project's profiles, None), Used by N,
        // New, Clone and Unlink (LinkPostProcessingProfileCmd)
        void drawPostProcessingProfileRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // a .postprofile picked in the Project window (R10); edits through pushFogProfileCommand
        void drawPostProcessingProfileAsset(const std::filesystem::path& asset);
        // drawn by the next propertyHeader before the row's label (the Fog's Set by profile box)
        std::function<void()> propertyLabelPrefix;
        // shown by the next propertyHeader while its label is hovered (a script property's `tooltip`, S106 R115)
        std::string propertyLabelTooltip;
        // the atmosphere's diagnostics about entity (docs/specs/S101-vapor.md R28), as help boxes;
        // volumeSetup adds the scene's and the Fog's reasons a Local Volumetric Fog does not show;
        // tableRow puts them in a row of their own under the open table's values
        void drawAtmosphereDiagnostics(SceneProject* sceneProject, Entity entity, bool volumeSetup, bool tableRow = false);
        void drawVolumetricCloudsComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the Presets menu of a Fog or Volumetric Clouds: a pick applies it as one undo step
        void drawAtmospherePresetsMenu(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                       const std::vector<AtmospherePreset>& presets, const char* current);
        // a foldout of a component's rows (an ImGui tree node, open by default)
        bool beginFoldout(const char* label);
        void endFoldout();
        // ImGui::SeparatorText that also names the group of the rows below it (the layout)
        void separatorText(const char* label);

        // ---- the layout of the frame being drawn (get_inspector_layout)
        InspectorLayout layoutDrawing;
        InspectorLayout layoutLast;
        // set while a component's body draws: its rows go into the layout
        bool layoutRecording = false;
        ComponentType layoutComponent = ComponentType::Transform;
        // the group headings open around the row being drawn: the component's separator, then
        // each foldout (a separator inside a foldout renames that level)
        std::vector<std::string> layoutGroups;
        void beginLayoutComponent(ComponentType cpType);
        void endLayoutComponent();
        void recordLayoutRow(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label,
                             SceneProject* sceneProject, const std::vector<Entity>& entities, bool visible = true);
        void drawReflectionProbeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawUIDocumentComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // its table's rows, then a bitmap font's Pixel Font rows (S51 R22, InspectorPixelFont.cpp)
        void drawTextComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawTextAnchor(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // game-ui-localization.md R32 (InspectorLocalization.cpp): Text's Localization Key with its
        // picker and missing badge; a UI Document's read-only Localization foldout in Play
        void drawTextLocalizationRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawUIDocumentLocalization(SceneProject* sceneProject, Entity entity);
        std::vector<std::pair<std::string, std::string>> localizationKeys;     // the picker's keys and source texts
        char localizationKeySearch[64] = {0};
        void drawPoseAnimatorComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawCameraComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawAudioComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSkyboxComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawParticleSystemComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawParticleExposedValues(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                       const particles::ParticleEffectDocument& document);
        void drawParticleCollisionPlanes(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        // the Path and the Skinned Mesh Renderer the effect reads (docs/specs/particle-limits-paths-skinned-shape.md R22, R23)
        void drawParticleBindings(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                  const particles::ParticleEffectDocument& document);
        void drawForceFieldComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // a particle edit's undo step, merging until the edit ends (InspectorParticles.cpp)
        void pushParticleCommand(CommandHistory* history, Command* command, bool commit);
        Command* particleEditCmd = nullptr;
        // a .particles asset picked in the Project window, shown until the GameObject selection
        // changes (Unity: the newest selection is what the Inspector shows)
        std::string inspectedParticleAsset;
        std::string lastProjectParticleFile;
        uint32_t inspectedParticleScene = 0;
        std::vector<Entity> inspectedParticleSelection;
        ParticlePreviewRender particleAssetPreview;
        bool updateInspectedParticleAsset(SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawParticleAssetInspector();
        // the curve and gradient fields whose keys are open, by field path
        std::set<std::string> particleExpanded;
        void drawLineRendererComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // Line and Trail Renderers (InspectorLinesTrails.cpp)
        void drawLineSegmentsList(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLinePositionsList(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLineRibbonRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities, bool hairline, bool gradient);
        void drawLineTextureRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities);
        void drawTrailRendererComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawPolygonComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawMeshPolygonComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawPointsComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawInstancedMeshComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawScriptComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawScriptPropertyAttributes(const ScriptProperty& prop);
        void drawRigidbody2DComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawRigidbodyComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawJoint2DComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawCharacterController2DComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawCharacterControllerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawWaterVolumeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawWaterExcluderComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawWaterWakeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the table's rows, then in Play its read-only State, Reason and Focus Distance
        void drawSimulationCullingComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // editor/dialogue/DialogueRunnerInspector.cpp (dialogue-graphs.md R24): the rows, Open and the
        // Start Entry list; in Play the state, the current node and Advance / option buttons
        void drawDialogueRunnerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawBuoyancyComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // InspectorVehicle.cpp (S96)
        void drawWheelColliderComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawVehicleDrivetrainComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // InspectorSplines.cpp (S18)
        void drawSplineComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSplineExtrudeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSplineInstantiateComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSplineAnimateComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // the last spline terrain bake's or Bake to GameObjects' message
        std::string splineBakeMessage;
        void drawJoint3DComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // navigation (InspectorNavigation.cpp)
        void drawNavMeshSurfaceComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawNavMeshAgentComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawNavMeshObstacleComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawNavMeshLinkComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawNavMeshModifierComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawNavGridComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void navAreaMaskRow(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject,
                            std::vector<Entity> entities, const char* help);
        void drawRagdollComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawActionComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawPositionTweenComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawRotationTweenComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawScaleTweenComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawColorTweenComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawAlphaTweenComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawSpriteAnimationComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawAnimationComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawKeyframeTracksComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        // onRemoveValue/onAddValue let the caller add companion property commands
        // (same undo step) when an entry is deleted or appended, e.g. keyframe
        // easings or cubic-spline tangents
        template<typename Component, typename ValueType>
        void drawTrackValues(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities, RowPropertyType rowType, const ValueType& defaultNewValue, const char* idPrefix, std::vector<ValueType> Component::*memberPtr, const char* propertyName,
                             const std::function<void(MultiPropertyCmd*, Entity, Component*, size_t)>& onRemoveValue = nullptr,
                             const std::function<void(MultiPropertyCmd*, Entity, Component*)>& onAddValue = nullptr);
        void drawTranslateTracksComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawRotateTracksComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawScaleTracksComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawMorphTracksComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLatticeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLatticeModifierComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLatticeFollowerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);
        void drawLatticeTracksComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities);

    public:
        // a dropdown's entries from an enum table (its labels, in its Inspector order)
        static std::vector<EnumEntry>* enumEntries(const reflect::EnumDesc& desc, uint64_t mask = 0);
        // the power-of-two sizes of a size slider (shadow maps, probes)
        static std::vector<int> powerOfTwoSizes;

        // the commands soundEvent.audition and soundEvent.matchLevels, on the inspected .soundevent
        void requestSoundEventAudition();
        void requestSoundEventMatchLevels();
        // soundEvent.playAsMusic: the inspected event through the music system (S39 R18), or stops it
        void requestSoundEventPlayAsMusic();
        // the command audioClip.detectTempo, on the inspected audio file (InspectorAudioClip.cpp)
        void requestAudioClipDetectTempo();

        static constexpr const char* WINDOW_NAME = "Inspector";

        InspectorWindow(Project* project);

        void setSceneWindow(SceneWindow* sceneWindow);

        void show();
        void stopTransientPreviews();
        void clearSceneState(uint32_t sceneId);
        void flushDirtyMaterialsForScene(uint32_t sceneId);
        void setOpen(bool open);
        bool isOpen() const;
        void focusNameInput();
        // opened if closed, and focused on its next draw
        void requestFocus();
        // the Inspector drew a .material or a .particles this frame or the last: the edit keys
        // and undo are the project's, not the selected GameObject's
        bool showsProjectAsset() const;
        // the Project window opened the .particles it has selected: the Inspector takes it again
        // even if the same file was picked before
        void showPickedParticleAgain() { lastProjectParticleFile.clear(); }
        // the project closes: the .material view and its scene go, what it held written first
        void resetMaterialAsset();
        // Component > Add... (main menu): opens the Add Component dialog for the selection
        void requestAddComponent();
        // Add Component's own path (the Search palette's components): one undo step per
        // GameObject of the selection; false with *why when it cannot be added to all of them
        bool canAddComponentToSelection(ComponentType type);
        bool addComponentToSelection(ComponentType type, std::string* why = nullptr);
        // Add Component > Audio Low Pass Filter and its siblings: the effect on each selected GameObject's
        // Audio Source, the source added where there is none (S97 REQ-5; InspectorAudioEffects.cpp)
        bool addAudioEffectToSelection(const std::string& effect, std::string* why = nullptr);
        // true once after Add Tag... or Add Layer...: the App opens Project Settings on Tags and Layers
        bool consumeTagsAndLayersRequest();
        // true once after a link popup's "Shader Globals...": the App opens Project Settings on Graphics
        bool consumeShaderGlobalsRequest();

        // ---- Record sources (animation clips 9.R5; the rows and the window test hook call them) ----

        // A Transform position / rotation / scale row edit of `entities` (`valueOf`: an entity's
        // new value, x y z or rotation x y z w): when Record claims the channel for some of them,
        // the claimed ones are recorded (live value + key at the playhead, one merge key until the
        // row is let go: finishRecordRow) and the others stay as they are; false: Record does not
        // take it (the row builds its PropertyCmd)
        bool recordRowEdit(SceneProject* sceneProject, ComponentType cpType, const std::string& id,
                           const std::vector<Entity>& entities, const std::function<std::vector<float>(Entity)>& valueOf);
        // the row was let go (deactivated): its record gesture ends
        void finishRecordRow();
        // anim-properties: the animatable property a row edits on `entity` (a component's Catalog
        // property, "enabled", a Lua script's "scripts[N].<field>"), empty when none
        ClipPropertyKey rowPropertyKey(SceneProject* sceneProject, Entity entity, ComponentType cpType, const std::string& id) const;
        // a row's command of an animatable property: recorded (its values keyed at the playhead
        // and previewed, no scene step) when Record claims it for some entities, which deletes it
        // (cmd is cleared); else added to the scene's history
        void submitRowCommand(SceneProject* sceneProject, ComponentType cpType, const std::string& id);
        bool recordPropertyCommand(SceneProject* sceneProject, ComponentType cpType, const std::string& id, Command* command);
        // a checkbox of a property (GameObject active, a component's enabled) set to `value`:
        // recorded for the claimed entities when Record claims it, false when it does not
        bool recordPropertyToggle(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType cpType,
                                  const ClipPropertyKey& key, bool value);
        // The Blend Shapes rows (MeshComponent morph weights): weight `index` of `entities` set to
        // `value`; recorded when Record claims the channel, else one scene step per drag (the
        // command notifies the channel write listeners); finishMorphEdit when the slider is let go
        bool setMorphWeight(SceneProject* sceneProject, const std::vector<Entity>& entities, int index, float value);
        void finishMorphEdit();
        // The rows of the last frame the Inspector was drawn (get_inspector_layout)
        const InspectorLayout& getLastLayout() const;
        // "Float", "Color3L"...: the widget a row draws
        static const char* rowPropertyTypeName(RowPropertyType type);
        // The selection's values of a property differ (lanes of vectors and colours compared
        // one by one, floats within 1e-4, as the rows show them)
        static bool propertyValuesDiffer(SceneProject* sceneProject, ComponentType cpType, const std::string& id, const std::vector<Entity>& entities);
    private:
        bool addComponentRequested = false;
    };

}
