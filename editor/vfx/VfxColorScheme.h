// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R85, D19, AC31)
// - Purpose: recolour a Visual Effect to a Color Scheme (a target hue and a target saturation),
//   shared by edit_vfx's apply_color_scheme and the Designer's Color Schemes tab.
// - Scope: every colour of the effect: the gradient roles, the inline gradients of layer fields
//   (a field at its default counts with its default ramp, which then becomes inline), the flash
//   colours, the colour defaults of exposed parameters that target them and the ramps of exposed
//   gradient parameters. Overlay and Lettering colours (the ink) only with includeInk. Never a
//   Media key colour (a technical value) or an emitter's own colours (its Color Role is a role).
// - Space: HSL over the sRGB-encoded values the document stores. HSL keeps every colour in gamut
//   under a hue rotation and a saturation scale, and leaves its L = (max + min) / 2 exactly where
//   it was, which is the "lightness never changes" of R85; a perceptual space (OKLCH) would need
//   gamut clipping, which moves lightness. The engine has no HSL helper (editor/widget/ColorMath.h
//   has HSV only), so the two conversions live here.
// - Maths (idempotent, unlike VFX.LAB's multiply):
//   1. saturation: the mean of S weighted by (1 - |2L - 1|) (how much colour a lightness can hold)
//      is brought to the target by one factor k, S' = min(1, k S), k solved so the clamped mean
//      lands on the target exactly;
//   2. hue: the dominant hue is the circular mean of H weighted by chroma S' (1 - |2L - 1|), and
//      every hue turns by target - dominant (a rigid rotation keeps the effect's hue relations);
//   3. nearly grey (weighted mean S below 0.2) and a vivid target (above 0.5): every colour takes
//      the target hue with S = 0.9 (1 - |2L - 1|^3) before step 1, as VFX.LAB does.
//   A second application finds the mean on target (k = 1) and the dominant hue on target (no
//   turn), and then writes nothing: applying a scheme twice is byte-identical to once.
// - Thread-safety: pure functions.

#pragma once

#include "math/Vector3.h"
#include "vfx/VfxDocument.h"

#include <cstddef>

namespace jasperengine::editor::vfxedit {

    struct VfxColorScheme {
        float hue = 0.0f;               // degrees, any value (wrapped to [0, 360))
        float saturation = 0.8f;        // the target weighted mean HSL saturation, 0 to 1
        // a custom hue alone: the effect keeps its mean saturation (only the hue turns)
        bool keepSaturation = false;
    };

    struct VfxRecolorReport {
        size_t colors = 0;              // colour keys and colours in scope
        bool grey = false;              // the nearly-grey case ran
        float dominantHue = 0.0f;       // before, degrees
        float meanSaturation = 0.0f;    // before
        bool changed = false;           // something was written
    };

    // sRGB-encoded rgb (0..1) <-> hue (degrees, [0, 360)), saturation, lightness (0..1)
    Vector3 vfxRgbToHsl(const Vector3& rgb);
    Vector3 vfxHslToRgb(const Vector3& hsl);

    // The effect's dominant hue and weighted mean saturation as applyColorScheme measures them
    // (before any change); false when it has no colour that holds any (all black, white or none).
    bool vfxMeasureColors(const vfx::VfxDocument& doc, bool includeInk, float& dominantHue, float& meanSaturation);

    // Recolours the document in place (see the contract). Unknown layer types are left alone.
    VfxRecolorReport applyColorScheme(vfx::VfxDocument& doc, const VfxColorScheme& scheme, bool includeInk = false);

}
