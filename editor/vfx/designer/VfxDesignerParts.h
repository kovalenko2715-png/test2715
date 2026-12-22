// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXDESIGNERPARTS_H
#define VFX_VFXDESIGNERPARTS_H

// Contract (docs/specs/VFX-visual-effects.md R62-R89): the parts of the Visual Effect Designer
// that are written apart from the window. The window (editor/window/VisualEffectDesigner*.cpp)
// owns the document, the stage, the selection and the layout; each part below draws inside the
// region the window gives it and commits its edits through the document
// (VisualEffectDocument::commit: one named undo step per gesture, a merge key for a drag, a no-op
// makes none; Esc during a drag restores). No part keeps document state between frames beyond an
// in-flight gesture and its own view state. Main thread, ImGui.

#include "imgui.h"
#include "math/Vector3.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    class VisualEffectDocument;
    class VfxPreviewStage;

    // What is selected in the Designer. View state: never part of undo; ids that no longer exist
    // after an undo are dropped by the window (prune()).
    struct VfxDesignerSelection {
        std::vector<std::string> layers;    // layer ids, the primary one last
        std::string path;                   // a selected path id (else the primary layer's path is the active one)
        int knot = -1;                      // a selected knot of the active path
        uint32_t serial = 0;                // bumped on every change, so parts can cache by it

        bool hasLayer(const std::string& id) const;
        const std::string& primaryLayer() const;        // "" when none
        void selectLayer(const std::string& id, bool additive = false);
        void selectPath(const std::string& id);
        void clear();
    };

    // what every part gets each frame
    struct VfxDesignerContext {
        Project* project = nullptr;
        std::shared_ptr<VisualEffectDocument> document;     // never null while the window draws parts
        VfxPreviewStage* stage = nullptr;
        VfxDesignerSelection* selection = nullptr;
        double playhead = 0.0;                              // seconds, the stage's time
        // the path the next path edit applies to: selection.path, else the primary layer's
        // placement or `path` field; "" when none
        std::string activePath;
    };

    // ---- the viewport's tools (R63, R72, R73): Draw Path, knot handles, the placement gizmo ----
    class VfxViewportTools {
    public:
        enum class Tool { Orbit, DrawPath };
        enum class Plane { Floor, Wall, View };

        VfxViewportTools();
        ~VfxViewportTools();

        void setTool(Tool tool);
        Tool tool() const;
        void setPlane(Plane plane);
        Plane plane() const;
        // the tool and plane buttons, drawn by the window in its toolbar row
        void drawToolbar(const VfxDesignerContext& context);
        // Called right after VfxPreviewStage::draw, over the stage image: draws handles and the
        // gizmo, runs the active gesture, commits on release. True while it owns the pointer (the
        // window then disables the stage's navigation).
        bool update(const VfxDesignerContext& context);
        // Esc: cancels a stroke or a drag and restores; false when nothing was in flight
        bool cancel();
        // commands the window binds in its shortcut context
        bool canDeleteKnot(const VfxDesignerContext& context) const;
        void deleteKnot(const VfxDesignerContext& context);
        void frameSelection(const VfxDesignerContext& context);     // F
        // a one-line message for the window's status line ("Blade now follows Stroke 2"); cleared when read
        std::string takeMessage();
        // the last Draw Path stroke that landed: the world points it gave add_path {stroke} (after
        // the sample filter, so bounded by its cap) and the path made; empty before one lands
        struct Stroke {
            std::string path;
            std::vector<Vector3> points;
        };
        const Stroke& lastStroke() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    // ---- the Library region (R79-R88): Starters, Kits, Layer Presets, Color Schemes, Looks, Paths ----
    class VfxLibraryPanel {
    public:
        VfxLibraryPanel();
        ~VfxLibraryPanel();

        void draw(const VfxDesignerContext& context, ImVec2 size);
        // True while a hover preview (R83) is showing a modified copy in the stage: the window must
        // not treat what the stage shows as the committed document, and the panel restores the
        // stage when the hover ends.
        bool previewing() const;
        // the Variations grid (R87), opened from the window's toolbar
        void openVariations();
        // Save To Library (R84) for the open effect or the selected layers
        void openSaveToLibrary();
        // releases thumbnails and GPU objects (the window closed)
        void release();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    // ---- Bake and Record (R89): panels inside the window, never a native save dialog ----
    class VfxBakePanel {
    public:
        enum class Kind { Bake, Record };

        VfxBakePanel();
        ~VfxBakePanel();

        void open(Kind kind);
        bool isOpen() const;
        void draw(const VfxDesignerContext& context);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

}

#endif
