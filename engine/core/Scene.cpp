// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "manager/ObjectManager.h"
#include "manager/SceneManager.h"
#include "component/ButtonComponent.h"
#include "component/Transform.h"
#include "component/InputFieldComponent.h"
#include "component/OnScreenControlComponents.h"
#include "component/PanelComponent.h"
#include "component/ScrollbarComponent.h"
#include "script/ScriptRuntime.h"
#include "render/RuntimeDecals.h"
#include "Scene.h"
#include "lighting/BakedLightingData.h"
#include "debug/DebugDraw.h"
#include "component/ComponentEvents.h"
#include "shader/ShaderGlobals.h"
#include "script/AsyncOwner.h"

#include "object/Camera.h"
#include "Engine.h"
#include "render/SystemRender.h"
#include "Screen.h"

#include "subsystem/RenderSystem.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/FoliageSystem.h"
#include "subsystem/LatticeSystem.h"
#include "subsystem/VertexAnimatorSystem.h"
#include "subsystem/TrailSystem.h"
#include "subsystem/CameraControlSystem.h"
#include "subsystem/UISystem.h"
#include "subsystem/UIDocumentSystem.h"
#include "subsystem/FluidSystem.h"
#include "subsystem/TitleArtSystem.h"
#include "vfx/VfxSwitch.h"
#if JASPERENGINE_VFX_ENABLED
#include "subsystem/VfxSystem.h"
#endif
#include "subsystem/VideoPlayerSystem.h"
#include "subsystem/SpringBonesSystem.h"
#include "subsystem/ActionSystem.h"
#include "subsystem/PoseAnimatorSystem.h"
#include "subsystem/AnimatorSystem.h"
#include "subsystem/AudioSystem.h"
#include "subsystem/PhysicsSystem.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/CullingSystem.h"
#include "subsystem/NavigationSystem.h"
#if JASPERENGINE_TERRAIN_WORLD
#include "subsystem/TerrainWorldSystem.h"
#endif
#include "subsystem/TilemapSystem.h"
#include "subsystem/LevelWorldSystem.h"
#include "picking/SceneBvh.h"
#include "lighting/BakedLightingRuntime.h"
#include "subsystem/ParticleSubsystem.h"
#include "subsystem/SplineSystem.h"
#if JASPERENGINE_VOXEL
#include "subsystem/VoxelSystem.h"
#endif
#include "subsystem/WaterInteractionSystem.h"
#include "util/Color.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

using namespace jasperengine;

namespace {
    // Every Scene alive, for a view loss (Scene::releaseLiveScenesGpu). A Scene deleted on another
    // thread while a view loss releases them waits for it to end, so the release never reaches a
    // deleted one; one deleted on the releasing thread itself is skipped
    struct LiveSceneRegistry {
        std::mutex mutex;
        std::condition_variable released;
        std::vector<Scene*> scenes;
        bool releasing = false;
        std::thread::id releaser;
    };

    LiveSceneRegistry& liveSceneRegistry(){
        static LiveSceneRegistry* registry = new LiveSceneRegistry();
        return *registry;
    }
}

Scene::Scene() : EntityRegistry() {
    init();
}

Scene::Scene(EntityPool defaultPool) : EntityRegistry(defaultPool) {
    init();
}

void Scene::init(){
    lifetime = std::make_shared<char>(0);

    registerSystem<ActionSystem>();
    // the Animators: after the Animation Players' blend is flushed (they own the bones they
    // bind), before the Pose Animators (whose weight blends over them) and the skinning
    registerSystem<AnimatorSystem>();
    // after the clips' blend is flushed, before the world matrices and the skinning
    registerSystem<PoseAnimatorSystem>();
    // after the scripts, before the meshes and transforms: generated chunks and followers are
    // drawn in the frame they change (docs/specs/S18-splines.md D3)
    registerSystem<SplineSystem>();
#if JASPERENGINE_VOXEL
    registerSystem<VoxelSystem>();
#endif
    registerSystem<MeshSystem>();
    // after the meshes' model loads, before the lattices and Render read what it places (T5 F1)
    registerSystem<FoliageSystem>();
#if JASPERENGINE_TERRAIN_WORLD
    // T4: after the meshes, before Render selects over the tiles it pumped in
    registerSystem<TerrainWorldSystem>();
#endif
    registerSystem<LatticeSystem>();
    // after the lattices, before Render reads the GPU state it writes (vertex animation spec 3.4)
    registerSystem<VertexAnimatorSystem>();
    // Camera Follow, then the Camera Shakers: after this frame's animation, physics interpolation
    // and onUpdate, before the layout and Render build the matrices (camera shake spec 5.2)
    registerSystem<CameraControlSystem>();
    registerSystem<UISystem>();
    registerSystem<UIDocumentSystem>();
    registerSystem<FluidSystem>();
    // S81: after the UI's layout (the companions' rects) and the fluids, before Render lends
    // the titles' images to their Images and Sprites
    registerSystem<TitleArtSystem>();
    // after the scripts' frame, before RenderSystem converts the frames it hands over
    registerSystem<VideoPlayerSystem>();
    // Spring Bones: the one late pass after every bone driver of the frame (the Animators, the
    // lattices, the Vertex Animators, the ragdolls' interpolation, the scripts), before Render
    // builds the world matrices and palettes (skeleton-sharing-spring-bones-variations.md D4)
    registerSystem<SpringBonesSystem>();
    registerSystem<RenderSystem>();
    // after Render, whose update makes this frame's world transforms (the trails' heads)
    registerSystem<TrailSystem>();
    // after Render too (this frame's world transforms): the Water Excluders the water draws test and
    // the Water Wakes' map it uploads
    registerSystem<WaterInteractionSystem>();
    // S106 R60: after Render's world transforms (the focuses'), before the tilemaps and physics,
    // which skip a Level it deactivates in the same frame
    registerSystem<LevelWorldSystem>();
    // before physics: agents set their bodies' velocities before the world steps (S19 D2)
    registerSystem<NavigationSystem>();
    // after Render's transforms, before physics: a Tilemap Collider 2D's chunks rebuild before the step
    registerSystem<TilemapSystem>();
    registerSystem<PhysicsSystem>();
    // after Render's world transforms and camera planes; after physics, whose load makes the
    // bodies it freezes (the next fixed steps read them frozen)
    registerSystem<CullingSystem>();
    // after physics (world collisions query it, never while it steps) and the transforms
    registerSystem<ParticleSubsystem>();
#if JASPERENGINE_VFX_ENABLED
    // VFX: after Render's world transforms (what an instance follows) and the particles, before
    // the audio (a marker's sound starts this frame) and the draws that read its queue items
    registerSystem<VfxSystem>();
#endif
    registerSystem<AudioSystem>();

    camera = NULL_ENTITY;
    defaultCamera = NULL_ENTITY;

    // All persistent scene configuration (background, SSAO/SSR, gravity, default shaders, ...)
    // defaults through the SceneSettings member; see SceneSettings.h.
    uiEventState = UIEventState::NOT_SET;

    // a scene made at runtime starts with its project's Physics 2D > New Scenes (off unless the
    // project turns them on); a scene loaded from a file or a cooked record takes the file's
    if (Physics2D::getNewSceneContinuousChains() || Physics2D::getNewSceneContinuousPairs()){
        ScenePhysics2DSettings world = getPhysics2DWorldSettings();
        world.continuousChains = Physics2D::getNewSceneContinuousChains();
        world.continuousPairs = Physics2D::getNewSceneContinuousPairs();
        setPhysics2DWorldSettings(world);
    }

    LiveSceneRegistry& live = liveSceneRegistry();
    std::lock_guard<std::mutex> lock(live.mutex);
    live.scenes.push_back(this);
}

Scene::~Scene(){
    // a scene deleted while the Engine still lists it (a view's scene, a layer the editor drew
    // through) would stay there: what walks the list reads freed memory, and a new Scene made at
    // the same address would count as running (isSceneRunning compares pointers). Only then: a
    // loading thread deleting a scene it never listed takes no frame semaphore
    if (Engine::isSceneRunning(this))
        Engine::removeScene(this);
    // nor stay among the scenes out of the draw list the frames tick (Engine::parkedScenes)
    Engine::forgetParkedScene(this);
    // and by its id in SceneManager (an editor Play scene, a game's created scene)
    SceneManager::forgetScenePtr(this);
    {
        LiveSceneRegistry& live = liveSceneRegistry();
        std::unique_lock<std::mutex> lock(live.mutex);
        if (live.releasing && live.releaser != std::this_thread::get_id())
            live.released.wait(lock, [&live](){ return !live.releasing; });
        live.scenes.erase(std::remove(live.scenes.begin(), live.scenes.end(), this), live.scenes.end());
    }
    tearingDown = true;
    // async work owned by the scene or its GameObjects ends without its callbacks
    AsyncOwners::sceneDestroyed(this);
    // first: handles that own entities of this scene and go during (or after) its teardown
    // leave them to it
    lifetime.reset();
    // GameObject::destroy calls still pending for it
    ObjectManager::forgetScene(this);
    // and the starts of its scripts still queued
    ScriptRuntime::forgetScene(this);
    // its runtime decals (their entities go with the scene)
    RuntimeDecals::forgetScene(this);
    // sounds of a deleted scene would play on; not in destroy(), which also runs on view recreation
    getSystem<AudioSystem>()->stopSceneSounds();
    destroy();
}

bool Scene::isActivationObserved() const{
    return ScriptRuntime::hasStarted(const_cast<Scene*>(this));
}

void Scene::onActiveInHierarchyChanged(const std::vector<Entity>& changed, bool nowActive){
    // out of the queries before their scripts' onDisable runs, whatever the frame's fixed steps (#1055)
    if (!nowActive){
        getSystem<PhysicsSystem>()->takeOutOfWorld(changed.data(), changed.size());
    }
    ScriptRuntime::onActiveInHierarchyChanged(this, changed, nowActive);
}

std::weak_ptr<char> Scene::getLifetime() const{
    return lifetime;
}

void Scene::removeSubscriptionsByTag(const std::string& substring) {
    // every event of every component (ComponentEvents.h), then the physics system's
    forEachComponentEvent(*this, [&substring](auto& event) { event.removeByTagSubstring(substring); });
    getSystem<PhysicsSystem>()->removeSubscriptionsByTag(substring);
    getSystem<TitleArtSystem>()->removeSubscriptionsByTag(substring);
    getSystem<CullingSystem>()->removeSubscriptionsByTag(substring);
#if JASPERENGINE_VFX_ENABLED
    getSystem<VfxSystem>()->removeSubscriptionsByTag(substring);
#endif
}

void Scene::setCamera(Camera* camera){
    setCamera(camera->getEntity());
}

void Scene::setCamera(Entity camera){
    if (CameraComponent* cameracomp = findComponent<CameraComponent>(camera)){
        if (camera != this->camera){
            this->camera = camera;
            if (defaultCamera != NULL_ENTITY && defaultCamera != camera){
                destroyEntity(defaultCamera);
                defaultCamera = NULL_ENTITY;
            }
            cameracomp->needUpdate = true;
            updateCameraSize();
        }
    }else{
        Log::error("Invalid camera entity: need CameraComponent");
    }
}

void Scene::switchCamera(Entity camera){
    if (CameraComponent* cameracomp = findComponent<CameraComponent>(camera)){
        if (camera != this->camera){
            this->camera = camera;
            cameracomp->needUpdate = true;
            updateCameraSize();
        }
    }else{
        Log::error("Invalid camera entity: need CameraComponent");
    }
}

Entity Scene::getCamera() const{
    return camera;
}

Entity Scene::resolveDisplayCamera(Entity own){
    if (own != NULL_ENTITY && isEntityCreated(own) && findComponent<CameraComponent>(own)){
        return own;
    }
    if (defaultCamera == NULL_ENTITY || !isEntityCreated(defaultCamera)){
        defaultCamera = createDefaultCamera();
        // (beside a scene camera that is off: sized as the scene's camera is, from the canvas)
        if (camera != NULL_ENTITY && camera != defaultCamera)
            getSystem<RenderSystem>()->updateCameraSize(defaultCamera);
    }
    return defaultCamera;
}

Entity Scene::getDisplayCamera(){
    return drawsWorldThrough(camera) ? camera : resolveDisplayCamera(NULL_ENTITY);
}

Entity Scene::getFrameCamera(){
    const Entity display = getDisplayCamera();
    if (drawsWorldThrough(display) || camera == NULL_ENTITY || camera == display)
        return display;
    const CameraComponent* component = findComponent<CameraComponent>(camera);
    return component && component->renderToTexture && component->enabled && isEntityActiveInHierarchy(camera) ? camera : display;
}

bool Scene::isDefaultCamera(Entity camera) const{
    return camera != NULL_ENTITY && camera == defaultCamera;
}

bool Scene::drawsWorldThrough(Entity camera) const{
    if (camera == NULL_ENTITY)
        return true;
    if (isDefaultCamera(camera))
        return false;
    // a disabled camera, or one on an inactive GameObject, renders nothing (Unity): the scene keeps
    // it as its camera (a script turns it on again), and the display gets the UI only meanwhile; one
    // that renders to a texture draws there, never to the display
    const CameraComponent* component = const_cast<Scene*>(this)->findComponent<CameraComponent>(camera);
    return component && component->enabled && !component->renderToTexture && isEntityActiveInHierarchy(camera);
}

void Scene::useDefaultCamera(){
    camera = resolveDisplayCamera(NULL_ENTITY);
    if (CameraComponent* cameracomp = findComponent<CameraComponent>(camera)){
        cameracomp->needUpdate = true;
    }
    updateCameraSize();
}

Entity Scene::createDefaultCamera(){
    defaultCamera = createSystemEntity();
    addComponent<CameraComponent>(defaultCamera);
    addComponent<Transform>(defaultCamera);

    CameraComponent& camera = getComponent<CameraComponent>(defaultCamera);
    camera.type = CameraType::CAMERA_UI;
    camera.transparentSort = false;
    camera.depthTest = false;

    Transform& cameratransform = getComponent<Transform>(defaultCamera);
    cameratransform.position = Vector3(0.0, 0.0, 1.0);

    return defaultCamera;
}

void Scene::setBackgroundColor(Vector4 color){
    settings.backgroundColor = color;
}

void Scene::setBackgroundColor(float red, float green, float blue){
    setBackgroundColor(Vector4(red, green, blue, 1.0));
}

void Scene::setBackgroundColor(float red, float green, float blue, float alpha){
    setBackgroundColor(Vector4(red, green, blue, alpha));
}

Vector4 Scene::getBackgroundColor() const{
    return settings.backgroundColor;
}

void Scene::setShadowQuality(ShadowQuality quality){
    // uniform-driven (no shader variant), so no mesh reload is needed
    settings.shadowQuality = quality;
}

ShadowQuality Scene::getShadowQuality() const{
    return settings.shadowQuality;
}

void Scene::setShadowDistance(float distance){
    settings.shadowDistance = (std::isfinite(distance) && distance > 0.0f) ? distance : 0.0f;
}

float Scene::getShadowDistance() const{
    return settings.shadowDistance;
}

void Scene::setShadowFadeFraction(float fraction){
    settings.shadowFadeFraction = std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : SceneSettings().shadowFadeFraction;
}

float Scene::getShadowFadeFraction() const{
    return settings.shadowFadeFraction;
}

void Scene::setShadowCascadeBlend(bool blend){
    settings.shadowCascadeBlend = blend;
}

bool Scene::isShadowCascadeBlend() const{
    return settings.shadowCascadeBlend;
}

ShadowTier Scene::getEffectiveShadowTier() const{
    return const_cast<Scene*>(this)->getSystem<RenderSystem>()->getEffectiveShadowTier();
}

void Scene::setShadowDebugView(ShadowDebugView view){
    shadowDebugView = view;
}

ShadowDebugView Scene::getShadowDebugView() const{
    return shadowDebugView;
}

void Scene::setMeshLodEnabled(bool enabled){
    settings.meshLodEnabled = enabled;
}

bool Scene::isMeshLodEnabled() const{
    return settings.meshLodEnabled;
}

void Scene::setMeshLodThreshold(float pixels){
    settings.meshLodThreshold = std::max(pixels, 0.0f);
}

float Scene::getMeshLodThreshold() const{
    return settings.meshLodThreshold;
}

void Scene::setMeshLodCrossFade(bool crossFade){
    settings.meshLodCrossFade = crossFade;
}

bool Scene::isMeshLodCrossFade() const{
    return settings.meshLodCrossFade;
}

void Scene::setMeshLodCrossFadeDuration(float seconds){
    settings.meshLodCrossFadeDuration = std::isfinite(seconds) ? std::clamp(seconds, 0.05f, 2.0f) : settings.meshLodCrossFadeDuration;
}

float Scene::getMeshLodCrossFadeDuration() const{
    return settings.meshLodCrossFadeDuration;
}

void Scene::setDepthPrepassEnabled(bool enabled){
    if (settings.depthPrepassEnabled != enabled){
        settings.depthPrepassEnabled = enabled;
        // the prepass pipelines are built with the mesh
        getSystem<RenderSystem>()->needReloadMeshes();
    }
}

bool Scene::isDepthPrepassEnabled() const{
    return settings.depthPrepassEnabled;
}

void Scene::setSceneColorScale(SceneColorScale scale){
    // read by RenderSystem each frame, so no reload is needed
    settings.sceneColorScale = scale;
}

SceneColorScale Scene::getSceneColorScale() const{
    return settings.sceneColorScale;
}

void Scene::setHtmlUiRenderMode(UIRenderMode mode){
    settings.htmlUiRenderMode = mode;
}

UIRenderMode Scene::getHtmlUiRenderMode() const{
    return settings.htmlUiRenderMode;
}

void Scene::setHtmlUiMsaaSamples(int samples){
    // UIDocumentSystem hands it to the screen context each frame; the context makes its target
    // again when the count it resolves to changes
    settings.htmlUiMsaaSamples = samples >= 8 ? 8 : samples >= 4 ? 4 : samples >= 2 ? 2 : samples >= 1 ? 1 : 0;
}

int Scene::getHtmlUiMsaaSamples() const{
    return settings.htmlUiMsaaSamples;
}

void Scene::setPlanarReflectionResolution(PlanarReflectionResolution resolution){
    settings.planarReflectionResolution = resolution;
}

PlanarReflectionResolution Scene::getPlanarReflectionResolution() const{
    return settings.planarReflectionResolution;
}

void Scene::setPlanarReflectionLayers(uint32_t layers){
    settings.planarReflectionLayers = layers;
}

uint32_t Scene::getPlanarReflectionLayers() const{
    return settings.planarReflectionLayers;
}

void Scene::setPlanarReflectionShadows(bool shadows){
    settings.planarReflectionShadows = shadows;
}

bool Scene::getPlanarReflectionShadows() const{
    return settings.planarReflectionShadows;
}

void Scene::setPlanarReflectionFarClip(float farClip){
    settings.planarReflectionFarClip = std::isfinite(farClip) ? std::max(farClip, 0.0f) : 0.0f;
}

float Scene::getPlanarReflectionFarClip() const{
    return settings.planarReflectionFarClip;
}

void Scene::setPlanarReflectionClipOffset(float offset){
    settings.planarReflectionClipOffset = std::isfinite(offset) ? offset : 0.0f;
}

float Scene::getPlanarReflectionClipOffset() const{
    return settings.planarReflectionClipOffset;
}

void Scene::setMaxPlanarReflections(int count){
    settings.maxPlanarReflections = std::clamp(count, 1, 4);
}

int Scene::getMaxPlanarReflections() const{
    return settings.maxPlanarReflections;
}

void Scene::setWaterWakeResolution(WaterWakeResolution resolution){
    settings.waterWakeResolution = resolution;
}

WaterWakeResolution Scene::getWaterWakeResolution() const{
    return settings.waterWakeResolution;
}

void Scene::setWaterWakeArea(float area){
    settings.waterWakeArea = std::isfinite(area) ? std::clamp(area, 8.0f, 1024.0f) : SceneSettings().waterWakeArea;
}

float Scene::getWaterWakeArea() const{
    return settings.waterWakeArea;
}

void Scene::setWaterWakeFade(float fade){
    settings.waterWakeFade = std::isfinite(fade) ? std::clamp(fade, 0.1f, 120.0f) : SceneSettings().waterWakeFade;
}

float Scene::getWaterWakeFade() const{
    return settings.waterWakeFade;
}

void Scene::setBakedLighting(const AssetRef& lightBake){
    settings.bakedLighting = lightBake;
}

const AssetRef& Scene::getBakedLighting() const{
    return settings.bakedLighting;
}

void Scene::setBakeTexelsPerMeter(float texelsPerMeter){
    settings.bakeTexelsPerMeter = bakedlighting::snapTexelsPerMeter(texelsPerMeter);
}

float Scene::getBakeTexelsPerMeter() const{
    return settings.bakeTexelsPerMeter;
}

void Scene::setBakeMaxAtlasSize(int size){
    settings.bakeMaxAtlasSize = bakedlighting::snapMaxAtlasSize(size);
}

int Scene::getBakeMaxAtlasSize() const{
    return settings.bakeMaxAtlasSize;
}

void Scene::setBakeMaskChannels(int channels){
    settings.bakeMaskChannels = bakedlighting::snapMaskChannels(channels);
}

int Scene::getBakeMaskChannels() const{
    return settings.bakeMaskChannels;
}

void Scene::setBakeBounceChannels(int channels){
    settings.bakeBounceChannels = bakedlighting::snapBounceChannels(channels);
}

int Scene::getBakeBounceChannels() const{
    return settings.bakeBounceChannels;
}

void Scene::setBakeBounceSamples(int samples){
    settings.bakeBounceSamples = bakedlighting::snapBounceSamples(samples);
}

int Scene::getBakeBounceSamples() const{
    return settings.bakeBounceSamples;
}

void Scene::setBakeDepthTileSize(int size){
    settings.bakeDepthTileSize = bakedlighting::snapDepthTileSize(size);
}

int Scene::getBakeDepthTileSize() const{
    return settings.bakeDepthTileSize;
}

void Scene::setBakeIndirect(bool indirect){
    settings.bakeIndirect = indirect;
}

bool Scene::getBakeIndirect() const{
    return settings.bakeIndirect;
}

void Scene::setBakeIndirectBounces(int bounces){
    settings.bakeIndirectBounces = bakedlighting::snapIndirectBounces(bounces);
}

int Scene::getBakeIndirectBounces() const{
    return settings.bakeIndirectBounces;
}

void Scene::setBakeSkySamples(int samples){
    settings.bakeSkySamples = bakedlighting::snapSkySamples(samples);
}

int Scene::getBakeSkySamples() const{
    return settings.bakeSkySamples;
}

void Scene::setBakeIndirectResolution(float pointsPerMeter){
    settings.bakeIndirectResolution = bakedlighting::snapIndirectResolution(pointsPerMeter);
}

float Scene::getBakeIndirectResolution() const{
    return settings.bakeIndirectResolution;
}

void Scene::setBakeLightProbes(int mode){
    settings.bakeLightProbes = std::clamp(mode, (int)LightProbeBakeMode::OFF, (int)LightProbeBakeMode::AUTO);
}

int Scene::getBakeLightProbes() const{
    return settings.bakeLightProbes;
}

void Scene::setBakeProbeSpacing(float meters){
    settings.bakeProbeSpacing = bakedlighting::snapProbeSpacing(meters);
}

float Scene::getBakeProbeSpacing() const{
    return settings.bakeProbeSpacing;
}

void Scene::setBakeMaxProbes(int probes){
    settings.bakeMaxProbes = bakedlighting::snapMaxProbes(probes);
}

int Scene::getBakeMaxProbes() const{
    return settings.bakeMaxProbes;
}

void Scene::setBakeReflectionBounces(int bounces){
    settings.bakeReflectionBounces = bakedlighting::snapReflectionBounces(bounces);
}

int Scene::getBakeReflectionBounces() const{
    return settings.bakeReflectionBounces;
}

double Scene::getSceneTime() const{
    return Engine::hasPinnedShaderTime() ? Engine::getPinnedShaderTime() : sceneTime;
}

void Scene::setSceneTime(double seconds){
    if (std::isfinite(seconds))
        sceneTime = seconds;
}

void Scene::advanceSceneTime(double delta, bool evenWhenPaused){
    if ((!sceneTimePaused || evenWhenPaused) && std::isfinite(delta) && delta > 0.0)
        sceneTime += delta;
}

void Scene::setSceneTimePaused(bool paused){
    sceneTimePaused = paused;
}

bool Scene::isSceneTimePaused() const{
    return sceneTimePaused;
}

void Scene::setLightEffectsEditMode(bool editMode){
    lightEffectsEditMode = editMode;
}

bool Scene::isLightEffectsEditMode() const{
    return lightEffectsEditMode;
}

void Scene::setLightEffectsPreview(bool preview){
    lightEffectsPreview = preview;
}

bool Scene::isLightEffectsPreview() const{
    return lightEffectsPreview;
}

void Scene::advanceLightEffectsPreview(double delta){
    if (lightEffectsPreview && std::isfinite(delta) && delta > 0.0)
        lightEffectsPreviewTime += delta;
}

double Scene::getLightEffectsTime() const{
    if (!lightEffectsEditMode)
        return getSceneTime();
    if (!lightEffectsPreview)
        return 0.0;
    return Engine::hasPinnedShaderTime() ? Engine::getPinnedShaderTime() : lightEffectsPreviewTime;
}

void Scene::setSSAOEnabled(bool ssaoEnabled){
    if (settings.ssaoEnabled != ssaoEnabled){
        settings.ssaoEnabled = ssaoEnabled;
        // toggling SSAO changes the mesh shader variant (USE_SSAO), so recompile (the loaded
        // variants draw meanwhile: every pass binds its AO texture or white)
        getSystem<RenderSystem>()->needReloadMeshVariants();
    }
}

bool Scene::isSSAOEnabled() const{
    return settings.ssaoEnabled;
}

void Scene::setSSAOMethod(SSAOMethod method){
    if (method == SSAOMethod::CLASSIC || method == SSAOMethod::CORTAO)
        settings.ssaoMethod = method;
}

SSAOMethod Scene::getSSAOMethod() const{
    return settings.ssaoMethod;
}

void Scene::setSSAOQuality(SSAOQuality quality){
    if (quality >= SSAOQuality::LOW && quality <= SSAOQuality::HIGH)
        settings.ssaoQuality = quality;
}

SSAOQuality Scene::getSSAOQuality() const{
    return settings.ssaoQuality;
}

void Scene::setSSAOCombine(SSAOCombine combine){
    if (combine == SSAOCombine::MULTIPLY || combine == SSAOCombine::MINIMUM)
        settings.ssaoCombine = combine;
}

SSAOCombine Scene::getSSAOCombine() const{
    return settings.ssaoCombine;
}

void Scene::setSSAOBentNormals(bool enabled){
    settings.ssaoBentNormals = enabled;
}

bool Scene::isSSAOBentNormals() const{
    return settings.ssaoBentNormals;
}

void Scene::setSSAOTemporal(bool enabled){
    settings.ssaoTemporal = enabled;
}

bool Scene::isSSAOTemporal() const{
    return settings.ssaoTemporal;
}

void Scene::setSSAOHalfResolution(bool enabled){
    settings.ssaoHalfResolution = enabled;
}

bool Scene::isSSAOHalfResolution() const{
    return settings.ssaoHalfResolution;
}

void Scene::setSSAODepthPyramid(bool enabled){
    settings.ssaoDepthPyramid = enabled;
}

bool Scene::isSSAODepthPyramid() const{
    return settings.ssaoDepthPyramid;
}

void Scene::setSSAORadius(float radius){
    if (std::isfinite(radius))
        settings.ssaoRadius = radius;
}

float Scene::getSSAORadius() const{
    return settings.ssaoRadius;
}

void Scene::setSSAOIntensity(float intensity){
    if (std::isfinite(intensity))
        settings.ssaoIntensity = intensity;
}

float Scene::getSSAOIntensity() const{
    return settings.ssaoIntensity;
}

void Scene::setSSAOBias(float bias){
    if (std::isfinite(bias))
        settings.ssaoBias = bias;
}

float Scene::getSSAOBias() const{
    return settings.ssaoBias;
}

void Scene::setSSAODebug(bool debug){
    settings.ssaoDebug = debug;
}

bool Scene::isSSAODebug() const{
    return settings.ssaoDebug;
}

void Scene::setSSREnabled(bool ssrEnabled){
    if (settings.ssrEnabled != ssrEnabled){
        settings.ssrEnabled = ssrEnabled;
        // SSR requires the depth pre-pass, so meshes must (re)build their depth shader
        getSystem<RenderSystem>()->needReloadMeshes();
    }
}

bool Scene::isSSREnabled() const{
    return settings.ssrEnabled;
}

void Scene::setSSRMaxDistance(float maxDistance){
    settings.ssrMaxDistance = maxDistance;
}

float Scene::getSSRMaxDistance() const{
    return settings.ssrMaxDistance;
}

void Scene::setSSRThickness(float thickness){
    settings.ssrThickness = thickness;
}

float Scene::getSSRThickness() const{
    return settings.ssrThickness;
}

void Scene::setSSRMaxSteps(int maxSteps){
    settings.ssrMaxSteps = maxSteps;
}

int Scene::getSSRMaxSteps() const{
    return settings.ssrMaxSteps;
}

void Scene::setSSRIntensity(float intensity){
    settings.ssrIntensity = intensity;
}

float Scene::getSSRIntensity() const{
    return settings.ssrIntensity;
}

void Scene::setSSRBlur(float blur){
    settings.ssrBlur = blur;
}

float Scene::getSSRBlur() const{
    return settings.ssrBlur;
}

void Scene::setSSRDebugMode(int mode){
    settings.ssrDebugMode = mode;
}

int Scene::getSSRDebugMode() const{
    return settings.ssrDebugMode;
}

void Scene::setFixedResolutionEnabled(bool fixedResolutionEnabled){
    if (settings.fixedResolutionEnabled != fixedResolutionEnabled){
        settings.fixedResolutionEnabled = fixedResolutionEnabled;
        // the offscreen target renders with PIP_RTT; (re)bake it on all
        // renderables so a runtime toggle works in exported builds too
        getSystem<RenderSystem>()->needReloadMeshes();
        getSystem<RenderSystem>()->needReloadUIs();
        getSystem<RenderSystem>()->needReloadSky();
        getSystem<RenderSystem>()->needReloadPoints();
        getSystem<RenderSystem>()->needReloadLines();
    }
}

bool Scene::isFixedResolutionEnabled() const{
    return settings.fixedResolutionEnabled;
}

void Scene::setFixedResolutionWidth(unsigned int width){
    settings.fixedResolutionWidth = width;
}

unsigned int Scene::getFixedResolutionWidth() const{
    return settings.fixedResolutionWidth;
}

void Scene::setFixedResolutionHeight(unsigned int height){
    settings.fixedResolutionHeight = height;
}

unsigned int Scene::getFixedResolutionHeight() const{
    return settings.fixedResolutionHeight;
}

void Scene::setFixedResolutionSize(unsigned int width, unsigned int height){
    settings.fixedResolutionWidth = width;
    settings.fixedResolutionHeight = height;
}

void Scene::setFixedResolutionFilter(TextureFilter filter){
    settings.fixedResolutionFilter = filter;
}

TextureFilter Scene::getFixedResolutionFilter() const{
    return settings.fixedResolutionFilter;
}

void Scene::setLightState(LightState state){
    if (settings.lightState != state){
        settings.lightState = state;
        getSystem<RenderSystem>()->needReloadMeshes();
    }
}

LightState Scene::getLightState() const{
    return settings.lightState;
}

void Scene::setGlobalIllumination(float intensity, Vector3 color){
    settings.globalIllumIntensity = intensity;
    settings.globalIllumColor = Color::sRGBToLinear(color);
    settings.globalIllumColorSRGB = color;
}

void Scene::setGlobalIllumination(float intensity){
    settings.globalIllumIntensity = intensity;
}

void Scene::setGlobalIllumination(Vector3 color){
    settings.globalIllumColor = Color::sRGBToLinear(color);
    settings.globalIllumColorSRGB = color;
}

float Scene::getGlobalIlluminationIntensity() const{
    return settings.globalIllumIntensity;
}

Vector3 Scene::getGlobalIlluminationColor() const{
    // not linearTosRGB(globalIllumColor): the float round trip drifts in the last digits
    return settings.globalIllumColorSRGB;
}

Vector3 Scene::getGlobalIlluminationColorLinear() const{
    return settings.globalIllumColor;
}

void Scene::setAmbientMode(AmbientMode source){
    settings.ambientMode = source;
}

AmbientMode Scene::getAmbientMode() const{
    return settings.ambientMode;
}

void Scene::setAmbientSkyColor(Vector3 color){
    settings.ambientSkyColor = Color::sRGBToLinear(color);
}

Vector3 Scene::getAmbientSkyColor() const{
    return Color::linearTosRGB(settings.ambientSkyColor);
}

Vector3 Scene::getAmbientSkyColorLinear() const{
    return settings.ambientSkyColor;
}

void Scene::setAmbientEquatorColor(Vector3 color){
    settings.ambientEquatorColor = Color::sRGBToLinear(color);
}

Vector3 Scene::getAmbientEquatorColor() const{
    return Color::linearTosRGB(settings.ambientEquatorColor);
}

Vector3 Scene::getAmbientEquatorColorLinear() const{
    return settings.ambientEquatorColor;
}

void Scene::setAmbientGroundColor(Vector3 color){
    settings.ambientGroundColor = Color::sRGBToLinear(color);
}

Vector3 Scene::getAmbientGroundColor() const{
    return Color::linearTosRGB(settings.ambientGroundColor);
}

Vector3 Scene::getAmbientGroundColorLinear() const{
    return settings.ambientGroundColor;
}

void Scene::setMaxLightsPerObject(int maxLightsPerObject){
    // a new capacity tier reloads the meshes (RenderSystem::update)
    settings.maxLightsPerObject = std::clamp(maxLightsPerObject, 1, MAX_LIGHTS_PER_OBJECT);
}

int Scene::getMaxLightsPerObject() const{
    return settings.maxLightsPerObject;
}

void Scene::setLitQuality(LitQuality litQuality){
    // a new quality reloads the lit meshes' variants (RenderSystem::update)
    settings.litQuality = litQuality;
}

LitQuality Scene::getLitQuality() const{
    return settings.litQuality;
}

void Scene::setPhysicalLightEV100(float ev100){
    // the lights in physical units resolve again (RenderSystem::resolveLights)
    if (std::isfinite(ev100))
        settings.physicalLightEV100 = std::clamp(ev100, -6.0f, 24.0f);
}

float Scene::getPhysicalLightEV100() const{
    return settings.physicalLightEV100;
}

void Scene::setCapsuleShadowsEnabled(bool enabled){
    // the lit variants take capsule shadows or leave them (RenderSystem::updateLightingFeatures)
    settings.capsuleShadowsEnabled = enabled;
}

bool Scene::isCapsuleShadowsEnabled() const{
    return settings.capsuleShadowsEnabled;
}

void Scene::setCapsuleShadowIntensity(float intensity){
    if (std::isfinite(intensity))
        settings.capsuleShadowIntensity = std::clamp(intensity, 0.0f, 1.0f);
}

float Scene::getCapsuleShadowIntensity() const{
    return settings.capsuleShadowIntensity;
}

void Scene::setCapsuleShadowSoftness(float softness){
    if (std::isfinite(softness))
        settings.capsuleShadowSoftness = std::clamp(softness, 0.0f, 2.0f);
}

float Scene::getCapsuleShadowSoftness() const{
    return settings.capsuleShadowSoftness;
}

void Scene::setAmbientLight2D(float intensity, Vector3 color){
    settings.ambientLight2DIntensity = intensity;
    settings.ambientLight2DColor = Color::sRGBToLinear(color);
}

void Scene::setAmbientLight2D(float intensity){
    settings.ambientLight2DIntensity = intensity;
}

void Scene::setAmbientLight2D(Vector3 color){
    settings.ambientLight2DColor = Color::sRGBToLinear(color);
}

float Scene::getAmbientLight2DIntensity() const{
    return settings.ambientLight2DIntensity;
}

Vector3 Scene::getAmbientLight2DColor() const{
    return Color::linearTosRGB(settings.ambientLight2DColor);
}

Vector3 Scene::getAmbientLight2DColorLinear() const{
    return settings.ambientLight2DColor;
}

void Scene::setLight2DSteps(int steps){
    // on and off is a variant of the 2D-lit meshes (RenderSystem::update), the count a uniform
    settings.light2DSteps = std::clamp(steps, 0, 16);
}

int Scene::getLight2DSteps() const{
    return settings.light2DSteps;
}

void Scene::setAmbientLight2DWithoutLights(bool enabled){
    settings.ambientLight2DWithoutLights = enabled;
}

bool Scene::isAmbientLight2DWithoutLights() const{
    return settings.ambientLight2DWithoutLights;
}

void Scene::setShadow2DQuality(ShadowQuality quality){
    settings.shadow2DQuality = quality;
}

ShadowQuality Scene::getShadow2DQuality() const{
    return settings.shadow2DQuality;
}

Vector2 Scene::getGravity2D() const{
    // getSystem is non-const but this lookup does not mutate the scene
    return const_cast<Scene*>(this)->getSystem<PhysicsSystem>()->getGravity2D();
}

void Scene::setGravity2D(Vector2 gravity){
    getSystem<PhysicsSystem>()->setGravity2D(gravity);
}

void Scene::setGravity2D(float x, float y){
    getSystem<PhysicsSystem>()->setGravity2D(x, y);
}

Vector3 Scene::getGravity3D() const{
    return const_cast<Scene*>(this)->getSystem<PhysicsSystem>()->getGravity3D();
}

void Scene::setGravity3D(Vector3 gravity){
    getSystem<PhysicsSystem>()->setGravity3D(gravity);
}

void Scene::setGravity3D(float x, float y, float z){
    getSystem<PhysicsSystem>()->setGravity3D(x, y, z);
}

void Scene::setPhysicsInterpolation(bool interpolation){
    getSystem<PhysicsSystem>()->setInterpolation(interpolation);
}

bool Scene::isPhysicsInterpolation() const{
    return const_cast<Scene*>(this)->getSystem<PhysicsSystem>()->isInterpolation();
}

bool Scene::rebuildPhysics(bool keepVelocities){
    return getSystem<PhysicsSystem>()->rebuildWorlds(keepVelocities);
}

void Scene::setPhysics2DSubSteps(int subSteps){
#ifdef JASPERENGINE_PHYSICS_2D
    getSystem<PhysicsSystem>()->setSubSteps2D(subSteps);
#else
    (void)subSteps;
#endif
}

int Scene::getPhysics2DSubSteps() const{
#ifdef JASPERENGINE_PHYSICS_2D
    return const_cast<Scene*>(this)->getSystem<PhysicsSystem>()->getSubSteps2D();
#else
    return SceneSettings().physics2DSubSteps;
#endif
}

void Scene::setFixedTimestep(float seconds){
    settings.fixedTimestep = (std::isfinite(seconds) && seconds > 0.0f) ? seconds : 0.0f;
}

float Scene::getFixedTimestep() const{
    return settings.fixedTimestep;
}

const ScenePhysics2DSettings& Scene::getPhysics2DWorldSettings() const{
    return const_cast<Scene*>(this)->getSystem<PhysicsSystem>()->getWorldSettings2D();
}

void Scene::setPhysics2DWorldSettings(const ScenePhysics2DSettings& settings){
    getSystem<PhysicsSystem>()->setWorldSettings2D(settings);
}

const ScenePhysics3DSettings& Scene::getPhysics3DWorldSettings() const{
    return const_cast<Scene*>(this)->getSystem<PhysicsSystem>()->getWorldSettings3D();
}

void Scene::setPhysics3DWorldSettings(const ScenePhysics3DSettings& settings){
    getSystem<PhysicsSystem>()->setWorldSettings3D(settings);
}

void Scene::setPhysics2DPointsPerMeter(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.pointsPerMeter = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DPointsPerMeter() const{
    return getPhysics2DWorldSettings().pointsPerMeter;
}

void Scene::setPhysics2DMaxRotation(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.maxRotation = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DMaxRotation() const{
    return getPhysics2DWorldSettings().maxRotation;
}

void Scene::setPhysics2DContactHertz(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.contactHertz = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DContactHertz() const{
    return getPhysics2DWorldSettings().contactHertz;
}

void Scene::setPhysics2DContactDampingRatio(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.contactDampingRatio = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DContactDampingRatio() const{
    return getPhysics2DWorldSettings().contactDampingRatio;
}

void Scene::setPhysics2DContactPushSpeed(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.contactPushSpeed = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DContactPushSpeed() const{
    return getPhysics2DWorldSettings().contactPushSpeed;
}

void Scene::setPhysics2DContactOffset(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.contactOffset = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DContactOffset() const{
    return getPhysics2DWorldSettings().contactOffset;
}

void Scene::setPhysics2DJointHertz(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.jointHertz = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DJointHertz() const{
    return getPhysics2DWorldSettings().jointHertz;
}

void Scene::setPhysics2DJointDampingRatio(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.jointDampingRatio = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DJointDampingRatio() const{
    return getPhysics2DWorldSettings().jointDampingRatio;
}

void Scene::setPhysics2DBounceThreshold(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.bounceThreshold = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DBounceThreshold() const{
    return getPhysics2DWorldSettings().bounceThreshold;
}

void Scene::setPhysics2DMaxLinearSpeed(float value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.maxLinearSpeed = value;
    setPhysics2DWorldSettings(settings);
}

float Scene::getPhysics2DMaxLinearSpeed() const{
    return getPhysics2DWorldSettings().maxLinearSpeed;
}

void Scene::setPhysics2DWarmStarting(bool value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.warmStarting = value;
    setPhysics2DWorldSettings(settings);
}

bool Scene::isPhysics2DWarmStarting() const{
    return getPhysics2DWorldSettings().warmStarting;
}

void Scene::setPhysics2DContinuous(bool value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.continuous = value;
    setPhysics2DWorldSettings(settings);
}

bool Scene::isPhysics2DContinuous() const{
    return getPhysics2DWorldSettings().continuous;
}

void Scene::setPhysics2DSleep(bool value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.sleep = value;
    setPhysics2DWorldSettings(settings);
}

bool Scene::isPhysics2DSleep() const{
    return getPhysics2DWorldSettings().sleep;
}

void Scene::setPhysics2DContinuousChains(bool value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.continuousChains = value;
    setPhysics2DWorldSettings(settings);
}

bool Scene::isPhysics2DContinuousChains() const{
    return getPhysics2DWorldSettings().continuousChains;
}

void Scene::setPhysics2DContinuousPairs(bool value){
    ScenePhysics2DSettings settings = getPhysics2DWorldSettings();
    settings.continuousPairs = value;
    setPhysics2DWorldSettings(settings);
}

bool Scene::isPhysics2DContinuousPairs() const{
    return getPhysics2DWorldSettings().continuousPairs;
}

void Scene::setPhysics3DVelocityIterations(int value){
    ScenePhysics3DSettings settings = getPhysics3DWorldSettings();
    settings.velocityIterations = value;
    setPhysics3DWorldSettings(settings);
}

int Scene::getPhysics3DVelocityIterations() const{
    return getPhysics3DWorldSettings().velocityIterations;
}

void Scene::setPhysics3DPositionIterations(int value){
    ScenePhysics3DSettings settings = getPhysics3DWorldSettings();
    settings.positionIterations = value;
    setPhysics3DWorldSettings(settings);
}

int Scene::getPhysics3DPositionIterations() const{
    return getPhysics3DWorldSettings().positionIterations;
}

void Scene::setPhysics3DBounceThreshold(float value){
    ScenePhysics3DSettings settings = getPhysics3DWorldSettings();
    settings.bounceThreshold = value;
    setPhysics3DWorldSettings(settings);
}

float Scene::getPhysics3DBounceThreshold() const{
    return getPhysics3DWorldSettings().bounceThreshold;
}

void Scene::setPhysics3DSleepThreshold(float value){
    ScenePhysics3DSettings settings = getPhysics3DWorldSettings();
    settings.sleepThreshold = value;
    setPhysics3DWorldSettings(settings);
}

float Scene::getPhysics3DSleepThreshold() const{
    return getPhysics3DWorldSettings().sleepThreshold;
}

void Scene::setPhysics3DSpeculativeDistance(float value){
    ScenePhysics3DSettings settings = getPhysics3DWorldSettings();
    settings.speculativeDistance = value;
    setPhysics3DWorldSettings(settings);
}

float Scene::getPhysics3DSpeculativeDistance() const{
    return getPhysics3DWorldSettings().speculativeDistance;
}

void Scene::setPhysics3DCollisionSteps(int value){
    ScenePhysics3DSettings settings = getPhysics3DWorldSettings();
    settings.collisionSteps = value;
    setPhysics3DWorldSettings(settings);
}

int Scene::getPhysics3DCollisionSteps() const{
    return getPhysics3DWorldSettings().collisionSteps;
}

void Scene::setDefaultMeshShader(const std::string& path){
    if (settings.defaultMeshShader != path){
        settings.defaultMeshShader = path;
        getSystem<RenderSystem>()->needReloadMeshes();
    }
}

const std::string& Scene::getDefaultMeshShader() const{
    return settings.defaultMeshShader;
}

void Scene::setDefaultUIShader(const std::string& path){
    if (settings.defaultUIShader != path){
        settings.defaultUIShader = path;
        getSystem<RenderSystem>()->needReloadUIs();
    }
}

const std::string& Scene::getDefaultUIShader() const{
    return settings.defaultUIShader;
}

void Scene::setDefaultSkyShader(const std::string& path){
    if (settings.defaultSkyShader != path){
        settings.defaultSkyShader = path;
        getSystem<RenderSystem>()->needReloadSky();
    }
}

const std::string& Scene::getDefaultSkyShader() const{
    return settings.defaultSkyShader;
}

void Scene::setDefaultPointsShader(const std::string& path){
    if (settings.defaultPointsShader != path){
        settings.defaultPointsShader = path;
        getSystem<RenderSystem>()->needReloadPoints();
    }
}

const std::string& Scene::getDefaultPointsShader() const{
    return settings.defaultPointsShader;
}

void Scene::setDefaultLinesShader(const std::string& path){
    if (settings.defaultLinesShader != path){
        settings.defaultLinesShader = path;
        getSystem<RenderSystem>()->needReloadLines();
    }
}

const std::string& Scene::getDefaultLinesShader() const{
    return settings.defaultLinesShader;
}

void Scene::setDefaultCustomShader(ShaderType type, const std::string& path){
    switch (type){
        case ShaderType::MESH:   setDefaultMeshShader(path);   break;
        case ShaderType::UI:     setDefaultUIShader(path);     break;
        case ShaderType::SKYBOX: setDefaultSkyShader(path);    break;
        case ShaderType::POINTS: setDefaultPointsShader(path); break;
        case ShaderType::LINES:  setDefaultLinesShader(path);  break;
        default: break; // internal pass types cannot have scene defaults
    }
}

const std::string& Scene::getDefaultCustomShader(ShaderType type) const{
    static const std::string empty;
    switch (type){
        case ShaderType::MESH:   return settings.defaultMeshShader;
        case ShaderType::UI:     return settings.defaultUIShader;
        case ShaderType::SKYBOX: return settings.defaultSkyShader;
        case ShaderType::POINTS: return settings.defaultPointsShader;
        case ShaderType::LINES:  return settings.defaultLinesShader;
        default: return empty;
    }
}

const ShaderRef& Scene::getDefaultShaderRef(ShaderType type) const{
    static const ShaderRef empty;
    switch (type){
        case ShaderType::MESH:   return settings.defaultMeshShader;
        case ShaderType::UI:     return settings.defaultUIShader;
        case ShaderType::SKYBOX: return settings.defaultSkyShader;
        case ShaderType::POINTS: return settings.defaultPointsShader;
        case ShaderType::LINES:  return settings.defaultLinesShader;
        default: return empty;
    }
}

void Scene::setDefaultShaderRef(ShaderType type, const ShaderRef& ref){
    setDefaultCustomShader(type, ref.path);
    switch (type){
        case ShaderType::MESH:   settings.defaultMeshShader = ref;   break;
        case ShaderType::UI:     settings.defaultUIShader = ref;     break;
        case ShaderType::SKYBOX: settings.defaultSkyShader = ref;    break;
        case ShaderType::POINTS: settings.defaultPointsShader = ref; break;
        case ShaderType::LINES:  settings.defaultLinesShader = ref;  break;
        default: break;
    }
}

// null for the types without a scene default
static ShaderUniformValues* defaultShaderUniformsField(SceneSettings& settings, ShaderType type){
    switch (type){
        case ShaderType::MESH:   return &settings.defaultMeshShaderUniforms;
        case ShaderType::UI:     return &settings.defaultUIShaderUniforms;
        case ShaderType::SKYBOX: return &settings.defaultSkyShaderUniforms;
        case ShaderType::POINTS: return &settings.defaultPointsShaderUniforms;
        case ShaderType::LINES:  return &settings.defaultLinesShaderUniforms;
        default: return nullptr;
    }
}

// `logged`: the caller's own flag, so a script calling it every frame says so once per call site
static ShaderUniformValues* writableDefaultShaderUniforms(SceneSettings& settings, ShaderType type, std::atomic<bool>& logged){
    ShaderUniformValues* field = defaultShaderUniformsField(settings, type);
    if (!field && !logged.exchange(true))
        Log::error("Shader type %i has no scene default shader: only mesh, UI, sky, points and lines do", (int)type);
    return field;
}

void Scene::setDefaultShaderUniforms(ShaderType type, const ShaderUniformValues& values){
    static std::atomic<bool> logged{false};
    ShaderUniformValues* field = writableDefaultShaderUniforms(settings, type, logged);
    if (!field || *field == values)
        return;
    *field = values;
    getSystem<RenderSystem>()->needUpdateDefaultShaderUniforms(type);
}

const ShaderUniformValues& Scene::getDefaultShaderUniforms(ShaderType type) const{
    static const ShaderUniformValues empty;
    const ShaderUniformValues* field = defaultShaderUniformsField(const_cast<SceneSettings&>(settings), type);
    return field ? *field : empty;
}

void Scene::setDefaultShaderUniform(ShaderType type, const std::string& name, const Vector4& value){
    static std::atomic<bool> logged{false};
    ShaderUniformValues* field = writableDefaultShaderUniforms(settings, type, logged);
    if (!field)
        return;
    if (ShaderUniforms::has(*field, name) && ShaderUniforms::get(*field, name) == value)
        return;
    if (ShaderUniforms::set(*field, name, value))
        getSystem<RenderSystem>()->needUpdateDefaultShaderUniforms(type);
}

void Scene::setDefaultShaderUniform(ShaderType type, const std::string& name, const Vector3& value){
    setDefaultShaderUniform(type, name, Vector4(value.x, value.y, value.z, 0.0f));
}

void Scene::setDefaultShaderUniform(ShaderType type, const std::string& name, const Vector2& value){
    setDefaultShaderUniform(type, name, Vector4(value.x, value.y, 0.0f, 0.0f));
}

void Scene::setDefaultShaderUniform(ShaderType type, const std::string& name, float value){
    setDefaultShaderUniform(type, name, Vector4(value, 0.0f, 0.0f, 0.0f));
}

Vector4 Scene::getDefaultShaderUniform(ShaderType type, const std::string& name) const{
    return ShaderUniforms::get(getDefaultShaderUniforms(type), name);
}

bool Scene::hasDefaultShaderUniform(ShaderType type, const std::string& name) const{
    return ShaderUniforms::has(getDefaultShaderUniforms(type), name);
}

bool Scene::removeDefaultShaderUniform(ShaderType type, const std::string& name){
    static std::atomic<bool> logged{false};
    ShaderUniformValues* field = writableDefaultShaderUniforms(settings, type, logged);
    if (!field || !ShaderUniforms::remove(*field, name))
        return false;
    getSystem<RenderSystem>()->needUpdateDefaultShaderUniforms(type);
    return true;
}

const ShaderUniformValues* Scene::getInheritedShaderUniforms(ShaderType type, const std::string& ownShader) const{
    if (!ownShader.empty() || getDefaultCustomShader(type).empty())
        return nullptr;
    const ShaderUniformValues& values = getDefaultShaderUniforms(type);
    return values.empty() ? nullptr : &values;
}

const std::vector<PostProcessPass>& Scene::getPostProcessPasses() const{
    return settings.postProcess;
}

void Scene::setPostProcessPasses(const std::vector<PostProcessPass>& passes){
    // only uniform values changed: keep the compiled chain
    bool sameChain = passes.size() == settings.postProcess.size();
    for (size_t i = 0; sameChain && i < passes.size(); i++){
        // (textures are bound when the chain loads)
        sameChain = passes[i].shader == settings.postProcess[i].shader &&
                    passes[i].enabled == settings.postProcess[i].enabled &&
                    passes[i].textures == settings.postProcess[i].textures;
    }

    settings.postProcess = passes;

    if (sameChain){
        getSystem<RenderSystem>()->needUpdatePostProcessUniforms();
    }else{
        getSystem<RenderSystem>()->needReloadPostProcess();
    }
}

void Scene::setPostProcessUniform(unsigned int index, const std::string& name, const Vector4& value){
    if (index >= settings.postProcess.size()){
        Log::error("Post-process pass %u does not exist, cannot set uniform '%s'", index, name.c_str());
        return;
    }

    if (ShaderUniforms::set(settings.postProcess[index].uniforms, name, value))
        getSystem<RenderSystem>()->needUpdatePostProcessUniforms();
}

void Scene::setPostProcessUniform(unsigned int index, const std::string& name, const Vector3& value){
    setPostProcessUniform(index, name, Vector4(value.x, value.y, value.z, 0.0f));
}

void Scene::setPostProcessUniform(unsigned int index, const std::string& name, const Vector2& value){
    setPostProcessUniform(index, name, Vector4(value.x, value.y, 0.0f, 0.0f));
}

void Scene::setPostProcessUniform(unsigned int index, const std::string& name, float value){
    setPostProcessUniform(index, name, Vector4(value, 0.0f, 0.0f, 0.0f));
}

Vector4 Scene::getPostProcessUniform(unsigned int index, const std::string& name) const{
    if (index >= settings.postProcess.size())
        return Vector4::ZERO;

    return ShaderUniforms::get(settings.postProcess[index].uniforms, name);
}

bool Scene::removePostProcessUniform(unsigned int index, const std::string& name){
    if (index >= settings.postProcess.size())
        return false;

    if (!ShaderUniforms::remove(settings.postProcess[index].uniforms, name))
        return false;

    getSystem<RenderSystem>()->needUpdatePostProcessUniforms();
    return true;
}

bool Scene::setPostProcessGlobalBinding(unsigned int index, const std::string& member, const std::string& global){
    if (index >= settings.postProcess.size()){
        Log::error("Post-process pass %u does not exist, cannot bind '%s'", index, member.c_str());
        return false;
    }
    if (!ShaderGlobals::setBinding(settings.postProcess[index].shaderGlobalBindings, member, global))
        return false;

    getSystem<RenderSystem>()->needUpdatePostProcessUniforms();
    return true;
}

std::string Scene::getPostProcessGlobalBinding(unsigned int index, const std::string& member) const{
    if (index >= settings.postProcess.size())
        return "";

    return ShaderGlobals::getBinding(settings.postProcess[index].shaderGlobalBindings, member);
}

const PostProcessingSettings& Scene::getPostProcessing() const{
    return settings.postProcessing;
}

void Scene::setPostProcessing(const PostProcessingSettings& postProcessing){
    PostProcessingSettings clamped = postProcessing;
    clamped.clamp();
    if (clamped == settings.postProcessing)
        return;
    settings.postProcessing = clamped;
    getSystem<RenderSystem>()->needUpdatePostProcessing();
}

void Scene::setPostProcessPassEnabled(unsigned int index, bool enabled){
    if (index >= settings.postProcess.size()){
        Log::error("Post-process pass %u does not exist, cannot enable it", index);
        return;
    }
    if (settings.postProcess[index].enabled == enabled)
        return;

    settings.postProcess[index].enabled = enabled;
    getSystem<RenderSystem>()->needReloadPostProcess();
}

bool Scene::isPostProcessPassEnabled(unsigned int index) const{
    if (index >= settings.postProcess.size())
        return false;

    return settings.postProcess[index].enabled;
}

bool Scene::canReceiveUIEvents(){
    switch (this->uiEventState) {
        case UIEventState::ENABLED:
            return true;
        case UIEventState::DISABLED:
            return false;
        case UIEventState::NOT_SET:
        default:
            Signature cameraSignature = getSignature(getCamera());
            if (cameraSignature.test(getComponentId<CameraComponent>())){
                return getComponent<CameraComponent>(getCamera()).type == CameraType::CAMERA_UI;
            }

            return false;
    }
}

UIEventState Scene::getEnableUIEvents() const{
    return this->uiEventState;
}

void Scene::setEnableUIEvents(UIEventState enableUIEvents){
    this->uiEventState = enableUIEvents;
}

void Scene::enableUIEvents(){
    this->uiEventState = UIEventState::ENABLED;
}

bool Scene::isEnableUIEvents() const{
    return this->uiEventState != UIEventState::DISABLED;
}

void Scene::setEnableUIEvents(bool enableUIEvents){
    this->uiEventState = enableUIEvents ? UIEventState::ENABLED : UIEventState::DISABLED;
}

void Scene::load(){
    if (camera == NULL_ENTITY){
        camera = resolveDisplayCamera(NULL_ENTITY);
    }

    if (!Engine::isViewLoaded())
        return;
    // loaded in a lost context and not released at its loss (a scene a loading thread was
    // building then): its objects go first, or its meshes would keep the lost context's handles
    const uint64_t context = SystemRender::getContextId();
    const uint64_t loadedIn = gpuContext.load();
    if (loadedIn != 0 && loadedIn != context && !gpuReleased.load())
        Engine::releaseSceneGpuOfLostContext(this);

    for (auto const &pair: systems) {
        pair.second->load();
    }
    gpuContext.store(context);
    gpuReleased.store(false);
}

BakedLightingRuntime& Scene::getBakedLightingRuntime(){
    if (!bakedLightingRuntime){
        bakedLightingRuntime = std::make_unique<BakedLightingRuntime>(this);
    }
    return *bakedLightingRuntime;
}

SceneBvh& Scene::getPickBvh(){
    if (!pickBvh){
        pickBvh = std::make_unique<SceneBvh>(this);
    }
    return *pickBvh;
}

DebugDrawState& Scene::getDebugDraw(){
    if (!debugDrawState){
        debugDrawState = std::make_unique<DebugDrawState>(this);
    }
    return *debugDrawState;
}

void Scene::notifyPickStructure(Signature components){
    if (pickBvh && pickBvh->tracks(components)){
        pickBvh->markStructureChanged();
    }
}

void Scene::notifyPickDirty(Entity entity){
    if (pickBvh){
        pickBvh->markDirty(entity);
    }
}

void Scene::destroy(){
    for (auto const& pair : systems){
        pair.second->destroy();
    }
}

void Scene::releaseGpu(){
    for (auto const& pair : systems){
        pair.second->releaseGpu();
    }
    gpuReleased.store(true);
}

void Scene::restoreGpu(){
    if (camera == NULL_ENTITY){
        camera = resolveDisplayCamera(NULL_ENTITY);
    }

    if (!Engine::isViewLoaded())
        return;
    for (auto const& pair : systems){
        pair.second->restoreGpu();
    }
    gpuContext.store(SystemRender::getContextId());
    gpuReleased.store(false);
}

void Scene::releaseLiveScenesGpu(){
    LiveSceneRegistry& live = liveSceneRegistry();
    std::vector<Scene*> snapshot;
    {
        std::lock_guard<std::mutex> lock(live.mutex);
        live.releasing = true;
        live.releaser = std::this_thread::get_id();
        snapshot = live.scenes;
    }
    // (outside the lock: a system's release may make or delete a Scene)
    for (Scene* scene : snapshot){
        {
            std::lock_guard<std::mutex> lock(live.mutex);
            if (std::find(live.scenes.begin(), live.scenes.end(), scene) == live.scenes.end())
                continue;
        }
        if (scene->gpuContext.load() == 0 || scene->gpuReleased.load())
            continue;
        scene->releaseGpu();
    }
    {
        std::lock_guard<std::mutex> lock(live.mutex);
        live.releasing = false;
    }
    live.released.notify_all();
}

void Scene::scheduleSubSystem(const std::string& name, SubSystem* system, const SystemDescriptor& descriptor){
    SystemDescriptor entry = descriptor;
    entry.name = name;

    entry.phase = SystemPhase::FixedUpdate;
    scheduler.add(entry, [system](SystemContext& context){ system->fixedUpdate(context.dt); }, system);
    entry.phase = SystemPhase::Update;
    scheduler.add(entry, [system](SystemContext& context){ system->update(context.dt); }, system);
    entry.phase = SystemPhase::Draw;
    scheduler.add(entry, [system](SystemContext&){ system->draw(); }, system);
}

ScheduledSystem& Scene::addSystemFunction(SystemDescriptor descriptor, std::function<void(SystemContext&)> function){
    return scheduler.add(std::move(descriptor), std::move(function));
}

SystemScheduler& Scene::getScheduler(){
    return scheduler;
}

void Scene::destroyHierarchyNow(Entity entity){
    ObjectManager::destroyImmediate(this, entity);
}

// Each phase starts with the holes of entities destroyed since closed (ComponentArray): the
// systems then find a settled array, and nothing destroyed before keeps a hole across frames
void Scene::draw(){
    compactComponents();
    scheduler.runPhase(*this, SystemPhase::Draw, 0.0);
    endFrame();
}

void Scene::update(double dt){
    compactComponents();
    scheduler.runPhase(*this, SystemPhase::Update, dt);
    scheduler.runPhase(*this, SystemPhase::PostUpdate, dt);
}

void Scene::fixedUpdate(double dt){
    compactComponents();
    scheduler.runPhase(*this, SystemPhase::FixedUpdate, dt);
}

void Scene::endFrame(){
    // what every enabled system's gate is past, else what is older than two frames
    Tick trimmed = frameEndTicks[0];
    Tick gate;
    if (scheduler.oldestGate(gate)){
        trimmed = gate;
    }
    if (trimmed > 0){
        trimRemovedComponents(trimmed);
    }
    frameEndTicks[0] = frameEndTicks[1];
    frameEndTicks[1] = getChangeClock().peek();
}

void Scene::updateCameraSize(){
    const Rect view = Engine::getViewRect();
    updateCanvasScale(view.getWidth(), view.getHeight(), (float)Engine::getCanvasWidth(), (float)Engine::getCanvasHeight(), Screen::getDpi());

    // and the default camera the display falls back to while the scene's camera is off
    const Entity fallback = (defaultCamera != NULL_ENTITY && defaultCamera != camera && isEntityCreated(defaultCamera)) ? defaultCamera : NULL_ENTITY;
    // none before load() picks one, nor once its GameObject is destroyed: nothing to size (the
    // display falls back to the default camera, drawsWorldThrough)
    const Entity own = (camera != NULL_ENTITY && isEntityCreated(camera)) ? camera : NULL_ENTITY;
    if (isUIScaled()){
        if (own != NULL_ENTITY)
            getSystem<RenderSystem>()->updateCameraSizeForCanvas(own, canvasScale.uiWidth, canvasScale.uiHeight);
        if (fallback != NULL_ENTITY)
            getSystem<RenderSystem>()->updateCameraSizeForCanvas(fallback, canvasScale.uiWidth, canvasScale.uiHeight);
    }else{
        if (own != NULL_ENTITY)
            getSystem<RenderSystem>()->updateCameraSize(own);
        if (fallback != NULL_ENTITY)
            getSystem<RenderSystem>()->updateCameraSize(fallback);
    }
}

void Scene::setCanvasScaler(const CanvasScalerSettings& settings){
    this->settings.canvasScaler = settings;
    // a scene the Engine runs lays out in it from the next frame (the editor applies its own)
    if (Engine::isViewLoaded() && Engine::isSceneRunning(this))
        updateCameraSize();
}

const CanvasScalerSettings& Scene::getCanvasScaler() const{
    return settings.canvasScaler;
}

void Scene::setCanvasScalerUseProjectDefault(bool useProjectDefault){
    settings.canvasScalerUseProjectDefault = useProjectDefault;
    if (Engine::isViewLoaded() && Engine::isSceneRunning(this))
        updateCameraSize();
}

bool Scene::isCanvasScalerUseProjectDefault() const{
    return settings.canvasScalerUseProjectDefault;
}

const CanvasScalerSettings& Scene::getEffectiveCanvasScaler() const{
    return settings.canvasScalerUseProjectDefault ? Engine::getDefaultCanvasScaler() : settings.canvasScaler;
}

void Scene::updateCanvasScale(float viewWidth, float viewHeight, float canvasWidth, float canvasHeight, float screenDpi){
    canvasScale = CanvasScaler::compute(getEffectiveCanvasScaler(), viewWidth, viewHeight, canvasWidth, canvasHeight, screenDpi, canvasScale);
    // a FollowGameCanvas result before a valid view: nothing is scaled
    if (getEffectiveCanvasScaler().mode == UIScaleMode::FollowGameCanvas)
        canvasScale.scaled = false;
}

const CanvasScalerResult& Scene::getCanvasScale() const{
    return canvasScale;
}

bool Scene::isUIScaled() const{
    if (!canvasScale.scaled)
        return false;
    // (EntityRegistry has no const lookup)
    const CameraComponent* cameraComponent = const_cast<Scene*>(this)->findComponent<CameraComponent>(camera);
    return cameraComponent && cameraComponent->type == CameraType::CAMERA_UI;
}

bool Scene::isDocumentScaled() const{
    return canvasScale.scaled;
}

Vector2 Scene::canvasToUI(const Vector2& canvasPoint) const{
    const int canvasWidth = Engine::getCanvasWidth();
    const int canvasHeight = Engine::getCanvasHeight();
    if (!isUIScaled() || canvasWidth <= 0 || canvasHeight <= 0)
        return canvasPoint;
    return Vector2(canvasPoint.x * canvasScale.uiWidth / (float)canvasWidth, canvasPoint.y * canvasScale.uiHeight / (float)canvasHeight);
}

Vector2 Scene::uiToCanvas(const Vector2& uiPoint) const{
    const int canvasWidth = Engine::getCanvasWidth();
    const int canvasHeight = Engine::getCanvasHeight();
    if (!isUIScaled() || canvasScale.uiWidth <= 0.0f || canvasScale.uiHeight <= 0.0f)
        return uiPoint;
    return Vector2(uiPoint.x * (float)canvasWidth / canvasScale.uiWidth, uiPoint.y * (float)canvasHeight / canvasScale.uiHeight);
}
