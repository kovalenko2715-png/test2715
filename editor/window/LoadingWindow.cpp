// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LoadingWindow.h"
#include "Backend.h"
#include "Theme.h"
#include "resources/icons/jasperengine-logo_png.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <vector>

using namespace jasperengine::editor;

void LoadingWindow::show() {
    App& app = Backend::getApp();
    if (app.isProjectLoading()) {
        drawProjectOverlay(app.getLoadingStatus());
        return;
    }

    // Build progress comes from worker threads, so nothing else keeps the loop awake (the status
    // bar draws it: showBuilds)
    if (ResourceProgress::hasActiveBuilds()) {
        app.requestRedraw();
    }
}

void LoadingWindow::showBuilds(bool hasBuilds) {
    // the shaders, textures, models and sounds that build while the editor stays usable: a status
    // bar segment, as Unity's progress bar, never a modal (owner decision 2026-12-05: a modal took the
    // keys from the window the user or a tool focused, and dimmed the editor)
    if (!hasBuilds) return;
    const OverallBuildProgress progress = ResourceProgress::getOverallProgress();
    if (!progress.hasActiveBuilds) return;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Preparing %d asset%s", progress.totalBuilds, progress.totalBuilds == 1 ? "" : "s");
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    ImGui::SameLine();
    const float height = ImGui::GetTextLineHeight() * 0.5f;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - height) * 0.5f);
    ImGui::ProgressBar(progress.totalProgress, ImVec2(Theme::dpi(80.0f), height), "");
    if ((hovered || ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) && ImGui::BeginTooltip()) {
        for (const ResourceBuildInfo& build : ResourceProgress::getAllActiveBuilds()) {
            ImGui::Text("%s %s %.0f%%", ResourceProgress::getResourceTypeName(build.type).c_str(), build.name.c_str(), build.progress * 100.0f);
        }
        ImGui::TextDisabled("The editor stays usable: what is not ready yet shows once it is.");
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
}

void LoadingWindow::drawProjectOverlay(const std::string& status) {
    if (!logoLoaded) {
        TextureData data;
        data.loadTextureFromMemory(jasperengine_logo_png, jasperengine_logo_png_len);
        logo.setData("editor:loading:logo", data);
        logo.load();
        logoLoaded = true;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoInputs;

    if (ImGui::Begin("##ProjectLoading", nullptr, flags)) {
        const ImVec2 windowSize = ImGui::GetWindowSize();
        const float barWidth = std::min(Theme::dpi(360.0f), windowSize.x);
        const float barHeight = Theme::dpi(6.0f);

        TextureRender* logoRender = logo.getRender();
        const float logoWidth = std::min(Theme::dpi(150.0f), windowSize.x);
        const float logoHeight = logo.getWidth() > 0
            ? logoWidth * logo.getHeight() / logo.getWidth() : 0.0f;
        const char* statusText = status.empty() ? "Loading..." : status.c_str();
        const ImVec2 statusSize = ImGui::CalcTextSize(statusText);

        const float contentHeight = logoHeight + Theme::dpi(12.0f) + statusSize.y + Theme::dpi(18.0f) + barHeight;
        ImGui::SetCursorPos(ImVec2(
            (windowSize.x - logoWidth) * 0.5f,
            (windowSize.y - contentHeight) * 0.45f));
        if (logoRender && logoRender->isCreated()) {
            ImGui::Image(Backend::getImGuiTexture(logoRender), ImVec2(logoWidth, logoHeight));
        } else {
            ImGui::Dummy(ImVec2(logoWidth, logoHeight));
        }

        ImGui::Dummy(ImVec2(0.0f, Theme::dpi(8.0f)));
        ImGui::SetCursorPosX((windowSize.x - statusSize.x) * 0.5f);
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::SubtleText);
        ImGui::TextUnformatted(statusText);
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Theme::dpi(16.0f)));
        ImGui::SetCursorPosX((windowSize.x - barWidth) * 0.5f);

        ImGui::ProgressBar(-static_cast<float>(ImGui::GetTime()),
                           ImVec2(barWidth, barHeight), "");
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
}
