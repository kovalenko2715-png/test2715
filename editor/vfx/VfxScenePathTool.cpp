// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxScenePathTool.h"

#include "Project.h"
#include "Scene.h"
#include "Theme.h"
#include "VfxOps.h"
#include "VisualEffectDocument.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/PropertyCmd.h"
#include "command/type/SplineEditCmd.h"
#include "component/SplineComponent.h"
#include "component/Transform.h"
#include "component/VisualEffectComponent.h"
#include "external/IconsFontAwesome6.h"
#include "render/SceneRender.h"
#include "spline/SplineEditor.h"
#include "util/UIProbe.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxPaths.h"
#include "vfx/designer/VfxViewportMath.h"

#include "imgui.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace jasperengine::editor::vfxedit {

namespace {

    // the stroke's simplify tolerance while Edit Path borrows the Draw Spline tool: effect paths are
    // a few units long, where the scene splines' 0.5 would leave two knots
    constexpr float kVspTolerance = 0.05f;
    constexpr uint32_t kVspOverlaySamples = 64;

    // the last refusal or result of the Inspector's path rows
    std::string& vspNote(){
        static std::string note;
        return note;
    }

    bool vspFail(std::string* error, const std::string& text){
        if (error) *error = text;
        return false;
    }

    SceneProject* vspEditableScene(Project* project, uint32_t sceneId, std::string* error){
        SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
        if (!sceneProject || !sceneProject->scene){
            vspFail(error, "The scene is not open.");
            return nullptr;
        }
        if (sceneProject->playState != ScenePlayState::STOPPED){
            vspFail(error, "Stop Play to edit a path: changes made in Play are not kept.");
            return nullptr;
        }
        return sceneProject;
    }

    const VisualEffectComponent* vspComponent(SceneProject* sceneProject, Entity effect, std::string* error){
        const VisualEffectComponent* component =
            sceneProject->scene->isEntityCreated(effect) ? sceneProject->scene->findComponent<VisualEffectComponent>(effect) : nullptr;
        if (!component) vspFail(error, "The GameObject has no Visual Effect.");
        return component;
    }

    std::shared_ptr<VisualEffectDocument> vspDocument(Project* project, const VisualEffectComponent& component, const std::string& pathId,
                                                      std::string* error){
        if (component.effect.path.empty()){
            vspFail(error, "Pick a Visual Effect (.vfx) first.");
            return nullptr;
        }
        std::string openError;
        std::shared_ptr<VisualEffectDocument> document = VisualEffectDocuments::open(project, component.effect.path, &openError);
        if (!document){
            vspFail(error, openError);
            return nullptr;
        }
        if (!document->doc().paths.contains(pathId)){
            vspFail(error, "The effect has no path '" + pathId + "'.");
            return nullptr;
        }
        return document;
    }

    Matrix4 vspWorld(Scene* scene, Entity entity){
        const Transform* transform = scene->findComponent<Transform>(entity);
        return transform ? transform->modelMatrix : Matrix4();
    }

    // the binding list with `pathId` following `spline`
    std::vector<VisualEffectPathBinding> vspBound(const VisualEffectComponent& component, const std::string& pathId, Entity spline){
        std::vector<VisualEffectPathBinding> next = component.paths;
        auto it = std::find_if(next.begin(), next.end(), [&](const VisualEffectPathBinding& b){ return b.path == pathId; });
        if (it == next.end()){
            next.push_back(VisualEffectPathBinding());
            it = next.end() - 1;
            it->path = pathId;
        }
        it->mode = VisualEffectPathMode::Spline;
        it->spline = spline;
        return next;
    }

    // A child GameObject of `effect` with a Spline holding `state` (none: empty), and `pathId` bound
    // to it, as one undo step named `label`. NULL_ENTITY + `error` when it could not be made.
    Entity vspCreateBoundSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, const SplineEditState* state,
                                const std::string& label, std::string* error){
        CommandHistory* history = CommandHandle::get(sceneId);
        UndoGroupScope scope(history);
        const size_t mark = history->mark();
        auto* create = new CreateEntityCmd(project, sceneId, pathId + " Path", EntityCreationType::SPLINE_EMPTY, effect);
        if (!history->addCommandNoMerge(create)){
            vspFail(error, "The Spline GameObject could not be made.");
            return NULL_ENTITY;
        }
        const Entity created = create->getEntity();
        if (state)
            history->addCommandNoMerge(new SplineEditCmd(project, sceneId, created, *state, SplineEditKind::Draw));
        // the component again: the new GameObject's components may have moved the arrays
        SceneProject* sceneProject = project->getScene(sceneId);
        const VisualEffectComponent* component = sceneProject ? vspComponent(sceneProject, effect, error) : nullptr;
        if (component){
            history->addCommandNoMerge(new PropertyCmd<std::vector<VisualEffectPathBinding>>(
                project, sceneId, effect, ComponentType::VisualEffectComponent, "paths", vspBound(*component, pathId, created)));
        }
        history->groupSince(mark, label);
        return created;
    }

}

// ---------------------------------------------------------------- the commands

Entity vfxBoundSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId){
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene || !sceneProject->scene->isEntityCreated(effect))
        return NULL_ENTITY;
    Scene* scene = sceneProject->scene;
    const VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(effect);
    if (!component)
        return NULL_ENTITY;
    for (const VisualEffectPathBinding& binding : component->paths){
        if (binding.path != pathId || binding.mode != VisualEffectPathMode::Spline)
            continue;
        if (binding.spline != NULL_ENTITY && scene->isEntityCreated(binding.spline) && scene->isComponentRegistered<SplineComponent>() &&
            scene->findComponent<SplineComponent>(binding.spline))
            return binding.spline;
    }
    return NULL_ENTITY;
}

vfx::Path vfxPathFromSceneSpline(const spline::SplineData& spline, const Matrix4& splineWorld, const Matrix4& effectWorld){
    const Matrix4 toEffect = effectWorld.affineInverse().affineMultiply(splineWorld);
    const Vector3 origin = toEffect.transformAffine(Vector3(0.0f, 0.0f, 0.0f));
    std::vector<spline::SplineKnot> knots;
    knots.reserve(spline.knotCount());
    for (const spline::SplineKnot& source : spline.knots()){
        spline::SplineKnot knot;
        knot.position = toEffect.transformAffine(source.position);
        knot.tangentIn = toEffect.transformAffine(source.tangentIn) - origin;
        knot.tangentOut = toEffect.transformAffine(source.tangentOut) - origin;
        knot.mode = source.mode;
        knots.push_back(knot);
    }
    vfx::Path path;
    path.spline.setType(spline.type());
    path.spline.setClosed(spline.closed());
    path.spline.setKnots(std::move(knots));
    return path;
}

bool beginVfxEditPath(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, std::string* error){
    SceneProject* sceneProject = vspEditableScene(project, sceneId, error);
    if (!sceneProject)
        return false;
    const VisualEffectComponent* component = vspComponent(sceneProject, effect, error);
    if (!component)
        return false;
    std::shared_ptr<VisualEffectDocument> document = vspDocument(project, *component, pathId, error);
    if (!document)
        return false;
    Entity target = vfxBoundSpline(project, sceneId, effect, pathId);
    if (target == NULL_ENTITY){
        target = vspCreateBoundSpline(project, sceneId, effect, pathId, nullptr, "Edit Path " + pathId, error);
        if (target == NULL_ENTITY)
            return false;
    }
    project->setSelectedEntity(sceneId, target);
    const SplineComponent* splineComponent = sceneProject->scene->findComponent<SplineComponent>(target);
    if (splineComponent && splineComponent->spline.knotCount() >= spline::SplineData::MIN_KNOTS){
        SplineEditor::get().beginEdit(project, sceneId, target);
    }else{
        SceneTools::activate(sceneId, std::make_unique<VfxScenePathTool>(project, sceneId, effect, target, pathId, document));
    }
    sceneProject->needUpdateRender = true;
    return true;
}

bool importVfxPathFromSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, std::string* error){
    SceneProject* sceneProject = vspEditableScene(project, sceneId, error);
    if (!sceneProject)
        return false;
    const VisualEffectComponent* component = vspComponent(sceneProject, effect, error);
    if (!component)
        return false;
    std::shared_ptr<VisualEffectDocument> document = vspDocument(project, *component, pathId, error);
    if (!document)
        return false;
    const Entity splineEntity = vfxBoundSpline(project, sceneId, effect, pathId);
    const SplineComponent* source = splineEntity != NULL_ENTITY ? sceneProject->scene->findComponent<SplineComponent>(splineEntity) : nullptr;
    if (!source || source->spline.knotCount() < spline::SplineData::MIN_KNOTS)
        return vspFail(error, "Path '" + pathId + "' follows no Spline with two knots: use Edit Path to draw one, or bind one under Paths.");

    const vfx::Path path =
        vfxPathFromSceneSpline(source->spline, vspWorld(sceneProject->scene, splineEntity), vspWorld(sceneProject->scene, effect));
    vfx::Json op = vfx::VfxCodec::pathToJson(path);
    // set_path takes knots, type and closed; a path's up axis is always +Y
    op.erase("upAxis");
    op["op"] = "set_path";
    op["id"] = pathId;
    vfx::VfxDocument next = document->doc();
    VfxOpResult result;
    if (!applyOps(next, vfx::Json::array({op}), VfxOpContext(), result))
        return vspFail(error, vfxOpErrorText(result.error) + " " + VFX_NOTHING_APPLIED);
    const VfxCommitResult r = document->commit(next, "Import Path From Spline (" + pathId + ")");
    if (!r.ok)
        return vspFail(error, r.message);
    return true;
}

bool bakeVfxPathToSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, std::string* error){
    SceneProject* sceneProject = vspEditableScene(project, sceneId, error);
    if (!sceneProject)
        return false;
    const VisualEffectComponent* component = vspComponent(sceneProject, effect, error);
    if (!component)
        return false;
    std::shared_ptr<VisualEffectDocument> document = vspDocument(project, *component, pathId, error);
    if (!document)
        return false;
    const spline::SplineData built = vfx::buildSpline(*document->doc().paths.find(pathId));
    if (built.knotCount() < spline::SplineData::MIN_KNOTS)
        return vspFail(error, "Path '" + pathId + "' has fewer than two knots: give it a template or knots first.");
    // the child sits at the effect's origin, so the effect's local knots are the Spline's
    SplineEditState state;
    state.type = built.type();
    state.closed = built.closed();
    state.upAxis = built.upAxis();
    state.knots = built.knots();
    const Entity created = vspCreateBoundSpline(project, sceneId, effect, pathId, &state, "Bake Path To Spline (" + pathId + ")", error);
    if (created == NULL_ENTITY)
        return false;
    sceneProject->needUpdateRender = true;
    return true;
}

void drawVfxPathTools(Project* project, SceneProject* sceneProject, Entity effect, const vfx::VfxDocument& doc){
    if (!project || !sceneProject || doc.paths.empty())
        return;
    if (!ImGui::TreeNodeEx("Paths in the Scene", ImGuiTreeNodeFlags_DefaultOpen))
        return;
    const uint32_t sceneId = sceneProject->id;
    const bool playing = sceneProject->playState != ScenePlayState::STOPPED;
    ImGui::BeginDisabled(playing);
    for (const auto& item : doc.paths){
        const std::string& pathId = item.id;
        ImGui::PushID(pathId.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(pathId.c_str());
        ImGui::SameLine();
        std::string error;
        if (ImGui::SmallButton(ICON_FA_PEN " Edit Path")){
            vspNote() = beginVfxEditPath(project, sceneId, effect, pathId, &error) ? std::string() : error;
        }
        ImGui::SetItemTooltip("Draw or edit, in the Scene view, a Spline this path follows (a child GameObject, snapped to surfaces)");
        UIProbe::item("vfx.inspector.edit_path." + pathId);
        ImGui::SameLine();
        const Entity bound = vfxBoundSpline(project, sceneId, effect, pathId);
        ImGui::BeginDisabled(bound == NULL_ENTITY);
        if (ImGui::SmallButton(ICON_FA_FILE_IMPORT " Import From Spline")){
            vspNote() = importVfxPathFromSpline(project, sceneId, effect, pathId, &error) ? "Path '" + pathId + "' now holds the Spline's knots." : error;
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Copy the knots of the Spline this path follows into the Visual Effect, in its local space");
        UIProbe::item("vfx.inspector.import_path." + pathId);
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_FA_FILE_EXPORT " Bake To Spline")){
            vspNote() = bakeVfxPathToSpline(project, sceneId, effect, pathId, &error) ? "Path '" + pathId + "' was baked to a child Spline it now follows." : error;
        }
        ImGui::SetItemTooltip("Make a child GameObject with a Spline of this path, and make the path follow it");
        UIProbe::item("vfx.inspector.bake_path." + pathId);
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    if (!vspNote().empty())
        ImGui::TextWrapped("%s", vspNote().c_str());
    ImGui::TreePop();
}

// ---------------------------------------------------------------- the Scene view tool

VfxScenePathTool::VfxScenePathTool(Project* project, uint32_t sceneId, Entity effect, Entity spline, std::string pathId,
                                   std::shared_ptr<VisualEffectDocument> document)
    : project(project), sceneId(sceneId), effect(effect), spline(spline), pathId(std::move(pathId)), document(std::move(document)){
    labelText = "Edit Path (" + this->pathId + ")";
    SplineEditor& editor = SplineEditor::get();
    SplineEditor::DrawSettings& settings = editor.getDrawSettings();
    savedMode = (int)settings.mode;
    savedSnap = (int)settings.snap;
    savedTolerance = settings.tolerance3D;
    settings.mode = SplineDrawMode::Freehand;
    settings.snap = SplineSnap::Surface;
    settings.tolerance3D = kVspTolerance;
    editor.beginDraw(sceneId, spline);
}

VfxScenePathTool::~VfxScenePathTool(){
    SplineEditor::DrawSettings& settings = SplineEditor::get().getDrawSettings();
    settings.mode = (SplineDrawMode)savedMode;
    settings.snap = (SplineSnap)savedSnap;
    settings.tolerance3D = savedTolerance;
}

bool VfxScenePathTool::available(const SceneProject& sceneProject) const{
    if (done || sceneProject.playState != ScenePlayState::STOPPED || !sceneProject.scene)
        return false;
    return sceneProject.scene->isEntityCreated(spline) && sceneProject.scene->findComponent<SplineComponent>(spline) != nullptr;
}

bool VfxScenePathTool::pointAt(const SceneToolEvent& event, Vector3& point) const{
    SceneProject* sceneProject = project->getScene(sceneId);
    return sceneProject && sceneProject->sceneRender && sceneProject->sceneRender->splinePointUnderCursor(spline, event.x, event.y, true, point);
}

SceneToolPress VfxScenePathTool::press(const SceneToolEvent& event){
    if (event.button != 0)
        return SceneToolPress::NotMine;
    SplineEditor& editor = SplineEditor::get();
    if (!editor.isDrawing() || editor.getDrawEntity() != spline)
        editor.beginDraw(sceneId, spline);
    Vector3 point;
    if (!pointAt(event, point)){
        note = "Nothing under the pointer to draw on: start the stroke over the scene.";
        return SceneToolPress::Captured;
    }
    stroking = true;
    note.clear();
    editor.addStrokePoint(point);
    if (SceneProject* sceneProject = project->getScene(sceneId)) sceneProject->needUpdateRender = true;
    return SceneToolPress::Captured;
}

void VfxScenePathTool::drag(const SceneToolEvent& event){
    if (!stroking)
        return;
    Vector3 point;
    if (pointAt(event, point)){
        SplineEditor::get().addStrokePoint(point);
        if (SceneProject* sceneProject = project->getScene(sceneId)) sceneProject->needUpdateRender = true;
    }
}

void VfxScenePathTool::release(const SceneToolEvent& event){
    (void)event;
    if (!stroking)
        return;
    stroking = false;
    SplineEditor& editor = SplineEditor::get();
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject || !sceneProject->sceneRender){
        editor.cancelDraw();
        return;
    }
    const Vector3 at = editor.getStroke().empty() ? Vector3(0.0f, 0.0f, 0.0f) : editor.getStroke().back();
    std::string error;
    if (!editor.finishDraw(project, sceneProject->sceneRender->worldPerPixelAt(at), &error)){
        // the tool stays for another try
        note = error.empty() ? std::string("The stroke made no Spline: draw a longer one.") : error;
        editor.beginDraw(sceneId, spline);
    }else{
        // the drawn Spline goes to the Edit Spline context; the tool ends
        project->setSelectedEntity(sceneId, spline);
        editor.beginEdit(project, sceneId, spline);
        done = true;
    }
    sceneProject->needUpdateRender = true;
}

bool VfxScenePathTool::key(ImGuiKey key, const SceneToolEvent& event){
    (void)event;
    if (key != ImGuiKey_Escape)
        return false;
    if (stroking){
        stroking = false;
        SplineEditor::get().beginDraw(sceneId, spline);
        note = "The stroke was cancelled: nothing was drawn.";
    }else{
        done = true;
    }
    if (SceneProject* sceneProject = project->getScene(sceneId)) sceneProject->needUpdateRender = true;
    return true;
}

void VfxScenePathTool::cancel(){
    stroking = false;
    SplineEditor& editor = SplineEditor::get();
    if (editor.isDrawing() && editor.getDrawEntity() == spline)
        editor.cancelDraw();
}

void VfxScenePathTool::drawOverlay(SceneRender& render, ImDrawList& list){
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!document || !sceneProject || !sceneProject->scene || !sceneProject->scene->isEntityCreated(effect))
        return;
    const vfx::Path* path = document->doc().paths.find(pathId);
    if (!path)
        return;
    // the path as the effect authored it, where the GameObject puts it: what the Spline replaces
    const Matrix4 world = vspWorld(sceneProject->scene, effect);
    const std::vector<Vector3> samples = vfxPathSamples(*path, kVspOverlaySamples);
    ImVec2 last;
    bool hasLast = false;
    for (size_t i = 0; i < samples.size(); i++){
        ImVec2 screen;
        const bool shown = SceneTools::worldToScreen(sceneId, render, world.transformAffine(samples[i]), screen);
        // dashed: every other segment
        if (shown && hasLast && (i % 2) == 1)
            list.AddLine(last, screen, IM_COL32(80, 220, 255, 170), Theme::dpi(2.0f));
        last = screen;
        hasLast = shown;
    }
}

std::string VfxScenePathTool::status() const{
    if (!note.empty())
        return note;
    return "Edit Path: drag over the scene to draw path '" + pathId + "' of the Visual Effect (snapped to surfaces). Esc leaves.";
}

}  // namespace jasperengine::editor::vfxedit
