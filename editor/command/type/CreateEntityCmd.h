// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <memory>
#include <vector>

#include "command/Command.h"
#include "command/CommandNames.h"
#include "command/PlayChangeReview.h"
#include "Project.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <any>
#include <functional>

namespace jasperengine{
    // component/SliderComponent.h
    enum class SliderDirection;
}

namespace jasperengine::editor{

    enum class EntityCreationType{
        EMPTY,
        GAMEOBJECT,
        BOX,
        PLANE,
        WALL,
        MIRROR,
        SPHERE,
        CYLINDER,
        CAPSULE,
        TORUS,
        IMAGE,
        SPRITE,
        TILEMAP,
        // grid tilemaps (S50): a Grid, and a Tilemap Layer (with the Mesh it draws as)
        TILEMAP_GRID,
        TILEMAP_LAYER,
        TEXT,
        BUTTON,
        SCROLLBAR,
        PROGRESSBAR,
        INPUT_FIELD,
        // ui-multitouch: on-screen controls (the stick in Joystick Pack's three modes)
        ONSCREEN_STICK_FIXED,
        ONSCREEN_STICK_FLOATING,
        ONSCREEN_STICK_DYNAMIC,
        ONSCREEN_BUTTON,
        TOUCH_AREA,
        PANEL,
        POLYGON,
        LAYOUT_GROUP,
        CANVAS_GROUP,
        POINT_LIGHT,
        DIRECTIONAL_LIGHT,
        SPOT_LIGHT,
        POINT_LIGHT_2D,
        SHADOW_CASTER_2D,
        JOINT2D,
        JOINT3D,
        RIGIDBODY2D,
        RIGIDBODY,
        SKYBOX,
        FOG,
        CAMERA,
        AUDIO_SOURCE,
        AUDIO_SOURCE_3D,
        ANIMATION,
        SPRITE_ANIMATION,
        POSITION_TWEEN,
        ROTATION_TWEEN,
        SCALE_TWEEN,
        COLOR_TWEEN,
        ALPHA_TWEEN,
        TRANSLATE_TRACKS,
        ROTATE_TRACKS,
        SCALE_TRACKS,
        MORPH_TRACKS,
        LATTICE_TRACKS,
        MODEL,
        // a version 2 Particle System on its own GameObject (Unity's: the default quad renderer)
        PARTICLE_SYSTEM,
        FORCE_FIELD,
        // a Particle System in UI units under a UI element (unscaled time, local space, the soft
        // image): its particles drawn in canvas order, clipped by panels
        UI_PARTICLE_SYSTEM,
        POINTS,
        LINE_RENDERER,
        TRAIL_RENDERER,
        MESH_POLYGON,
        TERRAIN,
        REFLECTION_PROBE,
        UI_DOCUMENT,
        WATER,
        FLUID_SIMULATION,
        // a Video Player into its render texture (video|<entity>), and one on the main
        // camera's far plane (a looping background)
        VIDEO_PLAYER,
        VIDEO_BACKGROUND,
        // a unit lattice (Transform + LatticeComponent); the menus create one through
        // LatticeEditorOps::createLattice, which fits and binds it around the selection
        LATTICE,
        LOCAL_VOLUMETRIC_FOG,
        VOLUMETRIC_CLOUDS,
        // a Decal Projector and the Mesh it draws (docs/specs/decal-projector.md)
        DECAL_PROJECTOR,
        // GameObject › Spline (S18 R23): a spline configured by its preset (SplinePresets).
        // SPLINE_DRAW is an empty spline the Draw Spline tool starts on.
        SPLINE_EMPTY,
        SPLINE_DRAW,
        SPLINE_ROAD,
        SPLINE_PATH,
        SPLINE_WALL,
        SPLINE_FENCE,
        SPLINE_RIVER,
        SPLINE_LAKE,
        SPLINE_CIRCLE,
        SPLINE_SQUARE,
        SPLINE_EDGE_2D,
        SPLINE_FILL_2D,
        SPLINE_CIRCLE_2D,
        // not a GameObject: the Hierarchy's "3D Object > Ragdoll..." opens the wizard on the selection
        RAGDOLL_WIZARD,
        // a full-stretch RectTransform the Safe Area component drives (GameObject > UI > Safe Area)
        SAFE_AREA,
        // an Image pinned over a world target with an Arrow child (GameObject > UI > World Marker;
        // indicators-camera-avoidance-stick-response R8)
        WORLD_MARKER,
        // the legacy action timeline's sound (S40 R17, R18): an action with an AudioSource that plays
        // a clip or a Sound Event, and a Mixer Snapshot action
        AUDIO_ACTION,
        SOUND_EVENT_ACTION,
        MIXER_SNAPSHOT_ACTION,
        // GameObject › Effects › Pixel › <preset> (S49 R20): a Particle System with a pixel
        // preset inline; the Hierarchy makes it (a PARTICLE_SYSTEM with the preset's effect)
        PIXEL_PARTICLE_SYSTEM,
        // GameObject > 2D Object > Sprite Batch (S52 R10): a Sprite with a Sprite Batch
        SPRITE_BATCH,
        // a Text in the built-in pixel font at x1 (S51 R25)
        TEXT_PIXEL,
        // a Voxel Volume; the Hierarchy's row opens its dialog (T6 R59), which makes it with its file
        VOXEL_VOLUME,
        // a Terrain World: the Hierarchy's row opens Create Terrain World (T4 R40), which makes it with its folder
        TERRAIN_WORLD,
        // GameObject > UI > Title Art and 2D Object > Title Art (S81 R6): an Image or a Sprite with a
        // Title Art Renderer (setTitleArt: its asset, at the bake's native size)
        TITLE_ART_UI,
        TITLE_ART_SPRITE,
        // not a GameObject: the Hierarchy's "3D Object > Vehicle..." makes the rig (VehicleRig.h, S96)
        VEHICLE_RIG,
        // GameObject > Light > Area Light (S99 R38): a 1 m x 1 m Rectangle facing down
        AREA_LIGHT,
        // GameObject > Effects > Fog Zone (docs/specs/S101-vapor.md R27): a Transform and a Fog Zone
        FOG_ZONE,
        // GameObject > 3D Object > Cone and Quad: a cone 1 across and 1 high, and Unity's Quad
        // (1 x 1, upright, facing +Z)
        CONE,
        QUAD,
        // GameObject > Light > Presets > <preset> (docs/specs/S105-baked-dynamic-lighting.md R71): the
        // preset's Point light; the Hierarchy makes it (LightPresetCmd::create, a POINT_LIGHT)
        LIGHT_PRESET,
        // a Light Probe Group box (docs/specs/baked-probes-and-indirect.md R11, R53)
        LIGHT_PROBE_GROUP,
        // GameObject > 2D Object > Level, Level World, Object Layer (S106 R117): a Transform and the
        // component (a Level in the scene's least used palette colour, R108)
        LEVEL,
        LEVEL_WORLD,
        OBJECT_LAYER,
        // GameObject > Effects > Visual Effect, or a .vfx dropped in the Scene view or the Hierarchy
        // (VFX R24): a Transform and a Visual Effect (setVisualEffect: the effect it plays)
        VISUAL_EFFECT,
        // GameObject > Effects > Post-processing Volume (docs/specs/scene-rendering-controls.md R9): a
        // Transform and a Global Post-processing Volume
        POST_PROCESSING_VOLUME,
        // GameObject > UI > Slider (docs/specs/ui-slider.md): a Slider and the children Unity's makes
        SLIDER,
        // GameObject > 3D Object > Text (docs/specs/S107-text-mesh.md R13, R18): a Text Mesh, its Text
        // and renderer, no RectTransform; "Text", anchored and aligned on the centre
        TEXT_3D,
        // not a kind: the number of them, kept last so a loop over every kind reaches a new one
        // (CreateEntityCmdTest holds each kind's Mesh to the submesh count it loads with)
        COUNT
    };

    class CreateEntityCmd: public Command{

    public:
        // the placeholder size of a Sprite created without an image (pixels each way): what
        // pixelart::firstSpriteImage reads as "never sized"
        static constexpr unsigned int NEW_SPRITE_SIZE = 100;

    private:
        struct ChildEntityData{
            Entity entity = NULL_ENTITY;
            Entity parent = NULL_ENTITY;
        };

        Project* project;
        uint32_t sceneId;
        std::string entityName;

        Entity entity;
        std::vector<ChildEntityData> childEntities;
        Entity parent;
        EntityCreationType type;
        bool addToPrefab;
        bool quiet = false;
        bool wasModified;
        bool wasMainCamera;
        // WATER: the library:underwater pass it added to the scene's post-processing (-1: none)
        int addedUnderwaterPass = -1;
        // TITLE_ART_*: the .titleart it shows (project-relative), and the step's name when set
        std::string titleArtPath;
        // VISUAL_EFFECT: the .vfx it plays (assets-relative), "" for none
        std::string visualEffectPath;
        // SLIDER: its direction, which lays its children out (a vertical one is turned)
        SliderDirection sliderDirection{};
        std::string description;

        // the Preset Manager's default presets of the components it makes (scene-check-presets-build-
        // content R11): resolved at the first execute, applied before the type's own settings
        bool applyDefaultPresets = false;
        bool presetsResolved = false;
        std::vector<std::unique_ptr<Command>> presetApplies;

        // Component type -> property name -> property setter function
        std::unordered_map<ComponentType, std::unordered_map<std::string, std::function<void(Entity)>>> propertySetters;
        uint64_t updateFlags;

    public:
        CreateEntityCmd(Project* project, uint32_t sceneId, std::string entityName, bool addToPrefab = false);
        CreateEntityCmd(Project* project, uint32_t sceneId, std::string entityName, EntityCreationType type, bool addToPrefab = false);
        CreateEntityCmd(Project* project, uint32_t sceneId, std::string entityName, EntityCreationType type, Entity parent, bool addToPrefab = false);

        bool execute() override;
        void undo() override;

        // "Create Cube": the name it got (or the name set with setDescription)
        std::string describe() const override { return description.empty() ? "Create " + entityName : description; }
        const char* typeName() const override { return "CreateEntityCmd"; }
        // The GameObject as it is now, pasted back with its id
        void collectKeepCommands(KeepContext& context) const override { context.addCreated(entity); }
        size_t memoryBytes() const override {
            return sizeof(*this) + entityName.size() + childEntities.capacity() * sizeof(ChildEntityData);
        }
        uint32_t getSceneId() const { return sceneId; }
        Entity getParent() const { return parent; }


        Entity getEntity();
        // GameObject > Create and create_entity: the components it makes get their default presets
        void setApplyDefaultPresets(bool apply) { applyDefaultPresets = apply; }
        size_t appliedPresetCount() const { return presetApplies.size(); }

        // Before the first execute: the id the GameObject gets (MCP create_entity id), as a redo
        // gets its first one; a taken id gives a new one
        void setEntity(Entity id) { entity = id; }

        // Skips the selection change, scene focus and log line, for brush-rate creation
        void setQuiet(bool quiet);
        // TITLE_ART_*: the title it shows; the step is "Create Title Art (<stem>)" (S81 R6)
        void setTitleArt(const std::string& projectRelativePath);
        void setDescription(const std::string& text) { description = text; }
        // VISUAL_EFFECT: the effect it plays; the step is "Create Visual Effect (<stem>)"
        void setVisualEffect(const std::string& assetsRelativePath);
        // SLIDER: made along this direction (Left To Right by default)
        void setSliderDirection(SliderDirection direction) { sliderDirection = direction; }

        template<typename T>
        void addProperty(ComponentType componentType, const std::string& propertyName, T value) {
            Scene* scene = project->getScene(sceneId)->scene;

            auto properties = Catalog::getProperties(componentType, nullptr);
            auto it = properties.find(propertyName);
            if (it != properties.end()) {
                this->updateFlags |= it->second.updateFlags;
            }

            propertySetters[componentType][propertyName] = [value, scene, propertyName, componentType](Entity entity) {
                // (a write: a new Sprite stores no submeshes[0] before its first build)
                T* valueRef = Catalog::getPropertyRef<T>(scene, entity, componentType, propertyName, true);
                if (valueRef != nullptr) {
                    *valueRef = value;
                }
            };
        }
    };

}
