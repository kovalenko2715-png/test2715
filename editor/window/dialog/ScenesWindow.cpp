// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScenesWindow.h"
#include "window/EditorModal.h"
#include "Theme.h"
#include "Out.h"

#include <algorithm>

namespace jasperengine::editor {

static constexpr float scenesDialogWidth = 600.0f;
static constexpr float scenesDialogHeight = 420.0f;
static constexpr float scenesDialogButtonWidth = 120.0f;
static constexpr ImGuiWindowFlags scenesNoScrollFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

void ScenesWindow::open(Project* project) {
    m_isOpen = true;
    m_project = project;
    m_entries.clear();

    for (const fs::path& scenePath : project->findSceneFiles()) {
        SceneEntry entry;
        entry.path = scenePath;
        entry.sceneId = project->findSceneByPath(scenePath);
        const SceneProject* sceneProject = project->getScene(entry.sceneId);
        // open in a tab without being listed (S98 REQ-28): not included until checked
        entry.included = sceneProject && sceneProject->inBuild;
        entry.wasIncluded = entry.included;

        if (entry.included) {
            entry.opened = sceneProject->opened;

            for (const SceneProject& parent : project->getScenes()) {
                if (project->hasChildScene(parent.id, entry.sceneId)) {
                    entry.parents.push_back({parent.id, parent.name});
                }
            }
        }

        m_entries.push_back(std::move(entry));
    }
}

bool ScenesWindow::isParentKept(uint32_t parentSceneId) const {
    for (const SceneEntry& entry : m_entries) {
        if (entry.sceneId == parentSceneId) {
            return entry.included;
        }
    }

    // A scene with no file of its own is not listed here
    return true;
}

std::string ScenesWindow::keptParentNames(const SceneEntry& entry) const {
    std::string names;
    for (const ParentRef& parent : entry.parents) {
        if (isParentKept(parent.sceneId)) {
            names += names.empty() ? parent.name : ", " + parent.name;
        }
    }

    return names;
}

void ScenesWindow::show() {
    if (!m_isOpen) return;

    ImGui::OpenPopup("Scenes in Build##ScenesModal");

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImVec2 size(
        std::min(Theme::dpi(scenesDialogWidth), viewport->WorkSize.x * 0.9f),
        std::min(Theme::dpi(scenesDialogHeight), viewport->WorkSize.y * 0.9f)
    );
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_Modal |
                             ImGuiWindowFlags_NoResize |
                             scenesNoScrollFlags;

    if (EditorModal::begin("Scenes in Build##ScenesModal", &m_isOpen, flags)) {
        if (!m_isOpen) {
            ImGui::CloseCurrentPopup();
        } else {
            drawScenes();
        }
        ImGui::EndPopup();
    }
}

void ScenesWindow::drawScenes() {
    const ImGuiStyle& style = ImGui::GetStyle();

    EditorModal::message("Only the checked scenes are in the builds; unchecking one keeps its file on disk, and an open one "
                         "stays open. edit_build_scenes does the same without this window.");
    ImGui::TextWrapped("Only the checked scenes are in the builds. "
                       "Unchecking one keeps its file on disk, and an open one stays open.");
    ImGui::Spacing();

    // A kept parent brings its child back, and that child can be a parent too
    bool restored = true;
    while (restored) {
        restored = false;
        for (SceneEntry& entry : m_entries) {
            if (!entry.included && !keptParentNames(entry).empty()) {
                entry.included = true;
                restored = true;
            }
        }
    }

    // Scenes never saved to a file (and open ones out of the build) are not counted here
    int plannedCount = 0;
    for (const SceneProject& scene : m_project->getScenes()) {
        if (scene.inBuild) plannedCount++;
    }
    for (const SceneEntry& entry : m_entries) {
        if (entry.included && !entry.wasIncluded) plannedCount++;
        else if (!entry.included && entry.wasIncluded) plannedCount--;
    }

    const float footerY = ImGui::GetWindowHeight() - style.WindowPadding.y - ImGui::GetFrameHeight();
    const float listHeight = std::max(1.0f, footerY - style.ItemSpacing.y * 2.0f - ImGui::GetCursorPosY());

    if (ImGui::BeginChild("##ScenesList", ImVec2(0, listHeight), ImGuiChildFlags_Borders)) {
        if (m_entries.empty()) {
            ImGui::TextDisabled("No scene file found in this project.");
        } else if (ImGui::BeginTable("##ScenesTable", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Scene", ImGuiTableColumnFlags_WidthStretch, 0.6f);
            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 0.4f);
            ImGui::TableHeadersRow();

            for (SceneEntry& entry : m_entries) {
                const std::string usedBy = keptParentNames(entry);

                const char* keptReason = nullptr;
                if (!usedBy.empty()) {
                    keptReason = "Used as a child scene";
                } else if (entry.included && plannedCount <= 1) {
                    keptReason = "The project needs at least one scene";
                }
                const bool locked = keptReason != nullptr;

                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                ImGui::BeginDisabled(locked);
                ImGui::Checkbox(entry.path.generic_string().c_str(), &entry.included);
                ImGui::EndDisabled();

                ImGui::TableNextColumn();
                if (!usedBy.empty()) {
                    ImGui::Text("Child of %s", usedBy.c_str());
                } else if (locked) {
                    ImGui::TextDisabled("%s", keptReason);
                } else if (!entry.included && (entry.opened || (!entry.wasIncluded && entry.sceneId != NULL_PROJECT_SCENE))) {
                    ImGui::TextDisabled("Open, not in the build");
                } else {
                    ImGui::TextDisabled("-");
                }
            }

            ImGui::EndTable();
        }
    }
    ImGui::EndChild();

    ImGui::SetCursorPos(ImVec2(style.WindowPadding.x, footerY - style.ItemSpacing.y));
    ImGui::Separator();

    // Unity-style footer: buttons on the right, primary first.
    const float footerWidth = std::max(1.0f, ImGui::GetWindowWidth() - style.WindowPadding.x * 2.0f);
    const float buttonWidth = std::clamp((footerWidth - style.ItemSpacing.x) * 0.5f, 1.0f, Theme::dpi(scenesDialogButtonWidth));
    const float buttonsWidth = buttonWidth * 2.0f + style.ItemSpacing.x;
    ImGui::SetCursorPos(ImVec2(style.WindowPadding.x + std::max(0.0f, footerWidth - buttonsWidth), footerY));

    if (EditorModal::button("OK", "ok", ImVec2(buttonWidth, 0))) {
        applyScenes();
        m_isOpen = false;
        ImGui::CloseCurrentPopup();
    }

    ImGui::SameLine();

    if (EditorModal::button("Cancel", "cancel", ImVec2(buttonWidth, 0)) ||
        (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
        m_isOpen = false;
        ImGui::CloseCurrentPopup();
    }
}

void ScenesWindow::applyScenes() {
    // Play can be started with F5 while this dialog is open
    if (m_project->isAnyScenePlaying()) {
        Out::warning("Cannot change the project scenes while a scene is playing");
        return;
    }

    bool changed = false;
    bool addFailed = false;

    // Added first so a swap is not refused for leaving no scene
    for (const SceneEntry& entry : m_entries) {
        if (!entry.included || entry.wasIncluded) {
            continue;
        }

        if (entry.sceneId != NULL_PROJECT_SCENE) {
            // open without being listed: it joins the build as it is
            m_project->addSceneToBuild(entry.sceneId);
            changed = true;
            continue;
        }
        m_project->loadScene(entry.path, false, true, false);

        // loadScene only reports a broken file through the output
        if (m_project->findSceneByPath(entry.path) == NULL_PROJECT_SCENE) {
            addFailed = true;
            continue;
        }

        changed = true;
    }

    // A failed add plus a removal would drop the scene it was meant to replace
    if (addFailed) {
        Out::warning("A scene could not be added, keeping the listed scenes");
    } else {
        for (const SceneEntry& entry : m_entries) {
            if (!entry.included && entry.wasIncluded) {
                // an open scene stays open out of the build; the reason of a refusal is logged
                changed = m_project->removeSceneFromBuild(entry.sceneId) || changed;
            }
        }
    }

    if (changed) {
        m_project->saveProjectFile();
    }
}

}
