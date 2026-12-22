// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S105 in the variants a build ships (docs/specs/S105-baked-dynamic-lighting.md R87, AC24): the scene's
// .lightbake decides its receivers' mask variants, the other lit meshes' depth tile variants and the
// fog's baked variants, also when the editor has not loaded that bake (a closed scene); a patterned
// light brings 'Lpt'; a scene without either ships none of them (R58).

#include "shader/ShaderVariantCollector.h"

#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "lighting/BakedLightingData.h"
#include "lighting/BakedLightingRuntime.h"
#include "model/MeshAsset.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "object/Primitive.h"
#include "object/environment/Fog.h"
#include "pool/ShaderPool.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"

#include "TempDir.h"

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include <set>
#include <string>

namespace BakedLightingVariantsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    class BakedLightingVariants : public ::testing::Test {
    protected:
        static void SetUpTestSuite(){
            editor::test::ensureEngine();
        }
    };

    // a 2 x 2 quad with both UV sets and normals (and white vertex colours with `colors`)
    void bakedVariantsQuad(Scene& scene, Mesh& quad, bool colors = false){
        MeshComponent& mesh = quad.getComponent<MeshComponent>();
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD2, 2);
        mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        if (colors)
            mesh.buffer.addAttribute(AttributeType::COLOR, 4);
        const float corners[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
        for (const auto& corner : corners){
            mesh.buffer.addVector3(AttributeType::POSITION, Vector3(corner[0], 0.0f, corner[1]));
            mesh.buffer.addVector2(AttributeType::TEXCOORD1, Vector2((corner[0] + 1.0f) * 0.5f, (corner[1] + 1.0f) * 0.5f));
            mesh.buffer.addVector2(AttributeType::TEXCOORD2, Vector2((corner[0] + 1.0f) * 0.5f, (corner[1] + 1.0f) * 0.5f));
            mesh.buffer.addVector3(AttributeType::NORMAL, Vector3(0.0f, 1.0f, 0.0f));
            if (colors)
                mesh.buffer.addVector4(AttributeType::COLOR, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
        }
        const std::vector<uint16_t> indices = {0, 3, 2, 0, 2, 1};
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), indices.size(), (char*)indices.data(), sizeof(uint16_t));
        scene.getSystem<MeshSystem>()->calculateMeshAABB(mesh);
    }

    struct BakedVariantCounts {
        size_t masks = 0;        // MESH keys with the masks field (2 or 3)
        size_t depthTiles = 0;   // with field 1
        size_t patterns = 0;     // with 'Lpt'
        bool fogTiles = false;   // VOLUMETRIC_FOG 'Btl'
        std::string names;
        std::set<uint64_t> mesh; // the MESH keys' properties
    };

    BakedVariantCounts bakedVariantsCollect(Scene& scene){
        ShaderVariantContent content;
        content.registry = &scene;
        content.entities = scene.getEntityList();
        std::set<ShaderKey> keys;
        ShaderVariantCollector::collectScene(&scene, content, {}, keys);
        BakedVariantCounts out;
        for (ShaderKey key : keys){
            const uint64_t properties = ShaderPool::getPropertiesFromKey(key);
            const ShaderType type = ShaderPool::getShaderTypeFromKey(key);
            if (type == ShaderType::VOLUMETRIC_FOG && (properties & 2u))
                out.fogTiles = true;
            if (type != ShaderType::MESH)
                continue;
            out.names += " " + ShaderPool::getShaderStr(ShaderType::MESH, properties, 0);
            out.mesh.insert(properties);
            const ShaderPool::BakedLighting field = ShaderPool::getBakedLighting(properties);
            out.masks += field >= ShaderPool::BakedLighting::MASKS ? 1 : 0;
            out.depthTiles += field == ShaderPool::BakedLighting::DEPTH_TILES ? 1 : 0;
            out.patterns += (properties & ShaderPool::getLightPatternsProperty()) ? 1 : 0;
        }
        return out;
    }

}

// R87: the bake's file alone (the editor holds no data for the scene) lists the receiver's masks,
// the other lit mesh's depth tiles and the fog's baked variants
TEST_F(BakedLightingVariants, BakeFileListsItsVariants){
    Scene scene;
    Mesh floor(&scene);
    bakedVariantsQuad(scene, floor);
    Primitive box(&scene);
    box.createBox(1.0f, 1.0f, 1.0f);
    Light light(&scene);
    light.setType(LightType::POINT);
    light.getComponent<LightComponent>().bakeMode = LightBakeMode::MIXED;
    Fog fog(&scene);
    fog.setType(FogType::HEIGHT);
    fog.setVolumetric(true);
    fog.setLightShafts(true);

    const BakedVariantCounts before = bakedVariantsCollect(scene);
    EXPECT_EQ(before.masks + before.depthTiles + before.patterns, 0u) << "R58: no bake, no baked variant:" << before.names;
    EXPECT_FALSE(before.fogTiles);

    BakedLightingData data;
    data.pageSize = 16;
    data.pageCount = 1;
    data.maskLayersPerPage = 1;
    data.layers.assign(16 * 16 * 4, 255);
    BakedLight baked;
    baked.entity = light.getEntity();
    baked.range = 10.0f;
    baked.maskChannel = 0;
    baked.depthTile = 0;
    data.lights.push_back(baked);
    BakedReceiver receiver;
    receiver.entity = floor.getEntity();
    receiver.size = 8;
    receiver.lights = {{0, 255}};
    data.receivers.push_back(receiver);
    data.depthTileSize = 32;
    data.depthAtlasSize = 34;
    data.depth.assign(34 * 34, 0x3C00);
    jasperengine::test::TempDir dir;
    const std::filesystem::path file = dir.file("Main.lightbake");
    std::string error;
    ASSERT_TRUE(bakedlighting::writeFile(file, data, bakedlighting::FileForm::Player, nullptr, error)) << error;
    scene.setBakedLighting(AssetRef(file.generic_string()));
    ASSERT_TRUE(scene.findBakedLightingRuntime() == nullptr || !scene.findBakedLightingRuntime()->hasData());

    const BakedVariantCounts after = bakedVariantsCollect(scene);
    EXPECT_GT(after.masks, 0u) << after.names;
    EXPECT_GT(after.depthTiles, 0u) << after.names;
    EXPECT_TRUE(after.fogTiles);
}

// R43: a patterned point or spot light ships 'Lpt' on the pixel-lit variants
TEST_F(BakedLightingVariants, PatternShipsLpt){
    Scene scene;
    Primitive box(&scene);
    box.createBox(1.0f, 1.0f, 1.0f);
    Light light(&scene);
    light.setType(LightType::POINT);
    EXPECT_EQ(bakedVariantsCollect(scene).patterns, 0u);
    light.getComponent<LightComponent>().pattern = LightPattern::ROTOR;
    EXPECT_GT(bakedVariantsCollect(scene).patterns, 0u);
}

// R38, R43, R87: each draw of a baked scene finds its variant in the build's list. The receiver's
// masks (field 2 without bounce light, 3 with it), the depth tiles (field 1) of a lit mesh that is
// not a receiver, also one whose geometry is a .mesh asset the scene has not read (a closed scene, as
// a build reads it), each with 'Lpt' under a patterned light, and the fog's 'Btl'
TEST_F(BakedLightingVariants, EveryBakedDrawShipsItsVariant){
    jasperengine::test::TempDir dir;
    for (int bounce = 0; bounce < 2; bounce++){
        Scene scene;
        Mesh floor(&scene);
        bakedVariantsQuad(scene, floor);
        // the moving object: vertex colours, which nothing else here has, so its keys are its own
        Mesh ball(&scene);
        bakedVariantsQuad(scene, ball, true);
        MeshComponent& ballMesh = ball.getComponent<MeshComponent>();
        const std::filesystem::path ballFile = dir.file("Ball.mesh");
        std::string error;
        ASSERT_TRUE(MeshAsset::save(ballFile, ballMesh, &error)) << error;
        ballMesh.buffer.clear();
        ballMesh.indices.clear();
        ballMesh.meshAsset = AssetRef(ballFile.generic_string());
        Light light(&scene);
        light.setType(LightType::POINT);
        light.getComponent<LightComponent>().bakeMode = LightBakeMode::MIXED;
        light.getComponent<LightComponent>().pattern = LightPattern::ROTOR;
        Fog fog(&scene);
        fog.setType(FogType::HEIGHT);
        fog.setVolumetric(true);
        fog.setLightShafts(true);

        BakedLightingData data;
        data.pageSize = 16;
        data.pageCount = 1;
        data.maskLayersPerPage = 1;
        data.bounceLayersPerPage = bounce;
        data.layers.assign((size_t)data.layerCount() * 16 * 16 * 4, 255);
        BakedLight baked;
        baked.entity = light.getEntity();
        baked.range = 10.0f;
        baked.maskChannel = 0;
        baked.bounceChannel = bounce ? 0 : -1;
        baked.depthTile = 0;
        data.lights.push_back(baked);
        BakedReceiver receiver;
        receiver.entity = floor.getEntity();
        receiver.size = 8;
        receiver.lights = {{0, 255}};
        data.receivers.push_back(receiver);
        data.depthTileSize = 32;
        data.depthAtlasSize = 34;
        data.depth.assign(34 * 34, 0x3C00);
        const std::filesystem::path file = dir.file(bounce ? "Bounce.lightbake" : "Masks.lightbake");
        ASSERT_TRUE(bakedlighting::writeFile(file, data, bakedlighting::FileForm::Player, nullptr, error)) << error;
        scene.setBakedLighting(AssetRef(file.generic_string()));

        const BakedVariantCounts keys = bakedVariantsCollect(scene);
        const uint64_t vc4 = shaderPropertyBit(10);
        const uint64_t lpt = ShaderPool::getLightPatternsProperty();
        const ShaderPool::BakedLighting maskField = bounce ? ShaderPool::BakedLighting::MASKS_AND_BOUNCE : ShaderPool::BakedLighting::MASKS;
        bool receiverKey = false, receiverOther = false, ballKey = false, ballOther = false;
        for (uint64_t properties : keys.mesh){
            const ShaderPool::BakedLighting field = ShaderPool::getBakedLighting(properties);
            if (!(properties & shaderPropertyBit(3)))
                continue;   // not pixel-lit: nothing baked
            EXPECT_NE(properties & lpt, 0u) << "a pixel-lit variant without the pattern: " << ShaderPool::getShaderStr(ShaderType::MESH, properties);
            if (properties & vc4){
                ballKey = ballKey || field == ShaderPool::BakedLighting::DEPTH_TILES;
                ballOther = ballOther || field != ShaderPool::BakedLighting::DEPTH_TILES;
            }else{
                receiverKey = receiverKey || field == maskField;
                receiverOther = receiverOther || (field != maskField && field != ShaderPool::BakedLighting::NONE);
            }
        }
        EXPECT_TRUE(receiverKey) << "bounce " << bounce << ":" << keys.names;
        EXPECT_FALSE(receiverOther) << "bounce " << bounce << ":" << keys.names;
        EXPECT_TRUE(ballKey) << "the .mesh asset's depth tile variant, bounce " << bounce << ":" << keys.names;
        EXPECT_FALSE(ballOther) << "bounce " << bounce << ":" << keys.names;
        EXPECT_TRUE(keys.fogTiles);
    }
}

}  // namespace BakedLightingVariantsTest_cpp
