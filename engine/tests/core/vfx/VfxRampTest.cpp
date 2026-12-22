// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxCodec.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxRamp.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

namespace VfxRampTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;
namespace fs = std::filesystem;

namespace {

    CompiledEffect compileBlast(){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/vfx/reference_blast.vfx";
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        VfxDocument doc;
        std::vector<Issue> issues;
        EXPECT_TRUE(VfxCodec::read(text, doc, issues));
        CompiledEffect compiled;
        EXPECT_TRUE(compile(doc, compiled, issues));
        return compiled;
    }

    void expectTexel(std::span<const uint8_t> row, size_t texel, int r, int g, int b, int a){
        ASSERT_GE(row.size(), (texel + 1) * 4);
        EXPECT_EQ(row[texel * 4 + 0], r) << "texel " << texel;
        EXPECT_EQ(row[texel * 4 + 1], g) << "texel " << texel;
        EXPECT_EQ(row[texel * 4 + 2], b) << "texel " << texel;
        EXPECT_EQ(row[texel * 4 + 3], a) << "texel " << texel;
    }

}

// R50, D9: one 64-texel row per layer with a gradient (Ribbon and Mesh), its role's or its inline
// gradient, sRGB-encoded as the keys store it, alpha in A; other kinds have no row
TEST(VfxRamp, OneRowPerLayerWithAGradient){
    const CompiledEffect compiled = compileBlast();
    ASSERT_EQ(compiled.rampRows, 3u);
    const int32_t shockwave = compiled.findLayer("shockwave");
    const int32_t spikes = compiled.findLayer("spikeBurst");
    const int32_t core = compiled.findLayer("coreFlash");
    const int32_t hit = compiled.findLayer("hit");
    ASSERT_TRUE(shockwave >= 0 && spikes >= 0 && core >= 0 && hit >= 0);
    EXPECT_EQ(rampRowOf(compiled, (size_t)shockwave), 0);
    EXPECT_EQ(rampRowOf(compiled, (size_t)spikes), 1);
    EXPECT_EQ(rampRowOf(compiled, (size_t)core), 2);
    EXPECT_EQ(rampRowOf(compiled, (size_t)hit), -1);
    EXPECT_EQ(rampRowOf(compiled, 99), -1);

    RampAtlas atlas;
    buildRampAtlas(compiled, atlas);
    EXPECT_EQ(atlas.width, kRampWidth);
    EXPECT_EQ(atlas.rows, 3u);
    ASSERT_EQ(atlas.pixels.size(), 3u * kRampWidth * 4u);
    // "main": [0.353, 0.051, 0.024] to [1, 0.984, 0.878]
    expectTexel(atlas.row(0), 0, 90, 13, 6, 255);
    expectTexel(atlas.row(0), kRampWidth - 1, 255, 251, 224, 255);
    // the inline gradient: white to [1, 0.886, 0.478]
    expectTexel(atlas.row(2), 0, 255, 255, 255, 255);
    expectTexel(atlas.row(2), kRampWidth - 1, 255, 226, 122, 255);
    EXPECT_TRUE(atlas.row(3).empty());
}

// R8: replacing a role rewrites only the rows of the layers that use it, in place
TEST(VfxRamp, RoleRewriteTouchesOnlyItsRows){
    const CompiledEffect compiled = compileBlast();
    RampAtlas atlas;
    buildRampAtlas(compiled, atlas);
    const std::vector<uint8_t> before = atlas.pixels;
    const uint8_t* pixels = atlas.pixels.data();

    const Gradient red = Gradient::constant(Vector3(1.0f, 0.0f, 0.0f), 0.5f);
    EXPECT_EQ(rewriteRampRole(compiled, "main", red, atlas), 1u);
    EXPECT_EQ(atlas.pixels.data(), pixels);
    for (size_t texel = 0; texel < kRampWidth; texel++)
        expectTexel(atlas.row(0), texel, 255, 0, 0, 128);
    const size_t rowBytes = kRampWidth * 4;
    EXPECT_TRUE(std::equal(before.begin() + (std::ptrdiff_t)rowBytes, before.end(), atlas.pixels.begin() + (std::ptrdiff_t)rowBytes));

    EXPECT_EQ(rewriteRampRole(compiled, "accent", red, atlas), 1u);
    expectTexel(atlas.row(1), 0, 255, 0, 0, 128);
    // the inline gradient belongs to no role
    EXPECT_TRUE(std::equal(before.begin() + (std::ptrdiff_t)(2 * rowBytes), before.end(), atlas.pixels.begin() + (std::ptrdiff_t)(2 * rowBytes)));
    EXPECT_EQ(rewriteRampRole(compiled, "smoke", red, atlas), 0u);
}

}  // namespace VfxRampTest_cpp
