// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXPATTERNS_H
#define VFX_VFXPATTERNS_H

// Contract (docs/specs/VFX-visual-effects.md R14, R55, D7)
// - Purpose: where the built-in images of Visual Effects are: the seven pattern textures of the
//   Surface Pattern field and the particle sprites the built-in presets and starters draw.
// - Resource paths are assets-relative ("vfx/patterns/clouds.png", "vfx/sprites/star.png"), so a
//   game loads them as ordinary textures: the editor ships the images (editor/resources/vfx/
//   patterns/ and sprites/, made by tools/vfx/gen_patterns.py, embedded with the library) and
//   writes the ones an effect uses into the project's assets under the same path, as it does
//   the soft particle image; an export cooks them with the effect's other textures. A player
//   never generates one (R55).
// - Patterns: 256 x 256, 8-bit grey (red), tileable, one tile per unit of the pattern
//   coordinate, row 0 at v = 0. Sprites: RGBA, white with the shape in alpha, top row first.
// - Thread-safety: pure functions.

#include "Export.h"

#include <string_view>

namespace jasperengine { namespace vfx {

    // The resource path of a built-in pattern by its Pattern token (VfxLayerFields.cpp: clouds,
    // flames, cells, sigil, streaks, waves, dots); null for none, texture (the layer's own
    // Pattern Texture) and an unknown token
    JASPERENGINE_API const char* builtinPatternPath(std::string_view patternToken);

    // Whether a texture path names a built-in image (under vfx/patterns/ or vfx/sprites/), which
    // the editor provides rather than the project
    JASPERENGINE_API bool isBuiltinResourcePath(std::string_view path);

}}

#endif // VFX_VFXPATTERNS_H
