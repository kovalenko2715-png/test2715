// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "scenetool/SceneTool.h"

#include "ecs/Entity.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;

    // "Pick in Scene" of a GameObject reference in the Inspector (docs/specs/S106-level-design.md
    // R114): while it is up the Scene view rings every GameObject the reference may hold (by the
    // property's type, ScriptReferences::isValidTarget), a click on one assigns it to the property of
    // every referrer (one undo step) and ends the pick; Esc, the badge's exit or a click on the button
    // again cancel it.
    class ReferencePickTool final : public SceneTool {
    public:
        // element: one element of a list of references, -1 for the property itself
        ReferencePickTool(Project* project, uint32_t sceneId, std::vector<Entity> referrers, uint32_t scriptIndex,
                          std::string property, int element);

        const char* id() const override { return "scene.pickReference"; }
        const char* label() const override { return "Pick in Scene"; }
        bool available(const SceneProject& sceneProject) const override;
        SceneToolPress press(const SceneToolEvent& event) override;
        void release(const SceneToolEvent& event) override;
        void hover(const SceneToolEvent& event) override;
        bool key(ImGuiKey key, const SceneToolEvent& event) override;
        void drawOverlay(SceneRender& render, ImDrawList& list) override;
        const char* exitTooltip() const override { return "Cancel the pick (Esc)"; }
        ImGuiMouseCursor cursor() const override { return hovered != NULL_ENTITY ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_Arrow; }
        std::string status() const override;

        // the GameObjects of the view's scene the reference may hold, in the scene's order (the
        // referrers themselves left out)
        std::vector<Entity> targets() const;
        // a pick of this property is up in the view of `sceneId`
        static bool picking(uint32_t sceneId, Entity referrer, uint32_t scriptIndex, const std::string& property, int element);

    private:
        struct Ring {
            Entity entity = NULL_ENTITY;
            ImVec2 centre;
            float radius = 0.0f;
        };

        Entity ringAt(float x, float y) const;
        void assign(Entity target);

        Project* project;
        uint32_t sceneId;
        std::vector<Entity> referrers;
        uint32_t scriptIndex;
        std::string property;
        int element;
        std::vector<Ring> rings;    // where the overlay drew them last
        Entity pressed = NULL_ENTITY;
        Entity hovered = NULL_ENTITY;
        bool finished = false;      // assigned or cancelled: the view deactivates the tool next frame
    };

    // The Inspector's "Pick in Scene" button of a GameObject reference of `referrers` (element >= 0:
    // that element of a list of them), drawn on the current line; a click starts the pick in the
    // Scene view of `sceneProject`, a click while it is up cancels it
    void drawPickInSceneButton(Project* project, SceneProject* sceneProject, const std::vector<Entity>& referrers, uint32_t scriptIndex,
                               const std::string& property, int element);

}
