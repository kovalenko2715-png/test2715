// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxBakeAlpha.h"

#include <algorithm>

namespace jasperengine::editor::vfxedit {

PoseColor vfxDeriveAlphaPixel(PoseColor onBlack, PoseColor onWhite, VfxAlphaMode mode){
    const PoseColor& b = onBlack;
    const PoseColor& w = onWhite;
    // ParticleEffectPreview.cpp's cell: coverage is what of the white shows through, and light
    // without coverage (additive) keeps its brightest channel as alpha
    const int alpha = std::clamp(255 - ((int)w.r - b.r + (int)w.g - b.g + (int)w.b - b.b) / 3, 0, 255);
    const int lit = std::max({(int)b.r, (int)b.g, (int)b.b});
    const int a = std::max(alpha, lit);
    if (a == 0) return PoseColor(0, 0, 0, 0);
    if (mode == VfxAlphaMode::Premultiplied){
        // the draw on black is the colour already multiplied by its coverage; a >= every channel
        return PoseColor(b.r, b.g, b.b, (uint8_t)a);
    }
    auto un = [a](int v){ return (uint8_t)std::clamp((v * 255 + a / 2) / a, 0, 255); };
    return PoseColor(un(b.r), un(b.g), un(b.b), (uint8_t)a);
}

bool vfxDeriveAlpha(const PoseImage& onBlack, const PoseImage& onWhite, PoseImage& out, std::string& error, VfxAlphaMode mode){
    if (onBlack.isEmpty() || onWhite.isEmpty()){
        error = "a frame's draw on black or on white is empty.";
        return false;
    }
    if (onBlack.getWidth() != onWhite.getWidth() || onBlack.getHeight() != onWhite.getHeight()){
        error = "a frame's draws on black (" + std::to_string(onBlack.getWidth()) + "x" + std::to_string(onBlack.getHeight()) + ") and on white (" +
                std::to_string(onWhite.getWidth()) + "x" + std::to_string(onWhite.getHeight()) + ") differ in size.";
        return false;
    }
    const int width = onBlack.getWidth(), height = onBlack.getHeight();
    out.create(width, height);
    for (int y = 0; y < height; y++){
        for (int x = 0; x < width; x++) out.setPixel(x, y, vfxDeriveAlphaPixel(onBlack.getPixel(x, y), onWhite.getPixel(x, y), mode));
    }
    return true;
}

}
