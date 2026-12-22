// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxPreviewScene.h"

#include "Engine.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "component/SkyboxComponent.h"
#include "math/Rect.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/LineRenderer.h"
#include "object/Primitive.h"
#include "object/environment/Skybox.h"
#include "render/CameraRender.h"
#include "render/FrameReadback.h"
#include "render/ObjectRender.h"
#include "render/PipelineState.h"
#include "subsystem/RenderSystem.h"
#include "texture/Texture.h"
#include "util/Angle.h"
#include "vfx/VfxEffectAsset.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace jasperengine::editor::vfxedit {

namespace {

    std::vector<VfxPreviewScene*>& vfxPrevLiveScenes(){
        static std::vector<VfxPreviewScene*> scenes;
        return scenes;
    }

    bool& vfxPrevInFrame(){
        static bool inFrame = false;
        return inFrame;
    }

    std::function<void()>& vfxPrevFrameRequester(){
        static std::function<void()> requester;
        return requester;
    }

    // a video plate: a backdrop or foreground plate is a textured wall of this scene, which shows an
    // image only (a video Media layer plays through its instance's own VfxVideoSource, a plate has
    // none), so a video plate is reported and not drawn
    bool vfxPrevIsVideo(const std::string& path){
        const size_t dot = path.find_last_of('.');
        if (dot == std::string::npos)
            return false;
        std::string extension = path.substr(dot);
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return (char)std::tolower(c); });
        return extension == ".webm" || extension == ".mp4" || extension == ".mov" || extension == ".mkv" || extension == ".ogv";
    }

    // a unit quad facing +Z (a wall) turned to face the camera, w x h at `center`
    Matrix4 vfxPrevFacingQuad(const VfxCameraSetup& camera, const Vector3& center, float width, float height){
        const Vector3 r = camera.right() * width;
        const Vector3 u = camera.trueUp() * height;
        const Vector3 back = camera.forward() * -1.0f;
        Matrix4 model;
        model.setColumn(0, Vector4(r.x, r.y, r.z, 0.0f));
        model.setColumn(1, Vector4(u.x, u.y, u.z, 0.0f));
        model.setColumn(2, Vector4(back.x, back.y, back.z, 0.0f));
        model.setColumn(3, Vector4(center.x, center.y, center.z, 1.0f));
        return model;
    }

}

VfxPreviewScene::VfxPreviewScene(uint32_t id): viewId(id){
    vfxPrevLiveScenes().push_back(this);
}

VfxPreviewScene::~VfxPreviewScene(){
    std::vector<VfxPreviewScene*>& live = vfxPrevLiveScenes();
    live.erase(std::remove(live.begin(), live.end(), this), live.end());
    releaseGpu();
}

void VfxPreviewScene::setInEditorFrame(bool inFrame){
    vfxPrevInFrame() = inFrame;
}

bool VfxPreviewScene::isInEditorFrame(){
    return vfxPrevInFrame();
}

void VfxPreviewScene::setFrameRequester(std::function<void()> requester){
    vfxPrevFrameRequester() = std::move(requester);
}

void VfxPreviewScene::releaseAllGpu(){
    for (VfxPreviewScene* scene : vfxPrevLiveScenes())
        scene->releaseGpu();
}

// ---------------------------------------------------------------- what plays

void VfxPreviewScene::ensureInstance(){
    if (instance)
        return;
    instance = vfx::VfxInstance::create();
    applyInstanceState();
    // a new instance (after a GPU release) shows the time the scene was at
    instance->setTime(time);
}

void VfxPreviewScene::applyInstanceState(){
    if (!instance)
        return;
    // a preview always draws the layers, whatever the device tier and the bake (R37)
    instance->setRenderMode(vfx::RenderMode::Live);
    instance->setLoop(vfx::LoopMode::Asset);
    instance->setEffect(effect);
    instance->setTransform(transform);
    if (seed != 0)
        instance->setSeed(seed);
    else if (effect)
        instance->setSeed(effect->document().seed);
    instance->setSoloLayer(solo);
    for (size_t i = 0; i < hidden.size(); i++)
        instance->setLayerHidden((uint32_t)i, hidden[i]);
}

void VfxPreviewScene::setEffect(std::shared_ptr<vfx::VfxEffectAsset> value){
    effect = std::move(value);
    if (instance)
        applyInstanceState();
    updated = false;
}

void VfxPreviewScene::setSeed(uint32_t value){
    seed = value;
    if (instance)
        applyInstanceState();
    updated = false;
}

void VfxPreviewScene::setTransform(const Matrix4& world){
    transform = world;
    if (instance)
        instance->setTransform(world);
    updated = false;
}

vfx::VfxInstance& VfxPreviewScene::editInstance(){
    ensureInstance();
    updated = false;
    return *instance;
}

void VfxPreviewScene::clearInstanceValues(){
    if (!instance)
        return;
    instance->clearOverrides();
    if (effect){
        for (const vfx::CompiledPath& path : effect->compiled().paths)
            instance->clearPath(path.id);
    }
    updated = false;
}

void VfxPreviewScene::setSoloLayer(int32_t layer){
    solo = layer;
    if (instance)
        instance->setSoloLayer(layer);
    updated = false;
}

void VfxPreviewScene::setLayerHidden(uint32_t layer, bool on){
    if (hidden.size() <= layer)
        hidden.resize((size_t)layer + 1, false);
    hidden[layer] = on;
    if (instance)
        instance->setLayerHidden(layer, on);
    updated = false;
}

void VfxPreviewScene::clearHiddenLayers(){
    for (size_t i = 0; i < hidden.size(); i++){
        if (hidden[i] && instance)
            instance->setLayerHidden((uint32_t)i, false);
    }
    hidden.clear();
    updated = false;
}

void VfxPreviewScene::setScreenEffects(bool on){
    screenEffects = on;
    updated = false;
}

// ---------------------------------------------------------------- clock

void VfxPreviewScene::update(double dt){
    ensureInstance();
    vfx::VfxUpdate step;
    step.dt = dt;
    step.cameraPosition = camera.position;
    step.cameraForward = camera.forward();
    step.cameraUp = camera.trueUp();
    step.cameraRight = camera.right();
    step.viewProjection = camera.viewProjection();
    step.viewportAspect = camera.aspect;
    step.visible = true;
    step.screenEffects = screenEffects;
    step.flashScale = 1.0f;
    step.submitScreen = true;
    // The instance submits its flashes and overlays to the engine's collector, which the base
    // scene's main camera draws: what the game submitted this frame is put back after, and what
    // this update submitted is kept here for this scene's own frame
    vfx::ScreenCollector& global = vfx::ScreenCollector::instance();
    const vfx::ScreenCollector saved = global;
    global.clear();
    instance->update(step);
    screen = global;
    global = saved;
    time = instance->time();

    // R15: the Screen layers' shake moves the preview's own camera
    shake = Vector2(0.0f, 0.0f);
    const vfx::FrameState& f = instance->frame();
    for (size_t i = 0; i < f.layers.size(); i++){
        const vfx::LayerFrame& layer = f.layers[i];
        if (layer.type != vfx::LayerType::Screen || !layer.live || !layer.shake.active || !screenEffects)
            continue;
        if ((i < hidden.size() && hidden[i]) || (solo >= 0 && solo != (int32_t)i))
            continue;
        shake.x += layer.shake.previewOffset.x;
        shake.y += layer.shake.previewOffset.y;
    }

    items.clear();
    if (instance->hasDraws()){
        items.emplace_back();
        instance->fillQueueItem(items.back());
    }
    updated = true;
}

void VfxPreviewScene::seek(double seconds){
    ensureInstance();
    instance->setTime(std::max(0.0, seconds));
    update(0.0);
}

void VfxPreviewScene::advance(double dt){
    update(std::max(0.0, dt));
}

const vfx::FrameState* VfxPreviewScene::frame() const{
    return instance && updated ? &instance->frame() : nullptr;
}

uint32_t VfxPreviewScene::particleCount() const{
    return instance ? instance->particleCount() : 0u;
}

uint64_t VfxPreviewScene::stateHash() const{
    return instance ? instance->stateHash() : 0u;
}

bool VfxPreviewScene::finished() const{
    return !instance || instance->finished();
}

bool VfxPreviewScene::hasDraws() const{
    return instance && instance->hasDraws();
}

// ---------------------------------------------------------------- view

void VfxPreviewScene::setCamera(const VfxCameraSetup& value){
    camera = value;
}

VfxCameraSetup VfxPreviewScene::drawnCamera() const{
    return shakeOn ? vfxShakenCamera(camera, shake) : camera;
}

void VfxPreviewScene::setBackground(VfxSceneBackground value, Scene* source){
    background = value;
    skySource = source;
}

void VfxPreviewScene::setPlates(const std::string& backdrop, const std::string& foreground){
    if (backdrop == backdropPath && foreground == foregroundPath)
        return;
    backdropPath = backdrop;
    foregroundPath = foreground;
    plateProblem.clear();
    for (const std::string* path : {&backdropPath, &foregroundPath}){
        if (!path->empty() && vfxPrevIsVideo(*path))
            plateProblem = "the video plate " + *path + " is not drawn: plates show images";
    }
    // the plates are made again with their textures by the next draw
    backdropPlate.reset();
    foregroundPlate.reset();
}

void VfxPreviewScene::setLook(const PostProcessingSettings* settings, const std::vector<PostProcessPass>* passes){
    // off and off again: the scene's post-processing is not set again
    if (!settings && !lookOn)
        return;
    lookOn = settings != nullptr;
    lookSettings = settings ? *settings : PostProcessingSettings();
    lookPasses = passes ? *passes : std::vector<PostProcessPass>();
    sceneLookApplied = false;
}

void VfxPreviewScene::setFigure(bool on){
    figureOn = on;
}

void VfxPreviewScene::setGuides(const std::vector<VfxGuideLine>& lines){
    guideLines = lines;
    guidesDirty = true;
}

// ---------------------------------------------------------------- the scene

void VfxPreviewScene::ensureScene(){
    if (scene)
        return;
    scene = new Scene(EntityPool::System);
    cameraObject = new Camera(scene);
    cameraObject->setType(CameraType::CAMERA_PERSPECTIVE);
    cameraObject->setAutoResize(false);
    scene->setCamera(cameraObject);
    // the Figure's shading; the effect's layers are unlit
    light = new Light(scene);
    light->setType(LightType::DIRECTIONAL);
    light->setDirection(-0.4f, -0.5f, -0.5f);
    light->setIntensity(4.0f);
    light->setShadows(false);
    // this scene's one queue item: its RenderSystem's slot is its own
    scene->getSystem<RenderSystem>()->setVfxQueueSource(this);
    sceneLoaded = false;
    warmed = false;
    sceneLookApplied = false;
    guidesDirty = true;
}

void VfxPreviewScene::destroyScene(){
    if (!scene)
        return;
    scene->getSystem<RenderSystem>()->setVfxQueueSource(nullptr);
    figureBody.reset();
    figureHead.reset();
    backdropPlate.reset();
    foregroundPlate.reset();
    guides.reset();
    sky.reset();
    delete light;
    delete cameraObject;
    delete scene;
    light = nullptr;
    cameraObject = nullptr;
    scene = nullptr;
    sceneLoaded = false;
    warmed = false;
}

void VfxPreviewScene::releaseGpu(){
    destroyScene();
    if (screenGpu)
        screenGpu->release();
    screenGpu.reset();
    screenPass.reset();
    target.destroy();
    frameCopy.destroy();
    // its layers' GPU objects go with it; the next draw makes one at the same time
    instance.reset();
    items.clear();
    drawn = false;
    updated = false;
    targetWidth = targetHeight = 0;
}

void VfxPreviewScene::applyBackground(){
    if (sky)
        sky->getComponent<SkyboxComponent>().visible = false;
    switch (background){
        case VfxSceneBackground::Black: scene->setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f); return;
        case VfxSceneBackground::White: scene->setBackgroundColor(1.0f, 1.0f, 1.0f, 1.0f); return;
        case VfxSceneBackground::Light: scene->setBackgroundColor(0.851f, 0.851f, 0.859f, 1.0f); return;
        case VfxSceneBackground::Clear: scene->setBackgroundColor(0.0f, 0.0f, 0.0f, 0.0f); return;
        case VfxSceneBackground::Dark:
        case VfxSceneBackground::Plates:
            scene->setBackgroundColor(0.122f, 0.122f, 0.129f, 1.0f);
            return;
        case VfxSceneBackground::Sky:
            break;
    }
    // the open scene's sky (ParticlePreviewRender's Scene Sky): its first Skybox, else its colour
    scene->setBackgroundColor(0.122f, 0.122f, 0.129f, 1.0f);
    const SkyboxComponent* source = nullptr;
    if (skySource && skySource->isComponentRegistered<SkyboxComponent>()){
        auto skies = skySource->getComponentArray<SkyboxComponent>();
        if (skies->size() > 0)
            source = &skies->getComponentFromIndex(0);
    }
    if (!source){
        if (skySource){
            const Vector4 color = skySource->getBackgroundColor();
            scene->setBackgroundColor(color.x, color.y, color.z, 1.0f);
        }
        return;
    }
    if (!sky)
        sky = std::make_unique<Skybox>(scene);
    SkyboxComponent& copy = sky->getComponent<SkyboxComponent>();
    if (copy.texture.getId() != source->texture.getId()){
        copy.texture = source->texture;
        copy.needReload = true;
    }
    copy.color = source->color;
    copy.rotation = source->rotation;
    copy.visible = true;
}

void VfxPreviewScene::applyPlates(const VfxCameraSetup& drawCamera, float aspect){
    const bool on = background == VfxSceneBackground::Plates;
    auto place = [&](std::unique_ptr<Primitive>& plate, const std::string& path, float distance, bool front){
        if (!on || path.empty() || vfxPrevIsVideo(path)){
            if (plate)
                plate->setVisible(false);
            return;
        }
        if (!plate){
            plate = std::make_unique<Primitive>(scene);
            plate->createWall(1.0f, 1.0f);
            plate->setTexture(path);
            plate->setReceiveLights(false);
            plate->setCastShadows(false);
            plate->setReceiveShadows(false);
            // the foreground keeps its image's transparency over the effect
            plate->setTransparent(front);
        }
        // the view at that depth, whole
        const float height = 2.0f * distance * std::tan(drawCamera.fovY * 0.5f);
        const Vector3 center = drawCamera.position + drawCamera.forward() * distance;
        plate->setLocalMatrix(vfxPrevFacingQuad(drawCamera, center, height * aspect, height));
        plate->setVisible(true);
    };
    place(backdropPlate, backdropPath, drawCamera.farClip * 0.8f, false);
    place(foregroundPlate, foregroundPath, drawCamera.nearClip * 2.0f, true);
}

void VfxPreviewScene::applyLook(){
    if (sceneLookApplied)
        return;
    scene->setPostProcessing(lookOn ? lookSettings : PostProcessingSettings());
    scene->setPostProcessPasses(lookOn ? lookPasses : std::vector<PostProcessPass>());
    sceneLookApplied = true;
}

bool VfxPreviewScene::effectReady(std::string& waitingFor){
    if (!effect)
        return true;
    // R56: the variants the effect draws with, both post colour states (the look decides which)
    // a current bake (on disk, or one held in memory) may draw the Baked quad (R37)
    const bool currentBake = effect->hasCurrentBake();
    if (warmEffect != effect.get() || warmRevision != effect->revision() || warmBake != currentBake){
        warmKeys.clear();
        vfx::collectShaderKeys(effect->document(), false, warmKeys, currentBake);
        vfx::collectShaderKeys(effect->document(), true, warmKeys, currentBake);
        warmEffect = effect.get();
        warmRevision = effect->revision();
        warmBake = currentBake;
    }
    const size_t pending = vfx::requestWarmUp(warmKeys);
    if (pending > 0){
        waitingFor = std::to_string(pending) + " Visual Effect shader variants";
        return false;
    }
    // Risk 7: a layer draws unpatterned until its pattern is loaded; a preview waits instead
    if (vfx::VfxEffectData* data = dynamic_cast<vfx::VfxEffectData*>(effect.get())){
        data->prepareDraw();
        for (const vfx::VfxPatternEntry& pattern : data->patterns()){
            if (pattern.state == vfx::VfxLoadState::Pending){
                waitingFor = "the pattern " + pattern.path;
                return false;
            }
        }
        for (const vfx::VfxLayerShared& layer : data->layers()){
            if (layer.image && layer.imageState == vfx::VfxLoadState::Pending){
                waitingFor = "a Media layer's image";
                return false;
            }
        }
    }
    // a Lettering layer draws nothing until its title's image is on the GPU: a first preview
    // showed the effect without its lettering, a second one with it
    if (instance && instance->waitingFor(waitingFor))
        return false;
    return true;
}

bool VfxPreviewScene::drawScreen(int width, int height, std::string& waitingFor){
    uint32_t features = screen.features();
    if (features == 0)
        return true;
    if (!screenGpu)
        screenGpu = std::make_unique<vfx::ScreenPassGpu>();
    vfx::ScreenPassGpu::Program* program = screenGpu->get(features);
    if (!program){
        waitingFor = "the screen pass's shader";
        return false;
    }
    vfx::vfx_screen_fs_t block;
    // an offscreen target's rows run top first on every backend
    vfx::fillScreenBlock(screen, (float)width, (float)height, false, block);
    if (!screenPass)
        screenPass = std::make_unique<CameraRender>();
    screenPass->setColorActions(LoadAction::LOAD, StoreAction::STORE);
    screenPass->setLabel("vfx preview screen");
    screenPass->startRenderPass(&target.getRender());
    screenPass->applyViewport(Rect(0.0f, 0.0f, (float)width, (float)height));
    PipelineState state;
    state.blend = BlendMode::PREMULTIPLIED;
    state.depthCompare = CompareFunc::ALWAYS;
    state.depthWrite = false;
    state.target = targetFormatFor(PipelineType::PIP_RTT);
    const bool began = program->render.beginDraw(state);
    if (began){
        if (features & vfx::ScreenFeature_Impact)
            program->render.addTexture(program->slotFrame, ShaderStageType::FRAGMENT, &frameCopy.getRender().getColorTexture());
        program->render.applyUniformBlock(program->slotParams, (unsigned int)sizeof(block), &block);
        program->render.draw(0, 3, 1);
    }
    screenPass->endRenderPass();
    if (!began){
        waitingFor = "the screen pass's pipeline";
        return false;
    }
    return true;
}

VfxPreviewScene::Status VfxPreviewScene::draw(int width, int height, VfxPixels* out, std::string& waitingFor){
    const Status status = drawNow(width, height, out, waitingFor);
    if (status == Status::Wait && vfxPrevFrameRequester())
        vfxPrevFrameRequester()();
    return status;
}

VfxPreviewScene::Status VfxPreviewScene::drawNow(int width, int height, VfxPixels* out, std::string& waitingFor){
    if (!isInEditorFrame()){
        waitingFor = "a frame of the editor that draws";
        return Status::Wait;
    }
    if (!Engine::isViewLoaded()){
        waitingFor = "the graphics view";
        return Status::Wait;
    }
    width = std::max(16, width);
    height = std::max(16, height);
    ensureScene();
    if (!sceneLoaded){
        scene->load();
        sceneLoaded = true;
    }
    // the frame for this camera and its screen requests (a seek or an advance of an earlier
    // frame keeps its time: dt 0 moves nothing)
    update(0.0);

    const float aspect = (float)width / (float)height;
    const VfxCameraSetup drawCamera = drawnCamera();
    cameraObject->setPosition(drawCamera.position);
    cameraObject->setTarget(drawCamera.target);
    cameraObject->setUp(drawCamera.trueUp());
    cameraObject->setPerspective(Angle::radToDefault(drawCamera.fovY), aspect, drawCamera.nearClip, drawCamera.farClip);

    applyBackground();
    applyPlates(drawCamera, aspect);
    applyLook();
    if (figureOn && !figureBody){
        // the 1.75 m reference dummy (R9): a body and a head, standing at the effect's origin
        figureBody = std::make_unique<Primitive>(scene);
        figureBody->createCapsule(0.17f, 1.15f);
        figureBody->setPosition(0.0f, 0.75f, 0.0f);
        figureBody->setColor(0.55f, 0.57f, 0.62f);
        figureBody->setCastShadows(false);
        figureHead = std::make_unique<Primitive>(scene);
        figureHead->createSphere(0.13f);
        figureHead->setPosition(0.0f, 1.62f, 0.0f);
        figureHead->setColor(0.55f, 0.57f, 0.62f);
        figureHead->setCastShadows(false);
    }
    if (figureBody){
        figureBody->setVisible(figureOn);
        figureHead->setVisible(figureOn);
    }
    if (guidesDirty){
        if (!guides && !guideLines.empty()){
            guides = std::make_unique<LineRenderer>(scene);
            guides->setUseWorldSpace(true);
        }
        if (guides){
            guides->clearLines();
            guides->setMaxLines((unsigned int)std::max<size_t>(1, guideLines.size()));
            for (const VfxGuideLine& line : guideLines)
                guides->addLine(line.from, line.to, line.color);
            guides->setVisible(!guideLines.empty());
        }
        guidesDirty = false;
    }

    if (!target.isCreated() || (int)target.getWidth() != width || (int)target.getHeight() != height){
        target.destroy();
        target.setWidth((unsigned int)width);
        target.setHeight((unsigned int)height);
        target.create();
        drawn = false;
    }
    RenderSystem& render = *scene->getSystem<RenderSystem>();
    render.update(0);
    if (!render.isAllLoaded()){
        waitingFor = "the preview's loading";
        return Status::Wait;
    }
    // a Look applies once its post-processing variant is built: a frame before it lacks the Look
    if (lookOn && !render.isPostProcessingApplied()){
        waitingFor = "the Look's post-processing";
        return Status::Wait;
    }
    if (!effectReady(waitingFor))
        return Status::Wait;

    Engine::ViewLayer layer;
    layer.scene = scene;
    layer.camera = cameraObject->getEntity();
    layer.viewRect = Rect(0.0f, 0.0f, (float)width, (float)height);
    layer.postProcessing = lookOn;
    layer.disableFog = true;
    const std::vector<Engine::ViewLayer> layers{layer};

    // shaders that read `time` see the effect's: the same request gives the same pixels
    const double previousPin = Engine::getPinnedShaderTime();
    Engine::setPinnedShaderTime(std::max(0.0, time));
    if (!warmed){
        // the first draw adds the camera's pipelines; the objects load them on the next update
        Engine::drawView(viewId, &target, layers);
        Engine::setPinnedShaderTime(previousPin);
        warmed = true;
        waitingFor = "the first draw's pipelines";
        return Status::Wait;
    }
    const uint32_t waitingBefore = ObjectRender::getWaitingDrawCount();
    // a texture still loading (a particle sprite the effect draws for the first time) draws
    // nothing of itself: that frame is not the effect's, and a second run would differ (AC29)
    const uint32_t loadingBefore = Texture::getLoadingAnswerCount();
    // a Look's bloom (blur, halation) chain whose program still builds is left out of the frame:
    // the first Look sheet of a session showed its first row without the glow (AC29)
    const uint32_t chainWaitsBefore = render.getPostChainWaitCount();
    if (screen.impactLive()){
        // an Impact Frame reads the frame: a second draw of it, only while one is live (R53)
        if (!frameCopy.isCreated() || (int)frameCopy.getWidth() != width || (int)frameCopy.getHeight() != height){
            frameCopy.destroy();
            frameCopy.setWidth((unsigned int)width);
            frameCopy.setHeight((unsigned int)height);
            frameCopy.create();
        }
        Engine::drawView(viewId, &frameCopy, layers);
    }
    Engine::drawView(viewId, &target, layers);
    // a pipeline still being made draws nothing: never read that back
    const bool settled = ObjectRender::getWaitingDrawCount() == waitingBefore;
    const bool screenDrawn = settled && drawScreen(width, height, waitingFor);
    Engine::setPinnedShaderTime(previousPin);
    if (!settled){
        waitingFor = "pipelines being compiled";
        return Status::Wait;
    }
    // a Look's passes (posterize, duotone, halftone) load in the draw once their shaders are built:
    // a frame drawn before lacks them (Ink and Paper showed its dark scene, not its paper)
    if (lookOn && !render.isPostProcessChainLoaded()){
        waitingFor = "the Look's passes";
        return Status::Wait;
    }
    if (render.getPostChainWaitCount() != chainWaitsBefore){
        waitingFor = "the Look's bloom and blur programs";
        return Status::Wait;
    }
    if (Texture::getLoadingAnswerCount() != loadingBefore){
        waitingFor = "textures still loading";
        return Status::Wait;
    }
    if (instance && instance->lastDrawLoading(waitingFor))
        return Status::Wait;
    if (!screenDrawn)
        return Status::Wait;
    targetWidth = width;
    targetHeight = height;
    drawn = true;
    if (out){
        std::vector<uint8_t> rgba;
        std::string error;
        if (!FrameReadback::readFramebuffer(target, rgba, &error) || rgba.size() < (size_t)width * (size_t)height * 4u){
            waitingFor = error.empty() ? std::string("the read-back") : "the read-back (" + error + ")";
            return Status::Wait;
        }
        out->width = width;
        out->height = height;
        out->rgba = std::move(rgba);
    }
    return Status::Done;
}

TextureRender* VfxPreviewScene::texture(){
    return drawn && target.isCreated() ? &target.getRender().getColorTexture() : nullptr;
}

}
