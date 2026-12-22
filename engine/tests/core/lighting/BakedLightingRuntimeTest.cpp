// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S105's baked lighting at run time without a device (docs/specs/S105-baked-dynamic-lighting.md
// AC4, AC12, AC13): the runtime's entity resolution (R85), its states (R12, R13), R35's guards run
// on change only, the receivers' light lists the selection reads (R23, R32), what the renderer
// packs for each light (R56), the batching rule (R34) and the lightmap coordinate (R34). The bake
// is made by hand here, as the baker would write it (BakedLightingData.h).

#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "lighting/BakedLightingRuntime.h"
#include "lighting/LightProbes.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"
#include "LogCapture.h"

#include "AllocationCounter.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <sstream>
#include <string>

namespace BakedLightingRuntimeTest_cpp {

using namespace jasperengine;

namespace {

    // two Mixed point lights and a receiver mesh with two submeshes: light A reaches both
    // submeshes, light B only the second; a third mesh is no receiver
    struct BakedRoom {
        Scene scene;
        Light lightA{&scene};
        Light lightB{&scene};
        Mesh floor{&scene};
        Mesh other{&scene};
        std::shared_ptr<BakedLightingData> data = std::make_shared<BakedLightingData>();

        BakedRoom(){
            for (Light* light : {&lightA, &lightB}){
                LightComponent& component = light->getComponent<LightComponent>();
                component.type = LightType::POINT;
                component.bakeMode = LightBakeMode::MIXED;
                component.range = 5.0f;
                component.shadowStrength = 0.75f;
            }
            lightA.getComponent<Transform>().worldPosition = Vector3(-1.0f, 2.0f, 0.0f);
            lightB.getComponent<Transform>().worldPosition = Vector3(1.0f, 2.0f, 0.0f);
            floor.getComponent<MeshComponent>().numSubmeshes = 2;
            floor.getComponent<Transform>().modelMatrix = Matrix4::translateMatrix(0.0f, 0.5f, 0.0f);

            data->pageSize = 32;
            data->pageCount = 1;
            data->maskLayersPerPage = 1;
            data->bounceLayersPerPage = 1;
            data->layers.assign((size_t)data->layerCount() * 32 * 32 * 4, 255);
            const Light* lights[2] = {&lightA, &lightB};
            for (int i = 0; i < 2; i++){
                BakedLight light;
                light.entity = lights[i]->getEntity();
                light.position = lights[i]->getComponent<Transform>().worldPosition;
                light.range = 5.0f;
                light.maskChannel = i;
                light.bounceChannel = i == 0 ? 1 : -1;
                light.bounceScale = 0.5f;
                data->lights.push_back(light);
            }
            // submesh 0: 4 x 4 texels, light A at full coverage; submesh 1: 8 x 8, A at 0 and B at 128
            BakedReceiver first;
            first.entity = floor.getEntity();
            first.submesh = 0;
            first.x = 0;
            first.y = 0;
            first.size = 4;
            first.lights = {{0, 255}};
            BakedReceiver second = first;
            second.submesh = 1;
            second.x = 8;
            second.size = 8;
            second.lights = {{0, 0}, {1, 128}};
            for (BakedReceiver* receiver : {&first, &second}){
                const Matrix4& model = floor.getComponent<Transform>().modelMatrix;
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 4; r++)
                        receiver->worldTransform[c * 4 + r] = model.get(c, r);
                data->receivers.push_back(*receiver);
            }
        }

        BakedLightingRuntime& runtime(){
            return scene.getBakedLightingRuntime();
        }

        bool samples(Light& light){
            BakedLightingRuntime::LightSampling sampling;
            return runtime().getLightSampling(light.getEntity(), sampling);
        }
    };

}

// R85: entries whose entity is missing, or is no longer a light or a mesh, are ignored
TEST(BakedLightingCore, MissingEntityIgnored){
    BakedRoom room;
    BakedLight missing = room.data->lights[0];
    missing.entity = 60000;
    BakedLight notALight = room.data->lights[0];
    notALight.entity = room.other.getEntity();
    room.data->lights.push_back(missing);
    room.data->lights.push_back(notALight);
    BakedReceiver notAMesh = room.data->receivers[0];
    notAMesh.entity = room.lightB.getEntity();
    room.data->receivers.push_back(notAMesh);
    room.runtime().setData(room.data);

    EXPECT_TRUE(room.samples(room.lightA));
    BakedLightingRuntime::LightSampling sampling;
    EXPECT_FALSE(room.runtime().getLightSampling(60000, sampling));
    EXPECT_FALSE(room.runtime().getLightSampling(room.other.getEntity(), sampling));
    EXPECT_FALSE(room.runtime().isReceiver(room.lightB.getEntity(), 0));
    EXPECT_TRUE(room.runtime().isReceiver(room.floor.getEntity(), 0));
    EXPECT_EQ(room.runtime().getLightState(60000), LightBakeState::NONE);
}

// R35: a BAKED light more than 1 cm off its baked place draws as a Realtime light until it is back
TEST(BakedLightingCore, MovedLightDrawsRealtimeAndReturns){
    BakedRoom room;
    room.runtime().setData(room.data);
    ASSERT_TRUE(room.samples(room.lightA));
    Transform& transform = room.lightA.getComponent<Transform>();
    const Vector3 baked = transform.worldPosition;

    transform.worldPosition = baked + Vector3(0.008f, 0.0f, 0.0f);
    room.runtime().lightChanged(room.lightA.getEntity());
    room.runtime().update();
    EXPECT_TRUE(room.samples(room.lightA)) << "within 1 cm counts as unchanged (R11)";

    transform.worldPosition = baked + Vector3(0.02f, 0.0f, 0.0f);
    room.runtime().lightChanged(room.lightA.getEntity());
    EXPECT_TRUE(room.runtime().update());
    EXPECT_FALSE(room.samples(room.lightA));
    EXPECT_TRUE(room.runtime().isLightDemoted(room.lightA.getEntity()));
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::BAKED);
    EXPECT_TRUE(room.samples(room.lightB)) << "the other light did not move";

    transform.worldPosition = baked;
    room.runtime().lightChanged(room.lightA.getEntity());
    EXPECT_TRUE(room.runtime().update());
    EXPECT_TRUE(room.samples(room.lightA));
}

TEST(BakedLightingCore, LargerRangeDemotes){
    BakedRoom room;
    room.runtime().setData(room.data);
    room.lightA.getComponent<LightComponent>().range = 5.5f;
    room.runtime().lightChanged(room.lightA.getEntity());
    room.runtime().update();
    EXPECT_FALSE(room.samples(room.lightA));
    room.lightA.getComponent<LightComponent>().range = 5.0f;
    room.runtime().lightChanged(room.lightA.getEntity());
    room.runtime().update();
    EXPECT_TRUE(room.samples(room.lightA));
}

TEST(BakedLightingCore, SmallerRangeKeeps){
    BakedRoom room;
    room.runtime().setData(room.data);
    room.lightA.getComponent<LightComponent>().range = 3.0f;
    room.runtime().lightChanged(room.lightA.getEntity());
    room.runtime().update();
    EXPECT_TRUE(room.samples(room.lightA));
}

// R35: a receiver whose world transform differs from the baked one stops sampling until it is back
TEST(BakedLightingCore, MovedReceiverStopsSampling){
    BakedRoom room;
    room.runtime().setData(room.data);
    BakedLightingRuntime::ReceiverPlacement placement;
    ASSERT_TRUE(room.runtime().getReceiver(room.floor.getEntity(), 1, placement));
    // the inner square of the second receiver, in the page's [0,1] (BakedLightingData.h)
    EXPECT_FLOAT_EQ(placement.scaleOffset.x, 8.0f / 32.0f);
    EXPECT_FLOAT_EQ(placement.scaleOffset.z, 10.0f / 32.0f);
    EXPECT_FLOAT_EQ(placement.scaleOffset.w, 2.0f / 32.0f);
    EXPECT_EQ(placement.firstBounceLayer, 1);

    Transform& transform = room.floor.getComponent<Transform>();
    const Matrix4 baked = transform.modelMatrix;
    transform.modelMatrix = Matrix4::translateMatrix(0.0f, 0.5f, 0.05f);
    room.runtime().transformChanged(room.floor.getEntity());
    EXPECT_TRUE(room.runtime().update());
    EXPECT_FALSE(room.runtime().getReceiver(room.floor.getEntity(), 1, placement));
    EXPECT_FALSE(room.runtime().isSamplingReceiver(room.floor.getEntity()));
    EXPECT_TRUE(room.runtime().isReceiver(room.floor.getEntity(), 1)) << "the variant stays (no rebuild while it moves)";

    transform.modelMatrix = baked;
    room.runtime().transformChanged(room.floor.getEntity());
    room.runtime().update();
    EXPECT_TRUE(room.runtime().getReceiver(room.floor.getEntity(), 1, placement));
}

// R35: Mode set to Realtime from a script stops the sampling at once, with no update
TEST(BakedLightingCore, ScriptSettingRealtimeStopsSampling){
    BakedRoom room;
    room.runtime().setData(room.data);
    ASSERT_TRUE(room.samples(room.lightA));
    room.lightA.getComponent<LightComponent>().bakeMode = LightBakeMode::REALTIME;
    EXPECT_FALSE(room.samples(room.lightA));
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::NONE);
    EXPECT_EQ(RenderSystem::packBakedLight(&room.runtime(), room.lightA.getEntity(), room.lightA.getComponent<LightComponent>()),
              Vector4(0.0f, 0.0f, 0.0f, 0.0f));
}

// R61: the guards run for what was reported changed, never in a still frame
TEST(BakedLightingCore, NoGuardWorkInAStillFrame){
    BakedRoom room;
    room.runtime().setData(room.data);
    room.runtime().update();
    const uint64_t checks = room.runtime().getGuardChecks();
    const uint64_t state = room.runtime().getStateRevision();
    for (int frame = 0; frame < 10; frame++)
        EXPECT_FALSE(room.runtime().update());
    EXPECT_EQ(room.runtime().getGuardChecks(), checks);
    EXPECT_EQ(room.runtime().getStateRevision(), state);
    // a report of a light that is not in the bake costs nothing either
    room.runtime().lightChanged(room.other.getEntity());
    room.runtime().transformChanged(room.lightA.getEntity());
    room.runtime().update();
    EXPECT_EQ(room.runtime().getGuardChecks(), checks);
    room.runtime().lightChanged(room.lightA.getEntity());
    room.runtime().update();
    EXPECT_EQ(room.runtime().getGuardChecks(), checks + 1);
}

// R23, R32: a sampling receiver lists the lights that reach it, by direct light or bounce (a light
// listed for its bounce alone has mean coverage 0 and stays selectable); Per Object never selects
// another, and a mesh that does not sample has no restriction
TEST(BakedLightingCore, PerObjectSkipsUnlistedLights){
    BakedRoom room;
    room.data->receivers[0].lights = {{0, 255}};
    room.data->receivers[1].lights = {{0, 64}};
    room.runtime().setData(room.data);
    const Entity floor = room.floor.getEntity();
    EXPECT_GT(room.runtime().getReceiverCoverage(floor, room.lightA.getEntity()), 0.0f);
    EXPECT_EQ(room.runtime().getReceiverCoverage(floor, room.lightB.getEntity()), BakedLightingRuntime::NOT_LISTED);
    EXPECT_EQ(room.runtime().getReceiverCoverage(room.other.getEntity(), room.lightB.getEntity()), BakedLightingRuntime::NO_RESTRICTION);

    // listed for its bounce alone: mean coverage 0, still in the list
    room.data->receivers[1].lights = {{0, 64}, {1, 0}};
    room.runtime().setData(room.data);
    EXPECT_EQ(room.runtime().getReceiverCoverage(floor, room.lightB.getEntity()), 0.0f);
    // moved off its baked place it takes the moving-object path, with every light
    room.floor.getComponent<Transform>().modelMatrix = Matrix4::translateMatrix(1.0f, 0.0f, 0.0f);
    room.runtime().transformChanged(floor);
    room.runtime().update();
    EXPECT_EQ(room.runtime().getReceiverCoverage(floor, room.lightB.getEntity()), BakedLightingRuntime::NO_RESTRICTION);
}

// a bake with no receivers (the baker writes pageCount 0 and no layers) is taken: its lights resolve
TEST(BakedLightingCore, BakeWithoutReceiversAccepted){
    BakedRoom room;
    room.data->receivers.clear();
    room.data->pageCount = 0;
    room.data->pageSize = 0;
    room.data->maskLayersPerPage = 0;
    room.data->bounceLayersPerPage = 0;
    room.data->layers.clear();
    for (BakedLight& light : room.data->lights){
        light.maskChannel = -1;
        light.bounceChannel = -1;
    }
    room.runtime().setData(room.data);
    ASSERT_TRUE(room.runtime().hasData());
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::BAKED);
    EXPECT_FALSE(room.samples(room.lightA)) << "no channel: nothing to sample";
    EXPECT_FALSE(room.runtime().isReceiver(room.floor.getEntity(), 0));
}

// R38: with no receiver baked, a light with a depth tile still samples it: a mesh that is no
// receiver takes its shadow from the tile, with no mask channel
TEST(BakedLightingCore, NoReceiversShadowsFromTheTile){
    BakedRoom room;
    room.data->receivers.clear();
    room.data->pageCount = 0;
    room.data->pageSize = 0;
    room.data->maskLayersPerPage = 0;
    room.data->bounceLayersPerPage = 0;
    room.data->layers.clear();
    room.data->depthTileSize = 32;
    room.data->depthAtlasSize = 68;
    room.data->depth.assign(68u * 68u, 0x3C00);
    for (size_t i = 0; i < room.data->lights.size(); i++){
        room.data->lights[i].maskChannel = -1;
        room.data->lights[i].bounceChannel = -1;
        room.data->lights[i].depthTile = (int)i;
    }
    room.runtime().setData(room.data);
    BakedLightingRuntime::LightSampling sampling;
    ASSERT_TRUE(room.runtime().getLightSampling(room.lightA.getEntity(), sampling));
    EXPECT_EQ(sampling.maskChannel, -1);
    EXPECT_EQ(sampling.bounceChannel, -1);
    EXPECT_EQ(sampling.depthTile, 0);
    EXPECT_FALSE(room.runtime().isSamplingReceiver(room.other.getEntity())) << "the mesh takes the tile, not a mask";
}

// R32: the coverage a folded light is scaled by is the mesh's mean, weighted by its receivers' texels
TEST(BakedLightingCore, ShFoldScaledByMeanCoverage){
    BakedRoom room;
    room.runtime().setData(room.data);
    const Entity floor = room.floor.getEntity();
    // A: 255 over 16 texels and 0 over 64; B: 128 over the 64
    EXPECT_NEAR(room.runtime().getReceiverCoverage(floor, room.lightA.getEntity()), 16.0f / 80.0f, 1e-5f);
    EXPECT_NEAR(room.runtime().getReceiverCoverage(floor, room.lightB.getEntity()), (64.0f * 128.0f / 255.0f) / 80.0f, 1e-5f);
}

// R34: a baked receiver is never auto-instanced (its atlas placement is per draw)
TEST(BakedLightingCore, ReceiversAreNotAutoInstanced){
    const bool instancing = Engine::isGpuInstancingEnabled();
    Engine::setGpuInstancingEnabled(true);
    MeshComponent mesh;
    mesh.numSubmeshes = 2;
    mesh.allowGpuInstancing = true;
    mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
    SubmeshShaderInputs inputs;
    inputs.normal = true;
    inputs.texCoord1 = true;
    inputs.texCoord2 = true;
    MeshShaderEnvironment environment;
    environment.lights = true;

    const SubmeshShaderVariant plain = RenderSystem::getSubmeshShaderVariant(environment, inputs);
    EXPECT_EQ(plain.properties & ShaderPool::getBakedLightingMask(), 0u);
    EXPECT_NE(RenderSystem::getSubmeshBatchVariant(mesh, mesh.submeshes[0], inputs, plain, "", "").properties, 0u)
        << "the control: the same submesh without the bake is instanced";

    inputs.bakedLighting = (uint8_t)ShaderPool::BakedLighting::MASKS_AND_BOUNCE;
    const SubmeshShaderVariant baked = RenderSystem::getSubmeshShaderVariant(environment, inputs);
    EXPECT_EQ(ShaderPool::getBakedLighting(baked.properties), ShaderPool::BakedLighting::MASKS_AND_BOUNCE);
    EXPECT_EQ(RenderSystem::getSubmeshBatchVariant(mesh, mesh.submeshes[0], inputs, baked, "", "").properties, 0u);
    Engine::setGpuInstancingEnabled(instancing);
}

// R34: the lightmap coordinate is the second UV set as it is: neither the sprite rect nor an
// instance rect touches it (they still move the material's v_uv2)
TEST(BakedLightingCore, LightmapCoordinateIgnoresSpriteAndInstanceRects){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    SubmeshShaderInputs inputs;
    inputs.normal = true;
    inputs.texCoord1 = true;
    inputs.texCoord2 = true;
    inputs.baseColorTexture = true;
    inputs.textureRect = true;
    MeshShaderEnvironment environment;
    environment.lights = true;
    // a rect and instancing on a receiver variant (the renderer gives an instanced mesh none; the
    // shader is checked with both rects present)
    const uint64_t properties = RenderSystem::getSubmeshShaderVariant(environment, inputs).properties |
                                shaderPropertyBit(18) | ShaderPool::getBakedLightingProperty(ShaderPool::BakedLighting::MASKS);
    std::string vertex, fragment, error;
    ASSERT_TRUE(ShaderVariantCompiler::preprocess(ShaderPool::getShaderKey(ShaderType::MESH, properties, 0), ShaderBackend::GLCore,
                                                  nullptr, vertex, fragment, &error)) << error;
    ASSERT_NE(vertex.find("textureRect"), std::string::npos) << "the control: the variant has a sprite rect";
    ASSERT_NE(vertex.find("i_textureRect"), std::string::npos) << "the control: the variant has an instance rect";
    std::istringstream lines(vertex);
    std::string line;
    int writes = 0;
    while (std::getline(lines, line)){
        const size_t at = line.find("v_lightmapUV");
        if (at == std::string::npos || line.find("out ") != std::string::npos)
            continue;
        writes++;
        EXPECT_NE(line.find("v_lightmapUV = a_texcoord2;"), std::string::npos) << line;
    }
    EXPECT_EQ(writes, 1);
    EXPECT_NE(fragment.find("in vec2 v_lightmapUV"), std::string::npos);
}

// R13: a light that is not BAKED (Realtime, NOT_BAKED, STALE, OVERFLOWED) packs nothing, so it draws
// exactly as a Realtime light; a BAKED one packs its channels, strength and bounce
TEST(LightBakeModeTest, NotBakedDrawsAsRealtime){
    BakedRoom room;
    room.data->lights[1].state = LightBakeState::OVERFLOWED;
    room.data->lights[1].maskChannel = -1;
    room.runtime().setData(room.data);
    const Vector4 none(0.0f, 0.0f, 0.0f, 0.0f);
    auto packed = [&](Light& light){
        return RenderSystem::packBakedLight(&room.runtime(), light.getEntity(), light.getComponent<LightComponent>());
    };

    const Vector4 baked = packed(room.lightA);
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::BAKED);
    EXPECT_EQ((int)baked.x & 31, 1) << "mask channel 0, plus one";
    EXPECT_EQ(((int)baked.x >> 5) & 15, 2) << "bounce channel 1, plus one";
    EXPECT_FLOAT_EQ(baked.y, 0.75f);
    EXPECT_FLOAT_EQ(baked.z, 0.5f);
    EXPECT_FLOAT_EQ(baked.w, (float)(255 | (255 << 8) | (255 << 16)));

    EXPECT_EQ(room.runtime().getLightState(room.lightB.getEntity()), LightBakeState::OVERFLOWED);
    EXPECT_EQ(packed(room.lightB), none);

    room.runtime().setLightStale(room.lightA.getEntity(), true);
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::STALE);
    EXPECT_EQ(packed(room.lightA), none);
    room.runtime().setLightStale(room.lightA.getEntity(), false);

    // not in the bake
    room.data->lights.erase(room.data->lights.begin());
    for (BakedReceiver& receiver : room.data->receivers)
        receiver.lights.clear();
    room.runtime().setData(room.data);
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::NOT_BAKED);
    EXPECT_EQ(packed(room.lightA), none);

    room.lightA.getComponent<LightComponent>().bakeMode = LightBakeMode::REALTIME;
    EXPECT_EQ(room.runtime().getLightState(room.lightA.getEntity()), LightBakeState::NONE);
    EXPECT_EQ(packed(room.lightA), none);
    EXPECT_EQ(RenderSystem::packBakedLight(nullptr, room.lightA.getEntity(), room.lightA.getComponent<LightComponent>()), none);
}

// R31, R62: the engine reads the scene's .lightbake itself (a player's load), here through a
// build's listing of the variants, which waits for it
TEST(BakedLightingCore, EngineLoadsTheSceneBake){
    BakedRoom room;
    test::TempDir dir;
    const std::filesystem::path file = dir.file("Room.lightbake");
    std::string error;
    ASSERT_TRUE(bakedlighting::writeFile(file, *room.data, bakedlighting::FileForm::Player, nullptr, error)) << error;
    room.scene.setBakedLighting(AssetRef(file.generic_string()));
    ASSERT_EQ(room.scene.findBakedLightingRuntime(), nullptr);

    std::vector<ShaderKey> keys;
    room.scene.getSystem<RenderSystem>()->getShaderVariants(room.floor.getEntity(), keys);
    ASSERT_NE(room.scene.findBakedLightingRuntime(), nullptr);
    EXPECT_TRUE(room.scene.getBakedLightingRuntime().hasData());
    EXPECT_TRUE(room.samples(room.lightA));
    EXPECT_TRUE(room.scene.getBakedLightingRuntime().isReceiver(room.floor.getEntity(), 1));

    // R85: a reference to a file that is not there is one error, and no bake
    BakedRoom missing;
    missing.scene.setBakedLighting(AssetRef(dir.file("Gone.lightbake").generic_string()));
    test::LogCapture log;
    missing.scene.getSystem<RenderSystem>()->getShaderVariants(missing.floor.getEntity(), keys);
    missing.scene.getSystem<RenderSystem>()->getShaderVariants(missing.floor.getEntity(), keys);
    EXPECT_EQ(log.count(D_LOG_ERROR, "Baked lighting"), 1u);
    EXPECT_TRUE(missing.scene.findBakedLightingRuntime() == nullptr || !missing.scene.findBakedLightingRuntime()->hasData());
}

// R31: the editor hands its own data over first; the engine then never reads the file again nor
// replaces it (the editor adopts what the runtime holds)
TEST(BakedLightingCore, EngineLoadSkippedWhenTheRuntimeHasData){
    BakedRoom room;
    test::TempDir dir;
    const std::filesystem::path file = dir.file("Room.lightbake");
    std::string error;
    BakedLightingData onDisk = *room.data;
    bakedlighting::dropLights(onDisk, {room.lightB.getEntity()});
    ASSERT_TRUE(bakedlighting::writeFile(file, onDisk, bakedlighting::FileForm::Player, nullptr, error)) << error;
    room.scene.setBakedLighting(AssetRef(file.generic_string()));
    room.runtime().setData(room.data);
    const std::shared_ptr<const BakedLightingData> handed = room.runtime().getSharedData();

    std::vector<ShaderKey> keys;
    room.scene.getSystem<RenderSystem>()->getShaderVariants(room.floor.getEntity(), keys);
    EXPECT_EQ(room.runtime().getSharedData(), handed);
    EXPECT_EQ(room.runtime().getData()->lights.size(), 2u) << "the file (one light) replaced the editor's data";
}

// ---- light probes at run time (docs/specs/baked-probes-and-indirect.md R16-R20: AC8, AC9)

namespace {

    BakedLightProbe probeAt(const Vector3& position, float constant, float up = 0.0f, float sky = 1.0f){
        BakedLightProbe probe;
        probe.position = position;
        for (int c = 0; c < 3; c++) probe.sh[c] = Vector4(0.0f, up, 0.0f, constant);
        probe.skyVisibility = sky;
        return probe;
    }

}

// R17: the weights are normalised, a nearer probe weighs more, and the blend is exact at a probe
TEST(LightProbesTest, BlendWeightsNormaliseAndPreferNear){
    std::vector<BakedLightProbe> probes = {probeAt(Vector3(0, 0, 0), 1.0f), probeAt(Vector3(2, 0, 0), 3.0f)};
    lightprobes::Index index;
    index.build(probes, 2.0f);
    EXPECT_EQ(index.getReach(), 4.0f);
    lightprobes::Blend blend;
    ASSERT_TRUE(index.blend(probes, Vector3(0.5f, 0, 0), blend));
    ASSERT_EQ(blend.count, 2);
    EXPECT_NEAR(blend.weights[0] + blend.weights[1], 1.0f, 1e-6f);
    EXPECT_EQ(blend.probes[0], 0u) << "nearest first";
    EXPECT_GT(blend.weights[0], blend.weights[1]);
    EXPECT_GT(blend.sh[0].w, 1.0f);
    EXPECT_LT(blend.sh[0].w, 2.0f);
    ASSERT_TRUE(index.blend(probes, Vector3(2, 0, 0), blend));
    EXPECT_NEAR(blend.sh[0].w, 3.0f, 0.05f) << "at a probe the blend is that probe's, to the softening";
    // at most PROBE_BLEND_COUNT, the nearest
    std::vector<BakedLightProbe> many;
    for (int i = 0; i < 20; i++) many.push_back(probeAt(Vector3(0.1f * (float)i, 0, 0), (float)i));
    index.build(many, 1.0f);
    ASSERT_TRUE(index.blend(many, Vector3(0, 0, 0), blend));
    EXPECT_EQ(blend.count, bakedlighting::PROBE_BLEND_COUNT);
    for (int k = 0; k < blend.count; k++) EXPECT_EQ(blend.probes[k], (uint32_t)k);
}

TEST(LightProbesTest, NoProbeInReachFallsBack){
    std::vector<BakedLightProbe> probes = {probeAt(Vector3(0, 0, 0), 1.0f)};
    lightprobes::Index index;
    index.build(probes, 1.0f);
    lightprobes::Blend blend;
    EXPECT_FALSE(index.blend(probes, Vector3(2.5f, 0, 0), blend));
    EXPECT_EQ(blend.count, 0);
    EXPECT_EQ(blend.sh[0].w, 0.0f);
}

namespace {

    // the BakedRoom's bake with a probe at (5, 0.5, 5), probes only, and its scene ambient of 0.2
    struct ProbedRoom : BakedRoom {
        Mesh mover{&scene};
        Vector4 ambient[3] = {Vector4(0, 0, 0, 0.2f), Vector4(0, 0, 0, 0.2f), Vector4(0, 0, 0, 0.2f)};
        ProbedRoom(){
            data->probes = {probeAt(Vector3(5.0f, 0.5f, 5.0f), 0.05f, 0.02f, 0.25f)};
            data->probeSpacing = 2.0f;
            MeshComponent& mesh = mover.getComponent<MeshComponent>();
            mesh.worldAABB = AABB(Vector3(4.5f, 0.0f, 4.5f), Vector3(5.5f, 1.0f, 5.5f));
        }
    };

}

// R16, R18, R20: a mesh that takes probes starts its SH from their blend, flagged as its whole
// environment; the probes' sky visibility (over the whole sphere) does not reach its block
TEST(LightProbesCore, MovingMeshTakesBlendedSh){
    ProbedRoom room;
    room.runtime().setData(room.data);
    MeshLights picked;
    RenderSystem::bakedObjectAmbient(&room.runtime(), room.mover.getEntity(), room.mover.getComponent<MeshComponent>(), room.ambient, picked);
    EXPECT_TRUE(picked.environmentFromSh);
    EXPECT_NEAR(picked.ambientSh[0].w, 0.05f, 1e-5f);
    EXPECT_NEAR(picked.ambientSh[0].y, 0.02f, 1e-5f);
    picked.epoch = 1;
    for (int c = 0; c < 3; c++) picked.sh[c] = picked.ambientSh[c];
    Vector4 sh[3];
    float whole = 0.0f, folded = 0.0f;
    RenderSystem::composeObjectAmbient(picked, false, room.ambient, sh, whole, folded);
    EXPECT_EQ(whole, 1.0f);
    EXPECT_EQ(folded, 0.0f) << "a probe of sky visibility 0.25 leaves the environment specular whole (R18)";
    // out of every probe's reach: the scene ambient, not flagged
    room.mover.getComponent<MeshComponent>().worldAABB = AABB(Vector3(40, 0, 40), Vector3(41, 1, 41));
    RenderSystem::bakedObjectAmbient(&room.runtime(), room.mover.getEntity(), room.mover.getComponent<MeshComponent>(), room.ambient, picked);
    EXPECT_FALSE(picked.environmentFromSh);
    EXPECT_EQ(picked.ambientSh[0].w, 0.2f);
}

TEST(LightProbesCore, OffKeepsSceneAmbient){
    ProbedRoom room;
    room.runtime().setData(room.data);
    room.mover.setLightProbeUsage(LightProbeUsage::OFF);
    MeshLights picked;
    RenderSystem::bakedObjectAmbient(&room.runtime(), room.mover.getEntity(), room.mover.getComponent<MeshComponent>(), room.ambient, picked);
    EXPECT_FALSE(picked.environmentFromSh);
    EXPECT_EQ(picked.ambientSh[0].w, 0.2f);
}

// R8, R16: a receiver that samples a bake with indirect layers takes no probe and keeps the scene
// ambient, marked for the draws that add the indirect light; one that moved off its place takes the
// probes again
TEST(LightProbesCore, ReceiverWithIndirectIgnoresProbes){
    ProbedRoom room;
    room.data->indirectLayersPerPage = 1;
    room.data->indirectScale = 1.0f;
    room.data->layers.assign((size_t)room.data->layerCount() * 32 * 32 * 4, 255);
    room.data->probes[0].position = Vector3(0.0f, 0.5f, 0.0f);
    room.runtime().setData(room.data);
    const Entity floor = room.floor.getEntity();
    MeshComponent& mesh = room.floor.getComponent<MeshComponent>();
    mesh.worldAABB = AABB(Vector3(-1, 0, -1), Vector3(1, 1, 1));
    ASSERT_TRUE(room.runtime().samplesIndirect(floor));
    MeshLights picked;
    RenderSystem::bakedObjectAmbient(&room.runtime(), floor, mesh, room.ambient, picked);
    EXPECT_FALSE(picked.environmentFromSh);
    EXPECT_TRUE(picked.receiverIndirect);
    EXPECT_EQ(picked.ambientSh[0].w, 0.2f);
    BakedLightingRuntime::ReceiverPlacement placement;
    ASSERT_TRUE(room.runtime().getReceiver(floor, 0, placement));
    EXPECT_EQ(placement.indirectLayer, room.data->indirectLayer(0));
    room.floor.getComponent<Transform>().modelMatrix = Matrix4::translateMatrix(3.0f, 0.0f, 0.0f);
    room.runtime().transformChanged(floor);
    room.runtime().update();
    RenderSystem::bakedObjectAmbient(&room.runtime(), floor, mesh, room.ambient, picked);
    EXPECT_NEAR(picked.ambientSh[0].w, 0.05f, 1e-5f) << "moved: the probes light it";
    EXPECT_FALSE(picked.receiverIndirect);
}

// R8 (review: receivers not drawn by the built-in Lit): only a draw whose variant adds the bake's
// indirect light drops the scene ambient from its SH; a library shader, a variant that dropped its
// baked lighting (S105's GLES3 fallbacks, a submesh without the baked variant) and a fork keep exactly
// the SH they had before
TEST(LightProbesCore, OnlyIndirectDrawsDropTheAmbient){
    MeshComponent mesh;
    mesh.numSubmeshes = 2;
    mesh.lights.epoch = 1;
    mesh.lights.receiverIndirect = true;
    const Vector4 ambient[3] = {Vector4(0, 0, 0, 0.2f), Vector4(0, 0, 0, 0.3f), Vector4(0, 0, 0, 0.4f)};
    for (int c = 0; c < 3; c++){
        mesh.lights.ambientSh[c] = ambient[c];
        mesh.lights.sh[c] = ambient[c] + Vector4(0.1f, 0.0f, 0.0f, 0.1f);   // a light folded over the cap
    }
    const uint64_t masks = ShaderPool::getBakedLightingProperty(ShaderPool::BakedLighting::MASKS);
    const uint64_t bounce = ShaderPool::getBakedLightingProperty(ShaderPool::BakedLighting::MASKS_AND_BOUNCE);
    const uint64_t depth = ShaderPool::getBakedLightingProperty(ShaderPool::BakedLighting::DEPTH_TILES);
    EXPECT_TRUE(RenderSystem::drawsBakedIndirect(mesh, masks, 0));
    EXPECT_TRUE(RenderSystem::drawsBakedIndirect(mesh, bounce, 1));
    EXPECT_FALSE(RenderSystem::drawsBakedIndirect(mesh, 0, 0)) << "a fallback variant without baked lighting";
    EXPECT_FALSE(RenderSystem::drawsBakedIndirect(mesh, depth, 0)) << "a submesh with depth tiles only";
    EXPECT_FALSE(RenderSystem::drawsBakedIndirect(mesh, masks, 2)) << "past the submeshes";
    mesh.submeshes[1].customShaderId = ShaderPool::registerCustomShader("builtin:lit#PBR_CLEARCOAT");
    EXPECT_TRUE(RenderSystem::drawsBakedIndirect(mesh, masks, 1)) << "the built-in Lit with a lobe";
    mesh.submeshes[1].customShaderId = ShaderPool::registerCustomShader("library:simple_lit");
    EXPECT_FALSE(RenderSystem::drawsBakedIndirect(mesh, masks, 1)) << "a library shader";
    mesh.submeshes[1].customShaderId = ShaderPool::registerCustomShader("shaders/myToonFork");
    EXPECT_FALSE(RenderSystem::drawsBakedIndirect(mesh, masks, 1)) << "a project fork";

    Vector4 sh[3];
    float whole = 0.0f, folded = 0.0f;
    RenderSystem::composeObjectAmbient(mesh.lights, true, ambient, sh, whole, folded);
    EXPECT_EQ(whole, 1.0f);
    EXPECT_EQ(folded, 1.0f);
    EXPECT_NEAR(sh[0].w, 0.1f, 1e-6f) << "the folded light alone";
    EXPECT_NEAR(sh[0].x, 0.1f, 1e-6f);
    RenderSystem::composeObjectAmbient(mesh.lights, false, ambient, sh, whole, folded);
    EXPECT_EQ(whole, 0.0f);
    EXPECT_NEAR(sh[1].w, 0.4f, 1e-6f) << "the scene ambient and the folded light, as before the bake";
    mesh.lights.receiverIndirect = false;
    EXPECT_FALSE(RenderSystem::drawsBakedIndirect(mesh, masks, 0)) << "not a receiver of indirect light";
}

// R18 (review: folded lights' highlight): a probe-lit mesh's block says what share of its SH the lights
// over its cap are, so their specular survives
TEST(LightProbesCore, FoldedShareOfAProbeLitMesh){
    MeshLights picked;
    picked.epoch = 1;
    picked.environmentFromSh = true;
    const Vector4 fallback[3];
    for (int c = 0; c < 3; c++){
        picked.ambientSh[c] = Vector4(0, 0, 0, 0.05f);
        picked.sh[c] = Vector4(0, 0, 0, 0.15f);
    }
    Vector4 sh[3];
    float whole = 0.0f, folded = 0.0f;
    RenderSystem::composeObjectAmbient(picked, false, fallback, sh, whole, folded);
    EXPECT_EQ(whole, 1.0f);
    EXPECT_NEAR(folded, 2.0f / 3.0f, 1e-5f);
    EXPECT_NEAR(sh[2].w, 0.15f, 1e-6f);
}

// R17 (review: pops): the blend is continuous as a point sweeps through a grid of unequal probes and out
// past its edge, where it fades to the scene ambient instead of switching
TEST(LightProbesTest, BlendIsContinuousAlongAPath){
    std::vector<BakedLightProbe> probes;
    for (int x = 0; x < 6; x++)
        for (int z = 0; z < 3; z++){
            const float value = 0.5f + 0.5f * std::sin(1.7f * (float)x + 2.3f * (float)z);
            probes.push_back(probeAt(Vector3(2.0f * (float)x, 0.0f, 2.0f * (float)z), value));
        }
    lightprobes::Index index;
    index.build(probes, 2.0f);
    const Vector4 ambient[3] = {Vector4(0, 0, 0, 0.8f), Vector4(0, 0, 0, 0.8f), Vector4(0, 0, 0, 0.8f)};
    auto lightAt = [&](const Vector3& at){
        lightprobes::Blend blend;
        if (!index.blend(probes, at, blend)) return ambient[0].w;
        Vector4 sh[3];
        lightprobes::fade(blend, ambient, sh);
        return sh[0].w;
    };
    // a step of 1 cm against a spacing of 2 m, from inside the grid out past its reach
    const float step = 0.01f;
    float previous = lightAt(Vector3(0.3f, 0.2f, 2.1f));
    float largest = 0.0f;
    for (int i = 1; i <= 2500; i++){
        const float t = (float)i * step;
        const float value = lightAt(Vector3(0.3f + t, 0.2f, 2.1f + 0.3f * t));
        largest = std::max(largest, std::fabs(value - previous));
        previous = value;
    }
    EXPECT_NEAR(previous, 0.8f, 1e-6f) << "past every probe: the scene ambient";
    EXPECT_LT(largest, 0.02f) << "no step between 1 cm samples above 2 % of the light";
}

// R19 (review: one sample for a whole terrain): a mesh larger than the probes' reach keeps the scene ambient
TEST(LightProbesCore, LargeMeshKeepsSceneAmbient){
    ProbedRoom room;
    room.runtime().setData(room.data);
    MeshComponent& mesh = room.mover.getComponent<MeshComponent>();
    mesh.worldAABB = AABB(Vector3(-200.0f, 0.0f, -200.0f), Vector3(210.0f, 1.0f, 210.0f));
    MeshLights picked;
    RenderSystem::bakedObjectAmbient(&room.runtime(), room.mover.getEntity(), mesh, room.ambient, picked);
    EXPECT_FALSE(picked.environmentFromSh);
    EXPECT_EQ(picked.ambientSh[0].w, 0.2f);
}

// R59: a bake with indirect layers and no Mixed light still makes receivers (their variant reads it)
TEST(LightProbesCore, IndirectAloneMakesReceivers){
    BakedRoom room;
    room.data->lights.clear();
    for (BakedReceiver& receiver : room.data->receivers) receiver.lights.clear();
    room.data->maskLayersPerPage = 0;
    room.data->bounceLayersPerPage = 0;
    room.data->indirectLayersPerPage = 1;
    room.data->indirectScale = 0.5f;
    room.data->layers.assign((size_t)room.data->layerCount() * 32 * 32 * 4, 128);
    room.runtime().setData(room.data);
    EXPECT_TRUE(room.runtime().isReceiver(room.floor.getEntity(), 0));
    EXPECT_EQ(room.runtime().receiverField(room.floor.getEntity(), 0), (uint8_t)ShaderPool::BakedLighting::MASKS);
}

// R42: without probes nothing blends
TEST(LightProbesCore, SceneWithoutProbesDoesNoWork){
    BakedRoom room;
    room.runtime().setData(room.data);
    MeshLights picked;
    Vector4 ambient[3] = {Vector4(0, 0, 0, 0.2f), Vector4(0, 0, 0, 0.2f), Vector4(0, 0, 0, 0.2f)};
    RenderSystem::bakedObjectAmbient(&room.runtime(), room.other.getEntity(), room.other.getComponent<MeshComponent>(), ambient, picked);
    EXPECT_FALSE(picked.environmentFromSh);
    EXPECT_EQ(room.runtime().getProbeBlends(), 0u);
    RenderSystem::bakedObjectAmbient(nullptr, room.other.getEntity(), room.other.getComponent<MeshComponent>(), ambient, picked);
    EXPECT_FALSE(picked.environmentFromSh);
}

// R44, measured: one moving mesh's probe blend against 2,048 probes (16 x 8 x 16, spacing 2), at a
// new position each call so no cell stays hot. The budget (2 us desktop) is enforced with the
// benchmark server's perfSlack(), printed always; the "R44 probe blend:" line is for grepping logs
TEST(LightProbesBench, BlendPerMovingMesh){
    std::vector<BakedLightProbe> probes;
    for (int x = 0; x < 16; x++)
        for (int y = 0; y < 8; y++)
            for (int z = 0; z < 16; z++)
                probes.push_back(probeAt(Vector3(2.0f * (float)x, 2.0f * (float)y, 2.0f * (float)z), 0.1f + 0.001f * (float)probes.size()));
    ASSERT_EQ(probes.size(), 2048u);
    lightprobes::Index index;
    index.build(probes, 2.0f);
    lightprobes::Blend blend;
    const int blends = 100000;
    int found = 0;
    float sink = 0.0f;   // keeps the blends from being optimised away
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < blends; i++){
        // a path that wanders the whole grid (30 x 14 x 30 m), off the probes' positions
        const float t = (float)i * 0.0137f;
        const Vector3 at(15.0f + 14.0f * std::sin(t), 7.0f + 6.0f * std::sin(t * 1.31f + 0.5f), 15.0f + 14.0f * std::cos(t * 0.73f));
        if (index.blend(probes, at, blend)){
            found++;
            sink += blend.sh[0].w;
        }
    }
    const double micros = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / blends;
    std::printf("[bench] R44 probe blend: %.3f us per blend over %zu probes (budget 2 us desktop), %d of %d in reach\n",
                micros, probes.size(), found, blends);
    EXPECT_EQ(found, blends) << "every point of the path is inside the grid";
    EXPECT_GT(sink, 0.0f);
    if (testsupport::perfSlack() > 0.0){
        EXPECT_LT(micros, 2.0 * testsupport::perfSlack());
    }
}

}  // namespace BakedLightingRuntimeTest_cpp
