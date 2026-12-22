// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightingWindow.h"

#include "Backend.h"
#include "Project.h"
#include "Scene.h"
#include "Theme.h"
#include "App.h"
#include "component/LightComponent.h"
#include "external/IconsFontAwesome6.h"
#include "lighting/BakedLightingData.h"
#include "lighting/LightBakeCollector.h"
#include "lighting/LightBakeEditor.h"
#include "lighting/LightModeRules.h"
#include "lighting/LightingActions.h"
#include "lighting/LightingTransforms.h"
#include "mcp/JobEstimate.h"
#include "util/FileUtils.h"
#include "vertexcolor/VertexPaintWindow.h"
#include "window/EditorModal.h"
#include "window/SceneWindow.h"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    std::string lwBytes(uint64_t bytes){
        char text[32];
        if (bytes >= (1ull << 20)) std::snprintf(text, sizeof(text), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
        else if (bytes >= 1024) std::snprintf(text, sizeof(text), "%.1f KB", (double)bytes / 1024.0);
        else std::snprintf(text, sizeof(text), "%llu B", (unsigned long long)bytes);
        return text;
    }

    std::string lwTime(int64_t utcSeconds){
        if (utcSeconds <= 0) return "unknown";
        const std::time_t t = static_cast<std::time_t>(utcSeconds);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
        return text;
    }

    // a label and its value, one row of a two-column table
    void lwRow(const char* label, const std::string& value){
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(label);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(value.c_str());
    }

    // the badge of a light's state (R70): nothing for a baked light
    bool lwBadge(LightBakeState state, const char*& glyph, ImU32& color){
        switch (state){
            case LightBakeState::STALE:
                glyph = ICON_FA_CIRCLE_EXCLAMATION;
                color = ImGui::GetColorU32(Theme::Colors::WarningText);
                return true;
            case LightBakeState::OVERFLOWED:
                glyph = ICON_FA_CIRCLE_XMARK;
                color = ImGui::GetColorU32(Theme::Colors::ErrorText);
                return true;
            case LightBakeState::NOT_BAKED:
                glyph = ICON_FA_CIRCLE_QUESTION;
                color = IM_COL32(190, 190, 190, 255);
                return true;
            case LightBakeState::NONE:
            case LightBakeState::BAKED:
                break;
        }
        return false;
    }

    // the marks of what animates or bounces a light (R70)
    std::string lwMarks(const LightComponent& light){
        std::string marks;
        if (light.effect != LightEffect::NONE) marks += ICON_FA_FIRE_FLAME_SIMPLE;
        if (light.pattern != LightPattern::NONE) marks += ICON_FA_BRAILLE;
        if (lightmode::isMixed(light) && light.bakeBounce) marks += ICON_FA_ARROW_TURN_UP;
        return marks;
    }

    LightBakeState lwStateOf(const LightBakeStaleness* staleness, Entity entity){
        const LightBakeLightStatus* status = staleness ? staleness->find(entity) : nullptr;
        return status ? status->state : LightBakeState::NOT_BAKED;
    }

}

LightingWindow::LightingWindow(Project* project): project(project) {
}

void LightingWindow::setOpen(bool open) {
    windowOpen = open;
}

void LightingWindow::openBakedAO() {
    windowOpen = true;
    focusBakedAO = true;
}

void LightingWindow::refresh(SceneProject& sceneProject, bool force) {
    const double now = ImGui::GetTime();
    if (!force && refreshedScene == sceneProject.id && refreshedAt >= 0.0 && now - refreshedAt < REFRESH_SECONDS) return;
    refreshedAt = now;
    refreshedScene = sceneProject.id;
    const std::vector<LightBakeFinding>* current = LightBakeEditor::get().findings(project, sceneProject.id, force);
    findings = current ? *current : std::vector<LightBakeFinding>();
    diskBytes = 0;
    const AssetRef& bake = sceneProject.scene->getBakedLighting();
    if (!bake.empty()){
        std::error_code ec;
        const uintmax_t size = std::filesystem::file_size(project->getAssetsPath() / FileUtils::pathFromUtf8(bake.path), ec);
        if (!ec) diskBytes = (uint64_t)size;
    }
}

void LightingWindow::show() {
    if (!windowOpen) return;
    ImGui::SetNextWindowSize(Theme::dpi(ImVec2(460, 620)), ImGuiCond_FirstUseEver);
    if (focusBakedAO) {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(WINDOW_NAME, &windowOpen)) {
        ImGui::End();
        return;
    }
    const bool revealAO = focusBakedAO;
    focusBakedAO = false;
    SceneProject* sceneProject = project->getScene(project->getSelectedSceneId());
    if (!sceneProject || !sceneProject->scene || sceneProject->sceneType != SceneType::SCENE_3D) {
        ImGui::TextDisabled("Baked lighting is for 3D scenes: select one in the Hierarchy.");
        ImGui::End();
        return;
    }
    ImGui::PushID((int)sceneProject->id);
    refresh(*sceneProject, false);
    ImGui::TextDisabled("Scene: %s", sceneProject->name.c_str());
    drawBakeBar(*sceneProject);
    if (!fixError.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(Theme::Colors::ErrorText, "%s", fixError.c_str());
        ImGui::PopTextWrapPos();
    }
    if (revealAO) {
        ImGui::SetScrollY(0.0f);
        ImGui::SetNextItemOpen(true);
    }
    if (ImGui::CollapsingHeader("Baked Ambient Occlusion", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& paint = jasperengine::editor::vertexcolor::VertexPaintWindow::get();
        paint.setProject(project);
        ImGui::PushID("baked_ao");  // the lightmap job above may also have a Cancel button
        paint.drawLightingAO(*sceneProject);
        ImGui::PopID();
    }
    if (ImGui::CollapsingHeader("Settings", ImGuiTreeNodeFlags_DefaultOpen)) drawSettings(*sceneProject);
    if (ImGui::CollapsingHeader("Status", ImGuiTreeNodeFlags_DefaultOpen)) drawStatus(*sceneProject);
    const std::string findingsHeader = "Findings (" + std::to_string(findings.size()) + ")###LightingFindings";
    if (ImGui::CollapsingHeader(findingsHeader.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) drawFindings(*sceneProject);
    ImGui::PopID();
    ImGui::End();
}

void LightingWindow::drawBakeBar(SceneProject& sceneProject) {
    LightBakeEditor& bakes = LightBakeEditor::get();
    const uint32_t sceneId = sceneProject.id;
    const bool playing = sceneProject.playState != ScenePlayState::STOPPED;
    const bool running = bakes.isRunning(sceneId);
    const char* refusal = playing ? "Stop Play to bake: a bake reads the edited scene." : "A bake of this scene is running.";

    ImGui::BeginDisabled(playing || running);
    if (ImGui::Button(ICON_FA_LIGHTBULB " Generate Lighting")) lightingui::startBake(project, sceneId, LightBakeRunMode::DIRTY);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", playing || running ? refusal : "Bake the stale and new Mixed lights (a full bake when meshes or settings changed)");
    ImGui::SameLine(0.0f, Theme::dpi(1.0f));
    if (ImGui::ArrowButton("##bake_menu", ImGuiDir_Down)) ImGui::OpenPopup("##bake_menu_popup");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && (playing || running)) ImGui::SetTooltip("%s", refusal);
    ImGui::EndDisabled();
    bool askClear = false;
    if (ImGui::BeginPopup("##bake_menu_popup")) {
        if (ImGui::MenuItem("Bake Preview")) lightingui::startBake(project, sceneId, LightBakeRunMode::FULL, LightBakeQuality::PREVIEW);
        ImGui::SetItemTooltip("A quick full bake: 1 sample a texel, no bounce light");
        if (ImGui::MenuItem("Bake Everything")) lightingui::startBake(project, sceneId, LightBakeRunMode::FULL);
        ImGui::SetItemTooltip("A full final bake of every Mixed light, whatever changed");
        // docs/specs/baked-probes-and-indirect.md R47
        if (ImGui::MenuItem("Bake Reflection Probes", nullptr, false, !LightBakeCollector::bakedReflectionProbes(*sceneProject.scene).empty()))
            lightingui::startReflectionBake(project, sceneId);
        ImGui::SetItemTooltip("Capture the Baked Reflection Probes again, keeping the rest of the bake");
        ImGui::Separator();
        if (ImGui::MenuItem("Clear Baked Data...", nullptr, false, !sceneProject.scene->getBakedLighting().empty())) askClear = true;
        ImGui::EndPopup();
    }
    if (askClear) ImGui::OpenPopup("Clear Baked Data?##lighting");
    if (EditorModal::begin("Clear Baked Data?##lighting", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Delete the scene's .lightbake and its reference?");
        ImGui::TextDisabled("Its Mixed lights draw as Realtime lights until the next bake.");
        EditorModal::message("Delete the scene's .lightbake and its reference? Its Mixed lights draw as Realtime lights until the next bake.");
        if (EditorModal::button("Clear", "yes")) {
            lightingui::startBake(project, sceneId, LightBakeRunMode::CLEAR);
            refresh(sceneProject, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (EditorModal::button("Cancel", "cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Preview Effects (R66): not saved, not an undo step
    ImGui::SameLine();
    bool preview = sceneProject.scene->isLightEffectsPreview();
    ImGui::BeginDisabled(playing);
    if (ImGui::Checkbox("Preview Effects", &preview)) sceneProject.scene->setLightEffectsPreview(preview);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", playing ? "Effects and patterns run in Play."
                                        : "Run light effects and patterns (Candle, Strobe, Rotor...) in edit mode. Not saved.");

    LightBakeProgress progress;
    if (bakes.progress(sceneId, progress)) {
        char overlay[96];
        std::snprintf(overlay, sizeof(overlay), "%s %.0f%%", lightingui::bakePhaseLabel(progress.phase), progress.phaseFraction * 100.0f);
        const float cancelWidth = ImGui::CalcTextSize("Cancel").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        ImGui::ProgressBar(progress.fraction, ImVec2(-cancelWidth, 0.0f), overlay);
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) bakes.cancel(sceneId);
        ImGui::TextDisabled("%s elapsed, about %s left", mcp::formatJobDuration(progress.elapsed).c_str(),
                            mcp::formatJobDuration(progress.remaining).c_str());
    }
}

void LightingWindow::drawSettings(SceneProject& sceneProject) {
    const uint32_t sceneId = sceneProject.id;
    const bool playing = sceneProject.playState != ScenePlayState::STOPPED;
    auto apply = [&](const char* property, double value) {
        std::string error;
        if (!lightingui::setBakeSetting(project, sceneId, property, value, &error)) fixError = error;
        else fixError.clear();
    };
    ImGui::BeginDisabled(playing);
    // a table per section (docs/specs/baked-probes-and-indirect.md R47: Baked Indirect, Light Probes,
    // Reflection Probes after S105's shadow mask settings)
    bool table = false;
    std::string tableId = "##LightingSettings";
    auto beginTable = [&]() {
        table = ImGui::BeginTable(tableId.c_str(), 2, ImGuiTableFlags_SizingStretchProp);
        if (table) {
            ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Indirect Resolution").x + Theme::dpi(16.0f));
            ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
        }
    };
    beginTable();
    for (const lightingui::BakeSettingRow& row : lightingui::bakeSettingRows()) {
        if (row.section) {
            if (table) ImGui::EndTable();
            ImGui::SeparatorText(row.section);
            tableId = std::string("##LightingSettings") + row.section;
            beginTable();
        }
        if (!table) continue;
        ImGui::PushID(row.property);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(row.label);
        ImGui::SetItemTooltip("%s (needs a bake)", row.help);
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-1.0f);
        const bool editing = editingSetting == row.property;
        const double current = editing ? editingValue : lightingui::bakeSetting(project, sceneId, row.property);
        const std::vector<int> allowed = lightingui::allowedSettingValues(row.property);
        if (row.isBool) {
            bool value = current != 0.0;
            if (ImGui::Checkbox("##value", &value)) apply(row.property, value ? 1.0 : 0.0);
        } else if (row.names) {
            int value = (int)current;
            if (ImGui::Combo("##value", &value, row.names)) apply(row.property, value);
        } else if (!allowed.empty()) {
            const std::string shown = std::to_string((int)current) + (row.property == std::string("bake_bounce_channels") && current == 0.0 ? " (no bounce)" : "");
            if (ImGui::BeginCombo("##value", shown.c_str())) {
                for (int value : allowed) {
                    const std::string label = std::to_string(value) + (row.property == std::string("bake_bounce_channels") && value == 0 ? " (no bounce)" : "");
                    if (ImGui::Selectable(label.c_str(), value == (int)current)) apply(row.property, value);
                }
                ImGui::EndCombo();
            }
        } else if (row.isFloat) {
            float value = (float)current;
            const float lowest = row.maximum > row.minimum ? row.minimum : bakedlighting::snapTexelsPerMeter(0.0f);
            const float highest = row.maximum > row.minimum ? row.maximum : bakedlighting::snapTexelsPerMeter(1e9f);
            if (ImGui::DragFloat("##value", &value, 0.25f, lowest, highest, "%.1f", ImGuiSliderFlags_AlwaysClamp)) {
                editingSetting = row.property;
                editingValue = value;
            }
        } else {
            int value = (int)current;
            const int lowest = row.maximum > row.minimum ? (int)row.minimum : bakedlighting::snapBounceSamples(0);
            const int highest = row.maximum > row.minimum ? (int)row.maximum : bakedlighting::snapBounceSamples(INT_MAX);
            if (ImGui::DragInt("##value", &value, 1.0f, lowest, highest, "%d", ImGuiSliderFlags_AlwaysClamp)) {
                editingSetting = row.property;
                editingValue = value;
            }
        }
        // a drag or a typed value is one undo step, when it ends
        if (ImGui::IsItemDeactivated() && editingSetting == row.property) {
            if (ImGui::IsItemDeactivatedAfterEdit()) apply(row.property, editingValue);
            editingSetting.clear();
        }
        ImGui::SetItemTooltip("%s (needs a bake)", row.help);
        ImGui::PopID();
    }
    if (table) ImGui::EndTable();
    ImGui::EndDisabled();
}

void LightingWindow::drawStatus(SceneProject& sceneProject) {
    LightBakeEditor& bakes = LightBakeEditor::get();
    const uint32_t sceneId = sceneProject.id;
    const LightBakeOutcome* last = bakes.lastResult(sceneId);
    ImGui::PushTextWrapPos(0.0f);
    if (last && !last->ok && !last->cancelled) ImGui::TextColored(Theme::Colors::ErrorText, "The last bake failed: %s", last->error.c_str());
    const std::shared_ptr<const BakedLightingData> data = bakes.bakedData(project, sceneId);
    if (!data) {
        ImGui::TextDisabled("Not baked. Generate Lighting bakes the shadows of the scene's Mixed lights.");
        ImGui::PopTextWrapPos();
        return;
    }
    ImGui::PopTextWrapPos();
    if (!ImGui::BeginTable("##LightingStatus", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
    ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Seconds per phase").x + Theme::dpi(16.0f));
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
    lwRow("Baked", lwTime(data->bakedAt) + (data->quality == LightBakeQuality::PREVIEW ? " (preview)" : " (final)"));
    uint32_t baked = 0, overflowed = 0;
    for (const BakedLight& light : data->lights) {
        if (light.state == LightBakeState::BAKED) baked++;
        else if (light.state == LightBakeState::OVERFLOWED) overflowed++;
    }
    const LightBakeStaleness* staleness = bakes.staleness(project, sceneId);
    const size_t unbaked = staleness ? staleness->unbaked().size() : 0;
    char text[160];
    std::snprintf(text, sizeof(text), "%u baked, %u overflowed, %zu need a bake", baked, overflowed, unbaked);
    lwRow("Lights", text);
    std::snprintf(text, sizeof(text), "%zu, %d page%s of %d x %d", data->receivers.size(), data->pageCount, data->pageCount == 1 ? "" : "s",
                  data->pageSize, data->pageSize);
    lwRow("Receivers", text);
    const LightBakeReport* report = last && last->ok ? &last->report : nullptr;
    if (report) {
        std::snprintf(text, sizeof(text), "%d of %d mask, %d of %d bounce", report->channelsUsed, report->channelsMax, report->bounceChannelsUsed,
                      report->bounceChannelsMax);
    } else {
        int used = 0;
        for (const BakedLight& light : data->lights) used = std::max(used, light.maskChannel + 1);
        std::snprintf(text, sizeof(text), "%d of %d mask", used, data->settings.maskChannels);
    }
    lwRow("Channels", text);
    const uint64_t bytes = lightBakeMemoryBytes(*data);
    const LightBakeMemory memory = last && last->ok ? last->memory : LightBakeMemory{bytes, bytes, bytes};
    lwRow("Memory", "desktop " + lwBytes(memory.desktop) + ", mobile " + lwBytes(memory.mobile) + ", web " + lwBytes(memory.web));
    lwRow("On disk", diskBytes ? lwBytes(diskBytes) : std::string("-"));
    // docs/specs/baked-probes-and-indirect.md R47
    if (data->hasIndirect()) {
        const uint64_t layerBytes = (uint64_t)data->pageSize * (uint64_t)data->pageSize * 4u * (uint64_t)data->pageCount;
        lwRow("Baked Indirect", std::to_string(data->pageCount) + " layer" + (data->pageCount == 1 ? "" : "s") + ", " + lwBytes(layerBytes));
    } else {
        lwRow("Baked Indirect", data->settings.indirect ? std::string("none (a preview, or no receiver)") : std::string("off"));
    }
    if (data->settings.lightProbes != LightProbeBakeMode::OFF) {
        std::snprintf(text, sizeof(text), "%zu kept, %u inside geometry, %u pruned, %.1f m apart", data->probes.size(), data->probesDropped,
                      data->probesPruned, data->probeSpacing);
        lwRow("Light Probes", text);
    }
    if (!data->reflectionProbes.empty()) {
        const LightBakeStaleness* status = bakes.staleness(project, sceneId);
        size_t staleProbes = 0;
        if (status) {
            for (const LightBakeReflectionStatus& probe : status->reflectionProbes) staleProbes += probe.reasons != 0 ? 1 : 0;
        }
        std::snprintf(text, sizeof(text), "%zu baked, %zu need a bake", data->reflectionProbes.size(), staleProbes);
        lwRow("Reflection Probes", text);
    }
    if (data->bakeSeconds > 0.0) {
        std::snprintf(text, sizeof(text), "%.1f s", data->bakeSeconds);
        lwRow("Bake time", text);
    }
    if (report) {
        // the numbers of this session's last bake (R28's report)
        std::snprintf(text, sizeof(text), "%s, %u re-traced, %.1f s%s%s", last->ran.c_str(), report->lightsRetraced, last->seconds,
                      last->reason.empty() ? "" : ": ", last->reason.c_str());
        lwRow("Last bake", text);
        std::snprintf(text, sizeof(text), "%llu texels, %llu rays", (unsigned long long)report->texels, (unsigned long long)report->raysCast);
        lwRow("Traced", text);
        std::string phases;
        for (int p = 0; p < LIGHT_BAKE_PHASE_COUNT; p++) {
            if (report->seconds[p] <= 0.0) continue;
            std::snprintf(text, sizeof(text), "%s%s %.2f", phases.empty() ? "" : ", ", lightBakePhaseName((LightBakePhase)p), report->seconds[p]);
            phases += text;
        }
        lwRow("Seconds per phase", phases.empty() ? std::string("-") : phases);
    }
    ImGui::EndTable();
}

void LightingWindow::drawFindings(SceneProject& sceneProject) {
    if (findings.empty()) {
        ImGui::TextDisabled("No findings.");
        return;
    }
    const bool playing = sceneProject.playState != ScenePlayState::STOPPED;
    const LightBakeFindingSeverity order[] = {LightBakeFindingSeverity::Error, LightBakeFindingSeverity::Warning, LightBakeFindingSeverity::Info};
    int index = 0;
    bool fixed = false;
    for (LightBakeFindingSeverity severity : order) {
        for (const LightBakeFinding& finding : findings) {
            if (finding.severity != severity || fixed) continue;
            ImGui::PushID(index++);
            const char* icon = severity == LightBakeFindingSeverity::Error ? ICON_FA_CIRCLE_XMARK
                             : severity == LightBakeFindingSeverity::Warning ? ICON_FA_TRIANGLE_EXCLAMATION : ICON_FA_CIRCLE_INFO;
            const ImVec4 color = severity == LightBakeFindingSeverity::Error ? Theme::Colors::ErrorText
                               : severity == LightBakeFindingSeverity::Warning ? Theme::Colors::WarningText : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            ImGui::TextColored(color, "%s", icon);
            ImGui::SameLine();
            const std::string fix = lightingui::fixLabel(project, sceneProject.id, finding);
            const float fixWidth = fix.empty() ? 0.0f : ImGui::CalcTextSize("Fix").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
            // the id names the finding (find_ui_item "##lightingfinding.<code>.<entity>")
            const std::string label = finding.message + "##lightingfinding." + finding.code + "." + std::to_string(finding.entity);
            const bool selectable = finding.entity != NULL_ENTITY && sceneProject.scene->isEntityCreated(finding.entity);
            // a click selects its GameObject, a double-click frames it in the Scene view
            if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick,
                                  ImVec2(ImGui::GetContentRegionAvail().x - fixWidth, 0.0f)) && selectable) {
                project->setSelectedEntity(sceneProject.id, finding.entity);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if (SceneWindow* sceneWindow = Backend::getApp().getSceneWindow())
                        sceneWindow->frameEntities(sceneProject.id, sceneProject.id, {finding.entity});
                }
            }
            if (ImGui::BeginItemTooltip()) {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
                ImGui::Text("%s (%s)", finding.code.c_str(), lightBakeFindingSeverityName(severity));
                ImGui::TextUnformatted(finding.message.c_str());
                ImGui::TextDisabled("Fix: %s", finding.fix.control.c_str());
                if (selectable) ImGui::TextDisabled("Click: select; double-click: frame it");
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
            if (!fix.empty()) {
                ImGui::SameLine();
                ImGui::BeginDisabled(playing);
                if (ImGui::SmallButton("Fix")) {
                    std::string error;
                    if (lightingui::applyFix(project, sceneProject.id, finding, &error)) fixError.clear();
                    else fixError = error;
                    // the list changed under the loop: read it again next frame
                    fixed = true;
                }
                ImGui::EndDisabled();
                ImGui::SetItemTooltip("%s (one undo step)", fix.c_str());
            }
            ImGui::PopID();
        }
    }
    if (fixed) refresh(sceneProject, true);
}

void LightingWindow::drawSceneBadges(Project* project, SceneProject& sceneProject, const ToScreen& toScreen, ImVec2 canvasMin, ImVec2 canvasSize) {
    Scene* scene = sceneProject.scene;
    if (!scene || sceneProject.sceneType != SceneType::SCENE_3D || sceneProject.playState != ScenePlayState::STOPPED ||
            sceneProject.displaySettings.hideLightIcons) {
        return;
    }
    auto lights = scene->getComponentArray<LightComponent>();
    if (lights->size() == 0) return;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize() * 0.85f;
    const float offset = Theme::dpi(11.0f);
    const LightBakeStaleness* staleness = nullptr;
    bool staleRead = false;
    for (size_t i = 0; i < lights->size(); i++) {
        const LightComponent& light = lights->getComponentFromIndex(i);
        if (light.type != LightType::POINT && light.type != LightType::SPOT) continue;
        const bool mixed = lightmode::isMixed(light);
        const std::string marks = lwMarks(light);
        if (!mixed && marks.empty()) continue;
        const Entity entity = lights->getEntity(i);
        Vector3 position;
        if (!lightingtransform::isVisible(*scene, entity) || !lightingtransform::worldPosition(*scene, entity, position) ||
                !scene->isEntityActiveInHierarchy(entity)) continue;
        float sx = 0.0f, sy = 0.0f;
        if (!toScreen(position, sx, sy) || sx < canvasMin.x || sy < canvasMin.y || sx > canvasMin.x + canvasSize.x ||
                sy > canvasMin.y + canvasSize.y) {
            continue;
        }
        const char* glyph = nullptr;
        ImU32 color = 0;
        if (mixed) {
            if (!staleRead) {
                staleness = LightBakeEditor::get().staleness(project, sceneProject.id);
                staleRead = true;
            }
            if (lwBadge(lwStateOf(staleness, entity), glyph, color)) {
                const ImVec2 center(sx + offset, sy - offset);
                drawList->AddCircleFilled(center, size * 0.62f, IM_COL32(20, 20, 24, 220));
                const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, glyph);
                drawList->AddText(font, size, ImVec2(center.x - extent.x * 0.5f, center.y - extent.y * 0.5f), color, glyph);
            }
        }
        if (!marks.empty()) {
            const float markSize = size * 0.8f;
            const ImVec2 extent = font->CalcTextSizeA(markSize, FLT_MAX, 0.0f, marks.c_str());
            const ImVec2 at(sx - extent.x * 0.5f, sy + offset);
            drawList->AddRectFilled(ImVec2(at.x - 2.0f, at.y - 1.0f), ImVec2(at.x + extent.x + 2.0f, at.y + extent.y + 1.0f), IM_COL32(20, 20, 24, 190),
                                    Theme::dpi(3.0f));
            drawList->AddText(font, markSize, at, IM_COL32(255, 214, 120, 255), marks.c_str());
        }
    }
}

void LightingWindow::drawHierarchyBadge(Project* project, SceneProject& sceneProject, Entity entity, ImVec2 rowMin, ImVec2 rowMax, float labelX,
                                        const std::string& icon) {
    Scene* scene = sceneProject.scene;
    if (!scene || sceneProject.playState != ScenePlayState::STOPPED) return;
    const LightComponent* light = scene->findComponent<LightComponent>(entity);
    if (!light || !lightmode::isMixed(*light)) return;
    const LightBakeStaleness* staleness = LightBakeEditor::get().staleness(project, sceneProject.id);
    const char* glyph = nullptr;
    ImU32 color = 0;
    const LightBakeState state = lwStateOf(staleness, entity);
    if (!lwBadge(state, glyph, color)) return;
    const float radius = ImGui::GetFontSize() * 0.2f;
    const ImVec2 center(labelX + ImGui::CalcTextSize(icon.c_str()).x, rowMin.y + (rowMax.y - rowMin.y) * 0.3f);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddCircleFilled(center, radius + 1.0f, IM_COL32(20, 20, 24, 255));
    drawList->AddCircleFilled(center, radius, color);
    if (ImGui::IsMouseHoveringRect(ImVec2(center.x - radius * 2.0f, center.y - radius * 2.0f), ImVec2(center.x + radius * 2.0f, center.y + radius * 2.0f)) &&
            !ImGui::GetDragDropPayload()) {
        ImGui::SetTooltip("%s", lightingui::lightStatusText(staleness ? staleness->find(entity) : nullptr).c_str());
    }
}
