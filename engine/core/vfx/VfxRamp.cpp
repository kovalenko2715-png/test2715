// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxRamp.h"

#include "util/Color.h"

#include <cmath>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    uint8_t vfxrByte(float v){
        if (!(v > 0.0f))
            return 0;
        if (v >= 1.0f)
            return 255;
        return (uint8_t)std::lround(v * 255.0f);
    }

}

std::span<uint8_t> RampAtlas::row(uint32_t index){
    const size_t stride = (size_t)width * 4;
    if (index >= rows || pixels.size() < (size_t)(index + 1) * stride)
        return {};
    return std::span<uint8_t>(pixels.data() + (size_t)index * stride, stride);
}

std::span<const uint8_t> RampAtlas::row(uint32_t index) const{
    const size_t stride = (size_t)width * 4;
    if (index >= rows || pixels.size() < (size_t)(index + 1) * stride)
        return {};
    return std::span<const uint8_t>(pixels.data() + (size_t)index * stride, stride);
}

int32_t rampRowOf(const CompiledEffect& compiled, size_t layerIndex){
    if (layerIndex >= compiled.layers.size())
        return -1;
    const CompiledLayer& layer = compiled.layers[layerIndex];
    return layer.hasSurface() ? layer.surface.rampRow : -1;
}

void writeRampRow(const Gradient& gradient, std::span<uint8_t> row){
    const size_t texels = row.size() / 4;
    for (size_t i = 0; i < texels; i++){
        const float t = texels > 1 ? (i + 1 == texels ? 1.0f : (float)i / (float)(texels - 1)) : 0.0f;
        // the colour as the gradient blends it, sRGB-encoded: a gradient blended in linear space
        // is encoded back after its blend
        Vector3 rgb;
        if (gradient.linear){
            const Vector4 linearColor = gradient.evaluate(t);
            rgb = Color::linearTosRGB(Vector3(linearColor.x, linearColor.y, linearColor.z));
        }else{
            rgb = gradient.evaluateEncoded(t);
        }
        uint8_t* texel = row.data() + i * 4;
        texel[0] = vfxrByte(rgb.x);
        texel[1] = vfxrByte(rgb.y);
        texel[2] = vfxrByte(rgb.z);
        texel[3] = vfxrByte(gradient.evaluateAlpha(t));
    }
}

void buildRampAtlas(const CompiledEffect& compiled, RampAtlas& out){
    out.width = kRampWidth;
    out.rows = compiled.rampRows > 0 ? compiled.rampRows : 1;
    out.pixels.assign((size_t)out.rows * out.width * 4, 255);
    for (const CompiledLayer& layer : compiled.layers){
        if (!layer.hasSurface() || layer.surface.rampRow < 0)
            continue;
        writeRampRow(layer.surface.gradient, out.row((uint32_t)layer.surface.rampRow));
    }
}

uint32_t rewriteRampRole(const CompiledEffect& compiled, std::string_view role, const Gradient& gradient, RampAtlas& atlas){
    const int32_t roleIndex = compiled.findRole(role);
    if (roleIndex < 0)
        return 0;
    uint32_t written = 0;
    for (const CompiledLayer& layer : compiled.layers){
        if (!layer.hasSurface() || layer.surface.roleIndex != roleIndex || layer.surface.rampRow < 0)
            continue;
        const std::span<uint8_t> row = atlas.row((uint32_t)layer.surface.rampRow);
        if (row.empty())
            continue;
        writeRampRow(gradient, row);
        written++;
    }
    return written;
}

}  // namespace jasperengine::vfx
