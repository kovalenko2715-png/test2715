// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxAssetInspector.h"

#include "EditorHost.h"
#include "Project.h"
#include "Theme.h"
#include "VfxPreviewStage.h"
#include "VfxReport.h"
#include "VisualEffectDocument.h"
#include "external/IconsFontAwesome6.h"
#include "util/FileUtils.h"
#include "util/TextFit.h"
#include "util/UIProbe.h"
#include "window/widget/ParticleChecksPanel.h"
#include "vfx/VfxDocumentOps.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct VfxInspectorState {
        fs::path asset;
        std::shared_ptr<vfxedit::VisualEffectDocument> document;
        std::string openError;
        std::string commitError;        // the last refused edit, until one goes through
        uint64_t durationDrag = 0;      // a drag's commits merge; a new drag is a new step
        uint32_t seed = 1;              // the Seed field while it is typed in
        bool seedActive = false;
    };

    VfxInspectorState& vfxInspectorState() {
        static VfxInspectorState* state = new VfxInspectorState();
        return *state;
    }

    // the Checks section's last report-only run: made again only when the document's path, rev or
    // the platform changes, so the page costs nothing between edits
    struct VfxInspectorChecks {
        std::string path;
        uint64_t rev = 0;
        std::string platform = "mobile";
        bool valid = false;
        qa::Json report;
        std::string error;
    };

    VfxInspectorChecks& vfxInspectorChecks() {
        static VfxInspectorChecks* checks = new VfxInspectorChecks();
        return *checks;
    }

    ImVec4 vfxInspectorStatusColor(const std::string& status) {
        if (status == "FAIL") return Theme::Colors::ErrorText;
        if (status == "WARN") return Theme::Colors::WarningText;
        if (status == "PASS") return ImVec4(0.40f, 0.78f, 0.45f, 1.0f);
        return ImVec4(0.6f, 0.6f, 0.6f, 1.0f);
    }

    void vfxInspectorCommit(VfxInspectorState& state, const vfx::VfxDocument& next, const char* stepName, const std::string& mergeKey) {
        const vfxedit::VfxCommitResult result = state.document->commit(next, stepName, mergeKey);
        state.commitError = result.ok ? std::string() : result.message;
    }

    void vfxInspectorLabel(const char* label) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
    }

    // "0.12 s", or "0.14 s (impact +0.02)" for a layer attached to a marker
    std::string vfxInspectorStart(const vfx::VfxDocument& doc, const vfx::Layer& layer) {
        char text[128];
        const double start = vfx::resolveStart(doc, layer);
        if (!layer.start.attached()) {
            std::snprintf(text, sizeof(text), "%.2f s", start);
        } else {
            std::snprintf(text, sizeof(text), "%.2f s (%s %+.2f)", start, layer.start.marker.c_str(), (double)layer.start.offset);
        }
        return text;
    }

}

void vfxedit::drawVfxAssetPage(Project* project, const fs::path& asset) {
    VfxInspectorState& state = vfxInspectorState();
    if (state.asset != asset || !state.document) {
        state.asset = asset;
        state.commitError.clear();
        state.seedActive = false;
        state.document = VisualEffectDocuments::open(project, FileUtils::pathToUtf8(asset), &state.openError);
    }
    if (!state.document) {
        ImGui::TextColored(Theme::Colors::ErrorText, "%s", state.openError.c_str());
        return;
    }
    VisualEffectDocument& document = *state.document;
    const vfx::VfxDocument& doc = document.doc();

    if (ImGui::Button(ICON_FA_PEN_TO_SQUARE " Open in Visual Effect Designer", ImVec2(-1.0f, 0.0f))) {
        getEditorHost().openVisualEffect(project, document.absolutePath());
    }
    UIProbe::item("asset.vfx.open");

    if (!document.editable()) {
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_LOCK);
        ImGui::SameLine();
        ImGui::TextWrapped("Read-only: %s", document.readOnlyReason().c_str());
    }
    if (!document.loadError().empty()) {
        ImGui::TextColored(Theme::Colors::ErrorText, "%s", document.loadError().c_str());
        textfit::wrappedDisabled("The last version that read is shown. Fix the file (Open as Text) and it reloads.");
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Effect");
    ImGui::BeginDisabled(!document.editable());
    if (ImGui::BeginTable("##vfx_asset_fields", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Duration").x + ImGui::GetFontSize() * 2.0f);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

        vfxInspectorLabel("Duration");
        float duration = doc.duration;
        const bool durationChanged = ImGui::DragFloat("##vfx_duration", &duration, 0.01f, 0.05f, 600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemActivated()) state.durationDrag++;
        UIProbe::item("asset.vfx.duration");
        ImGui::SetItemTooltip("The clip's length in seconds; with Loop on, time wraps here.");
        if (durationChanged && duration != doc.duration) {
            vfx::VfxDocument next = doc;
            next.duration = duration;
            vfxInspectorCommit(state, next, "Set Visual Effect Duration", "inspector.duration." + std::to_string(state.durationDrag));
        }

        vfxInspectorLabel("Loop");
        bool loop = doc.loop;
        if (ImGui::Checkbox("##vfx_loop", &loop)) {
            vfx::VfxDocument next = doc;
            next.loop = loop;
            vfxInspectorCommit(state, next, loop ? "Turn On Visual Effect Loop" : "Turn Off Visual Effect Loop", std::string());
        }
        UIProbe::item("asset.vfx.loop");
        ImGui::SetItemTooltip("Plays again from the start at the end of Duration.");

        vfxInspectorLabel("Seed");
        if (!state.seedActive) state.seed = doc.seed;
        ImGui::InputScalar("##vfx_seed", ImGuiDataType_U32, &state.seed);
        state.seedActive = ImGui::IsItemActive();
        UIProbe::item("asset.vfx.seed");
        ImGui::SetItemTooltip("Every layer's random values come from it: the same seed plays the same effect.");
        if (ImGui::IsItemDeactivatedAfterEdit() && state.seed != doc.seed) {
            vfx::VfxDocument next = doc;
            next.seed = state.seed;
            vfxInspectorCommit(state, next, "Set Visual Effect Seed", std::string());
        }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    if (!state.commitError.empty()) ImGui::TextColored(Theme::Colors::ErrorText, "%s", state.commitError.c_str());

    // the effect's own fields first, then what plays them: drawn before them, the preview and the
    // Checks table pushed Duration, Loop and Seed below a short Inspector
    drawVfxAssetPreview(project, document);

    // (a commit above reloaded the document: read it again)
    const vfx::VfxDocument& shown = document.doc();
    ImGui::Spacing();
    const std::vector<const vfx::Layer*> layers = vfx::orderedLayers(shown);
    ImGui::SeparatorText(("Layers (" + std::to_string(layers.size()) + ")").c_str());
    UIProbe::item("asset.vfx.layers");
    if (layers.empty()) {
        ImGui::TextDisabled("No layers yet.");
    } else if (ImGui::BeginTable("##vfx_asset_layers", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Type");
        ImGui::TableSetupColumn("Start");
        ImGui::TableSetupColumn("Duration");
        ImGui::TableHeadersRow();
        for (const vfx::Layer* layer : layers) {
            ImGui::TableNextRow();
            // a disabled layer is dimmed, as the Designer's timeline shows it
            ImGui::BeginDisabled(!layer->enabled);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(layer->name.empty() ? layer->id.c_str() : layer->name.c_str());
            ImGui::TableNextColumn();
            if (layer->known()) ImGui::TextUnformatted(vfx::layerTypeLabel(layer->type));
            else ImGui::Text("%s (unknown)", layer->unknownType.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(vfxInspectorStart(shown, *layer).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.2f s", (double)vfx::layerDuration(*layer));
            ImGui::EndDisabled();
        }
        ImGui::EndTable();
    }

    if (!document.issues().empty()) {
        ImGui::Spacing();
        ImGui::SeparatorText("Problems");
        UIProbe::item("asset.vfx.problems");
        for (const vfx::Issue& issue : document.issues()) {
            ImGui::TextColored(issue.error ? Theme::Colors::ErrorText : Theme::Colors::WarningText, "%s",
                               issue.error ? ICON_FA_CIRCLE_XMARK : ICON_FA_TRIANGLE_EXCLAMATION);
            ImGui::SameLine();
            const std::string text = issue.path.empty() ? issue.message : issue.path + ": " + issue.message;
            ImGui::TextWrapped("%s", text.c_str());
        }
    }

    drawVfxAssetChecks(project, document);
}

void vfxedit::drawVfxAssetPreview(Project* project, VisualEffectDocument& document) {
    // one stage for the page, following the inspected document (its commits keep the clock and
    // the preview seed); made again for another project
    static VfxPreviewStage* stage = nullptr;
    static Project* stageProject = nullptr;
    static std::string stagePath;
    if (!stage || stageProject != project) {
        delete stage;
        stage = new VfxPreviewStage(project);
        stageProject = project;
        stagePath.clear();
    }
    if (stagePath != FileUtils::pathToUtf8(document.absolutePath())) {
        stagePath = FileUtils::pathToUtf8(document.absolutePath());
        stage->setDocument(VisualEffectDocuments::find(document.absolutePath()));
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Preview");
    const float width = std::max(ImGui::GetContentRegionAvail().x, Theme::dpi(64.0f));
    stage->draw(ImVec2(width, std::min(width * 9.0f / 16.0f, Theme::dpi(260.0f))));

    // R60: play, pause, a scrub slider and Reroll
    if (ImGui::Button(stage->isPlaying() ? ICON_FA_PAUSE : ICON_FA_PLAY)) {
        if (stage->isPlaying()) stage->pause();
        else stage->play();
    }
    UIProbe::item("asset.vfx.preview.play");
    ImGui::SetItemTooltip(stage->isPlaying() ? "Pause" : "Play");
    ImGui::SameLine();
    const float rerollWidth = ImGui::CalcTextSize(ICON_FA_DICE " Reroll").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(std::max(Theme::dpi(40.0f), ImGui::GetContentRegionAvail().x - rerollWidth - ImGui::GetStyle().ItemSpacing.x));
    float time = (float)stage->getTime();
    if (ImGui::SliderFloat("##vfx_preview_time", &time, 0.0f, (float)stage->getRunEnd(), "%.2f s")) {
        stage->pause();
        stage->seek(time);
    }
    UIProbe::item("asset.vfx.preview.scrub");
    ImGui::SetItemTooltip("The preview's time: drag to scrub.");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_DICE " Reroll")) stage->reroll();
    UIProbe::item("asset.vfx.preview.reroll");
    ImGui::SetItemTooltip("A new preview seed: the effect's own Seed is unchanged.");

    static const char* const backgrounds[] = {"Dark", "Light", "Checker", "Scene Sky", "Plates"};
    int background = (int)stage->getBackground();
    ImGui::SetNextItemWidth(Theme::dpi(120.0f));
    if (ImGui::Combo("Background##vfx_preview_background", &background, backgrounds, 5)) stage->setBackground((VfxStageBackground)background);
    UIProbe::item("asset.vfx.preview.background");
    ImGui::SetItemTooltip("Behind the preview: Scene Sky is the open scene's, Plates the effect's preview images.");
}

void vfxedit::drawVfxAssetChecks(Project* project, VisualEffectDocument& document) {
    VfxInspectorChecks& checks = vfxInspectorChecks();
    if (!checks.valid || checks.path != document.projectPath() || checks.rev != document.rev()) {
        // the report only (frames 0): the request builder the Designer, check --vfx and preview_vfx share
        VfxPreviewRequest request;
        request.path = document.projectPath();
        request.hasDocument = true;
        request.document = document.doc();
        request.frames = 0;
        request.platform = checks.platform;
        checks.report = qa::Json();
        checks.error.clear();
        if (!runVfxCheck(project, request, checks.report, checks.error)) checks.report = qa::Json();
        checks.path = document.projectPath();
        checks.rev = document.rev();
        checks.valid = true;
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Checks");
    UIProbe::item("asset.vfx.checks");
    static const char* const platforms[] = {"mobile", "web", "desktop"};
    int platform = 0;
    for (int i = 0; i < 3; i++) {
        if (checks.platform == platforms[i]) platform = i;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (ImGui::Combo("Platform##vfx_checks", &platform, platforms, 3)) {
        checks.platform = platforms[platform];
        checks.valid = false;
    }
    UIProbe::item("asset.vfx.checks.platform");
    if (!checks.error.empty()) {
        ImGui::TextColored(Theme::Colors::ErrorText, "%s", checks.error.c_str());
        return;
    }
    if (!checks.report.is_object()) return;
    const std::string verdict = checks.report.value("verdict", "");
    ImGui::TextColored(vfxInspectorStatusColor(verdict), "%s", verdict.c_str());
    ImGui::SameLine();
    textfit::wrappedDisabled("From the document alone: the checks that need pixels SKIP (preview the effect for them). Cost is an estimate, "
                             "not measured on a device, and a metric cannot judge the look.");

    const std::vector<ParticleChecksPanel::Row> rows = ParticleChecksPanel::rowsOf(checks.report);
    if (rows.empty() || !ImGui::BeginTable("##vfx_asset_checks", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    // the id and the status at their own width: stretched by weight in a narrow Inspector the
    // Status column was narrower than PASS and SKIP, so only FAIL showed whole
    float idWidth = ImGui::CalcTextSize("Check").x;
    float statusWidth = ImGui::CalcTextSize("Status").x;
    for (const ParticleChecksPanel::Row& row : rows) {
        idWidth = std::max(idWidth, ImGui::CalcTextSize(row.id.c_str()).x);
        statusWidth = std::max(statusWidth, ImGui::CalcTextSize(row.status.c_str()).x);
    }
    const float pad = ImGui::GetStyle().CellPadding.x * 2.0f;
    ImGui::TableSetupColumn("Check", ImGuiTableColumnFlags_WidthFixed, idWidth + pad);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, statusWidth + pad);
    ImGui::TableSetupColumn("Measured");
    ImGui::TableSetupColumn("Why / Fix", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableHeadersRow();
    for (const ParticleChecksPanel::Row& row : rows) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(row.id.c_str());
        UIProbe::item("asset.vfx.checks.row." + row.id);
        ImGui::TableNextColumn();
        ImGui::TextColored(vfxInspectorStatusColor(row.status), "%s", row.status.c_str());
        UIProbe::item("asset.vfx.checks.status." + row.id + "." + row.status);
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", row.measured.c_str());
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", row.detail.c_str());
    }
    ImGui::EndTable();
}
