// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXRANDOM_H
#define VFX_VFXRANDOM_H

// The random values of a Visual Effect (docs/specs/VFX-visual-effects.md R23). Every random value
// is a hash of (document or instance seed, layer id, index, channel), never a stream: adding a layer,
// reordering layers or changing one layer's count never changes another layer's values (AC6),
// and any value can be computed on its own, in any order, for any time (AC5).
//
// - seed     VfxDocument::seed, or the instance's (R32)
// - layer    layerIdHash(layer.id): a layer keeps its values when others are added or renamed
// - index    the strand, spike, line, glyph or step the value is for
// - channel  which value of that index (a small constant per use: 0 width, 1 phase, ...)
//
// Integer-only (32-bit multiplies, shifts and xors), so a shader computes the same bits on every
// backend (GLSL ES 3.0 has uint arithmetic); no `sin`-based hash (spec §4, do-not-copy). A GPU twin
// must run exactly these steps.

#include <cstdint>
#include <string_view>

namespace jasperengine { namespace vfx {

    // A 32-bit avalanche (the "lowbias32" mix that particles/ParticleKernels.h hashRandom uses):
    // every input bit flips about half the output bits
    inline uint32_t hashMix32(uint32_t x){
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;
        return x;
    }

    // a layer id's hash (FNV-1a over its bytes, then mixed), stable across builds and platforms
    inline uint32_t layerIdHash(std::string_view id){
        uint32_t h = 2166136261u;
        for (const char c : id){
            h ^= (uint32_t)(unsigned char)c;
            h *= 16777619u;
        }
        return hashMix32(h);
    }

    // the 32 hashed bits of (seed, layer, index, channel): each input is folded in by its own mix,
    // so swapping two inputs gives another value
    inline uint32_t hashBits(uint32_t seed, uint32_t layerHash, uint32_t index, uint32_t channel){
        uint32_t h = hashMix32(seed ^ 0x9e3779b9u);
        h = hashMix32(h ^ layerHash);
        h = hashMix32(h ^ (channel * 0x85ebca6bu));
        h = hashMix32(h ^ (index * 0xc2b2ae35u));
        return h;
    }

    // a value in [0, 1): 24 bits, exact in a float
    inline float hashFloat(uint32_t seed, uint32_t layerHash, uint32_t index, uint32_t channel){
        return (float)(hashBits(seed, layerHash, index, channel) >> 8) * (1.0f / 16777216.0f);
    }

    // a value in [lo, hi)
    inline float hashRange(uint32_t seed, uint32_t layerHash, uint32_t index, uint32_t channel, float lo, float hi){
        return lo + (hi - lo) * hashFloat(seed, layerHash, index, channel);
    }

}}

#endif // VFX_VFXRANDOM_H
