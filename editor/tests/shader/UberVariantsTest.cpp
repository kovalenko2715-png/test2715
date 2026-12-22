// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The S13 uber variants on every backend an export targets (docs/specs/S13-post-fx.md AC11):
// each new bit alone (the grain types with the grain) and all bits on compile to GLSL 410,
// GLSL 300 es, HLSL 5, MSL (macOS, iOS) and SPIR-V within the engine's resource budget. The
// editor's shader compiler has every language (a game's has its own platform's only).
// The other fullscreen passes below include the Classic and CORTAO programs and their bindings.

#include <gtest/gtest.h>

#include "pool/ShaderPool.h"
#include "render/SSAOVariants.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"
#ifdef _WIN32
#include "shader/ShaderBuilder.h"
#endif

#include <set>
#include <string>
#include <vector>

namespace UberVariantsTest_cpp {

using namespace jasperengine;

TEST(UberVariants, CompileForEveryBackend) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const std::vector<uint32_t> variants = {
        UBER_VHS, UBER_HALATION, UBER_FILM_DAMAGE, UBER_GRAIN | UBER_GRAIN_LENS, UBER_GRAIN | UBER_GRAIN_FILMIC,
        UBER_VHS | UBER_HALATION | UBER_FILM_DAMAGE | UBER_GRAIN | UBER_GRAIN_LENS | UBER_BLOOM | UBER_LUT | UBER_DITHER,
        // S48's Glitch alone and with the pixel-art bits it meets (Stretch Fill, Palette Quantize)
        UBER_GLITCH, UBER_GLITCH | UBER_SHARP_BILINEAR | UBER_PALETTE | UBER_PIXELATE,
        (1u << UBER_FEATURE_COUNT) - 1u,
    };
    for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
        for (uint32_t features : variants) {
            ShaderData data;
            std::string error, log;
            const std::string name = ShaderPool::getShaderStr(ShaderType::BLIT, features, 0) + " (" + ShaderPool::getShaderLangStr(backend) + ")";
            EXPECT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::BLIT, features), backend, nullptr, data, &error, &log))
                << name << ": " << error << "\n" << log;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "") << name;
        }
    }
}

// #78: the background's vignette and dither under the in-shader colour, on every backend
TEST(UberVariants, BackgroundCompilesForEveryBackend) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
        ShaderData data;
        std::string error, log;
        EXPECT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::BACKGROUND, 0), backend, nullptr, data, &error, &log))
            << ShaderPool::getShaderLangStr(backend) << ": " << error << "\n" << log;
        EXPECT_NE(data.getUniformBlockIndexByName("u_fs_background"), -1) << ShaderPool::getShaderLangStr(backend);
        EXPECT_NE(data.getUniformBlockIndexByName("u_fs_postColor"), -1) << ShaderPool::getShaderLangStr(backend);
    }
}

// VFX R34, R47: the Visual Effects' screen pass, each combination of its parts, on every backend (no
// derivative, no texture fetch in its loop, the frame read only with the Impact Frame)
TEST(UberVariants, VfxScreenCompilesForEveryBackend) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
        for (uint32_t parts = 1; parts < 16u; parts++) {
            ShaderData data;
            std::string error, log;
            const std::string name = ShaderPool::getShaderStr(ShaderType::VFX_SCREEN, parts, 0) + " (" + ShaderPool::getShaderLangStr(backend) + ")";
            EXPECT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::VFX_SCREEN, parts), backend, nullptr, data, &error, &log))
                << name << ": " << error << "\n" << log;
            EXPECT_NE(data.getUniformBlockIndexByName("u_fs_vfxScreen"), -1) << name;
            // the Impact Frame bit alone samples the frame
            EXPECT_EQ(data.getTextureIndexByName("u_vfxFrame").first != -1, (parts & 2u) != 0) << name;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "") << name;
        }
    }
}

namespace {

    struct AoProgram {
        ShaderType type;
        uint64_t properties;
        const char* block;
        unsigned int bytes;
        std::vector<std::string> textures;
    };

    // The renderer binds these names and uploads one block of this exact size. A shader
    // can compile and still leave a texture unbound (e.g. a missing sampler pair).
    void compileAoPrograms(const std::vector<AoProgram>& programs) {
        ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
        ASSERT_EQ(ShaderPool::getShaderBackends().size(), 6u);
        std::set<std::string> esPrograms;
        for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
            for (const AoProgram& program : programs) {
                SCOPED_TRACE(ShaderPool::getShaderStr(program.type, program.properties) + " " + ShaderPool::getShaderLangStr(backend));
                const ShaderKey key = ShaderPool::getShaderKey(program.type, program.properties);
                ShaderData data;
                std::string error, log;
                ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, nullptr, data, &error, &log)) << error << "\n" << log;
                EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "");
                const ShaderStage* fragment = nullptr;
                for (const ShaderStage& stage : data.stages) {
                    EXPECT_TRUE(stage.storagebuffers.empty());
                    if (stage.type == ShaderStageType::FRAGMENT) fragment = &stage;
                }
                ASSERT_NE(fragment, nullptr);
                ASSERT_EQ(fragment->uniformblocks.size(), program.block ? 1u : 0u);
                if (program.block) {
                    EXPECT_EQ(fragment->uniformblocks[0].name, program.block);
                    EXPECT_EQ(fragment->uniformblocks[0].sizeBytes, program.bytes);
                }
                EXPECT_EQ(fragment->textures.size(), program.textures.size());
                EXPECT_EQ(fragment->samplers.size(), program.textures.size());
                EXPECT_EQ(fragment->textureSamplerPairs.size(), program.textures.size());
                for (const std::string& texture : program.textures)
                    EXPECT_GE(data.getTextureIndexByName("u_" + texture + "Texture").first, 0) << texture;
                for (const ShaderTexture& texture : fragment->textures) {
                    EXPECT_EQ(texture.type, texture.name == "u_lutTexture" ? TextureType::TEXTURE_3D : TextureType::TEXTURE_2D);
                    EXPECT_EQ(texture.samplerType, TextureSamplerType::FLOAT);
                }
                if (backend == ShaderBackend::GLES3) {
                    // Dropping a quality or bent-normal define would silently alias two programs.
                    EXPECT_TRUE(esPrograms.insert(fragment->source).second);
                    EXPECT_EQ(fragment->source.find("textureGather"), std::string::npos);
                    EXPECT_EQ(fragment->source.find("bitCount("), std::string::npos);
                } else if (backend == ShaderBackend::GLCore && program.type == ShaderType::SSAO && program.properties) {
                    EXPECT_NE(fragment->source.find("bitCount("), std::string::npos);
                }
#ifdef _WIN32
                if (backend == ShaderBackend::D3D11) {
                    EXPECT_TRUE(editor::ShaderBuilder::compileHlslBytecode(data));
                }
#endif
            }
        }
    }

}

TEST(UberVariants, CortaoEstimatorsCompileForEveryBackend) {
    EXPECT_EQ(ssao::sampleCount(0), 0);
    EXPECT_EQ(ssao::estimatorKey(-1, false, false), 1u);
    EXPECT_EQ(ssao::estimatorKey(3, false, false), 4u);
    std::vector<AoProgram> programs;
    const int counts[] = {8, 12, 16};
    for (int quality = 0; quality < 3; ++quality) {
        for (bool pyramid : {false, true}) {
            for (bool bent : {false, true}) {
                const uint64_t properties = ssao::estimatorKey(quality, pyramid, bent);
                EXPECT_EQ(properties, shaderPropertyBit(quality) | (pyramid ? 8u : 0u) | (bent ? 16u : 0u));
                EXPECT_EQ(ssao::sampleCount(properties), counts[quality]);
                AoProgram program{ShaderType::SSAO, properties, "u_fs_cortao", 240, {"depth", "normal", "extra", "lut"}};
                if (pyramid)
                    program.textures.insert(program.textures.end(), {"depth2", "depth4", "depth8"});
                programs.push_back(program);
            }
        }
    }
    compileAoPrograms(programs);
}

TEST(UberVariants, CortaoPassesAndClassicCompileForEveryBackend) {
    compileAoPrograms({
        {ShaderType::SSAO, 0, "u_fs_ssaoParams", 672, {"depth", "noise", "gbuffer"}},
        {ShaderType::SSAO_BLUR, 0, "u_fs_ssaoBlurParams", 16, {"ssao"}},
        {ShaderType::SSAO_BLUR, ssao::FILTER, "u_fs_cortao", 240, {"depth", "normal", "extra", "ao"}},
        {ShaderType::SSAO_BLUR, ssao::REDUCE, "u_fs_cortaoReduce", 16, {"depth"}},
        {ShaderType::SSAO_BLUR, ssao::TEMPORAL, "u_fs_cortaoTemporal", 96, {"depth", "ao", "previous", "previousDepth"}},
        {ShaderType::SSAO_BLUR, ssao::PUBLISH, nullptr, 0, {"ao"}},
        {ShaderType::SSAO_BLUR, ssao::HISTORY, nullptr, 0, {"depth"}},
    });
}

TEST(UberVariants, CortaoRejectsAmbiguousPassesAndMissingQuality) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    for (const ShaderKey& key : {ShaderPool::getShaderKey(ShaderType::SSAO, 3),
                                 ShaderPool::getShaderKey(ShaderType::SSAO, ssao::PYRAMID | ssao::BENT),
                                 ShaderPool::getShaderKey(ShaderType::SSAO, shaderPropertyBit(63) | 1),
                                 ShaderPool::getShaderKey(ShaderType::SSAO_BLUR, ssao::FILTER | ssao::TEMPORAL)}) {
        ShaderData data;
        std::string error;
        EXPECT_FALSE(ShaderVariantCompiler::compile(key, ShaderBackend::GLES3, nullptr, data, &error));
        EXPECT_NE(error.find("ssao"), std::string::npos) << error;
    }
}

}  // namespace UberVariantsTest_cpp
