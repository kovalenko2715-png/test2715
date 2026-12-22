// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The screenshot tools' blank-render check (BF23 F15): noise of a level or two on a flat image
// is still a blank frame, real content is not. And the transparent screenshot's difference matte
// (#502): a frame over black and over white gives colour and straight alpha.

#include "mcp/tools/PlayViewCommon.h"

#include "stb_image_write.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace FlatPngTest_cpp {

namespace {

    std::vector<uint8_t> flatPngOf(const std::vector<uint8_t>& rgb, int width, int height) {
        std::vector<uint8_t> png;
        auto append = [](void* context, void* data, int size) {
            auto* bytes = static_cast<std::vector<uint8_t>*>(context);
            const uint8_t* begin = static_cast<const uint8_t*>(data);
            bytes->insert(bytes->end(), begin, begin + size);
        };
        EXPECT_NE(stbi_write_png_to_func(append, &png, width, height, 3, rgb.data(), width * 3), 0);
        return png;
    }

    std::vector<uint8_t> flatPngPixels(int width, int height, uint8_t r, uint8_t g, uint8_t b) {
        std::vector<uint8_t> rgb;
        for (int i = 0; i < width * height; i++) rgb.insert(rgb.end(), {r, g, b});
        return rgb;
    }

}

using jasperengine::editor::mcp::w3::differenceMatte;
using jasperengine::editor::mcp::w3::isFlatPng;

TEST(FlatPng, ExactlyFlatIsFlat) {
    std::string colour;
    EXPECT_TRUE(isFlatPng(flatPngOf(flatPngPixels(16, 16, 10, 20, 30), 16, 16), colour));
    EXPECT_EQ(colour, "#0a141e");
}

TEST(FlatPng, NoiseOfOneLevelIsStillFlat) {
    std::vector<uint8_t> rgb = flatPngPixels(16, 16, 10, 20, 30);
    for (size_t i = 0; i < rgb.size(); i += 7) rgb[i] += 1;
    std::string colour;
    EXPECT_TRUE(isFlatPng(flatPngOf(rgb, 16, 16), colour));
    EXPECT_FALSE(colour.empty());
}

TEST(FlatPng, RealContentIsNotFlat) {
    std::vector<uint8_t> small = flatPngPixels(16, 16, 10, 20, 30);
    small[3] += 8;   // one pixel a visible step away
    std::string colour;
    EXPECT_FALSE(isFlatPng(flatPngOf(small, 16, 16), colour));

    // a slow gradient differs little between neighbours, a lot from end to end
    std::vector<uint8_t> gradient;
    for (int i = 0; i < 64; i++) gradient.insert(gradient.end(), {static_cast<uint8_t>(i), 0, 0});
    EXPECT_FALSE(isFlatPng(flatPngOf(gradient, 64, 1), colour));
}

TEST(FlatPng, TheToleranceIsTwoLevels) {
    std::vector<uint8_t> rgb = flatPngPixels(16, 16, 10, 20, 30);
    rgb[3] += 2;
    std::string colour;
    EXPECT_TRUE(isFlatPng(flatPngOf(rgb, 16, 16), colour));
    rgb[3] += 1;
    EXPECT_FALSE(isFlatPng(flatPngOf(rgb, 16, 16), colour));
}

// four pixels drawn over a black and a white background: background, opaque red, half-transparent
// green, and a background a tonemapper drew at 230 instead of 255 (the calibration)
TEST(DifferenceMatte, ColourAndStraightAlpha) {
    const uint8_t black[] = {0, 0, 0, 255,   200, 10, 10, 255,   0, 100, 0, 255,   0, 0, 0, 255};
    const uint8_t white[] = {230, 230, 230, 255,   200, 10, 10, 255,   115, 215, 115, 255,   230, 230, 230, 255};
    std::vector<uint8_t> rgba;
    differenceMatte(black, white, 4, rgba);
    ASSERT_EQ(rgba.size(), 16u);
    EXPECT_EQ(rgba[3], 0) << "background";
    EXPECT_EQ(rgba[15], 0) << "background";
    EXPECT_EQ(rgba[7], 255) << "opaque";
    EXPECT_EQ(rgba[4], 200);
    EXPECT_EQ(rgba[5], 10);
    EXPECT_NEAR(rgba[11], 128, 1) << "half transparent";
    EXPECT_NEAR(rgba[9], 200, 2) << "its colour, unmixed from the black";
    EXPECT_NEAR(rgba[8], 0, 1);
}

TEST(DifferenceMatte, NoBackgroundToTellIsOpaque) {
    const uint8_t black[] = {10, 20, 30, 255,   40, 50, 60, 255};
    const uint8_t white[] = {12, 21, 30, 255,   40, 50, 61, 255};
    std::vector<uint8_t> rgba;
    differenceMatte(black, white, 2, rgba);
    EXPECT_EQ(rgba[3], 255);
    EXPECT_EQ(rgba[7], 255);
    EXPECT_EQ(rgba[0], 10);
}

}  // namespace FlatPngTest_cpp
