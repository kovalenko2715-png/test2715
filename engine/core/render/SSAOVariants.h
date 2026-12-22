// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SSAO_VARIANTS_H
#define SSAO_VARIANTS_H

#include "shader/ShaderBuildTypes.h"

#include <algorithm>

namespace jasperengine::ssao {

    // Both families keep zero for Classic. SSAO selects one CORTAO sample count
    // and only the switches that change its fragment program.
    constexpr uint64_t PYRAMID = shaderPropertyBit(3);
    constexpr uint64_t BENT = shaderPropertyBit(4);

    constexpr uint64_t estimatorKey(int quality, bool pyramid, bool bent) {
        return shaderPropertyBit(std::clamp(quality, 0, 2)) | (pyramid ? PYRAMID : 0) | (bent ? BENT : 0);
    }

    // Zero for Classic or a malformed CORTAO key (including multiple qualities).
    constexpr int sampleCount(uint64_t properties) {
        switch (properties & ~(PYRAMID | BENT)) {
            case shaderPropertyBit(0): return 8;
            case shaderPropertyBit(1): return 12;
            case shaderPropertyBit(2): return 16;
            default: return 0;
        }
    }

    // SSAO_BLUR selects one pass. The filter direction and output size are uniforms.
    constexpr uint64_t FILTER = shaderPropertyBit(0);
    constexpr uint64_t REDUCE = shaderPropertyBit(1);
    constexpr uint64_t TEMPORAL = shaderPropertyBit(2);
    constexpr uint64_t PUBLISH = shaderPropertyBit(3);
    constexpr uint64_t HISTORY = shaderPropertyBit(4);

}

#endif // SSAO_VARIANTS_H
