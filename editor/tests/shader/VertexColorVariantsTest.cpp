// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/V1-vertex-colors.md R16: an export's shader list holds the four-value colour stream
// variant ('Vc4') of the submeshes a Vertex Colors component paints, so a game does not build it at
// runtime; a mesh without the component ships none. A colour stream used as an occlusion
// mask also reaches the SSR G-buffer, with the same channels the Lit program reads.

#include "shader/ShaderVariantCollector.h"

#include "Scene.h"
#include "component/InstancedMeshComponent.h"
#include "component/MeshComponent.h"
#include "component/VertexColorsComponent.h"
#include "object/Mesh.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderManifest.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "texture/MaterialPbr.h"

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include <set>
#include <string>
#include <vector>

namespace VertexColorVariantsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    class VertexColorVariants : public ::testing::Test {
    protected:
        static void SetUpTestSuite(){
            editor::test::ensureEngine();
        }
    };

    // a quad with positions and normals only: no colour of its own
    void buildQuad(Scene& scene, Mesh& quad){
        MeshComponent& mesh = quad.getComponent<MeshComponent>();
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        Attribute* position = mesh.buffer.getAttribute(AttributeType::POSITION);
        Attribute* normal = mesh.buffer.getAttribute(AttributeType::NORMAL);
        const Vector3 corners[4] = {Vector3(-1, -1, 0), Vector3(1, -1, 0), Vector3(1, 1, 0), Vector3(-1, 1, 0)};
        for (const Vector3& corner : corners){
            mesh.buffer.addVector3(position, corner);
            mesh.buffer.addVector3(normal, Vector3(0, 0, 1));
        }
        const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), 6, (char*)indices, sizeof(uint16_t));
        scene.getSystem<MeshSystem>()->calculateMeshAABB(mesh);
    }

    // the MESH variant names of a scene's export that draw a colour stream of four values
    std::set<std::string> vc4Variants(Scene& scene, size_t& meshKeys){
        ShaderVariantContent content;
        content.registry = &scene;
        content.entities = scene.getEntityList();
        std::set<ShaderKey> keys;
        ShaderVariantCollector::collectScene(&scene, content, {}, keys);
        std::set<std::string> names;
        meshKeys = 0;
        for (ShaderKey key : keys){
            if (ShaderPool::getShaderTypeFromKey(key) != ShaderType::MESH)
                continue;
            meshKeys++;
            const std::string name = ShaderPool::getShaderStr(ShaderType::MESH, ShaderPool::getPropertiesFromKey(key), 0);
            if (name.find("Vc4") != std::string::npos)
                names.insert(name);
        }
        return names;
    }

}

TEST_F(VertexColorVariants, PaintedSubmeshesShipTheColourStreamVariant){
    Scene scene;
    Mesh quad(&scene);
    buildQuad(scene, quad);

    size_t plainKeys = 0;
    EXPECT_TRUE(vc4Variants(scene, plainKeys).empty()) << "a mesh without colours and without the component draws none";
    ASSERT_GT(plainKeys, 0u);

    scene.addComponent<VertexColorsComponent>(quad.getEntity(), VertexColorsComponent());
    size_t paintedKeys = 0;
    const std::set<std::string> painted = vc4Variants(scene, paintedKeys);
    EXPECT_FALSE(painted.empty()) << "R16: the Vc4 variant of the painted submesh";
    EXPECT_EQ(paintedKeys, plainKeys + painted.size()) << "the plain variants stay (the component can be off at runtime)";
}

namespace {

    // Both draw paths upload a prefix ending with this vec4. An offset change can
    // read the wrong channels even when the program builds and its block is present.
    void expectOcclusionBlock(ShaderData& data, const char* block, const char* member, unsigned int offset) {
        unsigned int bytes = 0;
        const auto* members = data.getUniformBlockMembers(block, bytes);
        ASSERT_NE(members, nullptr) << block;
        ASSERT_FALSE(members->empty());
        EXPECT_EQ(bytes, offset + 16);
        EXPECT_EQ(ShaderData::getUniformShortName(members->back().name), member);
        EXPECT_EQ(members->back().offset, offset);
        EXPECT_EQ(members->back().type, ShaderUniformType::FLOAT4);
    }

}

TEST_F(VertexColorVariants, VertexOcclusionReachesTheGBufferOnEveryBackend) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    EXPECT_EQ(ShaderPool::getGBufferVertexOcclusionProperty(), shaderPropertyBit(29));
    for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
        SCOPED_TRACE(ShaderPool::getShaderLangStr(backend));
        for (const char* spec : {"gbuffer:Nor,Vc3,Vao", "gbuffer:Nor,Vc4,Vao",
                                "gbuffer:Nor,Vc3,Vao,Bct,Mrt,Occ,Uv2,Sto", "gbuffer:Nor,Vc4,Vao,Bct,Mrt,Occ,Uv2,Sto,Ist",
                                "gbuffer:Nor,Vc4,Ltc", "gbuffer:Nor,Vc3,Ist,Cin,Wnd", "gbuffer:Nor,Vc3,Ist,Cin,Wnd,Vao"}) {
            SCOPED_TRACE(spec);
            ShaderKey key;
            ShaderData data;
            std::string error, log;
            ASSERT_TRUE(ShaderPool::parseShaderSpec(spec, key, &error)) << error;
            ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, nullptr, data, &error, &log)) << error << "\n" << log;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "");
            EXPECT_GE(data.getAttrIndexByName("a_color"), 0);
            const bool vertexOcclusion = (key.properties & ShaderPool::getGBufferVertexOcclusionProperty()) != 0;
            const bool compact = (key.properties & ShaderPool::getFoliageProperties(ShaderType::GBUFFER, true, false, false)) != 0;
            EXPECT_EQ(data.getAttrIndexByName("i_color") >= 0, vertexOcclusion && !compact && (key.properties & shaderPropertyBit(7)));
            EXPECT_EQ(data.getAttrIndexByName("i_packed3") >= 0, compact);
            if (compact && vertexOcclusion) {
                EXPECT_GE(data.getAttrIndexByName("i_packed2"), 0);
            }
            EXPECT_EQ(data.getTextureIndexByName("u_occlusionTexture").first >= 0, (key.properties & shaderPropertyBit(16)) != 0);
            if (vertexOcclusion)
                expectOcclusionBlock(data, "u_fs_gbufferMaterial", "texCoordSets", 48);
            else
                expectOcclusionBlock(data, "u_fs_gbufferMaterial", "baseColorFactor", 16);
        }
    }
}

// Wind reads phase and bend from the compact stream. Vertex AO also needs the tint
// in i_packed2, whereas expanded instances supply a separate i_color attribute.
TEST_F(VertexColorVariants, CompactWindAndVertexOcclusionShareTheInstanceStream) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    MeshComponent mesh;
    Submesh& submesh = mesh.submeshes[0];
    submesh.hasNormal = true;
    submesh.hasVertexColor4 = true;
    auto& channels = submesh.material.pbr.edit().vertexColor;
    channels.use = VertexColorUse::MASKS;
    channels.a = VertexColorTarget::OCCLUSION;
    InstancedMeshComponent instances;
    instances.foliage = true;
    instances.foliageWind = true;
    instances.foliageExpanded = true;
    EXPECT_FALSE(RenderSystem::getSubmeshShaderInputs(mesh, submesh, nullptr, &instances, false).foliageWind);
    instances.foliageExpanded = false;
    const auto inputs = RenderSystem::getSubmeshShaderInputs(mesh, submesh, nullptr, &instances, false);
    ASSERT_TRUE(inputs.instanced && inputs.compactInstance && inputs.foliageWind);
    MeshShaderEnvironment environment;
    environment.lights = environment.ssao = environment.ssr = environment.cavityNormals = true;
    const auto variant = RenderSystem::getSubmeshShaderVariant(environment, inputs);
    ASSERT_NE(variant.gbufferProperties & ShaderPool::getGBufferVertexOcclusionProperty(), 0u);
    const auto reference = ShaderReference::withFeatures(ShaderReference::BUILTIN_LIT, variant.litDefines);
    const auto sources = ShaderVariantCompiler::resolveCustomShaderSources(reference, nullptr);
    ASSERT_TRUE(sources.valid) << sources.error;
    const ShaderKey keys[] = {
        ShaderPool::getShaderKey(ShaderType::MESH, variant.properties, ShaderPool::registerCustomShader(reference)),
        ShaderPool::getShaderKey(ShaderType::DEPTH, variant.depthProperties),
        ShaderPool::getShaderKey(ShaderType::GBUFFER, variant.gbufferProperties),
    };
    for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
        SCOPED_TRACE(ShaderPool::getShaderLangStr(backend));
        for (const ShaderKey& key : keys) {
            const ShaderType type = ShaderPool::getShaderTypeFromKey(key);
            SCOPED_TRACE(ShaderPool::getShaderStr(type, key.properties, key.customId));
            ShaderData data;
            std::string error, log;
            ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, type == ShaderType::MESH ? &sources : nullptr, data, &error, &log))
                << error << "\n" << log;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "");
            EXPECT_GE(data.getUniformBlockIndexByName("u_vs_foliage"), 0);
            EXPECT_EQ(data.getAttrIndex(AttributeType::INSTANCECOLOR), -1);
            EXPECT_EQ(data.getAttrIndex(AttributeType::INSTANCEMATRIXCOL1), -1);
            std::set<int> locations;
            for (AttributeType attr : {AttributeType::POSITION, AttributeType::NORMAL, AttributeType::COLOR,
                                       AttributeType::INSTANCEPACKED0, AttributeType::INSTANCEPACKED1,
                                       AttributeType::INSTANCEPACKED2, AttributeType::INSTANCEPACKED3}) {
                if (attr == AttributeType::INSTANCEPACKED2 && type == ShaderType::DEPTH)
                    continue; // the depth pass reads wind, not tint
                const int location = data.getAttrIndex(attr);
                EXPECT_GE(location, 0) << static_cast<int>(attr);
                EXPECT_TRUE(locations.insert(location).second) << "aliased input at " << location;
            }
            if (type == ShaderType::GBUFFER)
                expectOcclusionBlock(data, "u_fs_gbufferMaterial", "texCoordSets", 48);
        }
    }
}

TEST_F(VertexColorVariants, LitAndSsrReadAmbientOcclusionOnEveryBackend) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    for (ShaderBackend backend : ShaderPool::getShaderBackends()) {
        SCOPED_TRACE(ShaderPool::getShaderLangStr(backend));
        std::string error, log;
        for (bool lobes : {false, true}) {
            std::vector<std::string> defines = {"LIT_VC_OCCLUSION"};
            if (lobes) defines.insert(defines.end(), {"PBR_CLEARCOAT", "PBR_SHEEN"});
            const std::string reference = ShaderReference::withFeatures(ShaderReference::BUILTIN_LIT, defines);
            SCOPED_TRACE(reference);
            const auto sources = ShaderVariantCompiler::resolveCustomShaderSources(reference, nullptr);
            ASSERT_TRUE(sources.valid) << sources.error;
            ShaderKey key;
            const char* spec = lobes ? "mesh:Uv1,Puc,Nor,Vc4,Ibl,Sao,Pcl" : "mesh:Uv1,Puc,Nor,Vc3,Ibl,Sao";
            ASSERT_TRUE(ShaderPool::parseShaderSpec(spec, key, &error, reference)) << error;
            ShaderData data;
            ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, &sources, data, &error, &log)) << error << "\n" << log;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "");
            EXPECT_GE(data.getTextureIndexByName("u_ssaoTexture").first, 0);
            EXPECT_GE(data.getTextureIndexByName("u_lambertianEnvTexture").first, 0);
            // Post colour prepends four vectors to the per-camera block.
            expectOcclusionBlock(data, "u_fs_litFrame", "ssaoViewport", lobes ? 160u : 96u);
        }
        ShaderData composite;
        const ShaderKey key = ShaderPool::getShaderKey(ShaderType::COMPOSITE, 0);
        ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, nullptr, composite, &error, &log)) << error << "\n" << log;
        EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(composite), "");
        EXPECT_GE(composite.getTextureIndexByName("u_ssaoTexture").first, 0);
        EXPECT_GE(composite.getTextureIndexByName("u_occlusionGBufferTexture").first, 0);
    }
}

}  // namespace VertexColorVariantsTest_cpp
