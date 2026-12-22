// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisualEffectDesignerWindow.h"

#include "App.h"
#include "Backend.h"
#include "Project.h"
#include "Theme.h"
#include "animation/PreviewOwner.h"
#include "component/VisualEffectComponent.h"
#include "external/IconsFontAwesome6.h"
#include "pose/PoseImage.h"
#include "subsystem/VfxSystem.h"
#include "util/FileUtils.h"
#include "util/TextFit.h"
#include "util/UIProbe.h"
#include "widget/CurveField.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewStage.h"
#include "vfx/VisualEffectDocument.h"
#include "vfx/designer/VfxDesignerModel.h"
#include "vfx/designer/VfxDesignerPrefs.h"
#include "titleart/library/TitleSfx.h"

#include "vfx/VfxDocumentOps.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // the In Context preview's PreviewOwner key
    const char vfxDesignerInContextOwner = 0;

    const char* vfxDesignerBackgroundLabel(vfxedit::VfxStageBackground background) {
        switch (background) {
            case vfxedit::VfxStageBackground::Dark: return "Dark";
            case vfxedit::VfxStageBackground::Light: return "Light";
            case vfxedit::VfxStageBackground::Checker: return "Checker";
            case vfxedit::VfxStageBackground::Sky: return "Scene Sky";
            case vfxedit::VfxStageBackground::Plates: return "Plates";
        }
        return "Dark";
    }

    // a toggle button that looks pressed while on
    bool vfxDesignerToggle(const char* label, bool on, const char* tooltip) {
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, Theme::Colors::ButtonActivated);
        const bool clicked = ImGui::Button(label);
        if (on) ImGui::PopStyleColor();
        if (tooltip && *tooltip) ImGui::SetItemTooltip("%s", tooltip);
        return clicked;
    }

    // the next toolbar button beside the last item when it fits before `right` (screen x), else at
    // the start of the next row: in a narrow window every button stays reachable
    void vfxDesignerToolbarSameLine(float right, const char* nextLabel) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float width = ImGui::CalcTextSize(nextLabel, nullptr, true).x + style.FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right) ImGui::SameLine();
    }

}

VisualEffectDesignerWindow::VisualEffectDesignerWindow(Project* project): project(project) {
    timeline.setProbeName("vfx_designer.timeline");
}

VisualEffectDesignerWindow::~VisualEffectDesignerWindow() {
    leaveInContext();
    releaseLive();
}

// ---------------------------------------------------------------- lifecycle

void VisualEffectDesignerWindow::setOpen(bool open) {
    if (open == windowOpen && open == (stage != nullptr)) return;
    windowOpen = open;
    loadPrefs();
    vfxedit::VfxDesignerPrefs::editor().setFlag("window.open", open);
    if (open) {
        createLive();
    } else {
        leaveInContext();
        savePrefs();
        releaseLive();
    }
    vfxedit::VfxDesignerPrefs::editor().save();
}

void VisualEffectDesignerWindow::requestFocus() {
    setOpen(true);
    focusRequested = true;
}

void VisualEffectDesignerWindow::createLive() {
    if (stage) return;
    stage = std::make_unique<vfxedit::VfxPreviewStage>(project);
    tools = std::make_unique<vfxedit::VfxViewportTools>();
    library = std::make_unique<vfxedit::VfxLibraryPanel>();
    bake = std::make_unique<vfxedit::VfxBakePanel>();
    vfxedit::VfxDesignerPrefs& prefs = vfxedit::VfxDesignerPrefs::editor();
    stage->setShowPaths(prefs.flag("view.paths", true));
    stage->setShowGrid(prefs.flag("view.grid", true));
    stage->setShowFigure(prefs.flag("view.figure", false));
    stage->setBloom(prefs.flag("view.bloom", false));
    stage->setBackground((vfxedit::VfxStageBackground)std::clamp((int)prefs.number("view.background", 0.0f), 0, 4));
    if (document) stage->setDocument(document);
}

void VisualEffectDesignerWindow::releaseLive() {
    releaseChecks();
    if (tools) tools->cancel();
    if (library) library->release();
    bake.reset();
    library.reset();
    tools.reset();
    stage.reset();
    rectValid = false;
    focused = false;
}

void VisualEffectDesignerWindow::loadPrefs() {
    vfxedit::VfxDesignerPrefs& prefs = vfxedit::VfxDesignerPrefs::editor();
    const std::filesystem::path projectPath = project ? project->getProjectPath() : std::filesystem::path();
    if (prefs.projectPath() == projectPath && !projectPath.empty()) return;
    prefs.load(projectPath);
    leftWidth = prefs.number("region.left", 260.0f);
    rightWidth = prefs.number("region.right", 360.0f);
    timelineHeight = prefs.number("region.timeline", 220.0f);
    libraryCollapsed = prefs.flag("region.libraryCollapsed", false);
    propertiesCollapsed = prefs.flag("region.propertiesCollapsed", false);
    timelineCollapsed = prefs.flag("region.timelineCollapsed", false);
    checksShown = prefs.flag("checks.shown", false);
}

void VisualEffectDesignerWindow::savePrefs() {
    vfxedit::VfxDesignerPrefs& prefs = vfxedit::VfxDesignerPrefs::editor();
    if (prefs.file().empty()) return;
    prefs.setNumber("region.left", leftWidth);
    prefs.setNumber("region.right", rightWidth);
    prefs.setNumber("region.timeline", timelineHeight);
    prefs.setFlag("region.libraryCollapsed", libraryCollapsed);
    prefs.setFlag("region.propertiesCollapsed", propertiesCollapsed);
    prefs.setFlag("region.timelineCollapsed", timelineCollapsed);
    prefs.setFlag("checks.shown", checksShown);
    if (stage) {
        prefs.setFlag("view.paths", stage->getShowPaths());
        prefs.setFlag("view.grid", stage->getShowGrid());
        prefs.setFlag("view.figure", stage->getShowFigure());
        prefs.setFlag("view.bloom", stage->getBloom());
        prefs.setNumber("view.background", (float)stage->getBackground());
    }
    prefs.setText("window.effect", document ? document->projectPath() : std::string());
    prefs.save();
}

void VisualEffectDesignerWindow::restoreFromPrefs() {
    loadPrefs();
    vfxedit::VfxDesignerPrefs& prefs = vfxedit::VfxDesignerPrefs::editor();
    if (!prefs.flag("window.open", false)) return;
    const std::string effect = prefs.text("window.effect");
    std::string error;
    if (effect.empty() || !open(FileUtils::pathFromUtf8(effect), &error)) setOpen(true);
}

void VisualEffectDesignerWindow::resetForProjectSwitch() {
    leaveInContext();
    savePrefs();
    releaseLive();
    document.reset();
    selection.clear();
    search.clear();
    propertyStart.reset();
    propertyKey.clear();
    statusMessage.clear();
    vfxedit::VfxDesignerPrefs::editor().clear();
    if (windowOpen) createLive();
}

void VisualEffectDesignerWindow::clearSceneState(uint32_t sceneId) {
    if (inContextEntity == NULL_ENTITY || inContextScene != sceneId) return;
    // the scene and its instance go with it: nothing to restore
    PreviewOwner::releaseFor(&vfxDesignerInContextOwner);
    inContextEntity = NULL_ENTITY;
    inContextScene = 0;
}

bool VisualEffectDesignerWindow::windowRect(ImVec2& min, ImVec2& max) const {
    if (!rectValid) return false;
    min = rectMin;
    max = rectMax;
    return true;
}

bool VisualEffectDesignerWindow::typing() const {
    return focused && textActive;
}

// ---------------------------------------------------------------- the document

bool VisualEffectDesignerWindow::open(const std::filesystem::path& path, std::string* error) {
    std::string why;
    std::shared_ptr<vfxedit::VisualEffectDocument> next = vfxedit::VisualEffectDocuments::open(project, FileUtils::pathToGenericUtf8(path), &why);
    if (!next) {
        loadMessage = why;
        if (error) *error = why.empty() ? "\"" + FileUtils::pathToGenericUtf8(path) + "\" is not a Visual Effect of the project." : why;
        return false;
    }
    loadMessage.clear();
    if (next != document) {
        leaveInContext();
        releaseChecks();
        document = next;
        selection.clear();
        propertyStart.reset();
        propertyKey.clear();
        if (stage) stage->setDocument(document);
    }
    requestFocus();
    loadPrefs();
    vfxedit::VfxDesignerPrefs::editor().setText("window.effect", document->projectPath());
    vfxedit::VfxDesignerPrefs::editor().save();
    return true;
}

void VisualEffectDesignerWindow::closeDocument() {
    leaveInContext();
    releaseChecks();
    document.reset();
    selection.clear();
    if (stage) stage->clear();
}

std::filesystem::path VisualEffectDesignerWindow::documentPath() const {
    return document ? document->absolutePath() : std::filesystem::path();
}

std::string VisualEffectDesignerWindow::layerId(const std::string& ref) const {
    if (!document) return std::string();
    const vfx::Layer* layer = vfxedit::findLayerRef(document->doc(), ref);
    return layer ? layer->id : std::string();
}

bool VisualEffectDesignerWindow::selectLayers(const std::vector<std::string>& refs, std::string* error) {
    if (!document) {
        if (error) *error = "No Visual Effect is open: give path first.";
        return false;
    }
    std::vector<std::string> ids;
    for (const std::string& ref : refs) {
        const std::string id = layerId(ref);
        if (id.empty()) {
            if (error) *error = "There is no layer \"" + ref + "\" (a layer is named by its id or its name).";
            return false;
        }
        ids.push_back(id);
    }
    selection.clear();
    for (const std::string& id : ids) selection.selectLayer(id, true);
    return true;
}

bool VisualEffectDesignerWindow::selectPath(const std::string& id, std::string* error) {
    if (!document || !document->doc().paths.contains(id)) {
        if (error) *error = "There is no path \"" + id + "\" in the open effect.";
        return false;
    }
    selection.selectPath(id);
    return true;
}

void VisualEffectDesignerWindow::pruneSelection() {
    if (!document) return;
    const vfx::VfxDocument& doc = document->doc();
    const size_t before = selection.layers.size();
    selection.layers.erase(std::remove_if(selection.layers.begin(), selection.layers.end(), [&doc](const std::string& id) { return !doc.layers.contains(id); }),
                           selection.layers.end());
    const bool pathGone = !selection.path.empty() && !doc.paths.contains(selection.path);
    if (pathGone) {
        selection.path.clear();
        selection.knot = -1;
    }
    if (selection.layers.size() != before || pathGone) selection.serial++;
}

std::string VisualEffectDesignerWindow::activePath() const {
    if (!document) return std::string();
    const vfx::VfxDocument& doc = document->doc();
    if (!selection.path.empty() && doc.paths.contains(selection.path)) return selection.path;
    const vfx::Layer* layer = doc.layers.find(selection.primaryLayer());
    if (!layer) return std::string();
    if (layer->hasPlacement && doc.paths.contains(layer->placement.path)) return layer->placement.path;
    const std::string& path = vfx::tokenOf(*layer, "path");
    return doc.paths.contains(path) ? path : std::string();
}

vfxedit::VfxDesignerContext VisualEffectDesignerWindow::context() {
    vfxedit::VfxDesignerContext ctx;
    ctx.project = project;
    ctx.document = document;
    ctx.stage = stage.get();
    ctx.selection = &selection;
    ctx.playhead = getTime();
    ctx.activePath = activePath();
    return ctx;
}

bool VisualEffectDesignerWindow::commit(const vfx::VfxDocument& next, const std::string& stepName, const std::string& mergeKey, std::string* error) {
    vfxedit::VfxCommitOptions options;
    options.stepName = stepName;
    options.mergeKey = mergeKey;
    return commitWith(next, options, error);
}

bool VisualEffectDesignerWindow::commitWith(const vfx::VfxDocument& next, const vfxedit::VfxCommitOptions& options, std::string* error) {
    if (!document) {
        if (error) *error = "No Visual Effect is open.";
        return false;
    }
    const vfxedit::VfxCommitResult result = document->commit(next, options);
    if (!result.ok) {
        statusMessage = result.message;
        if (error) *error = result.message;
        return false;
    }
    pruneSelection();
    return true;
}

bool VisualEffectDesignerWindow::runOps(const nlohmann::ordered_json& ops, const std::string& stepName, std::string* error,
                                        std::vector<std::string>* added) {
    if (!document) {
        if (error) *error = "No Visual Effect is open.";
        return false;
    }
    vfxedit::VfxLibrary& lib = vfxedit::VfxLibrary::get();
    if (project) lib.setProject(project->getProjectPath());
    vfxedit::VfxOpContext ctx;
    ctx.activePath = activePath();
    ctx.playhead = (float)getTime();
    ctx.effectPath = document->projectPath();
    ctx.library = &lib;
    vfx::VfxDocument next = document->doc();
    vfxedit::VfxOpResult result;
    if (!vfxedit::applyOps(next, ops, ctx, result)) {
        const std::string message = vfxedit::vfxOpErrorText(result.error) + " " + vfxedit::VFX_NOTHING_APPLIED;
        statusMessage = message;
        if (error) *error = message;
        return false;
    }
    vfxedit::VfxCommitOptions options;
    options.stepName = stepName;
    // R17: a Lettering layer from text writes its title in the same undo step
    for (const vfxedit::VfxTitleRequest& request : result.titleRequests) {
        const titlelibrary::SfxTitleResult plan = titlelibrary::planSfxTitle(project, request.templateRef, request.text, request.path);
        if (!plan.ok) {
            const std::string message = "Lettering layer from " + request.templateRef + ": " + plan.error + " " + vfxedit::VFX_NOTHING_APPLIED;
            statusMessage = message;
            if (error) *error = message;
            return false;
        }
        for (const WriteFilesCmd::Item& item : plan.writeItems()) options.files.push_back({item.path, item.content});
    }
    if (!commitWith(next, options, error)) return false;
    if (added && !result.addedLayers.empty()) *added = result.addedLayers;
    if (!result.addedLayers.empty()) {
        selection.clear();
        for (const std::string& id : result.addedLayers) selection.selectLayer(id, true);
    }
    // R70: the playhead moves where the new layer shows
    if (result.playhead) setTime(*result.playhead);
    return true;
}

// ---------------------------------------------------------------- the clock and the view

void VisualEffectDesignerWindow::setTime(double seconds) {
    if (stage) stage->seek(std::max(0.0, seconds));
}

double VisualEffectDesignerWindow::getTime() const {
    return stage ? stage->getTime() : 0.0;
}

void VisualEffectDesignerWindow::play() {
    if (stage) stage->play();
}

void VisualEffectDesignerWindow::pause() {
    if (stage) stage->pause();
}

void VisualEffectDesignerWindow::stepFrames(int frames) {
    if (stage) stage->stepFrames(frames);
}

bool VisualEffectDesignerWindow::setTool(const std::string& tool, std::string* error) {
    if (!tools) {
        if (error) *error = "The Visual Effect Designer is closed.";
        return false;
    }
    if (tool == "orbit") tools->setTool(vfxedit::VfxViewportTools::Tool::Orbit);
    else if (tool == "draw_path") tools->setTool(vfxedit::VfxViewportTools::Tool::DrawPath);
    else {
        if (error) *error = "tool is orbit or draw_path.";
        return false;
    }
    return true;
}

bool VisualEffectDesignerWindow::setLayerHidden(const std::string& ref, bool hidden, std::string* error) {
    const std::string id = layerId(ref);
    if (id.empty() || !stage) {
        if (error) *error = "There is no layer \"" + ref + "\" in the open effect.";
        return false;
    }
    stage->setLayerHidden(id, hidden);
    return true;
}

bool VisualEffectDesignerWindow::setSolo(const std::string& ref, std::string* error) {
    if (!stage) {
        if (error) *error = "The Visual Effect Designer is closed.";
        return false;
    }
    const std::string id = ref.empty() ? std::string() : layerId(ref);
    if (!ref.empty() && id.empty()) {
        if (error) *error = "There is no layer \"" + ref + "\" in the open effect.";
        return false;
    }
    stage->setSoloLayer(id);
    return true;
}

void VisualEffectDesignerWindow::setSearch(const std::string& query) {
    search = query;
}

void VisualEffectDesignerWindow::setChecksShown(bool shown) {
    checksShown = shown;
    if (shown && narrow) {
        narrowTab = Region::Checks;
        narrowTabRequested = true;
    }
}

// ---------------------------------------------------------------- In Context (R75)

bool VisualEffectDesignerWindow::setInContext(bool on, std::string* error) {
    if (!on) {
        leaveInContext();
        return true;
    }
    if (!document || !project) {
        if (error) *error = "No Visual Effect is open.";
        return false;
    }
    SceneProject* sceneProject = project->getSelectedScene();
    Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    if (!scene || project->isAnyScenePlaying()) {
        if (error) *error = "In Context needs an open scene in Edit mode.";
        return false;
    }
    Entity found = NULL_ENTITY;
    for (Entity entity : project->getSelectedEntities(sceneProject->id)) {
        const VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
        if (component && (component->effect.path == document->projectPath() || component->effect.path == document->assetPath())) {
            found = entity;
            break;
        }
    }
    if (found == NULL_ENTITY) {
        if (error) *error = "Select a GameObject whose Visual Effect plays " + document->projectPath() + " in the open scene, then turn In Context on.";
        return false;
    }
    std::shared_ptr<VfxSystem> system = scene->findSystem<VfxSystem>();
    if (!system) {
        if (error) *error = "The scene plays no Visual Effects (this editor was built without the vfx module).";
        return false;
    }
    leaveInContext();
    std::weak_ptr<char> lifetime = scene->getLifetime();
    PreviewOwner::acquireFor(&vfxDesignerInContextOwner, sceneProject->id, found, scene, "Visual Effect Designer", [this, scene, lifetime, found]() {
        // another preview took the instance: it is put back as saved
        if (!lifetime.expired()) {
            if (std::shared_ptr<VfxSystem> owner = scene->findSystem<VfxSystem>()) owner->previewStop(found);
        }
        inContextEntity = NULL_ENTITY;
        inContextScene = 0;
    });
    inContextScene = sceneProject->id;
    inContextEntity = found;
    inContextTime = -1.0;
    tickInContext();
    return true;
}

void VisualEffectDesignerWindow::tickInContext() {
    if (inContextEntity == NULL_ENTITY || !project) return;
    SceneProject* sceneProject = project->getScene(inContextScene);
    Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    if (!scene || !scene->isEntityCreated(inContextEntity) || project->isAnyScenePlaying()) {
        leaveInContext();
        return;
    }
    std::shared_ptr<VfxSystem> system = scene->findSystem<VfxSystem>();
    if (!system) return;
    const double time = getTime();
    if (time != inContextTime) {
        system->previewSeek(inContextEntity, time);
        inContextTime = time;
        // the Scene view draws on demand: it shows the new time
        Backend::getApp().requestFrame();
    }
}

void VisualEffectDesignerWindow::leaveInContext() {
    if (inContextEntity == NULL_ENTITY) return;
    const Entity entity = inContextEntity;
    inContextEntity = NULL_ENTITY;
    if (project) {
        if (SceneProject* sceneProject = project->getScene(inContextScene)) {
            if (sceneProject->scene) {
                if (std::shared_ptr<VfxSystem> system = sceneProject->scene->findSystem<VfxSystem>()) system->previewStop(entity);
            }
        }
    }
    inContextScene = 0;
    PreviewOwner::releaseFor(&vfxDesignerInContextOwner);
    Backend::getApp().requestFrame();
}

// ---------------------------------------------------------------- state

VisualEffectDesignerWindow::Json VisualEffectDesignerWindow::state() const {
    Json s = {{"open", windowOpen}, {"focused", focused}, {"stage", stage != nullptr}, {"narrow", narrow}, {"message", statusMessage}};
    s["path"] = document ? Json(document->projectPath()) : Json();
    s["checks"] = {{"shown", checksShown}, {"pending", checksPending}, {"frames", checksFrames}, {"error", checksError}};
    s["in_context"] = {{"on", inContextEntity != NULL_ENTITY}, {"scene", inContextScene}, {"entity", (uint64_t)inContextEntity}};
    if (!document) return s;
    const vfx::VfxDocument& doc = document->doc();
    s["rev"] = document->rev();
    s["read_only"] = !document->editable();
    s["duration"] = doc.duration;
    s["time"] = getTime();
    if (stage) {
        const vfxedit::VfxStageStats stats = stage->stats();
        s["playing"] = stage->isPlaying();
        s["loop"] = stage->getLoop();
        s["speed"] = stage->getSpeed();
        s["seed"] = stage->getSeed();
        s["live_layers"] = stats.liveLayers;
        s["particles"] = stats.particles;
        s["solo"] = stage->getSoloLayer();
        Json hidden = Json::array();
        for (const auto& entry : doc.layers) {
            if (stage->isLayerHidden(entry.id)) hidden.push_back(entry.id);
        }
        s["hidden"] = hidden;
    }
    if (tools) {
        s["tool"] = tools->tool() == vfxedit::VfxViewportTools::Tool::DrawPath ? "draw_path" : "orbit";
        // what the last Draw Path gave add_path {stroke}, so a caller can replay it through edit_vfx
        const vfxedit::VfxViewportTools::Stroke& stroke = tools->lastStroke();
        if (!stroke.path.empty()) {
            Json points = Json::array();
            for (const Vector3& point : stroke.points) points.push_back(Json::array({point.x, point.y, point.z}));
            s["last_stroke"] = {{"path", stroke.path}, {"points", std::move(points)}};
        }
    }
    // the rows, front first
    Json rows = Json::array();
    const std::vector<const vfx::Layer*> ordered = vfx::orderedLayers(doc);
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
        const vfx::Layer& layer = **it;
        rows.push_back({{"id", layer.id}, {"name", layer.name}, {"type", layer.known() ? vfx::layerTypeKey(layer.type) : layer.unknownType},
                        {"start", vfx::resolveStart(doc, layer)}, {"duration", vfx::layerDuration(layer)}, {"marker", layer.start.marker},
                        {"enabled", layer.enabled}});
    }
    s["layers"] = rows;
    s["markers"] = Json::object();
    for (const auto& marker : doc.markers) s["markers"][marker.id] = marker.value.time;
    s["selection"] = {{"layers", selection.layers}, {"path", selection.path}, {"knot", selection.knot}};
    s["active_path"] = activePath();
    // Properties as the search leaves them (what the rows draw), and the primary layer's warnings
    s["search"] = search;
    Json properties = Json::array();
    for (const vfxedit::VfxPropertyRow& row : vfxedit::vfxPropertyRows(doc, selection.layers, search)) {
        properties.push_back({{"group", row.group}, {"key", row.key}, {"default", row.isDefault}, {"mixed", row.mixed}});
    }
    s["properties"] = properties;
    s["warnings"] = vfxedit::vfxLayerWarnings(doc, selection.primaryLayer());
    if (checksReport.is_object()) {
        Json checks = Json::array();
        for (const Json& row : checksReport.value("checks", Json::array())) {
            checks.push_back({{"id", row.value("id", "")}, {"status", row.value("status", "")}, {"measured", row.value("measured", Json())}});
        }
        s["checks"]["verdict"] = checksReport.value("verdict", "");
        s["checks"]["rows"] = checks;
        s["checks"]["fixes"] = checksReport.value("fixes", Json::array()).size();
    }
    return s;
}

// ---------------------------------------------------------------- drawing

void VisualEffectDesignerWindow::show() {
    if (!windowOpen) return;
    showContents();
}

void VisualEffectDesignerWindow::showContents() {
    if (!stage) createLive();
    if (focusRequested) {
        ImGui::SetNextWindowFocus();
        focusRequested = false;
    }
    bool stillOpen = true;
    ImGui::SetNextWindowSize(Theme::dpi(ImVec2(1280.0f, 780.0f)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(WINDOW_NAME, &stillOpen, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        // a hidden tab: the stage shows nothing, so it draws nothing
        focused = false;
        rectValid = false;
        ImGui::End();
        if (!stillOpen) setOpen(false);
        return;
    }
    focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    rectMin = ImGui::GetWindowPos();
    rectMax = ImVec2(rectMin.x + ImGui::GetWindowWidth(), rectMin.y + ImGui::GetWindowHeight());
    rectValid = true;
    UIProbe::rect("vfx_designer.window", rectMin.x, rectMin.y, rectMax.x, rectMax.y);

    pruneSelection();
    tickChecks();
    tickInContext();
    if (tools) {
        const std::string message = tools->takeMessage();
        if (!message.empty()) statusMessage = message;
    }
    // the Curve window opened from Properties shows where the playhead is in the primary layer's life
    if (document) {
        if (const vfx::Layer* layer = document->doc().layers.find(selection.primaryLayer())) {
            ui::CurveWindow& curves = ui::CurveWindow::get();
            if (curves.openedFrom(WINDOW_NAME)) curves.setPlayhead(vfxedit::vfxLayerU(document->doc(), *layer, (float)getTime()));
        }
        if (stage) stage->setHighlightPath(activePath());
    }

    drawToolbar();
    ImGui::Separator();
    if (!document) {
        textfit::wrappedDisabled("Double-click a .vfx in the Project window, or create one with Assets > Create > Visual Effect.");
        if (!loadMessage.empty()) ImGui::TextColored(Theme::Colors::ErrorText, "%s", loadMessage.c_str());
    } else {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float statusHeight = ImGui::GetFrameHeight();
        const float scale = std::max(1.0f, ImGui::GetFontSize() / 16.0f);
        narrow = avail.x < 960.0f * scale;
        const float height = std::max(120.0f, avail.y - statusHeight - ImGui::GetStyle().ItemSpacing.y);
        if (narrow) drawNarrowTabs(avail.x, height);
        else drawRegions(avail.x, height);
        drawStatusBar();
    }
    textActive = ImGui::GetIO().WantTextInput;
    // Esc: a viewport stroke or drag in flight (the timeline handles its own drags)
    if (focused && tools && !timeline.busy() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) tools->cancel();
    ImGui::End();
    if (!stillOpen) setOpen(false);
}

void VisualEffectDesignerWindow::drawToolbar() {
    if (!document) {
        ImGui::TextDisabled(ICON_FA_WAND_MAGIC_SPARKLES " No Visual Effect open");
        return;
    }
    const vfx::VfxDocument& doc = document->doc();
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::Text(ICON_FA_WAND_MAGIC_SPARKLES " %s", document->absolutePath().filename().string().c_str());
    UIProbe::item("vfx_designer.toolbar.name");
    if (!document->editable()) {
        ImGui::SameLine();
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_LOCK " Read-only");
        ImGui::SetItemTooltip("%s", document->readOnlyReason().c_str());
    }
    if (!document->loadError().empty()) {
        ImGui::SameLine();
        ImGui::TextColored(Theme::Colors::ErrorText, ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SetItemTooltip("%s", document->loadError().c_str());
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%zu layers, %.2f s", doc.layers.size(), doc.duration);
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    if (tools) {
        ImGui::SameLine();
        tools->drawToolbar(context());
    }
    vfxDesignerToolbarSameLine(right, ICON_FA_PLUS " Add Layer");
    ImGui::BeginDisabled(!document->editable());
    if (ImGui::Button(ICON_FA_PLUS " Add Layer")) ImGui::OpenPopup("##vfx_add_layer");
    UIProbe::item("vfx_designer.add_layer");
    drawAddLayerMenu();
    vfxDesignerToolbarSameLine(right, "Variations");
    if (ImGui::Button("Variations") && library) library->openVariations();
    ImGui::SetItemTooltip("Nine seeded variants of this effect; a click adopts one (one undo step)");
    vfxDesignerToolbarSameLine(right, ICON_FA_BOOKMARK " Save To Library");
    if (ImGui::Button(ICON_FA_BOOKMARK " Save To Library") && library) library->openSaveToLibrary();
    ImGui::EndDisabled();
    vfxDesignerToolbarSameLine(right, ICON_FA_FILM " Bake");
    if (ImGui::Button(ICON_FA_FILM " Bake") && bake) bake->open(vfxedit::VfxBakePanel::Kind::Bake);
    ImGui::SetItemTooltip("A sprite sheet, a PNG sequence, a still or the Baked data for low-end devices");
    vfxDesignerToolbarSameLine(right, ICON_FA_CAMERA " Record");
    if (ImGui::Button(ICON_FA_CAMERA " Record") && bake) bake->open(vfxedit::VfxBakePanel::Kind::Record);
    ImGui::SetItemTooltip("A video of the preview (MP4 or MOV, through FFmpeg)");
    vfxDesignerToolbarSameLine(right, "In Context");
    const bool inContext = isInContext();
    if (vfxDesignerToggle("In Context", inContext, "Previews the effect at the selected GameObject in the open scene, with its post-processing (Scene view)")) {
        std::string error;
        if (!setInContext(!inContext, &error)) statusMessage = error;
    }
    UIProbe::item("vfx_designer.in_context");
    vfxDesignerToolbarSameLine(right, ICON_FA_LIST_CHECK " Checks");
    if (vfxDesignerToggle(ICON_FA_LIST_CHECK " Checks", checksShown, "The filmstrip and the checks preview_vfx returns")) setChecksShown(!checksShown);
    UIProbe::item("vfx_designer.checks_toggle");
}

void VisualEffectDesignerWindow::drawRegions(float width, float height) {
    const float scale = std::max(1.0f, ImGui::GetFontSize() / 16.0f);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float collapsedSize = ImGui::GetFrameHeight();
    const float bottom = timelineCollapsed ? ImGui::GetFrameHeightWithSpacing() : std::clamp(timelineHeight * scale, 100.0f, height * 0.7f);
    const float top = std::max(80.0f, height - bottom - ImGui::GetStyle().ItemSpacing.y);
    const float left = libraryCollapsed ? collapsedSize : std::clamp(leftWidth * scale, 140.0f, width * 0.35f);
    const float right = propertiesCollapsed ? collapsedSize : std::clamp(rightWidth * scale, 200.0f, width * 0.45f);

    // Library | Viewport | Properties
    ImGui::BeginChild("##vfx_left", ImVec2(left, top), true);
    if (libraryCollapsed) {
        if (ImGui::Button(ICON_FA_CHEVRON_RIGHT "##vfx_expand_library")) libraryCollapsed = false;
        ImGui::SetItemTooltip("Show the Library");
    } else {
        if (ImGui::SmallButton(ICON_FA_CHEVRON_LEFT "##vfx_collapse_library")) libraryCollapsed = true;
        ImGui::SetItemTooltip("Hide the Library");
        drawLibrary(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::InvisibleButton("##vfx_split_left", ImVec2(spacing, top));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive() && !libraryCollapsed) leftWidth = std::clamp(leftWidth + ImGui::GetIO().MouseDelta.x / scale, 140.0f, 900.0f);
    if (ImGui::IsItemDeactivated()) savePrefs();
    ImGui::SameLine(0.0f, 0.0f);
    drawViewport(std::max(120.0f, width - left - right - 2.0f * spacing), top);
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::InvisibleButton("##vfx_split_right", ImVec2(spacing, top));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive() && !propertiesCollapsed) rightWidth = std::clamp(rightWidth - ImGui::GetIO().MouseDelta.x / scale, 200.0f, 1000.0f);
    if (ImGui::IsItemDeactivated()) savePrefs();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginChild("##vfx_right", ImVec2(right, top), true);
    if (propertiesCollapsed) {
        if (ImGui::Button(ICON_FA_CHEVRON_LEFT "##vfx_expand_properties")) propertiesCollapsed = false;
        ImGui::SetItemTooltip("Show Properties");
    } else {
        drawRightColumn(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    }
    ImGui::EndChild();

    // the Timeline under them, its top edge a splitter
    ImGui::InvisibleButton("##vfx_split_bottom", ImVec2(width, ImGui::GetStyle().ItemSpacing.y));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActive() && !timelineCollapsed) timelineHeight = std::clamp(timelineHeight - ImGui::GetIO().MouseDelta.y / scale, 100.0f, 900.0f);
    if (ImGui::IsItemDeactivated()) savePrefs();
    drawTimeline(width, bottom);
}

void VisualEffectDesignerWindow::drawNarrowTabs(float width, float height) {
    // R62: below 960 px the regions are tabs of one area
    if (!ImGui::BeginTabBar("##vfx_narrow_tabs")) return;
    const struct {
        Region region;
        const char* label;
    } tabs[] = {{Region::Viewport, "Viewport###vfx_tab_viewport"}, {Region::Properties, "Properties###vfx_tab_properties"},
                {Region::Timeline, "Timeline###vfx_tab_timeline"}, {Region::Library, "Library###vfx_tab_library"},
                {Region::Checks, "Checks###vfx_tab_checks"}};
    for (const auto& tab : tabs) {
        const ImGuiTabItemFlags flags = narrowTabRequested && narrowTab == tab.region ? ImGuiTabItemFlags_SetSelected : 0;
        if (!ImGui::BeginTabItem(tab.label, nullptr, flags)) continue;
        narrowTab = tab.region;
        const float tabHeight = std::max(80.0f, height - ImGui::GetFrameHeightWithSpacing());
        switch (tab.region) {
            case Region::Viewport: drawViewport(width, tabHeight); break;
            case Region::Properties:
                ImGui::BeginChild("##vfx_narrow_properties", ImVec2(width, tabHeight), true);
                drawProperties();
                ImGui::EndChild();
                break;
            case Region::Timeline: drawTimeline(width, tabHeight); break;
            case Region::Library: drawLibrary(width, tabHeight); break;
            case Region::Checks:
                ImGui::BeginChild("##vfx_narrow_checks", ImVec2(width, tabHeight), true);
                drawChecks();
                ImGui::EndChild();
                break;
        }
        ImGui::EndTabItem();
    }
    narrowTabRequested = false;
    ImGui::EndTabBar();
}

void VisualEffectDesignerWindow::drawLibrary(float width, float height) {
    if (!library) return;
    library->draw(context(), ImVec2(width, height));
}

void VisualEffectDesignerWindow::drawViewport(float width, float height) {
    ImGui::BeginChild("##vfx_viewport", ImVec2(width, height), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (stage) {
        // the view toggles, backgrounds, Reroll and Reframe
        if (vfxDesignerToggle("Paths", stage->getShowPaths(), "Draw the effect's paths")) stage->setShowPaths(!stage->getShowPaths());
        ImGui::SameLine();
        if (vfxDesignerToggle("Grid", stage->getShowGrid(), "Draw the floor grid")) stage->setShowGrid(!stage->getShowGrid());
        ImGui::SameLine();
        if (vfxDesignerToggle("Figure", stage->getShowFigure(), "A 1.75 m figure for scale")) stage->setShowFigure(!stage->getShowFigure());
        ImGui::SameLine();
        if (vfxDesignerToggle("Bloom", stage->getBloom(), "Bloom on the preview")) stage->setBloom(!stage->getBloom());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Theme::dpi(100.0f));
        if (ImGui::BeginCombo("##vfx_background", vfxDesignerBackgroundLabel(stage->getBackground()))) {
            for (int i = 0; i <= (int)vfxedit::VfxStageBackground::Plates; i++) {
                const auto background = (vfxedit::VfxStageBackground)i;
                if (ImGui::Selectable(vfxDesignerBackgroundLabel(background), stage->getBackground() == background)) stage->setBackground(background);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Background");
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_DICE " Reroll")) stage->reroll();
        ImGui::SetItemTooltip("A new preview seed; the effect's own seed is unchanged");
        UIProbe::item("vfx_designer.reroll");
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_EXPAND " Reframe")) stage->reframe();
        const ImVec2 size = ImGui::GetContentRegionAvail();
        stage->draw(ImVec2(std::max(16.0f, size.x), std::max(16.0f, size.y)));
        UIProbe::item("vfx_designer.viewport");
        if (tools) {
            const bool owns = tools->update(context());
            stage->setNavigationEnabled(!owns);
        }
    }
    ImGui::EndChild();
}

void VisualEffectDesignerWindow::drawRightColumn(float width, float height) {
    (void)width;
    if (bake && bake->isOpen()) {
        bake->draw(context());
        return;
    }
    if (!checksShown) {
        if (ImGui::SmallButton(ICON_FA_CHEVRON_RIGHT "##vfx_collapse_properties")) propertiesCollapsed = true;
        ImGui::SetItemTooltip("Hide Properties");
        drawProperties();
        return;
    }
    // Properties above, the Filmstrip and Checks below
    const float half = std::max(80.0f, height * 0.5f);
    ImGui::BeginChild("##vfx_properties_half", ImVec2(0.0f, half), false);
    drawProperties();
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::BeginChild("##vfx_checks_half", ImVec2(0.0f, 0.0f), false);
    drawChecks();
    ImGui::EndChild();
}

void VisualEffectDesignerWindow::drawStatusBar() {
    if (stage) {
        ImGui::TextDisabled("%s", stage->statsLine().c_str());
        if (!stage->waitingFor().empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("(waiting for %s)", stage->waitingFor().c_str());
        }
        ImGui::SameLine();
    }
    if (isInContext()) {
        ImGui::TextColored(Theme::Colors::WarningText, "In Context: shown in the Scene view");
        ImGui::SameLine();
    }
    ImGui::TextUnformatted(statusMessage.c_str());
    UIProbe::item("vfx_designer.status");
}
