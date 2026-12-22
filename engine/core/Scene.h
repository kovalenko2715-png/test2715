// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SCENE_H
#define SCENE_H

#include "Entity.h"
#include "SubSystem.h"
#include "EntityRegistry.h"
#include "SystemScheduler.h"
#include "Export.h"
#include "SceneSettings.h"
#include "render/shadow/ShadowTiers.h"
#include "render/Render.h"
#include "math/Vector2.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>


namespace jasperengine{

    class Camera;
    class SceneBvh;
    class BakedLightingRuntime;
    class DebugDrawState;

    // LightState, ShadowQuality and SceneColorScale live in SceneSettings.h (they are scene-setting types).

    enum class UIEventState {
        NOT_SET,
        ENABLED,
        DISABLED
    };

    class JASPERENGINE_API Scene : public EntityRegistry {
    private:

        Entity camera;
        Entity defaultCamera;

        // All persistent scene configuration lives here (defaults from SceneSettings). The
        // public getters/setters below delegate to it, keeping the side effects (shader
        // reloads) and color-space conversions that can't live in a plain-data struct.
        // Gravity's live value stays in PhysicsSystem; settings.gravity* is only the default.
        SceneSettings settings;
        // the Scene view's shadow debug view: editor state, not a setting (never saved)
        ShadowDebugView shadowDebugView = ShadowDebugView::NONE;

        // which bones Animators must write and which skins they own changed (an outfit put on or
        // taken off, a Spring Bones chain bound): never saved (skeleton-sharing-spring-bones-variations D2)
        uint64_t rigInputsRevision = 1;

        // the scene clock (getSceneTime), never saved
        double sceneTime = 0.0;
        bool sceneTimePaused = false;
        // the light effects' clock in the editor's edit mode (getLightEffectsTime), never saved
        bool lightEffectsEditMode = false;
        bool lightEffectsPreview = false;
        double lightEffectsPreviewTime = 0.0;

        UIEventState uiEventState;

        // the Canvas Scaler's last result (updateCanvasScale)
        CanvasScalerResult canvasScale;

        std::vector<std::pair<std::string, std::shared_ptr<SubSystem>>> systems;
        // runs the systems' phases (the SubSystems' and the system functions)
        SystemScheduler scheduler;

        // Alive from construction to the start of the destructor (see getLifetime)
        std::shared_ptr<char> lifetime;
        bool tearingDown = false;
        uint32_t unloadCount = 0;
        // the render context its systems last loaded in (SystemRender::getContextId; 0 before any
        // load), and whether a view loss released them since (read by the thread a view loss runs on)
        std::atomic<uint64_t> gpuContext{0};
        std::atomic<bool> gpuReleased{false};

        void init();
        Entity createDefaultCamera();
        // the SubSystem's FixedUpdate, Update and Draw entries in the scheduler
        void scheduleSubSystem(const std::string& name, SubSystem* system, const SystemDescriptor& descriptor);
        // the change tick at the end of the last frames (Removed<T> trimming without a gate)
        Tick frameEndTicks[2] = {0, 0};

        // the picking BVH, made by the first query (getPickBvh); until then the hooks below
        // cost one pointer test
        std::unique_ptr<SceneBvh> pickBvh;
        // the scene's baked lighting (S105), made when data is first handed to it
        std::unique_ptr<BakedLightingRuntime> bakedLightingRuntime;
        // Debug Draw's shapes (debug/DebugDraw.h), made by the first shape drawn into the scene
        std::unique_ptr<DebugDrawState> debugDrawState;
        void notifyPickStructure(Signature components);
        void notifyPickDirty(Entity entity);

    protected:

        // The add/remove hooks go only to the systems that handle the type (declareHookType)
        void onComponentAdded(Entity entity, ComponentId componentId) override {
            for (auto const& pair : systems) {
                if (pair.second->handlesHookType(componentId)) {
                    pair.second->onComponentAdded(entity, componentId);
                }
            }
            if (pickBvh) {
                Signature added;
                added.set(componentId);
                notifyPickStructure(added);
            }
        }

        void onComponentRemoved(Entity entity, ComponentId componentId) override {
            for (auto const& pair : systems) {
                if (pair.second->handlesHookType(componentId)) {
                    pair.second->onComponentRemoved(entity, componentId);
                }
            }
            if (pickBvh) {
                Signature removed;
                removed.set(componentId);
                notifyPickStructure(removed);
            }
        }

        // physics re-filters the entity's bodies; picking's layer masks see the new layer
        void onEntityLayerChanged(Entity entity) override {
            for (auto const& pair : systems) {
                pair.second->onEntityLayerChanged(entity);
            }
            if (pickBvh) {
                notifyPickDirty(entity);
            }
        }

        // the scripts' onEnable / onDisable (and a first init) once they started (ScriptRuntime)
        bool isActivationObserved() const override;
        void onActiveInHierarchyChanged(const std::vector<Entity>& changed, bool nowActive) override;

        void onEntityDestroyed(Entity entity, Signature signature) override {
            for (auto const& pair : systems) {
                SubSystem* system = pair.second.get();
                system->forEachHookType(signature, [&](size_t componentId) {
                    system->onComponentRemoved(entity, (ComponentId)componentId);
                });
            }
            if (pickBvh) {
                notifyPickStructure(signature);
            }
        }

        // GameObject.destroy semantics (ObjectManager: scripts stopped first)
        void destroyHierarchyNow(Entity entity) override;

    public:
        // the scene's rig inputs revision (AnimatorRig compares it to bind again)
        uint64_t getRigInputsRevision() const { return rigInputsRevision; }
        void bumpRigInputsRevision() { rigInputsRevision++; }


        Scene();
        Scene(EntityPool defaultPool);
        virtual ~Scene();

        Scene* asScene() override { return this; }

        // A scene is its entities' only registry: a copy would share their sub-resources
        Scene(const Scene&) = delete;
        Scene& operator=(const Scene&) = delete;

        // Expires when the scene starts being deleted. A handle that owns an entity
        // (EntityHandle(Scene*)) keeps it to know whether the scene is still there when it
        // goes: a GameObject made from Lua goes when the garbage collector takes it, which
        // can be after its scene was deleted (a Play copy at play stop, or any scene before
        // lua_close at shutdown). The scene destroys all its entities, so nothing leaks.
        std::weak_ptr<char> getLifetime() const;

        // How many times the scene was unloaded (ScriptRuntime::unloadScenes: a scene load
        // replaced it, Play stopped). A Scene can outlive its unload (the editor keeps a replaced
        // Play scene until Stop, and plays a scene it switched away from again in the same
        // Scene): to a script, a handle made before the last unload is stale all the same
        // (EntityHandle::hasLoadedScene), even where an entity of the same id lives now
        uint32_t getUnloadCount() const { return unloadCount; }
        void markUnloaded() { unloadCount++; }

        // Being deleted (set first thing in the destructor): what goes with it sends no
        // callbacks (physics contact Exits...). Not Scene::destroy, which also runs when a
        // view is recreated.
        bool isTearingDown() const { return tearingDown; }

        void load();
        void destroy();
        // A view loss (Engine::systemViewDestroyed / systemViewLoaded): every system releases
        // (restores) its GPU objects and keeps its CPU state (SubSystem::releaseGpu); destroy()
        // is the real teardown
        void releaseGpu();
        void restoreGpu();
        // A view loss, after the engine's scenes: every other live scene not released yet (one a
        // script, a transition or the editor's Play keeps off the engine) releases its GPU objects,
        // so it loads them again in the next context when it is shown. A scene that never loaded
        // (one a loading thread is still building) holds none and is left to its builder
        static void releaseLiveScenesGpu();
        void draw();
        void update(double dt);
        void fixedUpdate(double dt);
        // The frame's end (draw calls it): Removed<T> entries every enabled system's gate is
        // past go, or those older than two frames when no system ran
        void endFrame();

        // Deprecated, as Engine::removeSubscriptionsByTag: SubscriptionOwnerIndex::releaseOwner
        void removeSubscriptionsByTag(const std::string& substring);

        // the Canvas Scaler of the current view, then the camera: a UI scene's camera spans the
        // UI size, any other the game canvas (Engine::systemViewChanged, includeScene, setCamera)
        void updateCameraSize();

        // Canvas Scaler (the UI's own space). The scene's settings, used unless
        // useProjectDefault (then Engine::getDefaultCanvasScaler()); a change applies at once
        // when the view exists (the next frame lays the UI out in it)
        void setCanvasScaler(const CanvasScalerSettings& settings);
        const CanvasScalerSettings& getCanvasScaler() const;
        void setCanvasScalerUseProjectDefault(bool useProjectDefault);
        bool isCanvasScalerUseProjectDefault() const;
        // what applies to this scene: its own settings or the project default
        const CanvasScalerSettings& getEffectiveCanvasScaler() const;
        // Recomputes the result for a view of viewWidth x viewHeight physical pixels showing a
        // game canvas of canvasWidth x canvasHeight (updateCameraSize passes the Engine's; the
        // editor passes the Game view's for the Scene view)
        void updateCanvasScale(float viewWidth, float viewHeight, float canvasWidth, float canvasHeight, float screenDpi);
        // {uiWidth, uiHeight, scaleFactor} of the current view (the safe-area contract);
        // scaled is false under FollowGameCanvas
        const CanvasScalerResult& getCanvasScale() const;
        // the native UI of this scene lays out in the scaled UI size: a scaler other than
        // FollowGameCanvas and a UI camera (CAMERA_UI)
        bool isUIScaled() const;
        // the screen HTML UI documents lay out in the scaled UI size (a scaler other than
        // FollowGameCanvas, whatever the camera)
        bool isDocumentScaled() const;
        // game canvas pixels <-> this scene's UI units (identity when not scaled)
        Vector2 canvasToUI(const Vector2& canvasPoint) const;
        Vector2 uiToCanvas(const Vector2& uiPoint) const;

        void setCamera(Camera* camera);
        void setCamera(Entity camera);
        // as setCamera, keeping the default camera: a view that alternates between its own
        // camera and the scene's every frame (the editor's Game view) does not make it again
        void switchCamera(Entity camera);
        Entity getCamera() const;
        // Back to the scene's own default camera (a UI camera, made if needed): its camera
        // GameObject went to another scene (SceneManager::moveGameObjectToScene)
        void useDefaultCamera();
        // The camera the display is drawn through: `own` (the camera a build wrote, the main
        // camera) when it is one, else the default camera, made if needed, through which UI
        // draws and the world does not. The one rule a game and the editor's Game view share
        // (Unity: "No cameras rendering"); the scene's camera is not changed.
        Entity resolveDisplayCamera(Entity own);
        // the default camera: the scene has no camera of its own rendering to the display
        bool isDefaultCamera(Entity camera) const;
        // The display gets a world through `camera` (the scene's camera, a view's): not through
        // the default camera, which draws the UI only, nor through a disabled camera or one on an
        // inactive GameObject. The renderer's UI-only pass, the editor's "No cameras rendering"
        // notice and the MCP tools' note all go by it, every frame.
        bool drawsWorldThrough(Entity camera) const;
        // The camera the display is drawn through this frame: the scene's camera while it renders,
        // else the default camera (the UI only). What draws, and the UI's layout, read it; everything
        // else (the audio listener, scripts' scene.camera, camera shakes) keeps the scene's camera.
        Entity getDisplayCamera();
        // The camera the frame's world is drawn for (its shadow maps, culled lists, the main camera's
        // effects): the display camera while it draws a world, else the scene's camera while it
        // renders into its texture, else the display camera (the UI only)
        Entity getFrameCamera();

        void setBackgroundColor(Vector4 color);
        void setBackgroundColor(float red, float green, float blue);
        void setBackgroundColor(float red, float green, float blue, float alpha);
        Vector4 getBackgroundColor() const;

        void setShadowQuality(ShadowQuality quality);
        ShadowQuality getShadowQuality() const;
        // directional shadow distance (metres, 0: the quality tier's), its fade and the cascade blend
        void setShadowDistance(float distance);
        float getShadowDistance() const;
        void setShadowFadeFraction(float fraction);
        float getShadowFadeFraction() const;
        void setShadowCascadeBlend(bool blend);
        bool isShadowCascadeBlend() const;
        // the shadow quality tier the scene renders with (its Quality, or the platform's)
        ShadowTier getEffectiveShadowTier() const;
        // the Scene view's shadow debug view (editor only, not saved)
        void setShadowDebugView(ShadowDebugView view);
        ShadowDebugView getShadowDebugView() const;

        // The picking BVH of the scene (MeshRaycast, the editor's Scene view picking): made on
        // the first call, destroyed with the scene
        SceneBvh& getPickBvh();
        // null until a query made it
        SceneBvh* findPickBvh() const { return pickBvh.get(); }
        // Debug Draw's shapes and lines (DebugDraw::*): made on first use, gone with the scene
        DebugDrawState& getDebugDraw();
        DebugDrawState* findDebugDraw() const { return debugDrawState.get(); }
        // the entity's bounds changed (RenderSystem): its leaf is refitted at the next query
        void markPickDirty(Entity entity) { if (pickBvh) notifyPickDirty(entity); }

        // The scene's baked lighting (docs/specs/S105-baked-dynamic-lighting.md): its loaded
        // .lightbake and each light's and receiver's state at run time. Made on the first call
        // (the loader or the editor handing it data), destroyed with the scene
        BakedLightingRuntime& getBakedLightingRuntime();
        // null until then: a scene that never had baked data does no baked work
        BakedLightingRuntime* findBakedLightingRuntime() const { return bakedLightingRuntime.get(); }

        void setMeshLodEnabled(bool enabled);
        bool isMeshLodEnabled() const;

        void setMeshLodThreshold(float pixels);
        float getMeshLodThreshold() const;

        // Cross Fade and Cross-fade Duration (seconds, 0.05..2) of the detail levels
        void setMeshLodCrossFade(bool crossFade);
        bool isMeshLodCrossFade() const;
        void setMeshLodCrossFadeDuration(float seconds);
        float getMeshLodCrossFadeDuration() const;

        void setDepthPrepassEnabled(bool enabled);
        bool isDepthPrepassEnabled() const;

        void setSceneColorScale(SceneColorScale scale);
        SceneColorScale getSceneColorScale() const;

        // The screen HTML UI documents (SceneSettings, S92): read each frame, no reload. Samples:
        // 0 = the project's, else 1, 2, 4 or 8 (another count goes to the one below it); a change
        // makes the next frame recreate the document target
        void setHtmlUiRenderMode(UIRenderMode mode);
        UIRenderMode getHtmlUiRenderMode() const;
        void setHtmlUiMsaaSamples(int samples);
        int getHtmlUiMsaaSamples() const;

        // Planar reflections (SceneSettings): read each frame by RenderSystem, no reload
        void setPlanarReflectionResolution(PlanarReflectionResolution resolution);
        PlanarReflectionResolution getPlanarReflectionResolution() const;
        void setPlanarReflectionLayers(uint32_t layers);
        uint32_t getPlanarReflectionLayers() const;
        void setPlanarReflectionShadows(bool shadows);
        bool getPlanarReflectionShadows() const;
        // metres, 0: the viewing camera's far clip (negative values read as 0)
        void setPlanarReflectionFarClip(float farClip);
        float getPlanarReflectionFarClip() const;
        void setPlanarReflectionClipOffset(float offset);
        float getPlanarReflectionClipOffset() const;
        // 1..4 (clamped)
        void setMaxPlanarReflections(int count);
        int getMaxPlanarReflections() const;

        // The wake map of Water Wakes (SceneSettings): read each step by WaterInteractionSystem
        void setWaterWakeResolution(WaterWakeResolution resolution);
        WaterWakeResolution getWaterWakeResolution() const;
        // metres across, 8..1024 (clamped)
        void setWaterWakeArea(float area);
        float getWaterWakeArea() const;
        // seconds, 0.1..120 (clamped)
        void setWaterWakeFade(float fade);
        float getWaterWakeFade() const;

        // Baked dynamic lighting (SceneSettings, S105 R83): the scene's .lightbake and the
        // settings its next bake runs with. The setters store the nearest allowed value
        // (bakedlighting::snap*); the bake reads them, nothing per frame does
        void setBakedLighting(const AssetRef& lightBake);
        const AssetRef& getBakedLighting() const;
        void setBakeTexelsPerMeter(float texelsPerMeter);
        float getBakeTexelsPerMeter() const;
        void setBakeMaxAtlasSize(int size);
        int getBakeMaxAtlasSize() const;
        void setBakeMaskChannels(int channels);
        int getBakeMaskChannels() const;
        void setBakeBounceChannels(int channels);
        int getBakeBounceChannels() const;
        void setBakeBounceSamples(int samples);
        int getBakeBounceSamples() const;
        void setBakeDepthTileSize(int size);
        int getBakeDepthTileSize() const;
        // docs/specs/baked-probes-and-indirect.md R1, R10, R23
        void setBakeIndirect(bool indirect);
        bool getBakeIndirect() const;
        void setBakeIndirectBounces(int bounces);
        int getBakeIndirectBounces() const;
        void setBakeSkySamples(int samples);
        int getBakeSkySamples() const;
        void setBakeIndirectResolution(float pointsPerMeter);
        float getBakeIndirectResolution() const;
        void setBakeLightProbes(int mode);      // LightProbeBakeMode as an int
        int getBakeLightProbes() const;
        void setBakeProbeSpacing(float meters);
        float getBakeProbeSpacing() const;
        void setBakeMaxProbes(int probes);
        int getBakeMaxProbes() const;
        void setBakeReflectionBounces(int bounces);
        int getBakeReflectionBounces() const;

        // The clock of this scene's game-time animation (library:water's waves, ripples and
        // caustics, any shader declaring a sceneTime member, Water.getTime): the seconds the scene
        // has run, scaled by Time.timeScale. Engine::runFrame advances it with the game's frame
        // delta, so it holds while the game, the editor's Play or this scene is paused, at time
        // scale 0 and while the simulation is held; the editor moves a stopped scene's clock (the
        // Scene view's Always Refresh). 0 when the scene is made. A pinned shader time
        // (Engine::setPinnedShaderTime, golden tests) replaces it wherever it is read.
        double getSceneTime() const;
        void setSceneTime(double seconds);
        // adds delta (seconds) unless the clock is paused (evenWhenPaused: the editor's clock of
        // a stopped scene, whose engine clock is paused)
        void advanceSceneTime(double delta, bool evenWhenPaused = false);
        void setSceneTimePaused(bool paused);
        bool isSceneTimePaused() const;

        // The clock of light effects and patterns (docs/specs/S105-baked-dynamic-lighting.md R4):
        // the scene time (getSceneTime: the time scale, pauses and a pinned shader time) in a game
        // and in Play. The editor puts a scene it edits in edit mode, where the clock is 0 unless
        // Preview Effects (the Lighting window) is on: then it is a preview clock the editor
        // advances (a pinned shader time replaces it). Never saved.
        void setLightEffectsEditMode(bool editMode);
        bool isLightEffectsEditMode() const;
        void setLightEffectsPreview(bool preview);
        bool isLightEffectsPreview() const;
        // adds delta (seconds) to the preview clock while Preview Effects is on
        void advanceLightEffectsPreview(double delta);
        double getLightEffectsTime() const;

        void setSSAOEnabled(bool ssaoEnabled);
        bool isSSAOEnabled() const;

        void setSSAOMethod(SSAOMethod method);
        SSAOMethod getSSAOMethod() const;

        void setSSAOQuality(SSAOQuality quality);
        SSAOQuality getSSAOQuality() const;

        void setSSAOCombine(SSAOCombine combine);
        SSAOCombine getSSAOCombine() const;

        void setSSAOBentNormals(bool enabled);
        bool isSSAOBentNormals() const;

        void setSSAOTemporal(bool enabled);
        bool isSSAOTemporal() const;

        void setSSAOHalfResolution(bool enabled);
        bool isSSAOHalfResolution() const;

        void setSSAODepthPyramid(bool enabled);
        bool isSSAODepthPyramid() const;

        void setSSAORadius(float radius);
        float getSSAORadius() const;

        void setSSAOIntensity(float intensity);
        float getSSAOIntensity() const;

        void setSSAOBias(float bias);
        float getSSAOBias() const;

        void setSSAODebug(bool debug);
        bool isSSAODebug() const;

        void setSSREnabled(bool ssrEnabled);
        bool isSSREnabled() const;

        void setSSRMaxDistance(float maxDistance);
        float getSSRMaxDistance() const;

        void setSSRThickness(float thickness);
        float getSSRThickness() const;

        void setSSRMaxSteps(int maxSteps);
        int getSSRMaxSteps() const;

        void setSSRIntensity(float intensity);
        float getSSRIntensity() const;

        void setSSRBlur(float blur);
        float getSSRBlur() const;

        // the SSR debug view: 0 off, 1 reflection, 2 normal, 3 roughness, 4 metallic, 5 albedo,
        // 6 environment specular, 7 reflection source, 8 occlusion (docs/rendering/reflections.md)
        void setSSRDebugMode(int mode);
        int getSSRDebugMode() const;

        void setFixedResolutionEnabled(bool fixedResolutionEnabled);
        bool isFixedResolutionEnabled() const;

        void setFixedResolutionWidth(unsigned int width);
        unsigned int getFixedResolutionWidth() const;

        void setFixedResolutionHeight(unsigned int height);
        unsigned int getFixedResolutionHeight() const;

        void setFixedResolutionSize(unsigned int width, unsigned int height);

        void setFixedResolutionFilter(TextureFilter filter);
        TextureFilter getFixedResolutionFilter() const;

        void setLightState(LightState state);
        LightState getLightState() const;

        void setGlobalIllumination(float intensity, Vector3 color);
        void setGlobalIllumination(float intensity);
        void setGlobalIllumination(Vector3 color);

        float getGlobalIlluminationIntensity() const;
        Vector3 getGlobalIlluminationColor() const;
        Vector3 getGlobalIlluminationColorLinear() const;

        // Environment Lighting > Source and the Gradient's colours (sRGB; the Linear getters as
        // stored)
        void setAmbientMode(AmbientMode source);
        AmbientMode getAmbientMode() const;
        void setAmbientSkyColor(Vector3 color);
        Vector3 getAmbientSkyColor() const;
        Vector3 getAmbientSkyColorLinear() const;
        void setAmbientEquatorColor(Vector3 color);
        Vector3 getAmbientEquatorColor() const;
        Vector3 getAmbientEquatorColorLinear() const;
        void setAmbientGroundColor(Vector3 color);
        Vector3 getAmbientGroundColor() const;
        Vector3 getAmbientGroundColorLinear() const;

        // lights each object is lit by (1..16); the other lights reaching it are folded into
        // its spherical-harmonics ambient
        void setMaxLightsPerObject(int maxLightsPerObject);
        int getMaxLightsPerObject() const;

        // the built-in Lit's shading quality (a variant of every lit mesh: they reload)
        void setLitQuality(LitQuality litQuality);
        LitQuality getLitQuality() const;
        // the exposure (EV100, -6..24) lights in physical units are drawn at
        void setPhysicalLightEV100(float ev100);
        float getPhysicalLightEV100() const;

        // capsule shadows (spec S57 R2): the lit variants take them while on (they reload);
        // intensity 0..1, softness 0..2 (the penumbra's widening per metre along the light)
        void setCapsuleShadowsEnabled(bool enabled);
        bool isCapsuleShadowsEnabled() const;
        void setCapsuleShadowIntensity(float intensity);
        float getCapsuleShadowIntensity() const;
        void setCapsuleShadowSoftness(float softness);
        float getCapsuleShadowSoftness() const;

        void setAmbientLight2D(float intensity, Vector3 color);
        void setAmbientLight2D(float intensity);
        void setAmbientLight2D(Vector3 color);

        float getAmbientLight2DIntensity() const;
        Vector3 getAmbientLight2DColor() const;
        Vector3 getAmbientLight2DColorLinear() const;

        // Light Steps: the bands each Light 2D's light is quantized into, 0 (off) to 16 (clamped)
        void setLight2DSteps(int steps);
        int getLight2DSteps() const;
        // the Ambient Light 2D tints the unlit 2D materials of a scene without a Light 2D too
        // (on in new scenes, off in scenes saved before it)
        void setAmbientLight2DWithoutLights(bool enabled);
        bool isAmbientLight2DWithoutLights() const;

        void setShadow2DQuality(ShadowQuality quality);
        ShadowQuality getShadow2DQuality() const;

        // convenience forwarders to PhysicsSystem gravity
        Vector2 getGravity2D() const;
        void setGravity2D(Vector2 gravity);
        void setGravity2D(float x, float y);

        Vector3 getGravity3D() const;
        void setGravity3D(Vector3 gravity);
        void setGravity3D(float x, float y, float z);

        // forwarder to PhysicsSystem::setInterpolation: bodies drawn between their last two
        // fixed steps, so they move smoothly at any frame rate
        void setPhysicsInterpolation(bool interpolation);
        bool isPhysicsInterpolation() const;

        // forwarder to PhysicsSystem::rebuildWorlds: the scene's 2D and 3D worlds made again from
        // its components, as at a Play's start (a level rebuilt in place then runs as a fresh one);
        // false when deferred to the end of the current physics step
        bool rebuildPhysics(bool keepVelocities = false);

        // forwarder to PhysicsSystem::setSubSteps2D: Box2D sub-steps of each fixed step (1..16)
        void setPhysics2DSubSteps(int subSteps);
        int getPhysics2DSubSteps() const;

        // Fixed Timestep override while this is the main scene (seconds; 0 = the project's).
        // Applied when a load makes it the main scene, not by this setter
        void setFixedTimestep(float seconds);
        float getFixedTimestep() const;
        // S96 WP-E: forwarders to PhysicsSystem::setWorldSettings2D/3D: the 2D world's units,
        // rotation cap and tuning and the 3D solver (physics/WorldSettings.h; a value out of its
        // range is clamped)
        void setPhysics2DWorldSettings(const ScenePhysics2DSettings& settings);
        const ScenePhysics2DSettings& getPhysics2DWorldSettings() const;
        void setPhysics3DWorldSettings(const ScenePhysics3DSettings& settings);
        const ScenePhysics3DSettings& getPhysics3DWorldSettings() const;
        void setPhysics2DPointsPerMeter(float pointsPerMeter);
        float getPhysics2DPointsPerMeter() const;
        void setPhysics2DMaxRotation(float maxRotation);
        float getPhysics2DMaxRotation() const;
        void setPhysics2DContactHertz(float contactHertz);
        float getPhysics2DContactHertz() const;
        void setPhysics2DContactDampingRatio(float contactDampingRatio);
        float getPhysics2DContactDampingRatio() const;
        void setPhysics2DContactPushSpeed(float contactPushSpeed);
        float getPhysics2DContactPushSpeed() const;
        void setPhysics2DContactOffset(float contactOffset);
        float getPhysics2DContactOffset() const;
        void setPhysics2DJointHertz(float jointHertz);
        float getPhysics2DJointHertz() const;
        void setPhysics2DJointDampingRatio(float jointDampingRatio);
        float getPhysics2DJointDampingRatio() const;
        void setPhysics2DBounceThreshold(float bounceThreshold);
        float getPhysics2DBounceThreshold() const;
        void setPhysics2DMaxLinearSpeed(float maxLinearSpeed);
        float getPhysics2DMaxLinearSpeed() const;
        void setPhysics2DWarmStarting(bool warmStarting);
        bool isPhysics2DWarmStarting() const;
        void setPhysics2DContinuous(bool continuous);
        bool isPhysics2DContinuous() const;
        void setPhysics2DSleep(bool sleep);
        bool isPhysics2DSleep() const;
        void setPhysics2DContinuousChains(bool continuousChains);
        bool isPhysics2DContinuousChains() const;
        void setPhysics2DContinuousPairs(bool continuousPairs);
        bool isPhysics2DContinuousPairs() const;
        void setPhysics3DVelocityIterations(int velocityIterations);
        int getPhysics3DVelocityIterations() const;
        void setPhysics3DPositionIterations(int positionIterations);
        int getPhysics3DPositionIterations() const;
        void setPhysics3DBounceThreshold(float bounceThreshold);
        float getPhysics3DBounceThreshold() const;
        void setPhysics3DSleepThreshold(float sleepThreshold);
        float getPhysics3DSleepThreshold() const;
        void setPhysics3DSpeculativeDistance(float speculativeDistance);
        float getPhysics3DSpeculativeDistance() const;
        void setPhysics3DCollisionSteps(int collisionSteps);
        int getPhysics3DCollisionSteps() const;

        void setDefaultMeshShader(const std::string& path);
        const std::string& getDefaultMeshShader() const;

        void setDefaultUIShader(const std::string& path);
        const std::string& getDefaultUIShader() const;

        void setDefaultSkyShader(const std::string& path);
        const std::string& getDefaultSkyShader() const;

        void setDefaultPointsShader(const std::string& path);
        const std::string& getDefaultPointsShader() const;

        void setDefaultLinesShader(const std::string& path);
        const std::string& getDefaultLinesShader() const;

        void setDefaultCustomShader(ShaderType type, const std::string& path);
        const std::string& getDefaultCustomShader(ShaderType type) const;
        // The default shader of a type with the asset GUIDs of its files (editor references)
        const ShaderRef& getDefaultShaderRef(ShaderType type) const;
        void setDefaultShaderRef(ShaderType type, const ShaderRef& ref);

        // Property values of a default shader (mesh, UI, sky, points, lines), inherited by the
        // objects that use it, under their own: Scene > Default Shaders > <Shader> Properties.
        // Other types log an error and change nothing.
        void setDefaultShaderUniforms(ShaderType type, const ShaderUniformValues& values);
        const ShaderUniformValues& getDefaultShaderUniforms(ShaderType type) const;
        void setDefaultShaderUniform(ShaderType type, const std::string& name, const Vector4& value);
        void setDefaultShaderUniform(ShaderType type, const std::string& name, const Vector3& value);
        void setDefaultShaderUniform(ShaderType type, const std::string& name, const Vector2& value);
        void setDefaultShaderUniform(ShaderType type, const std::string& name, float value);
        Vector4 getDefaultShaderUniform(ShaderType type, const std::string& name) const;
        bool hasDefaultShaderUniform(ShaderType type, const std::string& name) const;
        bool removeDefaultShaderUniform(ShaderType type, const std::string& name);
        // What an object whose own shader is ownShader inherits: null when it has a shader of its
        // own, when the scene has no default shader of the type, or no values for it
        const ShaderUniformValues* getInheritedShaderUniforms(ShaderType type, const std::string& ownShader) const;

        // ordered user post-process chain; setting it rebuilds the RenderSystem passes
        // unless only uniform values changed
        const std::vector<PostProcessPass>& getPostProcessPasses() const;
        void setPostProcessPasses(const std::vector<PostProcessPass>& passes);

        // one u_fs_postParams member of a pass; rewrites the value without rebuilding the chain
        void setPostProcessUniform(unsigned int index, const std::string& name, const Vector4& value);
        void setPostProcessUniform(unsigned int index, const std::string& name, const Vector3& value);
        void setPostProcessUniform(unsigned int index, const std::string& name, const Vector2& value);
        void setPostProcessUniform(unsigned int index, const std::string& name, float value);
        Vector4 getPostProcessUniform(unsigned int index, const std::string& name) const;
        bool removePostProcessUniform(unsigned int index, const std::string& name);
        // a u_fs_postParams member of pass index that follows a global shader value
        // (Shader.setGlobal*); "" unbinds. False when nothing changed
        bool setPostProcessGlobalBinding(unsigned int index, const std::string& member, const std::string& global);
        std::string getPostProcessGlobalBinding(unsigned int index, const std::string& member) const;
        void setPostProcessPassEnabled(unsigned int index, bool enabled);
        bool isPostProcessPassEnabled(unsigned int index) const;

        // the engine's post-processing of the main camera (PostProcessingSettings in
        // SceneSettings.h); setting it clamps the values and lets RenderSystem rebake what
        // changed (the colour LUT, the shaders' post-processing define, the uber pass)
        const PostProcessingSettings& getPostProcessing() const;
        void setPostProcessing(const PostProcessingSettings& postProcessing);

        bool canReceiveUIEvents();

        UIEventState getEnableUIEvents() const;
        void setEnableUIEvents(UIEventState enableUIEvents);
        void enableUIEvents();

        bool isEnableUIEvents() const;
        void setEnableUIEvents(bool enableUIEvents);

        // System methods

        // A SubSystem: its fixedUpdate, update and draw run as MainThread | Exclusive systems
        // named after the class
        template<typename T>
        std::shared_ptr<T> registerSystem(){
            SystemDescriptor descriptor;
            descriptor.resources = SystemResource::MainThread | SystemResource::Exclusive;
            return registerSystem<T>(descriptor);
        }

        // ...with its own descriptor (reads, writes, resources, dependsOn, everyNFrames) for
        // its three phase entries; the descriptor's phase is not used, and an empty name is
        // the class name
        template<typename T>
        std::shared_ptr<T> registerSystem(SystemDescriptor descriptor){
            const char* typeName = typeid(T).name();

            [[maybe_unused]] auto it = std::find_if(systems.begin(), systems.end(), [&](const auto& pair) { return pair.first == typeName; });

            assert(it == systems.end() && "Registering system more than once");

            auto system = std::make_shared<T>(this);
            systems.push_back(std::make_pair(typeName, system));
            if (descriptor.name.empty()){
                descriptor.name = ecs::readableTypeName(typeName);
            }
            scheduleSubSystem(descriptor.name, system.get(), descriptor);
            return system;
        }

        // the registered system of that type, or nullptr (getSystem asserts it exists)
        template<typename T>
        std::shared_ptr<T> findSystem(){
            const char* typeName = typeid(T).name();

            auto it = std::find_if(systems.begin(), systems.end(), [&](const auto& pair) { return pair.first == typeName; });

            return it != systems.end() ? std::dynamic_pointer_cast<T>(it->second) : nullptr;
        }

        // A system function run in the descriptor's phase (see SystemScheduler)
        ScheduledSystem& addSystemFunction(SystemDescriptor descriptor, std::function<void(SystemContext&)> function);

        SystemScheduler& getScheduler();

        template<typename T>
        std::shared_ptr<T> getSystem(){
            const char* typeName = typeid(T).name();

            auto it = std::find_if(systems.begin(), systems.end(), [&](const auto& pair) { return pair.first == typeName; });

            assert(it != systems.end() && "System not found.");

            return std::dynamic_pointer_cast<T>(it->second);
        }
    };

}

#endif //SCENE_H