// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_TILE_RULE_NOISE_H
#define TILEMAP_TILE_RULE_NOISE_H

// The Tile Rules noise gate (docs/specs/S106-level-design.md R18, D5): 2D value noise on an integer
// lattice, smoothed in 16.16 fixed point, octaves summed with halving weights. Integer arithmetic
// only, so every platform and compiler gives the same value for the same cell (R34); it does not
// use the optional noise module (engine/core/noise), which a game may leave out.
//
// Octave o (0-based) has a lattice step of max(1, scale >> o) cells and weight 65536 >> o. A cell
// samples its centre: the fraction inside its lattice step is (2 * r + 1) / (2 * step). Lattice
// values are tileset::cellHash(seed, TILE_NOISE_STROKE + o, X, Y) >> 16. The result is the
// weighted mean, 0 to 65535.

#include "tilemap/Tileset.h"

#include <cstdint>

namespace jasperengine::tilerules{

    constexpr uint32_t TILE_NOISE_STROKE = 0x6e6f6900u;     // "noi\0": the octave is added to it
    constexpr int TILE_NOISE_MAX_OCTAVES = 4;
    // a coverage of 1 passes every cell: the noise never reaches 65536
    constexpr int32_t TILE_NOISE_ONE = 65536;

    // floored division and modulo of a by b > 0 (C++ rounds toward zero)
    constexpr int64_t floorDiv(int64_t a, int64_t b){
        const int64_t q = a / b;
        return (a % b != 0 && a < 0) ? q - 1 : q;
    }
    constexpr int64_t floorMod(int64_t a, int64_t b){
        const int64_t m = a % b;
        return m < 0 ? m + b : m;
    }

    // 3t^2 - 2t^3 of t in 16.16 (0 to 65536)
    constexpr int64_t noiseSmooth(int64_t t){
        return (t * t * (3 * 65536 - 2 * t)) >> 32;
    }

    // the noise at cell (x, y): 0 to 65535
    inline uint32_t valueNoise(uint32_t seed, int scale, int octaves, int32_t x, int32_t y){
        if (scale < 1)
            scale = 1;
        if (octaves < 1)
            octaves = 1;
        if (octaves > TILE_NOISE_MAX_OCTAVES)
            octaves = TILE_NOISE_MAX_OCTAVES;
        int64_t total = 0, weights = 0;
        for (int o = 0; o < octaves; o++){
            const int64_t step = (scale >> o) > 0 ? (scale >> o) : 1;
            const int64_t lx = floorDiv(x, step), ly = floorDiv(y, step);
            const int64_t fx = ((2 * (x - lx * step) + 1) << 15) / step;
            const int64_t fy = ((2 * (y - ly * step) + 1) << 15) / step;
            const int64_t sx = noiseSmooth(fx), sy = noiseSmooth(fy);
            const uint32_t stroke = TILE_NOISE_STROKE + (uint32_t)o;
            // wrapping keeps the lattice defined at the int32 edge
            const int32_t x0 = (int32_t)lx, y0 = (int32_t)ly;
            const int32_t x1 = (int32_t)((uint32_t)x0 + 1u), y1 = (int32_t)((uint32_t)y0 + 1u);
            const int64_t a = tileset::cellHash(seed, stroke, x0, y0) >> 16;
            const int64_t b = tileset::cellHash(seed, stroke, x1, y0) >> 16;
            const int64_t c = tileset::cellHash(seed, stroke, x0, y1) >> 16;
            const int64_t d = tileset::cellHash(seed, stroke, x1, y1) >> 16;
            const int64_t bottom = a + (((b - a) * sx) >> 16);
            const int64_t top = c + (((d - c) * sx) >> 16);
            const int64_t value = bottom + (((top - bottom) * sy) >> 16);
            const int64_t weight = 65536 >> o;
            total += value * weight;
            weights += weight;
        }
        return (uint32_t)(total / weights);
    }

}

#endif // TILEMAP_TILE_RULE_NOISE_H
