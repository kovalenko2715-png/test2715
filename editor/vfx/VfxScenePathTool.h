// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R29, R74)
// - Purpose: a Visual Effect's paths in the Scene view. Edit Path binds one path id of the effect on
//   a GameObject to a scene Spline and hands that Spline to the editor's Spline tools: it reuses the
//   Spline the id is bound to, else makes a child GameObject with an empty Spline and binds the id
//   to it (Spline mode) as one undo step. An empty Spline is drawn with VfxScenePathTool (a stroke
//   in the Scene view snapped to the surfaces under it, through the Draw Spline tool's stroke); one
//   with knots, and the drawn one, go to the Edit Spline context (knot drags, Ctrl+click insert,
//   Delete). Import From Spline copies a scene Spline's knots, in the effect's local space, into the
//   document path (edit_vfx's set_path; one undo step of the .vfx); Bake To Spline makes a child
//   GameObject with a Spline of the document path and binds the id to it (one undo step).
// - Edit mode only: in Play the edits would not be kept, and every call refuses.
// - Thread-safety: main thread.

#pragma once

#include "ecs/Entity.h"
#include "math/Matrix4.h"
#include "scenetool/SceneTool.h"
#include "spline/SplineData.h"
#include "vfx/VfxDocument.h"

#include <cstdint>
#include <memory>
#include <string>

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::vfxedit {

    class VisualEffectDocument;

    // the GameObject with a Spline that `pathId` of the Visual Effect on `effect` is bound to;
    // NULL_ENTITY when it is not bound to a live one
    Entity vfxBoundSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId);

    // a scene Spline (its local knots and its GameObject's world matrix) as a document path in the
    // effect's local space: positions as points, Bezier handles as directions; radius and roll
    // left at their defaults (a path has no width)
    vfx::Path vfxPathFromSceneSpline(const spline::SplineData& spline, const Matrix4& splineWorld, const Matrix4& effectWorld);

    // R74 Edit Path for `pathId` (see the contract); false + `error` when it cannot start
    bool beginVfxEditPath(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, std::string* error = nullptr);
    // Import From Spline: the Spline bound to `pathId` into the document path
    bool importVfxPathFromSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, std::string* error = nullptr);
    // Bake To Spline: the document path as a child Spline, bound to `pathId`
    bool bakeVfxPathToSpline(Project* project, uint32_t sceneId, Entity effect, const std::string& pathId, std::string* error = nullptr);

    // the component Inspector's rows: per path of the effect, Edit Path, Import From Spline and Bake To Spline
    void drawVfxPathTools(Project* project, SceneProject* sceneProject, Entity effect, const vfx::VfxDocument& doc);

    // The Scene view tool that draws an empty bound Spline: a press-drag-release stroke snapped to
    // surfaces (the Draw Spline tool's Freehand stroke), then the Edit Spline context takes the
    // Spline and the tool ends. Over the view it draws the path as the effect authored it. Esc
    // cancels a stroke, and with none leaves the tool.
    class VfxScenePathTool final : public SceneTool {
    public:
        VfxScenePathTool(Project* project, uint32_t sceneId, Entity effect, Entity spline, std::string pathId,
                         std::shared_ptr<VisualEffectDocument> document);
        ~VfxScenePathTool() override;

        const char* id() const override { return "vfx.editPath"; }
        const char* label() const override { return labelText.c_str(); }
        const char* exitTooltip() const override { return "Leave Edit Path"; }
        bool available(const SceneProject& sceneProject) const override;
        SceneToolPress press(const SceneToolEvent& event) override;
        void drag(const SceneToolEvent& event) override;
        void release(const SceneToolEvent& event) override;
        bool key(ImGuiKey key, const SceneToolEvent& event) override;
        void cancel() override;
        void drawOverlay(SceneRender& render, ImDrawList& list) override;
        std::string status() const override;

    private:
        Project* project = nullptr;
        uint32_t sceneId = 0;
        Entity effect = NULL_ENTITY;
        Entity spline = NULL_ENTITY;
        std::string pathId;
        std::shared_ptr<VisualEffectDocument> document;
        std::string labelText;
        std::string note;
        bool stroking = false;
        bool done = false;
        // the Draw Spline tool's settings while this tool borrows it (restored after)
        int savedMode = 0;
        int savedSnap = 0;
        float savedTolerance = 0.0f;

        bool pointAt(const SceneToolEvent& event, Vector3& point) const;
    };

}
