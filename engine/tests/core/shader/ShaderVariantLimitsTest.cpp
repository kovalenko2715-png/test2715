// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S105's baked receiver variants against GLES3/WebGL2's guarantees (docs/specs/S105-baked-dynamic-
// lighting.md AC18, R53-R57): the baked lighting takes one fragment texture and one sampler (R54)
// and its per-light vectors keep the heaviest Lit within 224 fragment uniform vectors (R56), for
// every combination a scene gives a lit mesh (ShaderVariantLimitsSlow); a variant still past the
// bind limits is built without it, after every other fallback (R55). Each case prints what the
// GLES3 fragment stage costs ([baked-gles] lines).

#include "pool/ShaderPool.h"
#include "shader/ShaderManifest.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"
#include "texture/MaterialPbr.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

namespace ShaderVariantLimitsTest_cpp {

using namespace jasperengine;

namespace {

    struct LimitsCompiled {
        ShaderData data;
        std::string log;
        std::string name;
    };

    struct LimitsCase {
        uint64_t properties = 0;
        std::string reference;   // the builtin:lit reference with the variant's defines ("": none)
    };

    // a textured, normal-mapped baked receiver (masks and bounce) under shadowing point and spot
    // lights at a High-filter tier, with what takes fragment textures (IBL, SSAO, the post colour)
    LimitsCase heavyBakedLit(int lightCapacity, const std::vector<std::string>& extraDefines = {}){
        SubmeshShaderInputs inputs;
        inputs.texCoord1 = true;
        inputs.texCoord2 = true;
        inputs.normal = true;
        inputs.tangent = true;
        inputs.baseColorTexture = true;
        inputs.normalTexture = true;
        inputs.bakedLighting = (uint8_t)ShaderPool::BakedLighting::MASKS_AND_BOUNCE;
        MeshShaderEnvironment environment;
        // (a scene with depth tiles and a patterned light: 'Lpt' on every lit variant, field 1 on the
        // meshes that are not receivers)
        environment.bakedDepthTiles = true;
        environment.lightPatterns = true;
        environment.lights = true;
        environment.lightCapacity = lightCapacity;
        environment.shadows = true;
        environment.shadowsHQ = true;
        environment.ibl = true;
        environment.ssao = true;
        environment.postColor = true;
        environment.fog = true;
        const SubmeshShaderVariant variant = RenderSystem::getSubmeshShaderVariant(environment, inputs);
        LimitsCase out;
        out.properties = variant.properties;
        std::vector<std::string> defines = variant.litDefines;
        defines.insert(defines.end(), extraDefines.begin(), extraDefines.end());
        if (!defines.empty())
            out.reference = ShaderReference::withFeatures(ShaderReference::BUILTIN_LIT, defines);
        return out;
    }

    LimitsCompiled limitsCompile(const LimitsCase& variant, ShaderBackend backend){
        LimitsCompiled out;
        uint16_t customId = 0;
        CustomShaderSources sources;
        if (!variant.reference.empty()){
            customId = ShaderPool::registerCustomShader(variant.reference);
            sources = ShaderVariantCompiler::resolveCustomShaderSources(variant.reference, nullptr);
            EXPECT_TRUE(sources.valid) << sources.error;
        }
        out.name = ShaderPool::getShaderStr(ShaderType::MESH, variant.properties, customId) + " " + variant.reference +
                   " (" + ShaderPool::getShaderLangStr(backend) + ")";
        std::string error;
        EXPECT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, variant.properties, customId), backend,
                                                   variant.reference.empty() ? nullptr : &sources, out.data, &error, &out.log))
            << out.name << ": " << error << "\n" << out.log;
        return out;
    }

    const ShaderStage* limitsFragmentOf(const ShaderData& data){
        for (const ShaderStage& stage : data.stages){
            if (stage.type == ShaderStageType::FRAGMENT)
                return &stage;
        }
        return nullptr;
    }

    bool hasBakedTexture(const LimitsCompiled& compiled){
        ShaderData data = compiled.data;
        return data.getTextureIndexByName("u_bakedLighting").first >= 0;
    }

    // the GLES3 fragment stage within 16 textures, 16 samplers over both stages and 224 vectors
    void expectWithinGles3(const LimitsCompiled& compiled){
        const ShaderStage* fragment = limitsFragmentOf(compiled.data);
        ASSERT_NE(fragment, nullptr) << compiled.name;
        size_t vectors = 0;
        for (const ShaderUniformBlock& block : fragment->uniformblocks)
            vectors += (block.sizeBytes + 15) / 16;
        size_t samplers = 0;
        for (const ShaderStage& stage : compiled.data.stages)
            samplers += stage.samplers.size();
        EXPECT_LE(fragment->textures.size(), 16u) << compiled.name;
        EXPECT_LE(samplers, 16u) << compiled.name;
        EXPECT_LE(vectors, 224u) << compiled.name;
        EXPECT_LE(fragment->uniformblocks.size(), 8u) << compiled.name;
        std::printf("[baked-gles] %s: %zu textures, %zu samplers (both stages), %zu uniform vectors in %zu blocks, baked lighting %s\n",
                    compiled.name.c_str(), fragment->textures.size(), samplers, vectors, fragment->uniformblocks.size(),
                    hasBakedTexture(compiled) ? "on" : "left out");
    }

}

// R54: a baked receiver's Lit keeps its array texture on GLES3 at one texture and one sampler more
// than without it, and Vulkan builds the same program
// docs/specs/baked-probes-and-indirect.md R40 (review: the backends): the baked receiver Lit variant
// (masks, bounce and its colour layer, the indirect read, IBL with the clearcoat and sheen lobes) and the
// same without a bake compile for every backend's language, the cross-compiled ones included
TEST(ShaderVariantLimitsTest, BakedLitCompilesForEveryBackend){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const LimitsCase baked = heavyBakedLit(8, {"PBR_CLEARCOAT", "PBR_SHEEN"});
    LimitsCase plain = baked;
    plain.properties &= ~ShaderPool::getBakedLightingMask();
    const uint16_t customId = ShaderPool::registerCustomShader(baked.reference);
    const CustomShaderSources sources = ShaderVariantCompiler::resolveCustomShaderSources(baked.reference, nullptr);
    ASSERT_TRUE(sources.valid) << sources.error;
    int compiled = 0;
    for (ShaderBackend backend : {ShaderBackend::GLCore, ShaderBackend::GLES3, ShaderBackend::D3D11, ShaderBackend::MetalMacOS,
                                  ShaderBackend::MetalIOS, ShaderBackend::Vulkan}){
        // (a platform's compiler builds only some languages: HLSL on Windows, MSL on Apple; this
        // runs there too, and a language the build has none for is said and left out)
        ShaderData without;
        std::string error, log;
        const bool plainOk = ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, plain.properties, customId), backend, &sources,
                                                            without, &error, &log);
        // (the variant without a bake is main's: when it does not build here, this build has no
        // compiler for the language)
        if (!plainOk){
            std::printf("[backends] %s: no compiler in this build (%s)\n", ShaderPool::getShaderLangStr(backend).c_str(), error.c_str());
            continue;
        }
        ShaderData withBake;
        EXPECT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, baked.properties, customId), backend, &sources,
                                                   withBake, &error, &log))
            << ShaderPool::getShaderLangStr(backend) << ": " << error << log;
        std::printf("[backends] %s: the baked receiver variant compiled\n", ShaderPool::getShaderLangStr(backend).c_str());
        compiled++;
    }
    EXPECT_GE(compiled, 3) << "at least GL, GLES3 and Vulkan";
}

TEST(ShaderVariantLimitsTest, BakedLitFitsGles3Units){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const LimitsCase baked = heavyBakedLit(8);
    ASSERT_EQ(ShaderPool::getBakedLighting(baked.properties), ShaderPool::BakedLighting::MASKS_AND_BOUNCE);
    LimitsCase plain = baked;
    plain.properties &= ~ShaderPool::getBakedLightingMask();

    const LimitsCompiled withBake = limitsCompile(baked, ShaderBackend::GLES3);
    const LimitsCompiled without = limitsCompile(plain, ShaderBackend::GLES3);
    EXPECT_TRUE(hasBakedTexture(withBake)) << withBake.log;
    EXPECT_EQ(withBake.log.find(ShaderVariantCompiler::BAKED_LIGHTING_LEFT_OUT), std::string::npos) << withBake.log;
    expectWithinGles3(withBake);
    // what the bake adds: its one texture and one sampler (a fallback the variant then takes, PCSS's
    // raw view, only removes)
    const ShaderStage* a = limitsFragmentOf(withBake.data);
    const ShaderStage* b = limitsFragmentOf(without.data);
    ASSERT_TRUE(a && b);
    std::vector<std::string> added;
    for (const ShaderTexture& texture : a->textures){
        bool before = false;
        for (const ShaderTexture& other : b->textures)
            before = before || other.name == texture.name;
        if (!before)
            added.push_back(texture.name);
    }
    for (const ShaderSampler& sampler : a->samplers){
        bool before = false;
        for (const ShaderSampler& other : b->samplers)
            before = before || other.name == sampler.name;
        if (!before)
            added.push_back(sampler.name);
    }
    ASSERT_EQ(added.size(), 2u) << withBake.name;
    EXPECT_EQ(added[0], "u_bakedLighting");
    EXPECT_NE(added[1].find("bakedLighting"), std::string::npos) << added[1];
    const LimitsCompiled vulkan = limitsCompile(heavyBakedLit(16), ShaderBackend::Vulkan);
    EXPECT_TRUE(hasBakedTexture(vulkan)) << vulkan.log;
}

namespace {

    // the textures and samplers a variant declares, by name: the fragment stage's textures, then
    // the samplers of both stages (sokol's 16 are shared)
    std::string limitsResources(const LimitsCompiled& compiled){
        std::string textures;
        std::string samplers;
        for (const ShaderStage& stage : compiled.data.stages){
            if (stage.type == ShaderStageType::FRAGMENT){
                for (const ShaderTexture& texture : stage.textures)
                    textures += (textures.empty() ? "" : " ") + texture.name;
            }
            for (const ShaderSampler& sampler : stage.samplers)
                samplers += (samplers.empty() ? "" : " ") + sampler.name;
        }
        return "textures [" + textures + "] samplers [" + samplers + "]";
    }

    // the fallbacks the build took, in the chain's order (ShaderVariantCompiler::compile)
    std::string limitsFallbacks(const LimitsCompiled& compiled){
        std::string out;
        for (const char* marker : {ShaderVariantCompiler::LIGHT_RECORDS_TAKEN, ShaderVariantCompiler::PCSS_LEFT_OUT,
                                   ShaderVariantCompiler::SPOT_MASKS_LEFT_OUT, ShaderVariantCompiler::SHADOWS_2D_LEFT_OUT,
                                   ShaderVariantCompiler::LIGHT_PROFILES_LEFT_OUT, ShaderVariantCompiler::BAKED_LIGHTING_LEFT_OUT}){
            if (compiled.log.find(marker) != std::string::npos)
                out += std::string(out.empty() ? "" : ", ") + marker;
        }
        return out.empty() ? "none" : out;
    }

    // whether the variant samples what its baked field asks for (masks, else the depth tiles)
    bool hasBakedResource(const LimitsCompiled& compiled, uint64_t properties){
        ShaderData data = compiled.data;
        if (ShaderPool::getBakedLighting(properties) == ShaderPool::BakedLighting::DEPTH_TILES)
            return data.getTextureIndexByName("u_bakedDepth").first >= 0 && data.getTextureIndexByName("u_bakedLighting").first < 0;
        return data.getTextureIndexByName("u_bakedLighting").first >= 0 && data.getTextureIndexByName("u_bakedDepth").first < 0;
    }

    enum class LimitsLights { PER_OBJECT_4, PER_OBJECT_8, PER_OBJECT_16, TILED };

    // The variants a scene can give a lit mesh in one light form, each with every baked field (1 on a
    // mesh that is not a receiver, 2 and 3 on a receiver) with and without 'Lpt': shadows off, on
    // with the Low and Medium tiers' grid, on with the High and Ultra filters and capsule and contact
    // shadows; an untextured material with vertex colours (the lighting room's) and one with every
    // core map; a bare scene and one with every scene feature that takes a fragment texture (IBL,
    // reflection probes, SSAO, the post colour, fog, Area Lights, IES Profiles). Lit Quality High
    // throughout (its LTC table with Area Lights). Each must keep its baked texture on GLES3; what does
    // not is listed with its resources and fallbacks.
    void limitsMatrix(LimitsLights form){
        ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
        std::vector<std::string> failures;
        size_t compiled = 0;
        size_t records = 0;
        size_t pcssLeftOut = 0;
        size_t profilesLeftOut = 0;
        for (int shadows = 0; shadows < 3; shadows++){
            for (int textured = 0; textured < 2; textured++){
                for (int sceneFeatures = 0; sceneFeatures < 2; sceneFeatures++){
                    for (int field = 1; field <= 3; field++){
                        for (int patterns = 0; patterns < 2; patterns++){
                            // (both UV sets: a receiver's lightmap coordinate is the second)
                            SubmeshShaderInputs inputs;
                            inputs.normal = true;
                            inputs.texCoord1 = true;
                            inputs.texCoord2 = true;
                            if (textured){
                                inputs.tangent = true;
                                inputs.baseColorTexture = true;
                                inputs.metallicRoughnessTexture = true;
                                inputs.normalTexture = true;
                                inputs.occlusionTexture = true;
                                inputs.emissiveTexture = true;
                            }else{
                                inputs.vertexColor4 = true;
                            }
                            inputs.bakedLighting = field >= 2 ? (uint8_t)field : 0;
                            MeshShaderEnvironment environment;
                            environment.lights = true;
                            environment.lightCapacity = form == LimitsLights::PER_OBJECT_4 ? 4 : (form == LimitsLights::PER_OBJECT_8 ? 8 : 16);
                            environment.tiledLights = form == LimitsLights::TILED;
                            environment.shadows = shadows > 0;
                            environment.shadowsHQ = shadows == 2;
                            environment.capsuleShadows = shadows == 2;
                            environment.contactShadows = shadows == 2;
                            environment.litQualityHigh = true;
                            environment.bakedDepthTiles = true;
                            environment.lightPatterns = patterns != 0;
                            if (sceneFeatures){
                                environment.ibl = true;
                                environment.reflectionProbes = true;
                                environment.ssao = true;
                                environment.postColor = true;
                                environment.fog = true;
                                environment.areaLights = true;
                                environment.iesProfiles = true;
                            }
                            const SubmeshShaderVariant variant = RenderSystem::getSubmeshShaderVariant(environment, inputs);
                            LimitsCase limitsCase;
                            limitsCase.properties = variant.properties;
                            if (!variant.litDefines.empty())
                                limitsCase.reference = ShaderReference::withFeatures(ShaderReference::BUILTIN_LIT, variant.litDefines);
                            EXPECT_EQ((int)ShaderPool::getBakedLighting(variant.properties), field) << ShaderPool::getShaderStr(ShaderType::MESH, variant.properties);
                            EXPECT_EQ((variant.properties & ShaderPool::getLightPatternsProperty()) != 0, patterns != 0);
                            const LimitsCompiled build = limitsCompile(limitsCase, ShaderBackend::GLES3);
                            compiled++;
                            records += build.log.find(ShaderVariantCompiler::LIGHT_RECORDS_TAKEN) != std::string::npos ? 1 : 0;
                            pcssLeftOut += build.log.find(ShaderVariantCompiler::PCSS_LEFT_OUT) != std::string::npos ? 1 : 0;
                            profilesLeftOut += build.log.find(ShaderVariantCompiler::LIGHT_PROFILES_LEFT_OUT) != std::string::npos ? 1 : 0;
                            if (!hasBakedResource(build, variant.properties) ||
                                    build.log.find(ShaderVariantCompiler::BAKED_LIGHTING_LEFT_OUT) != std::string::npos)
                                failures.push_back(build.name + ": " + limitsResources(build) + ", fallbacks " + limitsFallbacks(build));
                            expectWithinGles3(build);
                        }
                    }
                }
            }
        }
        std::printf("[baked-matrix] %d: %zu variants on GLES3, %zu in the records form, %zu without PCSS's raw view, "
                    "%zu without the light profiles, %zu without baked lighting\n",
                    (int)form, compiled, records, pcssLeftOut, profilesLeftOut, failures.size());
        std::string listed;
        for (const std::string& failure : failures)
            listed += "\n  " + failure;
        EXPECT_TRUE(failures.empty()) << failures.size() << " variants left their baked lighting out on GLES3:" << listed;
    }

}

// R54, R55: every combination a scene gives a lit mesh keeps its baked lighting on GLES3 and WebGL2
// (16 fragment textures, 16 samplers, 224 vectors); only extension maps with IES Profiles do not
// (FallbackDropsBakedLightingLast)
TEST(ShaderVariantLimitsSlow, BakedLitFitsGles3PerObject4){
    limitsMatrix(LimitsLights::PER_OBJECT_4);
}

TEST(ShaderVariantLimitsSlow, BakedLitFitsGles3PerObject8){
    limitsMatrix(LimitsLights::PER_OBJECT_8);
}

TEST(ShaderVariantLimitsSlow, BakedLitFitsGles3PerObject16){
    limitsMatrix(LimitsLights::PER_OBJECT_16);
}

TEST(ShaderVariantLimitsSlow, BakedLitFitsGles3Tiled){
    limitsMatrix(LimitsLights::TILED);
}

// The lighting room's Lit on the web player (Device Tier Low: Per Object lights, the grid filter, Lit
// Quality High; untextured, vertex colours): 'mesh_lit_Lq_PucShwNorVc4' with each baked field keeps
// its baked texture on GLES3, with its own name (the web player named all four alike, and warned of a
// stand-in: RenderSystem's meshStandIn)
TEST(ShaderVariantLimitsTest, LightingRoomVariantKeepsItsBakedLighting){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const char* suffixes[] = {"Bk1", "Bk2", "Bk1Bk2"};
    for (int field = 1; field <= 3; field++){
        // (its UV sets name no bit: the material has no map)
        SubmeshShaderInputs inputs;
        inputs.normal = true;
        inputs.texCoord1 = true;
        inputs.texCoord2 = true;
        inputs.vertexColor4 = true;
        inputs.bakedLighting = field >= 2 ? (uint8_t)field : 0;
        MeshShaderEnvironment environment;
        environment.lights = true;
        environment.shadows = true;
        environment.litQualityHigh = true;
        environment.bakedDepthTiles = true;
        const SubmeshShaderVariant variant = RenderSystem::getSubmeshShaderVariant(environment, inputs);
        LimitsCase limitsCase;
        limitsCase.properties = variant.properties;
        limitsCase.reference = ShaderReference::withFeatures(ShaderReference::BUILTIN_LIT, variant.litDefines);
        const uint16_t customId = ShaderPool::registerCustomShader(limitsCase.reference);
        EXPECT_EQ(ShaderPool::getShaderStr(ShaderType::MESH, variant.properties, customId),
                  std::string("mesh_lit_Lq_PucShwNorVc4") + suffixes[field - 1]);
        const LimitsCompiled build = limitsCompile(limitsCase, ShaderBackend::GLES3);
        std::printf("[baked-room] %s: %s, fallbacks %s\n", build.name.c_str(), limitsResources(build).c_str(), limitsFallbacks(build).c_str());
        EXPECT_TRUE(hasBakedResource(build, variant.properties)) << build.name << ": " << limitsResources(build) << "\n" << build.log;
        EXPECT_EQ(build.log.find(ShaderVariantCompiler::BAKED_LIGHTING_LEFT_OUT), std::string::npos) << build.log;
        expectWithinGles3(build);
        ShaderData data = build.data;
        EXPECT_EQ(RenderSystem::describeLeftOutLighting(variant.properties, data), "") << build.name;
    }
}

// R55: a variant past the bind limits gives up PCSS's raw view and the light profiles first, and its
// baked lighting only last; built without it, it is within the limits and says so
TEST(ShaderVariantLimitsTest, FallbackDropsBakedLightingLast){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    // three extension maps (the most a variant binds) and IES Profiles
    const LimitsCase heaviest = heavyBakedLit(8, {"PBR_CLEARCOAT", "PBR_CLEARCOAT_MAP", "PBR_SHEEN", "PBR_SHEEN_MAP",
                                                         "PBR_SPECULAR", "PBR_SPECULAR_MAP", MaterialPbr::IES_DEFINE});
    const LimitsCompiled compiled = limitsCompile(heaviest, ShaderBackend::GLES3);
    const size_t pcss = compiled.log.find(ShaderVariantCompiler::PCSS_LEFT_OUT);
    const size_t profiles = compiled.log.find(ShaderVariantCompiler::LIGHT_PROFILES_LEFT_OUT);
    const size_t baked = compiled.log.find(ShaderVariantCompiler::BAKED_LIGHTING_LEFT_OUT);
    ASSERT_NE(baked, std::string::npos) << compiled.log;
    EXPECT_NE(pcss, std::string::npos) << compiled.log;
    EXPECT_NE(profiles, std::string::npos) << compiled.log;
    EXPECT_LT(pcss, baked);
    EXPECT_LT(profiles, baked);
    EXPECT_FALSE(hasBakedTexture(compiled));
    expectWithinGles3(compiled);
    // what the renderer says of it (the variant_without_baked_lighting finding names the material)
    ShaderData data = compiled.data;
    EXPECT_NE(RenderSystem::describeLeftOutLighting(heaviest.properties, data).find("no baked lighting"), std::string::npos);
}

}  // namespace ShaderVariantLimitsTest_cpp
