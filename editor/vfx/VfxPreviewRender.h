// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXPREVIEWRENDER_H
#define VFX_VFXPREVIEWRENDER_H

// Contract (docs/specs/VFX-visual-effects.md D11, R43, R62, R93)
// - Purpose: the ONE renderer of Visual Effect previews. The Designer's stage, the Inspector's
//   preview, thumbnails, preview_vfx, bake_vfx and `check --vfx` all draw through these functions,
//   so they show the same pixels.
// - It draws a vfx::VfxInstance in a private offscreen scene (never the open scene, never the undo
//   stack), with its own clock and seed, as editor/render/preview/ParticlePreviewRender does for
//   particles. Flashes, overlays and shake are applied to the private frame and camera.
// - Deterministic: the same request gives the same bytes on one device.
// - Main thread, inside the editor frame that draws. They never draw stand-ins: while shaders,
//   pipelines or textures load they return false with an error starting `not_ready:`, and the
//   caller calls again on a later frame (the private scene keeps what it loaded).

#include "pose/PoseImage.h"
#include "ecs/Entity.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxReport.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    // one cell of a filmstrip image
    struct VfxFilmstripCell {
        double time = 0.0;          // seconds of the clip
        int row = 0;
        int col = 0;
        std::string layer;          // the layer id of a per-layer row; empty: the composite row
        std::string label;          // what is printed in the cell ("t=0.30s 3 layers 412 p"; a variant's name)
    };

    struct VfxFilmstrip {
        PoseImage image;            // opaque: cells on the requested background, with labels
        std::vector<VfxFilmstripCell> cells;
        int cellWidth = 0;
        int cellHeight = 0;
    };

    // Renders request.times (or request.frames spread over the run) of the request's effect as one
    // image: world layers framed once from the bounds of the whole run through request.view, screen
    // layers in a 16:9 band; request.layers adds one row per layer above the composite row.
    // Fills inputs.stats (one VfxFrameStats per time), the run hashes and emitter hashes, so the
    // caller can build the report with buildVfxReport(inputs). `inputs` comes from
    // buildVfxRunInputs(project, request, ...). With request.frames == 0 and no times it measures
    // nothing and returns an empty image.
    bool renderVfxFilmstrip(Project* project, const VfxPreviewRequest& request, VfxRunInputs& inputs,
                            VfxFilmstrip& out, std::string& error);

    // The same for several documents at once (preview_vfx `try`, the Variations grid, a library
    // sheet): one composite row per variant, labelled; at most 9 variants. No stats.
    struct VfxVariant {
        std::string label;
        vfx::VfxDocument document;
    };
    bool renderVfxVariants(Project* project, const VfxPreviewRequest& request, const std::vector<VfxVariant>& variants,
                           VfxFilmstrip& out, std::string& error);

    // The world box every render frames a run by: what the evaluator places over the run (the
    // emitter point of a Particles layer) and each Particles layer's analytic reach around it
    // (estimateVfx), so particles that fly from their emitter stay in view
    vfx::VfxBounds vfxRenderFraming(const VfxRunInputs& inputs);

    // One opaque still (thumbnails): `time` < 0 picks the effect's busiest time (most live layers,
    // then most particles).
    bool renderVfxStill(Project* project, const VfxPreviewRequest& request, double time, int width, int height,
                        PoseImage& out, std::string& error);

    // An instance in its scene (preview_vfx {entity, mode: scene}, R93): the Visual Effect component
    // of `entity` rendered through the scene's camera and post-processing at the request's times,
    // by stepping a copy of its state; the live scene and undo stack are left untouched (AC30).
    bool renderVfxSceneFilmstrip(Project* project, uint32_t sceneId, Entity entity, const VfxPreviewRequest& request,
                                 VfxRunInputs& inputs, VfxFilmstrip& out, std::string& error);

    // ---- capture for the bake (R43 to R45) ---------------------------------------------------
    struct VfxCaptureRequest {
        std::string path;               // a .vfx (project- or assets-relative)
        bool hasDocument = false;
        vfx::VfxDocument document;
        uint32_t seed = 0;              // 0: the document's
        double fps = 30.0;
        double start = 0.0;             // seconds
        double end = -1.0;              // < 0: the effect's duration (plus the particle tail for a one-shot)
        int cellWidth = 256;
        int cellHeight = 256;
        std::string view = "front";     // front, side, top, three_quarter
        bool includeLook = false;       // R44 Include Look: the request's look applied to each frame
        std::string look;               // "" the document's preview.look
        bool opaque = false;            // true: frames on `background` (Record Video); false: straight alpha
        std::string background = "dark";
    };

    struct VfxCapture {
        std::vector<PoseImage> frames;  // straight alpha (derived from a black and a white pass), or opaque
        // where the effect's origin falls in a frame, in pixels from its top-left, and the world
        // units one frame's width spans: what a Baked quad needs to sit where the live effect did
        float originX = 0.0f;
        float originY = 0.0f;
        float worldSize = 1.0f;
        bool additive = false;          // every baked layer was fully additive
        std::string recipe;             // vfx::bakeRecipeHash of the document
        std::string look;               // the Look applied to the frames ("" without Include Look)
        // layers left out (Screen, Overlay, Screen-space Lettering) and features dropped (Soft
        // Intersection), in words, for the result and the checks (R45)
        std::vector<std::string> warnings;
    };

    // Screen, Overlay and Screen-space Lettering layers are never captured when !opaque (R45).
    bool captureVfxFrames(Project* project, const VfxCaptureRequest& request, VfxCapture& out, std::string& error);

}

#endif
