// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The LOD cross-fade variant (MESH bit 40 'Lfd', spec S54 R6, R10, AC6):
// - it compiles for every backend an export targets (GLSL 300 es included) within the resource
//   budget, with exactly its base variant's bindings, so a fading draw keeps the base's uniform
//   and texture slots (lod-crossfade.md §7, the slot risk);
// - an export collects it only for meshes that can fade: with Cross Fade, Mesh LOD or the mesh's
//   Fade Mode off, or on a fork, no fade variant ships (the zero-cost variant list).

#include "shader/ShaderVariantCollector.h"

#include "Scene.h"
#include "component/InstancedMeshComponent.h"
#include "component/MeshComponent.h"
#include "object/Primitive.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderData.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include <set>
#include <string>
#include <vector>

namespace LodFadeVariantsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(LodFadeVariants, CompileForEveryBackendWithTheBaseBindings){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const uint64_t lit = shaderPropertyBit(1) | shaderPropertyBit(3) | shaderPropertyBit(4) | shaderPropertyBit(6) |
                         shaderPropertyBit(12) | shaderPropertyBit(19) | shaderPropertyBit(21);
    const std::vector<uint64_t> bases = {
        shaderPropertyBit(0) | shaderPropertyBit(1),     // unlit, textured
        lit,                                             // lit: lights, shadows, fog, IBL, SSAO
        lit | shaderPropertyBit(18),                     // instanced (the fade from the instance matrix)
        lit | shaderPropertyBit(13),                     // skinned
        lit | shaderPropertyBit(24),                     // alpha mask (a discard already)
    };
    for (ShaderBackend backend : ShaderPool::getShaderBackends()){
        for (uint64_t base : bases){
            const uint64_t fade = base | ShaderPool::getLodFadeProperty();
            const std::string name = ShaderPool::getShaderStr(ShaderType::MESH, fade, 0) + " (" + ShaderPool::getShaderLangStr(backend) + ")";
            ShaderData baseData, fadeData;
            std::string error, log;
            ASSERT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, base), backend, nullptr, baseData, &error, &log))
                << name << " base: " << error << "\n" << log;
            ASSERT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, fade), backend, nullptr, fadeData, &error, &log))
                << name << ": " << error << "\n" << log;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(fadeData), "") << name;
            EXPECT_TRUE(RenderSystem::sameLodFadeBindings(baseData, fadeData)) << name << " binds other slots than its base";
        }
    }
}

// A variant binds as its base when it has the same blocks, textures and samplers at the same slots;
// its texture-sampler pairs are its own GL sampler names (SokolShader binds textures and samplers by
// slot), so the same pairs in another order bind the same, a pair missing or different does not
// (scene-rendering-controls D8: the material channel view samples maps in another order)
TEST(LodFadeVariants, SamplerPairsCompareAsASet){
    auto pair = [](const char* texture, const char* sampler, unsigned int slot){
        ShaderTextureSamplerPair p;
        p.name = std::string(texture) + "_" + sampler;
        p.textureName = texture;
        p.samplerName = sampler;
        p.slot = slot;
        return p;
    };
    ShaderData base;
    base.stages.resize(1);
    base.stages[0].type = ShaderStageType::FRAGMENT;
    base.stages[0].textureSamplerPairs = {pair("u_baseColorTexture", "u_baseColor_smp", 0), pair("u_occlusionTexture", "u_occlusion_smp", 1)};
    ShaderData reordered = base;
    reordered.stages[0].textureSamplerPairs = {pair("u_occlusionTexture", "u_occlusion_smp", 0), pair("u_baseColorTexture", "u_baseColor_smp", 1)};
    EXPECT_TRUE(RenderSystem::sameLodFadeBindings(base, reordered)) << "the same pairs in another order";
    ShaderData other = base;
    other.stages[0].textureSamplerPairs = {pair("u_baseColorTexture", "u_baseColor_smp", 0), pair("u_emissiveTexture", "u_emissive_smp", 1)};
    EXPECT_FALSE(RenderSystem::sameLodFadeBindings(base, other)) << "another pair";
    ShaderData fewer = base;
    fewer.stages[0].textureSamplerPairs.pop_back();
    EXPECT_FALSE(RenderSystem::sameLodFadeBindings(base, fewer)) << "a pair missing";
}

namespace {

    class LodFadeVariantKeys : public ::testing::Test {
    protected:
        static void SetUpTestSuite(){
            editor::test::ensureEngine();
        }
    };

    // the MESH keys of a scene's export, with and without the fade bit. A fading draw is never
    // automatically instanced (S55), so the auto-instanced ('Aui') variants are counted apart:
    // each plain variant a fading draw can use has its fade sibling
    struct MeshKeys {
        size_t plain = 0;
        size_t fade = 0;
        size_t instancedFade = 0;
        size_t autoInstanced = 0;
        size_t autoInstancedFade = 0;
        std::string names;
    };

    MeshKeys lodFadeVariantsCollect(Scene& scene){
        ShaderVariantContent content;
        content.registry = &scene;
        content.entities = scene.getEntityList();
        std::set<ShaderKey> keys;
        ShaderVariantCollector::collectScene(&scene, content, {}, keys);
        MeshKeys out;
        for (ShaderKey key : keys){
            if (ShaderPool::getShaderTypeFromKey(key) != ShaderType::MESH)
                continue;
            const uint64_t properties = ShaderPool::getPropertiesFromKey(key);
            out.names += " " + ShaderPool::getShaderStr(ShaderType::MESH, properties, 0);
            const bool fade = properties & ShaderPool::getLodFadeProperty();
            if (properties & ShaderPool::getAutoInstancingProperty(ShaderType::MESH)){
                (fade ? out.autoInstancedFade : out.autoInstanced)++;
            }else if (fade){
                out.fade++;
                if (properties & shaderPropertyBit(18))
                    out.instancedFade++;
            }else{
                out.plain++;
            }
        }
        return out;
    }
}

TEST_F(LodFadeVariantKeys, OnlyMeshesThatCanFadeShipTheFadeVariant){
    Scene scene;
    scene.setMeshLodEnabled(true);
    scene.setMeshLodCrossFade(true);
    Primitive sphere(&scene);
    sphere.createSphere(1.0f, 24, 12);

    const MeshKeys on = lodFadeVariantsCollect(scene);
    EXPECT_GT(on.plain, 0u);
    EXPECT_EQ(on.fade, on.plain) << "each variant a fading draw can use has its fade sibling:" << on.names;
    EXPECT_EQ(on.autoInstancedFade, 0u) << "a fading draw is never auto-instanced, so no 'Aui' fade variant ships:" << on.names;

    // red control of the rule: every switch off ships none, and the same plain variants
    scene.setMeshLodCrossFade(false);
    MeshKeys off = lodFadeVariantsCollect(scene);
    EXPECT_EQ(off.fade, 0u) << "Cross Fade off";
    EXPECT_EQ(off.plain, on.plain);
    scene.setMeshLodCrossFade(true);

    scene.setMeshLodEnabled(false);
    EXPECT_EQ(lodFadeVariantsCollect(scene).fade, 0u) << "Mesh LOD off";
    scene.setMeshLodEnabled(true);

    sphere.setLodFadeMode(LodFadeMode::NONE);
    EXPECT_EQ(lodFadeVariantsCollect(scene).fade, 0u) << "the mesh's Fade Mode None";
    sphere.setLodFadeMode(LodFadeMode::CROSS_FADE);

    sphere.setLodEnabled(false);
    EXPECT_EQ(lodFadeVariantsCollect(scene).fade, 0u) << "the mesh's LOD off";
    sphere.setLodEnabled(true);

    sphere.setCustomShader("shaders/myMesh");
    EXPECT_EQ(lodFadeVariantsCollect(scene).fade, 0u) << "a fork has no fade variant";
}

TEST_F(LodFadeVariantKeys, AnInstancedMeshShipsItsInstancedFadeVariant){
    Scene scene;
    scene.setMeshLodEnabled(true);
    scene.setMeshLodCrossFade(true);
    Primitive sphere(&scene);
    sphere.createSphere(1.0f, 24, 12);
    scene.addComponent<InstancedMeshComponent>(sphere.getEntity(), {});
    EXPECT_GT(lodFadeVariantsCollect(scene).instancedFade, 0u);
}

}  // namespace LodFadeVariantsTest_cpp
