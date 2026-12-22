// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R43, D20)
// - Purpose: a Visual Effect bake's alpha. A frame is drawn twice, on opaque black and on opaque
//   white; coverage follows from their difference and the colour from the draw on black, so light
//   an additive layer adds with no coverage keeps its brightest channel as alpha (additive glow
//   survives on a transparent sheet). The maths is the Particle Effect preview's sheet cells'
//   (editor/particles/ParticleEffectPreview.cpp, the transparentCells branch of its cell loop),
//   restated here since that code is inline in the preview's frame loop.
// - Thread-safety: pure functions.

#pragma once

#include "pose/PoseImage.h"

#include <string>

namespace jasperengine::editor::vfxedit {

    enum class VfxAlphaMode {
        Straight,       // colour divided by alpha (PNG, the Sprite Sheet and the Baked data)
        Premultiplied   // colour times alpha: the draw on black, with the derived alpha
    };

    // one pixel of the frame from its draw on black and on white (their own alpha is ignored)
    PoseColor vfxDeriveAlphaPixel(PoseColor onBlack, PoseColor onWhite, VfxAlphaMode mode = VfxAlphaMode::Straight);

    // the frame from its two draws (same size, not empty); false with `error` otherwise
    bool vfxDeriveAlpha(const PoseImage& onBlack, const PoseImage& onWhite, PoseImage& out, std::string& error,
                        VfxAlphaMode mode = VfxAlphaMode::Straight);

}
