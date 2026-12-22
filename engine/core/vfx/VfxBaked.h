// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R37, R44, D20)
// - Purpose: the runtime reader of a Visual Effect's Baked data, `<name>.vfxbake.json` beside
//   `<name>.vfxbake.png` (written by editor/vfx/VfxSheetWriter): one page of cells packed with
//   4 px gutters on a 4 px grid, every cell the same trimmed size, identical frames stored once;
//   the index maps each frame to its cell. frameAt gives the cell to draw at a time and the next
//   one with the blend factor, for frame blending on one camera-facing quad. No rendering here.
// - The index's own file, not grid naming: a grid name cannot say where gutters are or that two
//   frames share a cell (D20).
// - Strict: a file whose cells fall outside its image or whose frames name a missing cell is
//   refused with one sentence, since a player cannot draw part of it.
// - Thread-safety: plain values and pure functions.

#ifndef VFX_BAKED_H
#define VFX_BAKED_H

#include "Export.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::vfx{

    constexpr const char* VFX_BAKE_FORMAT = "jasperengine.vfxbake";
    constexpr int VFX_BAKE_VERSION = 1;
    constexpr const char* VFX_BAKE_JSON_SUFFIX = ".vfxbake.json";
    constexpr const char* VFX_BAKE_PNG_SUFFIX = ".vfxbake.png";

    // a rectangle in the sheet's texture coordinates: u right, v down from the image's top row
    // (the PNG's row order), 0..1
    struct JASPERENGINE_API BakedUvRect{
        float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    };

    // what to draw at a time: `cell` now, `next` after it, mixed by `blend` (0: only `cell`)
    struct JASPERENGINE_API BakedFrameSample{
        int frame = -1, nextFrame = -1;     // frame numbers (-1: an empty sheet)
        BakedUvRect cell, next;
        float blend = 0.0f;
    };

    struct JASPERENGINE_API BakedSheet{
        std::string image;                  // the PNG's file name, beside the index
        int width = 0, height = 0;          // the PNG's pixels
        double fps = 30.0;
        int cellWidth = 0, cellHeight = 0;  // every cell's pixels (the frames trimmed to their union alpha bounds)
        int sourceWidth = 0, sourceHeight = 0;  // an untrimmed frame's pixels
        float pivotX = 0.5f, pivotY = 0.5f; // the effect's origin in a cell, 0..1 from its top-left (may lie outside)
        float worldSize = 1.0f;             // world units an untrimmed frame's width spans
        bool additive = false;              // every baked layer added light
        // vfx::bakeRecipeHash of the document baked (stale when the document's differs); the
        // index's `options` (fps, view, cell, look: how it was baked) are not read, and never
        // make it stale
        std::string recipe;
        std::vector<std::array<int, 4>> cells;  // x, y, width, height in the PNG's pixels
        std::vector<int> frames;            // per frame, its index into `cells`

        bool empty() const { return frames.empty() || cells.empty() || width <= 0 || height <= 0; }
        int frameCount() const { return static_cast<int>(frames.size()); }
        // frameCount / fps
        double duration() const;
        // a frame's cell in texture coordinates (an empty rect out of range)
        BakedUvRect frameUv(int frame) const;
        // Frame k shows at k / fps. Looping: time wraps over duration() and the last frame blends
        // into the first. Once: before 0 the first frame, from the last frame's time on the last
        // frame with no blend.
        BakedFrameSample frameAt(double time, bool loop) const;
    };

    // false with `error` (one sentence) for text that is not a bake index, a newer version, or
    // an index whose cells or frames do not fit its image
    JASPERENGINE_API bool readBakedSheet(std::string_view text, BakedSheet& out, std::string* error);
    JASPERENGINE_API bool loadBakedSheet(const std::string& path, BakedSheet& out, std::string* error);

}

#endif //VFX_BAKED_H
