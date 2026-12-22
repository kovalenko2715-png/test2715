// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R43 / AC24's alpha: a frame drawn on black and on white gives straight alpha the way the
// Particle Effect preview's sheet cells do, so additive glow keeps its light on a transparent
// sheet; premultiplied on request. The expected pixels are worked by hand from the draws an
// over-blend and an additive blend make on each background.

#include "vfx/VfxBakeAlpha.h"

#include <gtest/gtest.h>

#include <string>

namespace VfxBakeAlphaTest_cpp {

using jasperengine::editor::PoseColor;
using jasperengine::editor::PoseImage;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    ::testing::AssertionResult vfxAlphaSame(PoseColor actual, PoseColor expected){
        if (actual == expected) return ::testing::AssertionSuccess();
        return ::testing::AssertionFailure() << "got (" << (int)actual.r << ", " << (int)actual.g << ", " << (int)actual.b << ", " << (int)actual.a
                                             << "), expected (" << (int)expected.r << ", " << (int)expected.g << ", " << (int)expected.b << ", "
                                             << (int)expected.a << ")";
    }

}

TEST(VfxBakeAlpha, KnownPixelsGiveTheirStraightAlpha){
    // opaque red: the same on both backgrounds
    EXPECT_TRUE(vfxAlphaSame(ev::vfxDeriveAlphaPixel(PoseColor(255, 0, 0), PoseColor(255, 0, 0)), PoseColor(255, 0, 0, 255)));
    // red at alpha 128 over black (128, 0, 0) and over white (255, 127, 127)
    EXPECT_TRUE(vfxAlphaSame(ev::vfxDeriveAlphaPixel(PoseColor(128, 0, 0), PoseColor(255, 127, 127)), PoseColor(255, 0, 0, 128)));
    // white at alpha 128: (128, 128, 128) on black, white on white
    EXPECT_TRUE(vfxAlphaSame(ev::vfxDeriveAlphaPixel(PoseColor(128, 128, 128), PoseColor(255, 255, 255)), PoseColor(255, 255, 255, 128)));
    // nothing drawn: transparent black
    EXPECT_TRUE(vfxAlphaSame(ev::vfxDeriveAlphaPixel(PoseColor(0, 0, 0), PoseColor(255, 255, 255)), PoseColor(0, 0, 0, 0)));
}

TEST(VfxBakeAlpha, AdditiveGlowKeepsItsLight){
    // an additive layer adds (200, 100, 50): black becomes it, white stays white. Coverage alone
    // would say 117; the brightest channel (200) is the alpha and the colour is divided by it
    const PoseColor glow = ev::vfxDeriveAlphaPixel(PoseColor(200, 100, 50), PoseColor(255, 255, 255));
    EXPECT_TRUE(vfxAlphaSame(glow, PoseColor(255, 128, 64, 200)));
    // premultiplied: the draw on black, with that alpha
    EXPECT_TRUE(vfxAlphaSame(ev::vfxDeriveAlphaPixel(PoseColor(200, 100, 50), PoseColor(255, 255, 255), ev::VfxAlphaMode::Premultiplied),
                             PoseColor(200, 100, 50, 200)));
    EXPECT_TRUE(vfxAlphaSame(ev::vfxDeriveAlphaPixel(PoseColor(128, 0, 0), PoseColor(255, 127, 127), ev::VfxAlphaMode::Premultiplied),
                             PoseColor(128, 0, 0, 128)));
}

TEST(VfxBakeAlpha, ImagesArePixelByPixelAndSizesMustMatch){
    PoseImage onBlack(2, 1, PoseColor(0, 0, 0, 255)), onWhite(2, 1, PoseColor(255, 255, 255, 255));
    onBlack.setPixel(0, 0, PoseColor(255, 0, 0));
    onWhite.setPixel(0, 0, PoseColor(255, 0, 0));
    onBlack.setPixel(1, 0, PoseColor(200, 100, 50));
    PoseImage out;
    std::string error;
    ASSERT_TRUE(ev::vfxDeriveAlpha(onBlack, onWhite, out, error)) << error;
    ASSERT_EQ(out.getWidth(), 2);
    ASSERT_EQ(out.getHeight(), 1);
    EXPECT_TRUE(vfxAlphaSame(out.getPixel(0, 0), PoseColor(255, 0, 0, 255)));
    EXPECT_TRUE(vfxAlphaSame(out.getPixel(1, 0), PoseColor(255, 128, 64, 200)));

    ASSERT_TRUE(ev::vfxDeriveAlpha(onBlack, onWhite, out, error, ev::VfxAlphaMode::Premultiplied)) << error;
    EXPECT_TRUE(vfxAlphaSame(out.getPixel(1, 0), PoseColor(200, 100, 50, 200)));

    const PoseImage wrong(3, 1);
    EXPECT_FALSE(ev::vfxDeriveAlpha(onBlack, wrong, out, error));
    EXPECT_NE(error.find("differ in size"), std::string::npos) << error;
    EXPECT_FALSE(ev::vfxDeriveAlpha(PoseImage(), onWhite, out, error));
}

}  // namespace VfxBakeAlphaTest_cpp
