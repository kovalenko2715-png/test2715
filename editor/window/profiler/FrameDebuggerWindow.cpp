// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "FrameDebuggerWindow.h"
#include "DrawSourceLookup.h"
#include "util/TextFit.h"
#include "util/UIProbe.h"

#include "App.h"
#include "AppSettings.h"
#include "Backend.h"
#include "Project.h"
#include "Theme.h"
#include "render/RenderUtil.h"
#include "render/SSAOViews.h"
#include "render/SystemRender.h"
#include "render/DrawBatcher.h"
#include "render/RenderCost.h"

#include "imgui.h"

#include <algorithm>
#include <map>
#include <cstdio>
#include <cstring>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const char* const MODES[] = {"Color", "Alpha", "Depth", "R", "G", "B"};

    const char* loadName(PassLoadAction action){
        return action == PassLoadAction::Load ? "Load" : (action == PassLoadAction::DontCare ? "Don't care" : "Clear");
    }

    const char* storeName(PassStoreAction action){
        return action == PassStoreAction::Store ? "Store" : "Don't care";
    }

    std::string attachmentText(const PassAttachment& attachment){
        char text[160];
        std::snprintf(text, sizeof(text), "%s  %dx%d %s%s", attachment.label[0] ? attachment.label : "(unnamed)", attachment.width,
                      attachment.height, attachment.format, attachment.samples > 1 ? (" msaa " + std::to_string(attachment.samples)).c_str() : "");
        std::string out = text;
        if (attachment.mip)
            out += "  mip " + std::to_string(attachment.mip);
        if (attachment.cube)
            out += "  face " + std::to_string(attachment.slice);
        else if (attachment.array)
            out += "  slice " + std::to_string(attachment.slice);
        return out;
    }

    // a fold of the pass list: consecutive passes with the same label and size
    bool sameGroup(const PassRecord& a, const PassRecord& b){
        return std::strcmp(a.label, b.label) == 0 && a.width == b.width && a.height == b.height;
    }

}

FrameDebuggerWindow::FrameDebuggerWindow(App* app): app(app){
}

void FrameDebuggerWindow::setOpen(bool open){
    if (open && !windowOpen)
        focusRequested = true;
    windowOpen = open;
}

void FrameDebuggerWindow::setEnabled(bool on){
    enabled = on;
    if (!on){
        ao = {};
        if (requestedPreview)
            SystemRender::cancelPassPreview(*requestedPreview);
        requestedPreview.reset();
    }
}

std::string FrameDebuggerWindow::viewName(uint32_t tag) const{
    const Project* project = app ? app->getProject() : nullptr;
    const bool playing = project && project->isPlaySessionActive();
    if (tag == SystemRender::FRAME_STATS_FRAME){
        const SceneProject* selected = project ? project->getSelectedScene() : nullptr;
        const bool game = playing || (selected && SSAOViews::forScene(*app, *selected).primaryGame);
        return game ? "Game" : "Scene";
    }
    if (tag == GAME_VIEW_ID)
        return "Game";
    if (tag == SCENE_VIEW_ID)
        return playing ? "Scene" : "Scene overlays";
    return "View " + std::to_string(tag);
}

void FrameDebuggerWindow::inspectAO(uint32_t sceneId, bool game){
    Project* project = app ? app->getProject() : nullptr;
    const SceneProject* host = project ? project->getScene(sceneId) : nullptr;
    if (!host) return;
    setOpen(true);
    focusRequested = true;
    setEnabled(true);
    setFrozen(false);
    setViewTag(SSAOViews::forScene(*app, *host).tag(game));
    ao.active = true;
    ao.game = game;
    ao.sceneId = sceneId;
    ao.reveal = true;
    // Both scalar and packed AO store visibility in red. Keep the saved channel untouched.
    attachment = 0;
    mode = 3;
}

void FrameDebuggerWindow::drawAOControls(){
    ImGui::BeginDisabled(frozen);
    if (ImGui::RadioButton("Resolved AO", !ao.raw) && ao.raw){
        ao.raw = false;
        ao.reveal = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Raw AO", ao.raw) && !ao.raw){
        ao.raw = true;
        ao.reveal = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    textfit::text("White is fully open. Black is fully occluded.");
    if (frozen) return;

    Project* project = app->getProject();
    const SceneProject* host = project ? project->getScene(ao.sceneId) : nullptr;
    if (!host || (ao.sceneId != project->getSelectedSceneId() && !(ao.game && ao.sceneId == project->getPlaySessionSceneId()))){
        selectPass(-1);
        return;
    }
    const SSAOViews views = SSAOViews::forScene(*app, *host);
    if (!(ao.game ? views.gameVisible : views.sceneVisible)){
        selectPass(-1);
        return;
    }

    // A pass index can move when the camera or effects change. Follow the actual pass the
    // renderer published for this view, including the temporal output or a Classic fallback.
    viewTag = views.tag(ao.game);
    const auto& rendered = SSAOViews::source(*project, *host);
    const SSAOFrameStats stats = views.snapshot(*project, rendered, ao.game);
    const char* label = ao.raw ? stats.rawPass : stats.finalPass;
    const int width = (int)(ao.raw ? stats.width : stats.outputWidth);
    const int height = (int)(ao.raw ? stats.height : stats.outputHeight);
    const int previous = selectedPass;
    selectedPass = -1;
    if (stats.valid && stats.draws && label[0] && passes.viewTag == viewTag){
        for (size_t i = 0; i < passes.passes.size(); ++i){
            const auto& pass = passes.passes[i];
            if (pass.executed && pass.draws && pass.width == width && pass.height == height && std::strcmp(pass.label, label) == 0){
                selectedPass = (int)i;
                break;
            }
        }
    }
    if (selectedPass >= 0 && (ao.reveal || previous < 0 || ao.camera != stats.camera || ao.sourceId != rendered.id)){
        ao.reveal = true;
        ao.camera = stats.camera;
        ao.sourceId = rendered.id;
        ao.previousSerial = SystemRender::getPassPreview().serial;
        lastPreview = {};
    }
}

void FrameDebuggerWindow::show(){
    windowFocused = false;
    if (!windowOpen){
        if (enabled)
            setEnabled(false);
        return;
    }
    if (focusRequested){
        ImGui::SetNextWindowFocus();
        if (ao.active) ImGui::SetNextWindowCollapsed(false);
        focusRequested = false;
    }
    ImGui::SetNextWindowSize(Theme::dpi(ImVec2(900.0f, 560.0f)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(WINDOW_NAME, &windowOpen)){
        ImGui::End();
        return;
    }
    windowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!ao.active) mode = std::clamp(AppSettings::getProfilerSettings().debuggerMode, 0, 5);

    // the toolbar
    bool live = enabled;
    if (ImGui::Checkbox("Enable", &live))
        setEnabled(live);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Show the frame's passes live (the view redraws every frame)");
    ImGui::SameLine();
    ImGui::BeginDisabled(!enabled);
    ImGui::Checkbox("Freeze", &frozen);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Hold the last captured frame");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Theme::dpi(150.0f));
    if (ImGui::BeginCombo("##View", viewName(viewTag).c_str())){
        std::vector<uint32_t> tags = SystemRender::getRecordedViewTags();
        if (std::find(tags.begin(), tags.end(), SystemRender::FRAME_STATS_FRAME) == tags.end())
            tags.insert(tags.begin(), SystemRender::FRAME_STATS_FRAME);
        for (uint32_t tag : tags){
            if (ImGui::Selectable(viewName(tag).c_str(), tag == viewTag)){
                setViewTag(tag);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Draw list", &drawList);

    if (enabled){
        // its draw records while shown (a lease each frame: another consumer's go on when it stops)
        if (drawList)
            SystemRender::leaseDrawList(3);
        if (app)
            app->requestContinuousFrames(0.5);
        // GPU times for the passes, a few frames late
        SystemRender::leaseGpuTiming(1.0);
        // Inspect AO needs the latest completed pass list even while its GPU times are pending.
        if (!frozen)
            passes = SystemRender::getPassList(viewTag, !ao.active && SystemRender::getGpuTimingState().available);
    }

    ImGui::Separator();
    if (ao.active) drawAOControls();
    if (!enabled && passes.passes.empty()){
        ImGui::TextDisabled("Enable to list the passes of the %s view's frame.", viewName(viewTag).c_str());
        ImGui::End();
        return;
    }
    if (passes.passes.empty()){
        ImGui::TextDisabled("The %s view drew nothing in the last frames (is it shown?).", viewName(viewTag).c_str());
        ImGui::End();
        return;
    }
    ImGui::Text("Frame %llu: %zu passes in %zu commit(s)%s", (unsigned long long)passes.frame, passes.passes.size(), passes.commits.size(),
                passes.gpuFrameValid ? ("  GPU " + std::to_string(passes.gpuFrameMs).substr(0, 6) + " ms").c_str() : "");

    if (ImGui::BeginTable("##FrameDebugger", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)){
        ImGui::TableSetupColumn("Passes", ImGuiTableColumnFlags_WidthFixed, Theme::dpi(320.0f));
        ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::BeginChild("##PassTree", ImVec2(0.0f, 0.0f));
        drawPassTree();
        ImGui::EndChild();
        ImGui::TableNextColumn();
        ImGui::BeginChild("##PassDetail", ImVec2(0.0f, 0.0f));
        if (selectedPass >= 0 && selectedPass < (int)passes.passes.size())
            drawPassDetail(passes.passes[(size_t)selectedPass]);
        else if (ao.active)
            textfit::wrappedDisabled("No matching AO pass in this frame. Check In Use in the Scene Inspector.");
        else
            ImGui::TextDisabled("Select a pass.");
        ImGui::EndChild();
        ImGui::EndTable();
    }
    ImGui::End();
}

void FrameDebuggerWindow::drawPassTree(){
    const std::vector<PassRecord>& list = passes.passes;
    // the GameObject of each draw (docs/specs/profiler-attribution.md R20), looked up once a frame
    Project* project = app ? app->getProject() : nullptr;
    std::map<std::pair<const void*, Entity>, DrawSourceInfo> sources;
    auto sourceOf = [&](const DrawRecord& draw) -> const DrawSourceInfo* {
        if (draw.entity == NULL_ENTITY)
            return nullptr;
        const auto key = std::make_pair(draw.scene, (Entity)draw.entity);
        auto found = sources.find(key);
        if (found == sources.end()){
            DrawSourceInfo info;
            if (!resolveDrawSource(project, draw.scene, draw.entity, info))
                info.scene = nullptr;
            found = sources.emplace(key, info).first;
        }
        return found->second.scene ? &found->second : nullptr;
    };
    for (size_t i = 0; i < list.size();){
        size_t count = 1;
        while (i + count < list.size() && sameGroup(list[i], list[i + count]))
            count++;
        auto passRow = [&](size_t index, const char* text){
            const PassRecord& pass = list[index];
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow;
            const bool hasDraws = pass.numDraws > 0;
            if (!hasDraws)
                flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            // the cameras' passes show their draws (and the GameObjects that made them) at once
            else if (renderPassKind(pass.label) == RenderPassKind::Main)
                flags |= ImGuiTreeNodeFlags_DefaultOpen;
            if ((int)index == selectedPass)
                flags |= ImGuiTreeNodeFlags_Selected;
            const bool open = ImGui::TreeNodeEx((void*)(intptr_t)(index + 1), flags, "%s", text);
            if (ao.reveal && (int)index == selectedPass){
                ImGui::SetScrollHereY(0.5f);
                ao.reveal = false;
            }
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                selectPass((int)index);
            if (!pass.executed){
                ImGui::SameLine();
                ImGui::TextDisabled("(skipped)");
            }else if (pass.gpuValid){
                ImGui::SameLine();
                ImGui::TextDisabled("%.3f ms", pass.gpuMs);
            }
            if (hasDraws && open){
                for (uint32_t d = 0; d < pass.numDraws && pass.firstDraw + d < passes.draws.size(); d++){
                    const DrawRecord& draw = passes.draws[pass.firstDraw + d];
                    const DrawSourceInfo* source = sourceOf(draw);
                    const char* shader = draw.shader[0] ? draw.shader : draw.pipeline;
                    char line[256];
                    if (draw.instanceItems > 1){
                        // automatic GPU instancing: the objects one draw drew
                        std::snprintf(line, sizeof(line), "GPU Instancing (%u objects)  %s  %s  %u elements", (unsigned int)draw.instanceItems,
                                      source ? source->name.c_str() : "", shader, draw.elements);
                    }else if (draw.batchItems > 0){
                        std::snprintf(line, sizeof(line), "Dynamic Batch (%u objects)  %s  %s  %u elements", (unsigned int)draw.batchItems,
                                      source ? source->name.c_str() : "", shader, draw.elements);
                    }else{
                        std::snprintf(line, sizeof(line), "%s  %s  %u elements x%u", source ? source->name.c_str() : "-", shader,
                                      draw.elements, draw.instances);
                    }
                    // clicking a draw selects its GameObject; its ## id names it for find_ui_item
                    ImGui::PushID((int)(pass.firstDraw + d));
                    ImGui::Bullet();
                    ImGui::SameLine();
                    const std::string label = std::string(line) + "##fd-object-" + (source ? source->name : std::string());
                    if (ImGui::Selectable(label.c_str(), false, source ? 0 : ImGuiSelectableFlags_Disabled) && source)
                        selectDrawSource(project, draw.scene, draw.entity);
                    if (ImGui::IsItemHovered()){
                        if (draw.batchItems > 0 && draw.batchBreak != 0){
                            // (Unity's Frame Debugger) why its first object was not batched with the draw before it
                            ImGui::SetTooltip("Why this draw call can't be batched with the previous one: %s",
                                              getBatchBreakName((BatchBreak)draw.batchBreak));
                        }else if (source){
                            ImGui::SetTooltip("Select %s (%s)", source->name.c_str(), source->sceneName.c_str());
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
        };
        char text[160];
        if (count == 1){
            std::snprintf(text, sizeof(text), "%u  %s %dx%d", list[i].index, list[i].label, list[i].width, list[i].height);
            passRow(i, text);
        }else{
            std::snprintf(text, sizeof(text), "%s %dx%d x%zu", list[i].label, list[i].width, list[i].height, count);
            if (ao.reveal && selectedPass >= (int)i && selectedPass < (int)(i + count))
                ImGui::SetNextItemOpen(true);
            if (ImGui::TreeNodeEx((void*)(intptr_t)(100000 + i), ImGuiTreeNodeFlags_SpanAvailWidth, "%s", text)){
                for (size_t k = 0; k < count; k++){
                    std::snprintf(text, sizeof(text), "%u  %s #%zu", list[i + k].index, list[i + k].label, k + 1);
                    passRow(i + k, text);
                }
                ImGui::TreePop();
            }
        }
        i += count;
    }
}

void FrameDebuggerWindow::drawPassDetail(const PassRecord& pass){
    ImGui::Text("%s", pass.label);
    ImGui::TextDisabled("Pass %u of the %s view, commit %llu%s", pass.index, viewName(passes.viewTag).c_str(),
                        (unsigned long long)pass.commit, pass.executed ? "" : " (skipped by sokol)");
    if (ImGui::BeginTable("##Targets", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)){
        ImGui::TableSetupColumn("Attachment", ImGuiTableColumnFlags_WidthFixed, Theme::dpi(80.0f));
        ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Load / Store", ImGuiTableColumnFlags_WidthFixed, Theme::dpi(150.0f));
        ImGui::TableHeadersRow();
        auto row = [&](const char* slot, const std::string& target, const std::string& actions){
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(slot);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(target.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(actions.c_str());
        };
        if (pass.swapchain)
            row("Swapchain", std::to_string(pass.width) + "x" + std::to_string(pass.height),
                std::string(loadName(pass.colorLoad[0])) + " / " + storeName(pass.colorStore[0]));
        for (int i = 0; i < pass.numColors; i++){
            if (!pass.colors[i].used)
                continue;
            row(("Color " + std::to_string(i)).c_str(), attachmentText(pass.colors[i]),
                std::string(loadName(pass.colorLoad[i])) + " / " + storeName(pass.colorStore[i]));
            if (pass.resolves[i].used)
                row(("Resolve " + std::to_string(i)).c_str(), attachmentText(pass.resolves[i]), "");
        }
        if (pass.depth.used)
            row("Depth", attachmentText(pass.depth), std::string(loadName(pass.depthLoad)) + " / " + storeName(pass.depthStore));
        ImGui::EndTable();
    }
    ImGui::Text("Draws %u   Instances %u   Triangles %llu   Elements %llu", pass.draws, pass.instances,
                (unsigned long long)pass.triangles, (unsigned long long)pass.elements);
    ImGui::Text("Pipelines %u   Bindings %u   Uniforms %u bytes", pass.pipelines, pass.bindings, pass.uniformBytes);
    if (pass.gpuValid)
        ImGui::Text("CPU %.3f ms   GPU %.4f ms", pass.cpuMs, pass.gpuMs);
    else
        ImGui::Text("CPU %.3f ms   GPU %s", pass.cpuMs, pass.gpuPending ? "pending" : "n/a");
    ImGui::Separator();
    drawPreview(pass);
}

void FrameDebuggerWindow::drawPreview(const PassRecord& pass){
    if (pass.swapchain){
        textfit::wrappedDisabled("Swapchain pass: it draws into the window, which has no image to preview.");
        return;
    }
    // the attachments there are
    std::vector<std::pair<int, std::string>> choices;
    for (int i = 0; i < pass.numColors; i++){
        if (pass.colors[i].used)
            choices.emplace_back(i, "Color " + std::to_string(i));
    }
    if (pass.depth.used)
        choices.emplace_back(4, "Depth");
    if (choices.empty()){
        ImGui::TextDisabled("No attachment.");
        return;
    }
    if (std::none_of(choices.begin(), choices.end(), [&](const auto& c){ return c.first == attachment; })){
        attachment = choices.front().first;
        if (attachment == 4 && mode < 2)
            mode = 2;
    }
    ImGui::SetNextItemWidth(Theme::dpi(110.0f));
    std::string current;
    for (const auto& choice : choices){
        if (choice.first == attachment)
            current = choice.second;
    }
    if (ImGui::BeginCombo("##Attachment", current.c_str())){
        for (const auto& choice : choices){
            if (ImGui::Selectable(choice.second.c_str(), choice.first == attachment)){
                ao = {};
                attachment = choice.first;
                mode = attachment == 4 ? 2 : (mode == 2 ? 0 : mode);
            }
        }
        ImGui::EndCombo();
    }
    if (ao.active){
        ImGui::SameLine();
        ImGui::RadioButton("Visibility", true);
    }
    for (int m = 0; m < 6; m++){
        ImGui::SameLine();
        if (ImGui::RadioButton(MODES[m], !ao.active && mode == m)){
            ao = {};
            mode = m;
            ProfilerSettings settings = AppSettings::getProfilerSettings();
            settings.debuggerMode = m;
            AppSettings::setProfilerSettings(settings);
        }
    }
    if (mode == 2){
        ImGui::Checkbox("Linear (near/far)", &linearDepth);
        if (linearDepth){
            ImGui::SameLine();
            ImGui::SetNextItemWidth(Theme::dpi(160.0f));
            ImGui::DragFloatRange2("##NearFar", &nearPlane, &farPlane, 0.1f, 0.0001f, 100000.0f, "near %.3f", "far %.1f");
        }else{
            ImGui::SameLine();
            ImGui::SetNextItemWidth(Theme::dpi(220.0f));
            ImGui::DragFloatRange2("Levels", &depthMin, &depthMax, 0.001f, 0.0f, 1.0f, "%.3f", "%.3f");
        }
    }

    // which pass of that label it is, for the request
    uint32_t occurrence = 0;
    for (size_t i = 0; i < passes.passes.size() && passes.passes[i].index < pass.index; i++){
        if (std::strcmp(passes.passes[i].label, pass.label) == 0)
            occurrence++;
    }
    PassPreviewRequest request;
    request.viewTag = passes.viewTag;
    request.label = pass.label;
    request.occurrence = occurrence;
    request.attachment = attachment;
    request.mode = ao.active ? PassPreviewRequest::VISIBILITY : mode;
    if (mode == 2){
        request.nearPlane = linearDepth ? nearPlane : 0.0f;
        request.farPlane = linearDepth ? farPlane : 0.0f;
        request.depthMin = depthMin;
        request.depthMax = depthMax;
    }
    const auto now = std::chrono::steady_clock::now();
    if (enabled && !frozen && now - lastPreview > std::chrono::milliseconds(100)){
        SystemRender::requestPassPreview(request);
        requestedPreview = request;
        lastPreview = now;
    }
    const PassPreviewResult result = SystemRender::getPassPreview();
    if (!result.matches(request, ao.active ? ao.previousSerial : 0)){
        ImGui::TextDisabled(enabled ? "Preparing the preview..." : "Enable to preview the pass's output.");
        return;
    }
    if (result.unavailable){
        ImGui::TextColored(Theme::Colors::WarningText, "Preview unavailable: %s", result.reason.c_str());
        return;
    }
    TextureRender* texture = SystemRender::getPassPreviewTexture();
    if (!result.ready || !texture){
        ImGui::TextDisabled("Preparing the preview...");
        return;
    }
    ImGui::TextDisabled("%dx%d %s%s, shown at %dx%d (frame %llu)", result.sourceWidth, result.sourceHeight, result.format.c_str(),
                        result.resolved ? " (resolve image)" : "", result.width, result.height, (unsigned long long)result.frame);
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float scale = std::min(available.x / (float)result.width, std::max(available.y, Theme::dpi(64.0f)) / (float)result.height);
    const ImVec2 size((float)result.width * std::min(scale, 1.0f), (float)result.height * std::min(scale, 1.0f));
    ImGui::Image(Backend::getImGuiTexture(texture), size);
    if (UIProbe::enabled()) UIProbe::item(std::string("frame_debugger.preview.") + pass.label);
}
