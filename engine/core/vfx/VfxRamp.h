// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXRAMP_H
#define VFX_VFXRAMP_H

// Contract (docs/specs/VFX-visual-effects.md R8, R50, D9)
// - Purpose: the ramp atlas of a compiled Visual Effect: one RGBA8 texture kRampWidth texels wide,
//   one row per layer that has a gradient (every Ribbon and Mesh layer, CompiledSurface::rampRow).
//   Texel i of a row holds the layer's gradient at t = i / (kRampWidth - 1): rgb sRGB-encoded (as
//   Gradient keys store colours, blended as the gradient blends), alpha in A.
// - Sampling: the shader reads t at x = (t * (kRampWidth - 1) + 0.5) / kRampWidth (the texel
//   centres; VFX.LAB's half-texel shift is fixed), y = SurfaceUniforms::rampV, with a linear
//   filter and clamp.
// - R8: replacing a gradient role rewrites only the rows of the layers that use that role; the
//   texture is re-uploaded, nothing is rebuilt.
// - Thread-safety: plain values and pure functions.

#include "Export.h"
#include "math/Curve.h"
#include "vfx/VfxCompiled.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace jasperengine { namespace vfx {

    inline constexpr uint32_t kRampWidth = 64;

    struct JASPERENGINE_API RampAtlas {
        uint32_t width = kRampWidth;
        uint32_t rows = 0;
        // rows x width x 4 bytes, row 0 first
        std::vector<uint8_t> pixels;

        std::span<uint8_t> row(uint32_t index);
        std::span<const uint8_t> row(uint32_t index) const;
    };

    // the layer's row, -1 when it has none (a kind without a gradient, or an index out of range)
    JASPERENGINE_API int32_t rampRowOf(const CompiledEffect& compiled, size_t layerIndex);

    // writes one row (kRampWidth x 4 bytes) from a gradient
    JASPERENGINE_API void writeRampRow(const Gradient& gradient, std::span<uint8_t> row);

    // The whole atlas (replaced): compiled.rampRows rows, each its layer's resolved gradient.
    // At least one row (white) so a texture can always be made.
    JASPERENGINE_API void buildRampAtlas(const CompiledEffect& compiled, RampAtlas& out);

    // R8: rewrites the rows of the layers whose gradient is `role` from `gradient`, and returns how
    // many rows it wrote (0 for a role no layer uses). Allocates nothing.
    JASPERENGINE_API uint32_t rewriteRampRole(const CompiledEffect& compiled, std::string_view role, const Gradient& gradient,
                                              RampAtlas& atlas);

}}

#endif // VFX_VFXRAMP_H
