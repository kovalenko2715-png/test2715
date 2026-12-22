// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R60)
// - Purpose: the Inspector's asset page of a `.vfx` picked in the Project window. The Inspector
//   draws its header (InspectorWindow::drawInspectedAsset), then drawVfxAssetPage: the preview
//   and Checks sections (drawVfxAssetPreview, drawVfxAssetChecks: the parts other milestones
//   own), Open in Visual Effect Designer (EditorHost::openVisualEffect), Duration, Loop and Seed as
//   fields (each edit one project undo step through the shared VisualEffectDocument, a drag
//   merged into one), the layers in draw order with their timing, read-only, and what the read
//   and the validation found.
// - Thread-safety: main thread, inside the Inspector's window.

#pragma once

#include <filesystem>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    class VisualEffectDocument;

    // the page below the Inspector's asset header
    void drawVfxAssetPage(Project* project, const std::filesystem::path& asset);

    // the preview with play, pause, a scrub slider and Reroll (R60; the preview render, D11)
    void drawVfxAssetPreview(Project* project, VisualEffectDocument& document);
    // the Checks rows, from the request builder the Designer, the CLI and preview_vfx share (R60, R101)
    void drawVfxAssetChecks(Project* project, VisualEffectDocument& document);

}
