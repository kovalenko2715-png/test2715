// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxPreviewStage.h"

#include "Backend.h"
#include "PostProcessingPresets.h"
#include "Project.h"
#include "Theme.h"
#include "VfxBuiltinResources.h"
#include "VfxPreviewRender.h"
#include "VfxReport.h"
#include "VfxThumbnails.h"
#include "VfxTiming.h"
#include "VisualEffectDocument.h"
#include "render/RenderUtil.h"
#include "util/UIProbe.h"
#include "vfx/VfxCodec.h"
#include "widget/CanvasNavigation.h"
#include "window/Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace jasperengine::editor::vfxedit {

namespace {

    std::vector<VfxPreviewStage*>& vfxStageLive(){
        static std::vector<VfxPreviewStage*> stages;
        return stages;
    }

    std::function<void()>& vfxStageRequester(){
        static std::function<void()> requester;
        return requester;
    }

    void vfxStageRequestFrame(){
        if (vfxStageRequester())
            vfxStageRequester()();
    }

    // the renderer as runVfxCheck's source: measure() is the filmstrip's run, its image dropped
    class VfxStagePreviewSource : public VfxPreviewSource {
    public:
        Project* project = nullptr;

        bool measure(const VfxPreviewRequest& request, VfxRunInputs& inputs, std::string& error) override{
            VfxFilmstrip strip;
            return renderVfxFilmstrip(project, request, inputs, strip, error);
        }
    };

    VfxStagePreviewSource& vfxStageSource(){
        static VfxStagePreviewSource* source = new VfxStagePreviewSource();
        return *source;
    }

    constexpr float kVfxStageDegrees = 57.29577951f;

}

// ---------------------------------------------------------------- the stage

VfxPreviewStage::VfxPreviewStage(Project* owner): project(owner), scene(VFX_PREVIEW_VIEW_ID){
    vfxStageLive().push_back(this);
}

VfxPreviewStage::~VfxPreviewStage(){
    stopFollowing();
    std::vector<VfxPreviewStage*>& live = vfxStageLive();
    live.erase(std::remove(live.begin(), live.end(), this), live.end());
}

void VfxPreviewStage::stopFollowing(){
    if (followed && listener != 0)
        followed->removeListener(listener);
    listener = 0;
    followed.reset();
}

void VfxPreviewStage::setDocument(std::shared_ptr<VisualEffectDocument> document){
    if (document && document == followed){
        apply(document->doc());
        return;
    }
    stopFollowing();
    if (!document){
        clear();
        return;
    }
    followed = std::move(document);
    VisualEffectDocument* raw = followed.get();
    // a commit, an undo or a reload: the new document, the clock and the seed held
    listener = followed->addListener([this, raw](VfxChangeOrigin){
        if (followed.get() == raw)
            apply(raw->doc());
    });
    apply(followed->doc());
}

void VfxPreviewStage::setDocument(const vfx::VfxDocument& document){
    stopFollowing();
    apply(document);
}

void VfxPreviewStage::apply(const vfx::VfxDocument& document){
    std::string text = vfx::VfxCodec::write(document);
    if (asset && text == assetText)
        return;
    // a document that is no project file (a working copy, a hover preview) reads its built-in
    // images from the caches, not from the assets folder (VfxBuiltinResources.h)
    if (!followed)
        primeBuiltinTextures(document);
    // the same effect edited (its GUID; a working copy keeps it): replaced in place, the
    // instance rebinds and the stage seeks to the held time again
    const bool same = asset && !document.guid.empty() && asset->document().guid == document.guid;
    if (same){
        asset->setDocument(document);
    }else{
        asset = vfx::VfxEffectAsset::fromDocument(document);
        scene.setEffect(asset);
        time = 0.0;
        seedFromDocument = true;
        framed = false;
        loopRangeOn = false;
        soloLayer.clear();
        hiddenLayers.clear();
        showFigure = document.preview.figure;
    }
    assetText = std::move(text);
    runEnd = document.duration;
    if (!document.loop){
        // a one-shot plays until its last particle (the timing table's span)
        const VfxTiming timing = VfxTimingTable::compute(document);
        if (std::isfinite(timing.span))
            runEnd = std::max(runEnd, (double)timing.span);
    }
    runEnd = std::max(runEnd, 0.01);
    time = std::min(time, runEnd);
    if (seedFromDocument)
        seed = document.seed == 0 ? 1u : document.seed;
    scene.setSeed(seed);
    applyLayers();
    pendingSeek = true;
    pendingAdvance = 0.0;
    guidesDirty = true;
    lookDirty = true;
    changed();
    vfxStageRequestFrame();
}

void VfxPreviewStage::clear(){
    stopFollowing();
    asset.reset();
    assetText.clear();
    scene.setEffect(nullptr);
    playing = false;
    time = 0.0;
    changed();
}

bool VfxPreviewStage::hasEffect() const{
    return asset != nullptr;
}

// ---------------------------------------------------------------- clock

void VfxPreviewStage::play(){
    // a one-shot at its end plays again from the start
    if (!loopRangeOn && time >= runEnd - 1e-6 && !(asset && asset->document().loop)){
        time = 0.0;
        pendingSeek = true;
    }
    playing = true;
    changed();
    vfxStageRequestFrame();
}

void VfxPreviewStage::pause(){
    playing = false;
    changed();
}

void VfxPreviewStage::setSpeed(float value){
    speed = std::clamp(value, 0.05f, 4.0f);
}

void VfxPreviewStage::setLoopRange(double start, double end){
    loopRangeOn = end > start;
    loopStart = std::max(0.0, start);
    loopEnd = std::max(loopStart, end);
}

void VfxPreviewStage::seek(double seconds){
    time = std::clamp(seconds, 0.0, runEnd);
    pendingSeek = true;
    pendingAdvance = 0.0;
    changed();
    vfxStageRequestFrame();
}

void VfxPreviewStage::stepFrames(int frames){
    playing = false;
    seek(time + (double)frames / STEP_FPS);
}

double VfxPreviewStage::getDuration() const{
    return asset ? (double)asset->document().duration : 0.0;
}

void VfxPreviewStage::tick(double dt){
    if (!playing || !asset)
        return;
    const double step = std::clamp(dt, 0.0, 0.1) * speed;
    const bool documentLoops = asset->document().loop;
    if (documentLoops && !loopRangeOn){
        // the instance wraps by itself on its unwrapped clock (a Looping emitter has no seam, R4)
        pendingAdvance += step;
        const double duration = std::max(0.01, (double)asset->document().duration);
        time = std::fmod(time + step, duration);
    }else{
        const double start = loopRangeOn ? loopStart : 0.0;
        const double end = loopRangeOn ? loopEnd : runEnd;
        if (time + step >= end){
            if (loop || loopRangeOn){
                time = start;
                pendingSeek = true;
                pendingAdvance = 0.0;
            }else{
                pendingAdvance += std::max(0.0, end - time);
                time = end;
                playing = false;
            }
        }else{
            time += step;
            pendingAdvance += step;
        }
    }
    changed();
}

// ---------------------------------------------------------------- seed

void VfxPreviewStage::setSeed(uint32_t value){
    seed = value == 0 ? 1u : value;
    seedFromDocument = false;
    scene.setSeed(seed);
    pendingSeek = true;
    changed();
    vfxStageRequestFrame();
}

void VfxPreviewStage::reroll(){
    // the next of a fixed sequence: Reroll after Reroll never repeats a seed soon
    uint32_t next = seed * 1664525u + 1013904223u;
    if (next == 0)
        next = 1;
    setSeed(next);
}

// ---------------------------------------------------------------- view

void VfxPreviewStage::applyView(){
    scene.setCamera(vfxOrbitCamera(pivot, yaw, pitch, distance, (float)width / (float)height));
}

void VfxPreviewStage::orbit(float yawDegrees, float pitchDegrees){
    yaw += yawDegrees;
    pitch = std::clamp(pitch + pitchDegrees, -89.0f, 89.0f);
    applyView();
    changed();
}

void VfxPreviewStage::pan(float dx, float dy){
    const VfxCameraSetup current = vfxOrbitCamera(pivot, yaw, pitch, distance, (float)width / (float)height);
    // world units a screen point spans at the pivot
    const float perPoint = 2.0f * distance * std::tan(current.fovY * 0.5f) / (float)std::max(1, height);
    pivot = pivot - current.right() * (dx * perPoint) + current.trueUp() * (dy * perPoint);
    applyView();
    changed();
}

void VfxPreviewStage::zoom(float factor){
    distance = std::clamp(distance * factor, 0.05f, 500.0f);
    applyView();
    changed();
}

void VfxPreviewStage::reframe(){
    pivot = Vector3(0.0f, 1.0f, 0.0f);
    yaw = 25.8f;
    pitch = 20.0f;
    distance = 9.0f;
    if (asset){
        const vfx::VfxDocument& document = asset->document();
        if (!(document.preview.camera == vfx::PreviewCamera())){
            pivot = document.preview.camera.target;
            yaw = document.preview.camera.yaw;
            pitch = document.preview.camera.pitch;
            distance = document.preview.camera.distance;
        }else{
            vfx::EvalContext base;
            base.seed = seed;
            const vfx::VfxBounds bounds = vfx::boundsOverRun(asset->compiled(), 33, &base);
            const VfxCameraSetup framing = vfxFrameBounds(bounds, "three_quarter", (float)width / (float)height);
            const Vector3 offset = framing.position - framing.target;
            pivot = framing.target;
            distance = std::max(0.05f, offset.length());
            yaw = std::atan2(offset.x, offset.z) * kVfxStageDegrees;
            pitch = std::asin(std::clamp(offset.y / distance, -1.0f, 1.0f)) * kVfxStageDegrees;
        }
    }
    framed = true;
    applyView();
    changed();
}

void VfxPreviewStage::setPivot(const Vector3& value){
    pivot = value;
    applyView();
    changed();
}

void VfxPreviewStage::setShowPaths(bool on){
    showPaths = on;
    guidesDirty = true;
    changed();
}

void VfxPreviewStage::setHighlightPath(const std::string& pathId){
    if (highlightPath == pathId)
        return;
    highlightPath = pathId;
    guidesDirty = true;
    changed();
}

void VfxPreviewStage::setShowGrid(bool on){
    showGrid = on;
    guidesDirty = true;
    changed();
}

void VfxPreviewStage::setShowFigure(bool on){
    showFigure = on;
    changed();
}

void VfxPreviewStage::setBloom(bool on){
    bloom = on;
    lookDirty = true;
    changed();
}

void VfxPreviewStage::setBackground(VfxStageBackground value){
    background = value;
    changed();
}

int32_t VfxPreviewStage::layerIndex(const std::string& layerId) const{
    return asset && !layerId.empty() ? asset->compiled().findLayer(layerId) : -1;
}

void VfxPreviewStage::applyLayers(){
    scene.setSoloLayer(layerIndex(soloLayer));
    scene.clearHiddenLayers();
    for (const std::string& id : hiddenLayers){
        const int32_t index = layerIndex(id);
        if (index >= 0)
            scene.setLayerHidden((uint32_t)index, true);
    }
}

void VfxPreviewStage::setSoloLayer(const std::string& layerId){
    soloLayer = layerId;
    applyLayers();
    changed();
}

void VfxPreviewStage::setLayerHidden(const std::string& layerId, bool on){
    auto found = std::find(hiddenLayers.begin(), hiddenLayers.end(), layerId);
    if (on && found == hiddenLayers.end())
        hiddenLayers.push_back(layerId);
    else if (!on && found != hiddenLayers.end())
        hiddenLayers.erase(found);
    applyLayers();
    changed();
}

bool VfxPreviewStage::isLayerHidden(const std::string& layerId) const{
    return std::find(hiddenLayers.begin(), hiddenLayers.end(), layerId) != hiddenLayers.end();
}

std::vector<VfxGuideLine> VfxPreviewStage::guideLines() const{
    std::vector<VfxGuideLine> lines;
    if (showGrid){
        const Vector4 grid(0.32f, 0.32f, 0.35f, 1.0f);
        for (int i = -5; i <= 5; i++){
            const float at = (float)i;
            lines.push_back({Vector3(at, 0.0f, -5.0f), Vector3(at, 0.0f, 5.0f), i == 0 ? Vector4(0.25f, 0.45f, 0.85f, 1.0f) : grid});
            lines.push_back({Vector3(-5.0f, 0.0f, at), Vector3(5.0f, 0.0f, at), i == 0 ? Vector4(0.85f, 0.3f, 0.3f, 1.0f) : grid});
        }
    }
    if (showPaths && asset){
        for (const vfx::CompiledPath& path : asset->compiled().paths){
            const bool highlighted = path.id == highlightPath;
            const Vector4 color = highlighted ? Vector4(1.0f, 0.85f, 0.2f, 1.0f) : Vector4(0.45f, 0.75f, 1.0f, 1.0f);
            const size_t count = path.positions.size();
            for (size_t k = 0; k + 1 < count; k += 4){
                const size_t next = std::min(k + 4, count - 1);
                lines.push_back({path.positions[k], path.positions[next], color});
            }
            if (path.closed && count > 1)
                lines.push_back({path.positions[count - 1], path.positions[0], color});
            // the knots as small crosses
            const float half = highlighted ? 0.09f : 0.06f;
            for (const auto& knot : path.spline.knots()){
                const Vector3& p = knot.position;
                lines.push_back({p - Vector3(half, 0.0f, 0.0f), p + Vector3(half, 0.0f, 0.0f), color});
                lines.push_back({p - Vector3(0.0f, half, 0.0f), p + Vector3(0.0f, half, 0.0f), color});
                lines.push_back({p - Vector3(0.0f, 0.0f, half), p + Vector3(0.0f, 0.0f, half), color});
            }
        }
    }
    return lines;
}

VfxStageStats VfxPreviewStage::stats() const{
    VfxStageStats out;
    if (!asset)
        return out;
    out.layers = (uint32_t)asset->compiled().layers.size();
    out.particles = scene.particleCount();
    if (const vfx::FrameState* frame = scene.frame()){
        out.liveLayers = frame->totals.liveLayers;
        // R50: one draw a live world layer, and one screen pass for every flash and overlay
        for (const vfx::LayerFrame& layer : frame->layers){
            if (layer.live && layer.type != vfx::LayerType::Screen && layer.type != vfx::LayerType::Overlay)
                out.draws++;
        }
        if (frame->totals.anyFlash || frame->totals.anyOverlay)
            out.draws++;
    }
    return out;
}

std::string VfxPreviewStage::statsLine() const{
    const VfxStageStats s = stats();
    char line[128];
    std::snprintf(line, sizeof(line), "Particles %u   Draws %u   Layers %u / %u", s.particles, s.draws, s.liveLayers, s.layers);
    return line;
}

VfxCameraSetup VfxPreviewStage::camera() const{
    return scene.drawnCamera();
}

void VfxPreviewStage::screenToRay(ImVec2 position, Vector3& origin, Vector3& direction) const{
    vfxPixelRay(camera(), position.x - shownMin.x, position.y - shownMin.y, std::max(1.0f, shownSize.x), std::max(1.0f, shownSize.y), origin, direction);
}

bool VfxPreviewStage::worldToScreen(const Vector3& point, ImVec2& out) const{
    Vector2 pixel;
    if (!vfxWorldToPixel(camera(), point, std::max(1.0f, shownSize.x), std::max(1.0f, shownSize.y), pixel))
        return false;
    out = ImVec2(shownMin.x + pixel.x, shownMin.y + pixel.y);
    return true;
}

// ---------------------------------------------------------------- drawing

void VfxPreviewStage::renderFrame(){
    // not shown for a few frames (the Inspector shows another asset, a tab closed): nothing drawn,
    // nothing held on the GPU until it shows again
    if (ImGui::GetFrameCount() - shownFrame > 2){
        if (!released){
            scene.releaseGpu();
            released = true;
            dirty = true;
            pendingSeek = true;
        }
        return;
    }
    if (!asset || (!dirty && !playing))
        return;
    released = false;
    if (!framed)
        reframe();
    applyView();
    const vfx::VfxDocument& document = asset->document();
    Scene* openScene = nullptr;
    if (project){
        if (SceneProject* selected = project->getSelectedScene())
            openScene = selected->scene;
    }
    switch (background){
        case VfxStageBackground::Dark: scene.setBackground(VfxSceneBackground::Dark); break;
        case VfxStageBackground::Light: scene.setBackground(VfxSceneBackground::Light); break;
        // the view draws the checker under the image: the stage clears to nothing
        case VfxStageBackground::Checker: scene.setBackground(VfxSceneBackground::Clear); break;
        case VfxStageBackground::Sky: scene.setBackground(VfxSceneBackground::Sky, openScene); break;
        case VfxStageBackground::Plates: scene.setBackground(VfxSceneBackground::Plates); break;
    }
    scene.setPlates(document.preview.backdrop, document.preview.foreground);
    scene.setFigure(showFigure);
    if (lookDirty){
        // R42: the document's Look restyles the preview only; Bloom adds the stack's bloom on top
        PostProcessingSettings settings;
        std::vector<PostProcessPass> passes;
        const bool look = !document.preview.look.empty() && resolvePostProcessingLook(document.preview.look, settings, passes);
        if (bloom)
            settings.bloomEnabled = true;
        if (look || bloom)
            scene.setLook(&settings, &passes);
        else
            scene.setLook(nullptr, nullptr);
        lookDirty = false;
    }
    if (guidesDirty){
        scene.setGuides(guideLines());
        guidesDirty = false;
    }
    if (pendingSeek){
        scene.seek(time);
        pendingSeek = false;
        pendingAdvance = 0.0;
    }else if (pendingAdvance > 0.0){
        scene.advance(pendingAdvance);
        pendingAdvance = 0.0;
    }
    std::string why;
    if (scene.draw(width, height, nullptr, why) == VfxPreviewScene::Status::Done){
        waiting.clear();
        dirty = false;
    }else{
        waiting = why;
    }
    if (playing)
        vfxStageRequestFrame();
}

void VfxPreviewStage::draw(ImVec2 size){
    size.x = std::max(16.0f, size.x);
    size.y = std::max(16.0f, size.y);
    const int w = (int)size.x;
    const int h = (int)size.y;
    if (w != width || h != height){
        width = w;
        height = h;
        applyView();
        changed();
        vfxStageRequestFrame();
    }
    if (ImGui::GetFrameCount() - shownFrame > 2)
        changed();
    shownFrame = ImGui::GetFrameCount();
    tick(ImGui::GetIO().DeltaTime);
    ImGui::PushID(this);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    if (background == VfxStageBackground::Checker){
        const float cell = Theme::dpi(12.0f);
        drawList->AddRectFilled(min, max, IM_COL32(64, 64, 68, 255));
        for (float y = min.y; y < max.y; y += cell){
            for (float x = min.x; x < max.x; x += cell){
                const int parity = ((int)((x - min.x) / cell) + (int)((y - min.y) / cell)) & 1;
                if (parity)
                    drawList->AddRectFilled(ImVec2(x, y), ImVec2(std::min(x + cell, max.x), std::min(y + cell, max.y)), IM_COL32(96, 96, 100, 255));
            }
        }
    }
    TextureRender* texture = scene.texture();
    Widgets::image(texture ? Backend::getImGuiTexture(texture) : ImTextureID{}, size, IM_COL32(30, 30, 33, 255));
    UIProbe::item("vfx.stage");
    shownMin = min;
    shownSize = size;

    ImGui::SetCursorScreenPos(min);
    ImGui::InvisibleButton("##vfx_stage_input", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    if (navigation){
        // a drag orbits, Shift or the middle button pans, the wheel zooms, a double-click frames again
        if (ImGui::IsItemActive()){
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            if (delta.x != 0.0f || delta.y != 0.0f){
                if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 1.0f) || (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f) && ImGui::GetIO().KeyShift))
                    pan(delta.x, delta.y);
                else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f))
                    orbit(-delta.x * 0.4f, delta.y * 0.4f);
            }
        }
        CanvasNavOptions options;
        options.orbit = true;
        const CanvasNav nav = canvasNavigation(ImGui::GetItemID(), hovered, options);
        if (nav.orbitX != 0.0f || nav.orbitY != 0.0f)
            orbit(-nav.orbitX * 0.4f, nav.orbitY * 0.4f);
        if (nav.panX != 0.0f || nav.panY != 0.0f)
            pan(nav.panX, nav.panY);
        if (nav.zoom != 0.0f)
            zoom(std::pow(0.9f, nav.zoom));
        if (hovered){
            if (nav.wheelY != 0.0f)
                zoom(nav.wheelY > 0.0f ? 0.9f : 1.1f);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || nav.frame)
                reframe();
        }
    }
    // the next frame draws what changed (an idle editor draws nothing by itself)
    if (asset && (dirty || playing))
        vfxStageRequestFrame();

    // the statistics over the image's top-left corner (R62)
    const std::string line = asset ? statsLine() : std::string("No Visual Effect");
    const ImVec2 pad(Theme::dpi(6.0f), Theme::dpi(4.0f));
    drawList->AddText(ImVec2(min.x + pad.x + 1.0f, min.y + pad.y + 1.0f), IM_COL32(0, 0, 0, 200), line.c_str());
    drawList->AddText(ImVec2(min.x + pad.x, min.y + pad.y), IM_COL32(235, 235, 235, 255), line.c_str());
    if (!waiting.empty()){
        const std::string note = "Waiting for " + waiting;
        drawList->AddText(ImVec2(min.x + pad.x, max.y - ImGui::GetTextLineHeight() - pad.y), IM_COL32(235, 200, 120, 255), note.c_str());
    }
    ImGui::PopID();
}

void VfxPreviewStage::processFrame(){
    for (VfxPreviewStage* stage : vfxStageLive())
        stage->renderFrame();
}

void VfxPreviewStage::releaseAllGpu(){
    for (VfxPreviewStage* stage : vfxStageLive()){
        stage->scene.releaseGpu();
        stage->released = true;
        stage->dirty = true;
        stage->pendingSeek = true;
    }
}

void VfxPreviewStage::setFrameRequester(std::function<void()> requester){
    vfxStageRequester() = std::move(requester);
}

// ---------------------------------------------------------------- the editor's wiring

void installVfxPreviews(Project* project, std::function<void()> frameRequester){
    vfxStageSource().project = project;
    setVfxPreviewSource(&vfxStageSource());
    VfxPreviewScene::setFrameRequester(frameRequester);
    VfxPreviewStage::setFrameRequester(std::move(frameRequester));
}

void uninstallVfxPreviews(){
    if (vfxPreviewSource() == &vfxStageSource())
        setVfxPreviewSource(nullptr);
    vfxStageSource().project = nullptr;
    VfxPreviewScene::setFrameRequester(nullptr);
    VfxPreviewStage::setFrameRequester(nullptr);
}

void setVfxPreviewInEditorFrame(bool inFrame){
    VfxPreviewScene::setInEditorFrame(inFrame);
}

void processVfxPreviewFrame(){
    const bool wasInFrame = VfxPreviewScene::isInEditorFrame();
    VfxPreviewScene::setInEditorFrame(true);
    VfxPreviewStage::processFrame();
    VfxThumbnails::processFrame();
    VfxPreviewScene::setInEditorFrame(wasInFrame);
}

void releaseVfxPreviewGpu(){
    VfxThumbnails::releaseAllGpu();
    VfxPreviewStage::releaseAllGpu();
    VfxPreviewScene::releaseAllGpu();
}

}
