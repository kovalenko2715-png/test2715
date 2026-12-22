// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Visual Effect Designer's layer operations and keys (docs/specs/VFX-visual-effects.md R70,
// R71, R76, R77): Add Layer (the eight kinds and the Layer Presets, through add_layer so the smart
// defaults apply), delete, duplicate, copy and paste between effects (the clipboard is the op
// JSON), select all, Open in Particle Effect, the vfxDesigner.* commands, and the Filmstrip and
// Checks region on the request builder preview_vfx uses.

#include "VisualEffectDesignerWindow.h"

#include "App.h"
#include "Backend.h"
#include "EditorHost.h"
#include "Log.h"
#include "Project.h"
#include "Theme.h"
#include "external/IconsFontAwesome6.h"
#include "pose/PoseImage.h"
#include "render/TextureRender.h"
#include "texture/TextureData.h"
#include "util/QaChecks.h"
#include "util/UIProbe.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewRender.h"
#include "vfx/VfxPreviewStage.h"
#include "vfx/VfxReport.h"
#include "vfx/VisualEffectDocument.h"
#include "vfx/designer/VfxDesignerModel.h"
#include "window/ParticleEffectWindow.h"
#include "window/widget/ParticleChecksPanel.h"

#include "vfx/VfxDocumentOps.h"

#include <algorithm>
#include <iterator>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // the sfx title templates a Lettering layer can start from (S84's family `sfx`, R17)
    const char* const VFX_DESIGNER_SFX[] = {"impact", "rumble", "bang", "slash", "pop", "emote"};

    ImVec4 vfxDesignerStatusColor(const std::string& status) {
        if (status == "FAIL") return Theme::Colors::ErrorText;
        if (status == "WARN") return Theme::Colors::WarningText;
        if (status == "PASS") return ImVec4(0.45f, 0.8f, 0.45f, 1.0f);
        return ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
    }

}

// ---------------------------------------------------------------- Add Layer (R70)

bool VisualEffectDesignerWindow::addLayer(const std::string& kindOrPreset, const std::string& text, const std::string& templateRef, std::string* error) {
    if (!document) {
        if (error) *error = "No Visual Effect is open: give path first.";
        return false;
    }
    nlohmann::ordered_json op = {{"op", "add_layer"}};
    vfx::LayerType type = vfx::LayerType::Ribbon;
    const bool kind = vfx::layerTypeFromKey(kindOrPreset, type);
    if (kind) op["type"] = kindOrPreset;
    else op["preset"] = kindOrPreset;
    if (!text.empty() || !templateRef.empty()) {
        op["text"] = text;
        op["template"] = templateRef;
    }
    const std::string step = kind ? std::string("Add ") + vfx::layerTypeLabel(type) + " Layer" : "Add Layer " + kindOrPreset;
    return runOps(nlohmann::ordered_json::array({op}), step, error);
}

void VisualEffectDesignerWindow::drawAddLayerMenu() {
    if (!ImGui::BeginPopup("##vfx_add_layer")) return;
    std::string error;
    for (int i = 0; i < (int)vfx::LayerType::Count; i++) {
        const auto type = (vfx::LayerType)i;
        if (type == vfx::LayerType::Lettering) {
            if (ImGui::BeginMenu("Lettering")) {
                // R17: from text and an sfx template, the title made in the same undo step
                ImGui::SetNextItemWidth(Theme::dpi(160.0f));
                ImGui::InputText("Text##vfx_lettering_text", letteringText, sizeof(letteringText));
                ImGui::SetNextItemWidth(Theme::dpi(160.0f));
                ImGui::Combo("Template##vfx_lettering_template", &letteringTemplate, VFX_DESIGNER_SFX, (int)std::size(VFX_DESIGNER_SFX));
                if (ImGui::Button("Add From Text##vfx_lettering_add") && letteringText[0]) {
                    const int index = std::clamp(letteringTemplate, 0, (int)std::size(VFX_DESIGNER_SFX) - 1);
                    if (!addLayer("lettering", letteringText, std::string("sfx/") + VFX_DESIGNER_SFX[index], &error)) statusMessage = error;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Empty Lettering Layer") && !addLayer("lettering", std::string(), std::string(), &error)) statusMessage = error;
                ImGui::EndMenu();
            }
            continue;
        }
        if (ImGui::MenuItem(vfx::layerTypeLabel(type)) && !addLayer(vfx::layerTypeKey(type), std::string(), std::string(), &error)) statusMessage = error;
    }
    ImGui::Separator();
    if (ImGui::BeginMenu("Layer Presets")) {
        vfxedit::VfxLibrary& lib = vfxedit::VfxLibrary::get();
        if (project) lib.setProject(project->getProjectPath());
        for (const vfxedit::VfxLibraryEntry& entry : lib.entries(vfxedit::VfxLibraryKind::LayerPreset)) {
            if (ImGui::MenuItem((entry.name() + "##" + entry.id).c_str()) && !addLayer(entry.id, std::string(), std::string(), &error)) statusMessage = error;
        }
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- the layer operations (R77)

bool VisualEffectDesignerWindow::deleteSelection(std::string* error) {
    if (!document) return false;
    // a selected knot first, then a selected marker, then the layers
    if (tools && selection.knot >= 0) {
        const vfxedit::VfxDesignerContext ctx = context();
        if (tools->canDeleteKnot(ctx)) {
            tools->deleteKnot(ctx);
            return true;
        }
    }
    if (!timeline.selectedMarker().empty()) {
        timeline.request(ui::TimelineBars::Command::DeleteSelection);
        return true;
    }
    if (selection.layers.empty()) {
        if (error) *error = "Nothing is selected.";
        return false;
    }
    nlohmann::ordered_json ops = nlohmann::ordered_json::array();
    for (const std::string& id : selection.layers) ops.push_back({{"op", "remove_layer"}, {"layer", "id:" + id}});
    const std::string step = selection.layers.size() == 1 ? "Delete Layer" : "Delete " + std::to_string(selection.layers.size()) + " Layers";
    if (!runOps(ops, step, error)) return false;
    selection.clear();
    return true;
}

bool VisualEffectDesignerWindow::duplicateSelection(std::string* error) {
    if (!document || selection.layers.empty()) {
        if (error) *error = "Select a layer to duplicate.";
        return false;
    }
    nlohmann::ordered_json ops = nlohmann::ordered_json::array();
    for (const std::string& id : selection.layers) ops.push_back({{"op", "duplicate_layer"}, {"layer", "id:" + id}});
    return runOps(ops, selection.layers.size() == 1 ? "Duplicate Layer" : "Duplicate Layers", error);
}

bool VisualEffectDesignerWindow::copySelection() {
    if (!document || selection.layers.empty()) return false;
    // the clipboard is the op JSON: a paste in another effect is an op batch there
    ImGui::SetClipboardText(vfxedit::vfxLayersClipboard(document->doc(), selection.layers).dump().c_str());
    statusMessage = "Copied " + std::to_string(selection.layers.size()) + (selection.layers.size() == 1 ? " layer." : " layers.");
    return true;
}

bool VisualEffectDesignerWindow::paste(std::string* error) {
    if (!document) {
        if (error) *error = "No Visual Effect is open.";
        return false;
    }
    const char* text = ImGui::GetClipboardText();
    nlohmann::ordered_json ops;
    if (!text || !vfxedit::vfxPasteOps(document->doc(), text, ops)) {
        if (error) *error = "The clipboard holds no Visual Effect layers (copy layers in the Designer first).";
        return false;
    }
    return runOps(ops, ops.size() == 1 ? "Paste Layer" : "Paste Layers", error);
}

void VisualEffectDesignerWindow::selectAll() {
    if (!document) return;
    selection.clear();
    for (const vfx::Layer* layer : vfx::orderedLayers(document->doc())) selection.selectLayer(layer->id, true);
}

void VisualEffectDesignerWindow::frameSelection() {
    if (tools && document) tools->frameSelection(context());
}

bool VisualEffectDesignerWindow::openInParticleEffect(const std::string& ref, std::string* error) {
    const std::string id = layerId(ref);
    const vfx::Layer* layer = id.empty() ? nullptr : document->doc().layers.find(id);
    if (!layer || layer->type != vfx::LayerType::Particles) {
        if (error) *error = "\"" + ref + "\" is not a Particles layer of the open effect.";
        return false;
    }
    if (!layer->effect.empty()) {
        getEditorHost().openParticleEffect(layer->effect);
        return true;
    }
    if (!layer->inlineEmitter.is_object()) {
        if (error) *error = "The layer has no emitter: pick a .particles file under Effect first.";
        return false;
    }
    // R71: a sub-document that commits through this effect's document
    ParticleEffectWindow* window = Backend::getApp().getParticleEffectWindow();
    if (!window) return false;
    window->openVfxInlineEmitter(document->absolutePath(), id);
    return true;
}

// ---------------------------------------------------------------- the commands

bool VisualEffectDesignerWindow::canRunCommand(const std::string& id) const {
    if (!windowOpen || !document || !stage) return false;
    const bool editable = document->editable();
    if (id == "vfxDesigner.deleteSelection") return editable && (!selection.layers.empty() || selection.knot >= 0 || !timeline.selectedMarker().empty());
    if (id == "vfxDesigner.duplicate") return editable && !selection.layers.empty();
    if (id == "vfxDesigner.copy") return !selection.layers.empty();
    if (id == "vfxDesigner.paste" || id == "vfxDesigner.addMarker") return editable;
    if (id == "vfxDesigner.frameSelection") return tools != nullptr;
    return id == "vfxDesigner.playPause" || id == "vfxDesigner.orbitTool" || id == "vfxDesigner.drawPathTool" || id == "vfxDesigner.stepBack" ||
           id == "vfxDesigner.stepForward" || id == "vfxDesigner.home" || id == "vfxDesigner.end" || id == "vfxDesigner.selectAll";
}

bool VisualEffectDesignerWindow::runCommand(const std::string& id) {
    if (!canRunCommand(id)) return false;
    std::string error;
    bool ok = true;
    if (id == "vfxDesigner.playPause") {
        stage->isPlaying() ? stage->pause() : stage->play();
    } else if (id == "vfxDesigner.orbitTool") {
        ok = setTool("orbit", &error);
    } else if (id == "vfxDesigner.drawPathTool") {
        ok = setTool("draw_path", &error);
    } else if (id == "vfxDesigner.stepBack") {
        stepFrames(-1);
    } else if (id == "vfxDesigner.stepForward") {
        stepFrames(1);
    } else if (id == "vfxDesigner.home") {
        stage->pause();
        setTime(0.0);
    } else if (id == "vfxDesigner.end") {
        stage->pause();
        setTime(stage->getDuration());
    } else if (id == "vfxDesigner.addMarker") {
        timeline.request(ui::TimelineBars::Command::AddMarker);
    } else if (id == "vfxDesigner.deleteSelection") {
        ok = deleteSelection(&error);
    } else if (id == "vfxDesigner.duplicate") {
        ok = duplicateSelection(&error);
    } else if (id == "vfxDesigner.copy") {
        ok = copySelection();
    } else if (id == "vfxDesigner.paste") {
        ok = paste(&error);
    } else if (id == "vfxDesigner.selectAll") {
        selectAll();
    } else if (id == "vfxDesigner.frameSelection") {
        frameSelection();
    } else {
        return false;
    }
    if (!ok && !error.empty()) statusMessage = error;
    return ok;
}

// ---------------------------------------------------------------- Filmstrip and Checks (R76)

bool VisualEffectDesignerWindow::runChecks(int frames, std::string* error) {
    if (!document) {
        if (error) *error = "No Visual Effect is open.";
        return false;
    }
    if (frames < 0 || frames > vfxedit::VfxPreviewRequest::MAX_FRAMES) {
        if (error) *error = "frames is 0 to " + std::to_string(vfxedit::VfxPreviewRequest::MAX_FRAMES) + " (0: the report only).";
        return false;
    }
    setChecksShown(true);
    checksFrames = frames;
    checksPending = true;
    checksQueued = false;
    checksError.clear();
    checksGeneration++;
    return true;
}

void VisualEffectDesignerWindow::tickChecks() {
    for (Texture& texture : retiredTextures) texture.destroy();
    retiredTextures.clear();
    if (!checksPending || checksQueued || !document) return;
    // the renders draw inside the editor's drawing frame: the run is a main-thread task there
    checksQueued = true;
    const uint64_t generation = checksGeneration;
    getEditorHost().enqueueMainThreadTask([this, generation]() { runChecksNow(generation); });
    Backend::getApp().requestFrame();
}

void VisualEffectDesignerWindow::runChecksNow(uint64_t generation) {
    if (generation != checksGeneration || !checksPending || !document) return;
    checksQueued = false;
    // the request preview_vfx makes (R101, AC35): the document as it is, its own seed, mobile
    vfxedit::VfxPreviewRequest request;
    request.path = document->projectPath();
    request.hasDocument = true;
    request.document = document->doc();
    request.frames = checksFrames;
    qa::Json report;
    std::string error;
    bool ok = false;
    std::shared_ptr<PoseImage> image;
    if (checksFrames == 0) {
        ok = vfxedit::runVfxCheck(project, request, report, error);
    } else {
        vfxedit::VfxRunInputs inputs;
        ok = vfxedit::buildVfxRunInputs(project, request, inputs, error);
        vfxedit::VfxFilmstrip strip;
        if (ok) ok = vfxedit::renderVfxFilmstrip(project, request, inputs, strip, error);
        if (ok) {
            report = vfxedit::buildVfxReport(inputs);
            if (!strip.image.isEmpty()) image = std::make_shared<PoseImage>(strip.image);
        }
    }
    if (!ok) {
        // a shader, a pipeline or a pattern is still being made: the next frame tries again
        if (error.rfind("not_ready", 0) == 0) {
            Backend::getApp().requestFrame();
            return;
        }
        checksError = error;
        checksPending = false;
        return;
    }
    // the Designer's runs count toward the fix rounds as the tool's do
    vfxedit::vfxFailRounds().record(document->projectPath(), report["checks"]);
    checksReport = report;
    checksRev = document->rev();
    checksPending = false;
    if (image) {
        TextureData data(image->getWidth(), image->getHeight(), (unsigned int)image->getPixels().size(), ColorFormat::RGBA, 4, image->data());
        Texture next;
        next.setData("editor:vfx-designer-filmstrip:" + std::to_string(++filmstripSerial), data);
        TextureRender* render = next.getRender();
        if (render && render->isCreated()) {
            if (!filmstrip.empty()) retiredTextures.push_back(filmstrip);
            filmstrip = next;
            filmstripPixels = image;
        } else {
            next.destroy();
            Log::warn("Visual Effect Designer: the filmstrip's texture could not be created");
        }
    }
}

void VisualEffectDesignerWindow::releaseChecks() {
    // a queued run finds another generation and does nothing
    checksGeneration++;
    checksPending = false;
    checksQueued = false;
    checksReport = Json();
    checksError.clear();
    for (Texture& texture : retiredTextures) texture.destroy();
    retiredTextures.clear();
    if (!filmstrip.empty()) filmstrip.destroy();
    filmstrip = Texture();
    filmstripPixels.reset();
}

bool VisualEffectDesignerWindow::applyFix(int index, std::string* error) {
    const Json fixes = checksReport.is_object() ? checksReport.value("fixes", Json::array()) : Json::array();
    if (index < 0 || index >= (int)fixes.size() || !fixes[(size_t)index].contains("op")) {
        if (error) *error = "There is no fix " + std::to_string(index) + " (run the checks; the rows with a Fix have one).";
        return false;
    }
    const Json& fix = fixes[(size_t)index];
    const nlohmann::ordered_json op = nlohmann::ordered_json::parse(fix["op"].dump());
    if (!runOps(nlohmann::ordered_json::array({op}), "Fix " + fix.value("check", std::string("Check")), error)) return false;
    statusMessage = "Applied the fix of " + fix.value("check", std::string()) + " (one undo step). Run the checks again to see it.";
    return true;
}

void VisualEffectDesignerWindow::drawChecks() {
    if (!document) return;
    ImGui::SetNextItemWidth(Theme::dpi(110.0f));
    ImGui::SliderInt("Frames##vfx_checks_frames", &checksFrames, 0, vfxedit::VfxPreviewRequest::MAX_FRAMES);
    ImGui::SetItemTooltip("0: the report alone, from the document (the checks that need pixels SKIP)");
    ImGui::SameLine();
    ImGui::BeginDisabled(checksPending);
    if (ImGui::Button(ICON_FA_LIST_CHECK " Run Checks")) {
        std::string error;
        if (!runChecks(checksFrames, &error)) checksError = error;
    }
    ImGui::EndDisabled();
    UIProbe::item("vfx_designer.checks.run");
    if (checksPending) {
        ImGui::SameLine();
        ImGui::TextDisabled("Rendering...");
    }
    if (!checksError.empty()) ImGui::TextColored(Theme::Colors::ErrorText, "%s", checksError.c_str());
    if (!checksReport.is_object()) {
        ImGui::TextDisabled("Run the checks: the same filmstrip and rows as preview_vfx.");
        return;
    }
    const std::string verdict = checksReport.value("verdict", "");
    ImGui::TextColored(vfxDesignerStatusColor(verdict), "%s", verdict.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("seed %s, state_hash %s", checksReport.value("seed", Json(0)).dump().c_str(), checksReport.value("state_hash", "").c_str());
    if (checksRev != document->rev()) ImGui::TextColored(Theme::Colors::WarningText, "The effect changed since this run: run the checks again.");
    if (!filmstrip.empty() && filmstripPixels) {
        if (TextureRender* render = filmstrip.getRender()) {
            const float available = ImGui::GetContentRegionAvail().x;
            const float scale = std::min(1.0f, available / (float)filmstripPixels->getWidth());
            ImGui::Image(Backend::getImGuiTexture(render), ImVec2(filmstripPixels->getWidth() * scale, filmstripPixels->getHeight() * scale));
            UIProbe::item("vfx_designer.checks.filmstrip");
        }
    }
    const std::vector<ParticleChecksPanel::Row> rows = ParticleChecksPanel::rowsOf(checksReport);
    if (rows.empty() || !ImGui::BeginTable("##vfx_checks_rows", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Check");
    ImGui::TableSetupColumn("Status");
    ImGui::TableSetupColumn("Measured / Why");
    ImGui::TableSetupColumn("##fix", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    int fixClicked = -1;
    for (const ParticleChecksPanel::Row& row : rows) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(row.id.c_str());
        UIProbe::item("vfx_designer.checks.row." + row.id);
        ImGui::TableNextColumn();
        ImGui::TextColored(vfxDesignerStatusColor(row.status), "%s", row.status.c_str());
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s%s%s", row.measured.c_str(), row.detail.empty() ? "" : " - ", row.detail.c_str());
        ImGui::TableNextColumn();
        if (row.fix >= 0) {
            ImGui::PushID(row.id.c_str());
            if (ImGui::SmallButton("Fix")) fixClicked = row.fix;
            ImGui::PopID();
            UIProbe::item("vfx_designer.checks.fix." + row.id);
        }
    }
    ImGui::EndTable();
    if (fixClicked >= 0) {
        std::string error;
        if (!applyFix(fixClicked, &error)) statusMessage = error;
    }
}
