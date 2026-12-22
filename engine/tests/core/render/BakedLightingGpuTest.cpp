// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S105's baked receivers on the headless device (docs/specs/S105-baked-dynamic-lighting.md AC12,
// AC16, AC19): Mixed lights shadowed by a shadow mask the test bakes by hand (BakedLightingData.h's
// conventions: what the baker writes), with and without shadow-casting lights, eight at once, two
// receivers of one mesh, a receiver at LOD 1, the bounce light, and a scene without a bake drawing
// what it drew. Goldens in engine/tests/core/golden/ (JASPER_TEST_UPDATE_GOLDEN=1 rewrites them
// on glcore; Vulkan matches the same images). And docs/specs/baked-probes-and-indirect.md AC9, AC10,
// AC12: a receiver's baked indirect light and sky visibility, light probes lighting moving meshes,
// and a Baked Reflection Probe bound from its texture with no capture.

#include "Engine.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "lighting/BakedLightingRuntime.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "object/Primitive.h"
#include "pool/ShaderPool.h"
#include "render/LightingTiers.h"
#include "render/SystemRender.h"
#include "shader/RuntimeShaderCompiler.h"
#include "shader/ShaderDataSerializer.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/AtmosphereRenderer.h"
#include "object/environment/Fog.h"
#include "object/environment/ReflectionProbe.h"
#include "component/ReflectionProbeComponent.h"
#include "lighting/LightProbes.h"
#include "TempDir.h"
#include "stb_image_write.h"
#include "texture/TexturePrepare.h"

#include "sokol_gfx.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TestSystem.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace BakedLightingGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // a square floor of `side` metres at y 0 centred on (cx, cz), facing up, of n x n quads, both UV
    // sets spanning it (u along x, v along z); white vertex colours of `colors` channels, 3 or 4
    // (variants no other test made: 'Vc3', 'Vc4')
    void bakedFloor(Mesh& floor, Scene& scene, float side, float cx, float cz, int n = 1, int colors = 0){
        MeshComponent& mesh = floor.getComponent<MeshComponent>();
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD2, 2);
        mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        if (colors)
            mesh.buffer.addAttribute(AttributeType::COLOR, colors);
        for (int j = 0; j <= n; j++){
            for (int i = 0; i <= n; i++){
                const float u = (float)i / (float)n;
                const float v = (float)j / (float)n;
                mesh.buffer.addVector3(AttributeType::POSITION, Vector3(cx + (u - 0.5f) * side, 0.0f, cz + (v - 0.5f) * side));
                mesh.buffer.addVector2(AttributeType::TEXCOORD1, Vector2(u, v));
                mesh.buffer.addVector2(AttributeType::TEXCOORD2, Vector2(u, v));
                mesh.buffer.addVector3(AttributeType::NORMAL, Vector3(0.0f, 1.0f, 0.0f));
                if (colors == 4)
                    mesh.buffer.addVector4(AttributeType::COLOR, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
                else if (colors == 3)
                    mesh.buffer.addVector3(AttributeType::COLOR, Vector3(1.0f, 1.0f, 1.0f));
            }
        }
        std::vector<uint16_t> indices;
        for (int j = 0; j < n; j++){
            for (int i = 0; i < n; i++){
                const uint16_t a = (uint16_t)(j * (n + 1) + i);
                const uint16_t b = (uint16_t)(a + 1);
                const uint16_t c = (uint16_t)(a + n + 1);
                const uint16_t d = (uint16_t)(c + 1);
                // front faces up
                indices.insert(indices.end(), {a, c, d, a, d, b});
            }
        }
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), indices.size(), (char*)indices.data(), sizeof(uint16_t));
        scene.getSystem<MeshSystem>()->calculateMeshAABB(mesh);
        floor.setColor(0.8f, 0.8f, 0.8f);
        // a rough dielectric: the bounce light is diffuse alone (a metal has no diffuse albedo)
        Material material = floor.getMaterial();
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 0.9f;
        floor.setMaterial(material);
    }

    // a bake made by hand: one page, its mask and bounce layers written texel by texel
    struct HandBake {
        std::shared_ptr<BakedLightingData> data = std::make_shared<BakedLightingData>();

        HandBake(int pageSize, int maskLayers, int bounceLayers){
            data->pageSize = pageSize;
            data->pageCount = 1;
            data->maskLayersPerPage = maskLayers;
            data->bounceLayersPerPage = bounceLayers;
            data->layers.assign((size_t)data->layerCount() * pageSize * pageSize * 4, 0);
        }

        void light(Light& light, int channel, int bounceChannel = -1, float bounceScale = 0.0f){
            BakedLight baked;
            baked.entity = light.getEntity();
            baked.position = light.getPosition();
            baked.range = light.getComponent<LightComponent>().range;
            baked.maskChannel = channel;
            baked.bounceChannel = bounceChannel;
            baked.bounceScale = bounceScale;
            data->lights.push_back(baked);
            light.getComponent<LightComponent>().bakeMode = LightBakeMode::MIXED;
        }

        // a receiver at (x, y) of the page, its world transform the identity (the floors' vertices are
        // placed in world space), listing every light at full mean coverage
        int receiver(Mesh& mesh, int x, int y, int size){
            BakedReceiver receiver;
            receiver.entity = mesh.getEntity();
            receiver.x = x;
            receiver.y = y;
            receiver.size = size;
            const Matrix4 identity;
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 4; r++)
                    receiver.worldTransform[c * 4 + r] = identity.get(c, r);
            for (uint32_t l = 0; l < (uint32_t)data->lights.size(); l++)
                receiver.lights.push_back({l, 255});
            data->receivers.push_back(receiver);
            return (int)data->receivers.size() - 1;
        }

        // every texel of the receiver's block, padding included (its UV clamped to the square)
        void each(int index, const std::function<void(float u, float v, size_t texel)>& write){
            const BakedReceiver& receiver = data->receivers[(size_t)index];
            const int block = receiver.size + 2 * bakedlighting::RECEIVER_PADDING;
            for (int j = 0; j < block; j++){
                for (int i = 0; i < block; i++){
                    const float u = std::clamp(((float)(i - bakedlighting::RECEIVER_PADDING) + 0.5f) / (float)receiver.size, 0.0f, 1.0f);
                    const float v = std::clamp(((float)(j - bakedlighting::RECEIVER_PADDING) + 0.5f) / (float)receiver.size, 0.0f, 1.0f);
                    write(u, v, (size_t)(receiver.y + j) * data->pageSize + (size_t)(receiver.x + i));
                }
            }
        }

        void mask(int index, int channel, const std::function<float(float u, float v)>& coverage){
            const size_t layer = (size_t)data->maskLayer(data->receivers[(size_t)index].page, channel) * data->pageSize * data->pageSize;
            each(index, [&](float u, float v, size_t texel){
                data->layers[(layer + texel) * 4 + (size_t)(channel % 4)] = (uint8_t)std::lround(std::clamp(coverage(u, v), 0.0f, 1.0f) * 255.0f);
            });
        }

        // one depth tile (R37) for light `light`: the distance to the nearest occluder along each
        // direction, as a fraction of its range, border included (BakedLightingData.h)
        void depthTile(int light, int size, const std::function<float(const Vector3& direction)>& distance){
            data->depthTileSize = size;
            data->depthAtlasSize = size + 2;
            data->depth.assign((size_t)(size + 2) * (size_t)(size + 2), floatToHalf(1.0f));
            data->lights[(size_t)light].depthTile = 0;
            for (int j = 0; j < size + 2; j++){
                for (int i = 0; i < size + 2; i++){
                    const Vector2 uv = bakedlighting::octWrap(Vector2(((float)(i - 1) + 0.5f) / (float)size, ((float)(j - 1) + 0.5f) / (float)size));
                    const float value = std::clamp(distance(bakedlighting::octDecode(uv)), 0.0f, 1.0f);
                    data->depth[(size_t)j * (size_t)(size + 2) + (size_t)i] = floatToHalf(value);
                }
            }
        }

        // docs/specs/baked-probes-and-indirect.md R7: an indirect layer of the page (made on the first
        // call), its light and sky visibility at each texel of the receiver
        void indirect(int index, float scale, const std::function<Vector3(float u, float v)>& light,
                      const std::function<float(float u, float v)>& visibility){
            if (data->indirectLayersPerPage == 0){
                data->indirectLayersPerPage = 1;
                data->layers.resize((size_t)data->layerCount() * data->pageSize * data->pageSize * 4, 0);
            }
            data->indirectScale = scale;
            const size_t layer = (size_t)data->indirectLayer(data->receivers[(size_t)index].page) * data->pageSize * data->pageSize;
            each(index, [&](float u, float v, size_t texel){
                const Vector3 rgb = light(u, v);
                uint8_t* t = &data->layers[(layer + texel) * 4];
                t[0] = bakedlighting::encodeIndirect(rgb.x, scale);
                t[1] = bakedlighting::encodeIndirect(rgb.y, scale);
                t[2] = bakedlighting::encodeIndirect(rgb.z, scale);
                t[3] = bakedlighting::encodeVisibility(visibility(u, v));
            });
        }

        void bounce(int index, int channel, float scale, const std::function<float(float u, float v)>& factor){
            const size_t layer = (size_t)data->bounceLayer(data->receivers[(size_t)index].page, channel) * data->pageSize * data->pageSize;
            each(index, [&](float u, float v, size_t texel){
                data->layers[(layer + texel) * 4 + (size_t)(channel % 4)] = bakedlighting::encodeBounce(factor(u, v), scale);
            });
        }
    };

    // whether the segment from p to q crosses the box
    bool segmentHitsBox(const Vector3& p, const Vector3& q, const Vector3& low, const Vector3& high){
        float t0 = 0.0f;
        float t1 = 1.0f;
        for (int a = 0; a < 3; a++){
            const float d = q[a] - p[a];
            if (std::fabs(d) < 1e-8f){
                if (p[a] < low[a] || p[a] > high[a])
                    return false;
                continue;
            }
            float ta = (low[a] - p[a]) / d;
            float tb = (high[a] - p[a]) / d;
            if (ta > tb)
                std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
            if (t0 > t1)
                return false;
        }
        return true;
    }

    // where a ray from `origin` along a unit `direction` first enters the box (infinity: never)
    float rayToBox(const Vector3& origin, const Vector3& direction, const Vector3& low, const Vector3& high){
        float t0 = 0.0f;
        float t1 = 1e30f;
        for (int a = 0; a < 3; a++){
            if (std::fabs(direction[a]) < 1e-8f){
                if (origin[a] < low[a] || origin[a] > high[a])
                    return 1e30f;
                continue;
            }
            float ta = (low[a] - origin[a]) / direction[a];
            float tb = (high[a] - origin[a]) / direction[a];
            if (ta > tb)
                std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
            if (t0 > t1)
                return 1e30f;
        }
        return t0;
    }

    // the room: an 8 m floor, a wall along z at x 0 (2 m high), a light on its -x side
    const Vector3 WALL_LOW(-0.1f, 0.0f, -4.0f);
    const Vector3 WALL_HIGH(0.1f, 2.0f, 4.0f);
    // the wall's height in the test being run (BakedMatchesRealtime lowers it, so the shadow's far
    // edge falls on the floor)
    float roomWallHeight = 2.0f;
    const Vector3 ROOM_LIGHT(-2.0f, 2.5f, 0.0f);
    constexpr int ROOM_PAGE = 64;
    constexpr int ROOM_SIZE = 60;

    // the coverage of the room's light at a floor texel: 1 where it sees the light past the wall
    float roomCoverage(float u, float v){
        const Vector3 point(u * 8.0f - 4.0f, 0.01f, v * 8.0f - 4.0f);
        return segmentHitsBox(point, ROOM_LIGHT, WALL_LOW, Vector3(WALL_HIGH.x, roomWallHeight, WALL_HIGH.z)) ? 0.0f : 1.0f;
    }

    // the same with a source of `radius`: the share of 16 rays to a disc around the light facing the
    // texel that pass the wall (R21's soft edge, what Soft Shadows with that Source Radius draw)
    float roomSoftCoverage(float u, float v, float radius){
        const Vector3 point(u * 8.0f - 4.0f, 0.01f, v * 8.0f - 4.0f);
        const Vector3 axis = (ROOM_LIGHT - point).normalized();
        const Vector3 side = axis.crossProduct(std::fabs(axis.y) < 0.9f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f)).normalized();
        const Vector3 other = axis.crossProduct(side);
        int reached = 0;
        for (int ring = 0; ring < 4; ring++){
            for (int step = 0; step < 4; step++){
                const float r = radius * std::sqrt(((float)ring + 0.5f) / 4.0f);
                const float angle = 6.2831853f * ((float)step + 0.25f * (float)ring) / 4.0f;
                const Vector3 target = ROOM_LIGHT + side * (r * std::cos(angle)) + other * (r * std::sin(angle));
                reached += segmentHitsBox(point, target, WALL_LOW, Vector3(WALL_HIGH.x, roomWallHeight, WALL_HIGH.z)) ? 0 : 1;
            }
        }
        return (float)reached / 16.0f;
    }

    class BakedLightingGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override{
            LightingTiers::setLightMode(LightMode::AUTOMATIC);
            LightingTiers::resetTier();
            roomWallHeight = 2.0f;
            scene.setBackgroundColor(0.1f, 0.1f, 0.14f, 1.0f);
            scene.setGlobalIllumination(0.15f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 7.0f, 7.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            LightingTiers::setLightMode(LightMode::AUTOMATIC);
            LightingTiers::resetTier();
        }

        bool render(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
        }

        RenderSystem& renderSystem(){
            return *scene.getSystem<RenderSystem>();
        }

        std::vector<uint8_t> shot(){
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
            return rgba;
        }

        // a pixel of the fixed camera's image, at a place read off the test's golden (x right, y down,
        // of 640 x 360)
        static size_t pixelAt(int x, int y){
            const int width = (int)GpuEnvironment::target().getWidth();
            const int height = (int)GpuEnvironment::target().getHeight();
            return (size_t)std::clamp(y * height / 360, 0, height - 1) * width + (size_t)std::clamp(x * width / 640, 0, width - 1);
        }

        static int luma(const std::vector<uint8_t>& rgba, size_t pixel){
            return (rgba[pixel * 4] + rgba[pixel * 4 + 1] + rgba[pixel * 4 + 2]) / 3;
        }

        void roomLight(Light& light, bool shadows){
            light.setType(LightType::POINT);
            light.setPosition(ROOM_LIGHT.x, ROOM_LIGHT.y, ROOM_LIGHT.z);
            light.setRange(10.0f);
            light.setIntensity(14.0f);
            light.setShadows(shadows);
        }

        void roomWall(Primitive& wall){
            wall.createBox(WALL_HIGH.x - WALL_LOW.x, roomWallHeight - WALL_LOW.y, WALL_HIGH.z - WALL_LOW.z);
            wall.setPosition(0.0f, 0.5f * roomWallHeight, 0.0f);
            wall.setColor(0.6f, 0.5f, 0.4f);
        }

        const MeshComponent& meshOf(Mesh& mesh){
            return mesh.getComponent<MeshComponent>();
        }
    };

    // the largest channel difference of each pixel, averaged over those `use` keeps, out of 1
    double bakedMeanDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, const std::vector<bool>& use){
        double sum = 0.0;
        size_t count = 0;
        for (size_t p = 0; p < use.size(); p++){
            if (!use[p])
                continue;
            int largest = 0;
            for (int c = 0; c < 3; c++)
                largest = std::max(largest, std::abs((int)a[p * 4 + c] - (int)b[p * 4 + c]));
            sum += largest;
            count++;
        }
        return count ? sum / (double)count / 255.0 : 1.0;
    }

}

// AC12: a Mixed light behind a wall lights the near half of a baked floor and not the far half
// (it casts no shadow map: the light is the bake's alone), and with Dynamic Shadows on the floor
// takes the minimum of the two, the same
TEST_F(BakedLightingGpu, BakedWallBlocksLight){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Primitive wall(&scene);
    roomWall(wall);
    Light light(&scene);
    roomLight(light, false);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
    bake.mask(receiver, 0, roomCoverage);
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render()) << "the scene never finished loading";
    EXPECT_EQ(ShaderPool::getBakedLighting(meshOf(floor).submeshes[0].shaderProperties), ShaderPool::BakedLighting::MASKS);
    EXPECT_TRUE(renderSystem().getBakedLightingTexture().isCreated());
    EXPECT_GOLDEN("baked_wall_blocks_light");
    const std::vector<uint8_t> image = shot();
    const int lit = luma(image, pixelAt(200, 200));
    const int dark = luma(image, pixelAt(440, 200));
    EXPECT_GT(lit, dark + 60) << "the far half is lit by the light behind the wall";

    // the red control: the same light Realtime lights both halves (no shadow anywhere)
    light.getComponent<LightComponent>().bakeMode = LightBakeMode::REALTIME;
    ASSERT_TRUE(render());
    const std::vector<uint8_t> realtime = shot();
    EXPECT_GT(luma(realtime, pixelAt(440, 200)), dark + 12);

    // Dynamic Shadows on: min(baked, shadow map), the same far half
    light.getComponent<LightComponent>().bakeMode = LightBakeMode::MIXED;
    light.setShadows(true);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> both = shot();
    EXPECT_LE(std::abs(luma(both, pixelAt(440, 200)) - dark), 6);
    EXPECT_LE(std::abs(luma(both, pixelAt(200, 200)) - lit), 6);
    EXPECT_NO_ENGINE_ERRORS();
}

// AC12: the bake of the room against the same light Realtime and shadowed: the mean difference is
// under 2 % outside a 4-texel band around the shadow's edges (the band: where masks eroded and
// dilated by 4 texels draw differently)
TEST_F(BakedLightingGpu, BakedMatchesRealtime){
    JASPER_REQUIRE_GPU();
    roomWallHeight = 1.0f;
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Primitive wall(&scene);
    roomWall(wall);
    Light light(&scene);
    roomLight(light, true);
    // a source of 0.3 m: soft edges on both sides, which the band leaves out and inside which the
    // two draw measurably otherwise (a filtered shadow map against the bake's 16 rays a texel)
    LightComponent& component = light.getComponent<LightComponent>();
    component.softShadows = true;
    component.shadowSourceRadius = 0.3f;
    const float sourceRadius = component.shadowSourceRadius;

    // the realtime shadow
    ASSERT_TRUE(render());
    const std::vector<uint8_t> realtime = shot();

    // the bake's, the light casting no shadow map
    light.setShadows(false);
    auto bakeWith = [&](int grow){
        HandBake bake(ROOM_PAGE, 1, 0);
        bake.light(light, 0);
        const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
        const float texel = 1.0f / (float)ROOM_SIZE;
        bake.mask(receiver, 0, [&](float u, float v){
            float value = roomSoftCoverage(u, v, sourceRadius);
            for (int dj = -std::abs(grow); dj <= std::abs(grow); dj++){
                for (int di = -std::abs(grow); di <= std::abs(grow); di++){
                    const float other = roomSoftCoverage(std::clamp(u + di * texel, 0.0f, 1.0f), std::clamp(v + dj * texel, 0.0f, 1.0f), sourceRadius);
                    value = grow > 0 ? std::max(value, other) : std::min(value, other);
                }
            }
            return value;
        });
        scene.getBakedLightingRuntime().setData(bake.data);
        EXPECT_TRUE(render());
        return shot();
    };
    const std::vector<uint8_t> dilated = bakeWith(4);
    const std::vector<uint8_t> eroded = bakeWith(-4);
    const std::vector<uint8_t> baked = bakeWith(0);
    EXPECT_GOLDEN("baked_matches_realtime");

    std::vector<bool> outsideBand(realtime.size() / 4);
    size_t band = 0;
    for (size_t p = 0; p < outsideBand.size(); p++){
        bool same = true;
        for (int c = 0; c < 3; c++)
            same = same && std::abs((int)dilated[p * 4 + c] - (int)eroded[p * 4 + c]) <= 2;
        outsideBand[p] = same;
        band += same ? 0 : 1;
    }
    EXPECT_GT(band, 0u) << "no shadow edge in view";
    const double difference = bakedMeanDifference(baked, realtime, outsideBand);
    std::vector<bool> insideBand(outsideBand.size());
    for (size_t p = 0; p < insideBand.size(); p++)
        insideBand[p] = !outsideBand[p];
    const double inside = bakedMeanDifference(baked, realtime, insideBand);
    std::printf("[baked] baked against realtime: mean difference %.4f outside a band of %zu pixels, %.4f inside it\n", difference, band, inside);
    EXPECT_LT(difference, 0.02);
    EXPECT_GT(inside, 0.0) << "the band shows no difference: nothing for the 2 % rule to leave out";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC12: eight Mixed lights in two mask layers, each its own channel and pattern; Tiled and Per
// Object (the lights' rows and the block's vectors) draw them alike
TEST_F(BakedLightingGpu, BakedEightLights){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    std::vector<std::unique_ptr<Light>> lights;
    HandBake bake(ROOM_PAGE, 2, 0);
    for (int i = 0; i < 8; i++){
        auto light = std::make_unique<Light>(&scene);
        light->setType(LightType::POINT);
        light->setPosition(-3.5f + (float)i, 1.2f, (i % 2) ? 1.5f : -1.5f);
        light->setRange(3.0f);
        light->setIntensity(4.0f);
        light->setColor(0.3f + 0.7f * (float)((i * 37) % 11) / 10.0f, 0.3f + 0.7f * (float)((i * 53) % 7) / 6.0f,
                        0.3f + 0.7f * (float)((i * 71) % 5) / 4.0f);
        light->setShadows(false);
        bake.light(*light, i);
        lights.push_back(std::move(light));
    }
    const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
    for (int i = 0; i < 8; i++){
        // stripes of i + 2 a side, slanted by the light
        bake.mask(receiver, i, [i](float u, float v){
            return ((int)std::floor((u + v * (float)(i % 3)) * (float)(i + 2)) % 2) ? 1.0f : 0.15f;
        });
    }
    scene.getBakedLightingRuntime().setData(bake.data);

    LightingTiers::setLightMode(LightMode::TILED);
    ASSERT_TRUE(render());
    EXPECT_NE(meshOf(floor).submeshes[0].shaderProperties & ShaderPool::getLightingProperty(ShaderPool::LightingFeature::TILED_LIGHTS), 0u);
    EXPECT_GOLDEN("baked_eight_lights");
    const std::vector<uint8_t> tiled = shot();

    LightingTiers::setLightMode(LightMode::PER_OBJECT);
    ASSERT_TRUE(render());
    const std::vector<bool> all(tiled.size() / 4, true);
    EXPECT_LT(bakedMeanDifference(tiled, shot(), all), 0.01) << "Per Object draws the baked lights otherwise";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC12: two receivers with one geometry, each its own place in the atlas and its own mask
TEST_F(BakedLightingGpu, BakedTwoInstancesOfOneMesh){
    JASPER_REQUIRE_GPU();
    Mesh left(&scene);
    Mesh right(&scene);
    bakedFloor(left, scene, 3.5f, -2.0f, 0.0f);
    bakedFloor(right, scene, 3.5f, 2.0f, 0.0f);
    Light light(&scene);
    light.setType(LightType::POINT);
    light.setPosition(0.0f, 2.0f, 0.0f);
    light.setRange(8.0f);
    light.setIntensity(10.0f);
    light.setShadows(false);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    const int a = bake.receiver(left, 0, 0, 28);
    const int b = bake.receiver(right, 32, 32, 28);
    bake.mask(a, 0, [](float u, float v){ return (u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f) < 0.09f ? 0.0f : 1.0f; });
    bake.mask(b, 0, [](float u, float v){ return ((int)(u * 4.0f) + (int)(v * 4.0f)) % 2 ? 1.0f : 0.0f; });
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_two_instances_of_one_mesh");
    const std::vector<uint8_t> image = shot();
    EXPECT_LT(luma(image, pixelAt(225, 183)) + 20, luma(image, pixelAt(215, 234)))
        << "the left receiver's disc of shadow";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC12, R36: a receiver drawn at LOD 1 reads the masks as at LOD 0 (the levels share its vertices)
TEST_F(BakedLightingGpu, BakedLod1){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f, 24);
    Primitive wall(&scene);
    roomWall(wall);
    Light light(&scene);
    roomLight(light, false);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
    bake.mask(receiver, 0, roomCoverage);
    scene.getBakedLightingRuntime().setData(bake.data);

    const MeshComponent& mesh = meshOf(floor);
    ASSERT_TRUE(render());
    for (int i = 0; i < 600 && mesh.numLods < 2; i++)
        GpuEnvironment::drawFrames(1);
    ASSERT_GT(mesh.numLods, 1u) << "the floor has no level 1";
    const std::vector<uint8_t> lod0 = shot();
    floor.forceLod(1);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_lod1");
    const std::vector<bool> all(lod0.size() / 4, true);
    EXPECT_LT(bakedMeanDifference(lod0, shot(), all), 0.01);
    floor.forceLod(-1);
    EXPECT_NO_ENGINE_ERRORS();
}

// AC12, R33: baked shadows show in a scene where no light has shadows on (and nothing could cast)
TEST_F(BakedLightingGpu, BakedWithoutAShadowCastingLight){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Light light(&scene);
    roomLight(light, false);
    light.setPosition(0.0f, 2.0f, 0.0f);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
    // a ring of shadow with a soft inner edge
    bake.mask(receiver, 0, [](float u, float v){
        const float r = std::sqrt((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f));
        return (r > 0.2f && r < 0.3f) ? 0.0f : std::clamp((r - 0.08f) * 10.0f, 0.0f, 1.0f);
    });
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    EXPECT_EQ(meshOf(floor).submeshes[0].shaderProperties & shaderPropertyBit(4), 0u) << "a variant with shadows";
    EXPECT_GOLDEN("baked_without_a_shadow_casting_light");
    const std::vector<uint8_t> image = shot();
    EXPECT_LT(luma(image, pixelAt(320, 257)) + 20, luma(image, pixelAt(320, 310)));
    EXPECT_NO_ENGINE_ERRORS();
}

// R33: that variant binds no shadow atlas
TEST_F(BakedLightingGpu, NoShadowAtlasBoundWithoutShadowCasters){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Light light(&scene);
    roomLight(light, false);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    bake.mask(bake.receiver(floor, 0, 0, ROOM_SIZE), 0, roomCoverage);
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    const Submesh& submesh = meshOf(floor).submeshes[0];
    ASSERT_NE(submesh.shaderProperties & ShaderPool::getBakedLightingMask(), 0u);
    ASSERT_TRUE(submesh.shader);
    ShaderData& data = submesh.shader->shaderData;
    EXPECT_EQ(data.getTextureIndex(TextureShaderType::SHADOWATLAS).first, -1);
    EXPECT_EQ(data.getTextureIndex(TextureShaderType::SHADOWPOINTATLAS).first, -1);
    EXPECT_NE(data.getTextureIndexByName("u_bakedLighting").first, -1);
    EXPECT_NO_ENGINE_ERRORS();
}

// R55: a receiver loading while its baked variant builds draws a stand-in (the plain variant, which
// lacks the bake by design: ShaderPool::getFallbackProperties), which is no fallback: no "no baked
// lighting" warning and no variant_without_baked_lighting entry, before or after its own variant
// comes. A first floor makes the plain variant ready; the builder holds the baked variants
// "building" (the ShaderPool hook LightingGpu's OIT test uses) while a second floor, the receiver,
// loads (a loaded mesh keeps its variant until the new one is made, so only a first load stands in).
// Both floors have vertex colours: the pool keeps what earlier tests made, and none made these
TEST_F(BakedLightingGpu, StandInIsNotABakedFallback){
    JASPER_REQUIRE_GPU();
    Mesh plainFloor(&scene);
    bakedFloor(plainFloor, scene, 8.0f, 0.0f, -9.0f, 1, 4);
    Light light(&scene);
    roomLight(light, false);
    ASSERT_TRUE(render());
    ASSERT_EQ(meshOf(plainFloor).submeshes[0].shaderProperties & ShaderPool::getBakedLightingMask(), 0u);

    std::atomic<bool> held{true};
    std::atomic<int> heldAsks{0};
    ShaderPool::setShaderBuilder([&held, &heldAsks](ShaderKey key){
        if (ShaderPool::getShaderTypeFromKey(key) == ShaderType::MESH &&
                (ShaderPool::getPropertiesFromKey(key) & ShaderPool::getBakedLightingMask()) && held.load()){
            heldAsks.fetch_add(1);
            return ShaderBuildResult({}, ResourceLoadState::Loading);
        }
        return RuntimeShaderCompiler::request(key);
    });
    struct BuilderReset{ ~BuilderReset(){ ShaderPool::setShaderBuilder(nullptr); } } reset;

    LogCapture log;
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f, 1, 4);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    bake.mask(bake.receiver(floor, 0, 0, ROOM_SIZE), 0, roomCoverage);
    scene.getBakedLightingRuntime().setData(bake.data);
    ASSERT_TRUE(GpuEnvironment::runFrames([&heldAsks](){ return heldAsks.load() > 0; }))
        << "the baked variant was never asked for";
    const Submesh& standIn = meshOf(floor).submeshes[0];
    ASSERT_EQ(ShaderPool::getBakedLighting(standIn.shaderProperties), ShaderPool::BakedLighting::MASKS);
    ASSERT_TRUE(standIn.shader && standIn.shader->isCreated()) << "the floor draws nothing while its variant builds";
    ASSERT_EQ(standIn.shader->shaderData.getTextureIndexByName("u_bakedLighting").first, -1) << "not the stand-in";
    EXPECT_EQ(log.count(D_LOG_WARN, "no baked lighting"), 0u);
    EXPECT_TRUE(renderSystem().getBakedLightingFallbacks().empty());

    held.store(false);
    ASSERT_TRUE(render()) << "the scene never finished loading once the baked variant could build";
    EXPECT_NE(meshOf(floor).submeshes[0].shader->shaderData.getTextureIndexByName("u_bakedLighting").first, -1);
    EXPECT_EQ(log.count(D_LOG_WARN, "no baked lighting"), 0u);
    EXPECT_TRUE(renderSystem().getBakedLightingFallbacks().empty());
    EXPECT_NO_ENGINE_ERRORS();
}

// R87: a player whose build lacks a receiver's baked variant draws it with the plain one, and says so
// once ("is not in this build"), not also as an R55 fallback ("no baked lighting"). The build is the
// test's shader folder without the receiver's variant, with the runtime compiler off ('Vc3' floors:
// variants no other test made)
TEST_F(BakedLightingGpu, AVariantTheBuildLacksWarnsOnce){
    JASPER_REQUIRE_GPU();
    Mesh plainFloor(&scene);
    bakedFloor(plainFloor, scene, 8.0f, 0.0f, -9.0f, 1, 3);
    Light light(&scene);
    roomLight(light, false);
    ASSERT_TRUE(render());
    const Submesh& plain = meshOf(plainFloor).submeshes[0];
    const ShaderKey plainKey = ShaderPool::getShaderKey(ShaderType::MESH, plain.shaderProperties, plain.customShaderId);
    ASSERT_EQ(plain.shaderProperties & ShaderPool::getBakedLightingMask(), 0u);

    // the build: the plain variant's file in the shader folder, and the built-in Lit's baked one (a
    // build ships it: the Lit Quality fork's stand-in while the fork's is created)
    const uint64_t bakedProperties = plain.shaderProperties | ShaderPool::getBakedLightingProperty(ShaderPool::BakedLighting::MASKS);
    const std::string reference = ShaderPool::getCustomShaderName(plain.customShaderId);
    std::vector<std::filesystem::path> files;
    struct BuildReset{
        std::vector<std::filesystem::path>* files;
        ~BuildReset(){
            RuntimeShaderCompiler::setEnabled(true);
            std::error_code ec;
            for (const std::filesystem::path& file : *files) std::filesystem::remove(file, ec);
        }
    } reset{&files};
    for (const ShaderKey key : {plainKey, ShaderPool::getShaderKey(ShaderType::MESH, bakedProperties, 0)}){
        const uint16_t customId = ShaderPool::getCustomIdFromKey(key);
        CustomShaderSources sources;
        if (customId)
            sources = ShaderVariantCompiler::resolveCustomShaderSources(reference, nullptr);
        ShaderData built;
        std::string error;
        ASSERT_TRUE(ShaderVariantCompiler::compile(key, ShaderPool::getShaderBackend(), customId ? &sources : nullptr, built, &error)) << error;
        files.push_back(std::filesystem::path(TestSystem::get().getShaderPath()) /
            (ShaderPool::getShaderStr(ShaderType::MESH, ShaderPool::getPropertiesFromKey(key), customId) + "_" + ShaderPool::getShaderLangStr() + ".sdat"));
        ASSERT_TRUE(ShaderDataSerializer::writeToFile(files.back().string(), ShaderPool::getStorageKey(key), built, &error)) << error;
    }
    RuntimeShaderCompiler::setEnabled(false);

    LogCapture log;
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f, 1, 3);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    bake.mask(bake.receiver(floor, 0, 0, ROOM_SIZE), 0, roomCoverage);
    scene.getBakedLightingRuntime().setData(bake.data);
    ASSERT_TRUE(render()) << "the receiver never loaded with the plain variant in its place";
    ASSERT_EQ(ShaderPool::getBakedLighting(meshOf(floor).submeshes[0].shaderProperties), ShaderPool::BakedLighting::MASKS);
    EXPECT_EQ(log.count(D_LOG_WARN, "is not in this build"), 1u);
    EXPECT_EQ(log.count(D_LOG_WARN, "no baked lighting"), 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// AC19, R58: a scene without baked data draws the same passes with the same variants and textures,
// a runtime made and left empty changing nothing
TEST_F(BakedLightingGpu, NoBakeSamePassesAndBindings){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Primitive wall(&scene);
    roomWall(wall);
    Light light(&scene);
    roomLight(light, true);

    auto frame = [&](){
        EXPECT_TRUE(render());
        GpuEnvironment::drawFrames(2);
        std::vector<std::string> record;
        for (const PassRecord& pass : SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false).passes)
            record.push_back(std::string("pass ") + pass.label);
        for (Mesh* mesh : {(Mesh*)&floor, (Mesh*)&wall}){
            const Submesh& submesh = meshOf(*mesh).submeshes[0];
            record.push_back(ShaderPool::getShaderStr(ShaderType::MESH, submesh.shaderProperties, submesh.customShaderId));
            if (submesh.shader){
                for (const ShaderStage& stage : submesh.shader->shaderData.stages){
                    record.push_back("textures " + std::to_string(stage.textures.size()));
                    for (const ShaderUniformBlock& block : stage.uniformblocks)
                        record.push_back(block.name + " " + std::to_string(block.sizeBytes));
                }
            }
        }
        return record;
    };
    const std::vector<std::string> before = frame();
    const std::vector<uint8_t> image = shot();
    EXPECT_EQ(scene.findBakedLightingRuntime(), nullptr);

    // the runtime made, given nothing (an empty bake), then cleared
    scene.getBakedLightingRuntime().setData(std::make_shared<BakedLightingData>());
    EXPECT_FALSE(scene.getBakedLightingRuntime().hasData());
    EXPECT_EQ(frame(), before);
    scene.getBakedLightingRuntime().clear();
    EXPECT_EQ(frame(), before);
    EXPECT_FALSE(renderSystem().getBakedLightingTexture().isCreated());
    for (const std::string& line : before)
        EXPECT_EQ(line.find("Bk"), std::string::npos) << line;
    const std::vector<bool> all(image.size() / 4, true);
    EXPECT_EQ(bakedMeanDifference(image, shot(), all), 0.0);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {
    // the bounce room: the floor lit by its light on the -x half only (the bake's mask) and bounced
    // on all of it, more towards +z
    void bounceRoom(Scene& scene, Mesh& floor, Light& light){
        bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
        light.setType(LightType::POINT);
        light.setPosition(0.0f, 2.5f, 0.0f);
        light.setRange(10.0f);
        light.setIntensity(12.0f);
        light.setShadows(false);
        light.getComponent<LightComponent>().bakeBounce = true;
        HandBake bake(ROOM_PAGE, 1, 1);
        // (a bounce factor is irradiance per unit intensity divided by pi: BakedLightingData.h)
        bake.light(light, 0, 0, 0.04f);
        const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
        bake.mask(receiver, 0, [](float u, float){ return u < 0.5f ? 1.0f : 0.0f; });
        bake.bounce(receiver, 0, 0.04f, [](float u, float v){ return 0.04f * v * (0.5f + 0.5f * u); });
        scene.getBakedLightingRuntime().setData(bake.data);
    }
}

// AC16, R49: the bounce light of a baked light on its receiver, where the mask leaves it unlit too
TEST_F(BakedLightingGpu, BakedBounceRoom){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    Light light(&scene);
    bounceRoom(scene, floor, light);
    ASSERT_TRUE(render());
    EXPECT_EQ(ShaderPool::getBakedLighting(meshOf(floor).submeshes[0].shaderProperties), ShaderPool::BakedLighting::MASKS_AND_BOUNCE);
    EXPECT_GOLDEN("baked_bounce_room");
    const std::vector<uint8_t> image = shot();
    const int near = luma(image, pixelAt(400, 95));
    const int far = luma(image, pixelAt(440, 320));
    EXPECT_GT(far, near + 20) << "no bounce where the light is masked out";

    // the red control: Indirect Multiplier 0 takes it away
    light.getComponent<LightComponent>().indirectMultiplier = 0.0f;
    ASSERT_TRUE(render());
    const std::vector<uint8_t> unbounced = shot();
    EXPECT_LE(std::abs(luma(unbounced, pixelAt(440, 320)) - luma(unbounced, pixelAt(400, 95))), 6);
    EXPECT_LT(luma(unbounced, pixelAt(440, 320)) + 20, far);
    EXPECT_NO_ENGINE_ERRORS();
}

// AC16, R49: the same bake follows the light's colour (red, then blue) with no rebake
TEST_F(BakedLightingGpu, BakedBounceFollowsColor){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    Light light(&scene);
    bounceRoom(scene, floor, light);
    const size_t bounced = pixelAt(440, 320);

    light.setColor(1.0f, 0.1f, 0.1f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> red = shot();
    EXPECT_GT(red[bounced * 4], red[bounced * 4 + 2] + 20);

    light.setColor(0.1f, 0.1f, 1.0f);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_bounce_follows_color");
    const std::vector<uint8_t> blue = shot();
    EXPECT_GT(blue[bounced * 4 + 2], blue[bounced * 4] + 20);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {
    // the room light's depth tile: the wall and the floor, as fractions of its range
    float roomDepth(const Vector3& direction, float range){
        float distance = rayToBox(ROOM_LIGHT, direction, WALL_LOW, Vector3(WALL_HIGH.x, roomWallHeight, WALL_HIGH.z));
        if (direction.y < -1e-6f)
            distance = std::min(distance, -ROOM_LIGHT.y / direction.y);
        return distance / range;
    }

    // the pixels of `a` darker than `b` by more than `by` (in any channel)
    size_t darkerPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int by){
        size_t count = 0;
        for (size_t p = 0; p + 3 < a.size() && p + 3 < b.size(); p += 4){
            const int la = (a[p] + a[p + 1] + a[p + 2]) / 3;
            const int lb = (b[p] + b[p + 1] + b[p + 2]) / 3;
            count += (lb - la > by) ? 1 : 0;
        }
        return count;
    }
}

// AC14, R38: a mesh that is not a baked receiver (a character) behind the wall takes its shadow from
// the light's depth tile: dark, where the light Realtime lights it
TEST_F(BakedLightingGpu, BakedCharacterBehindWall){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Primitive wall(&scene);
    roomWall(wall);
    Primitive character(&scene);
    character.createBox(0.6f, 1.4f, 0.6f);
    character.setPosition(1.8f, 0.7f, 1.0f);
    character.setColor(0.8f, 0.7f, 0.6f);
    Light light(&scene);
    roomLight(light, false);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    bake.mask(bake.receiver(floor, 0, 0, ROOM_SIZE), 0, roomCoverage);
    bake.depthTile(0, 64, [](const Vector3& direction){ return roomDepth(direction, 10.0f); });
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    EXPECT_EQ(ShaderPool::getBakedLighting(meshOf(character).submeshes[0].shaderProperties), ShaderPool::BakedLighting::DEPTH_TILES);
    EXPECT_TRUE(renderSystem().getBakedDepthTexture().getWidth() == 66);
    EXPECT_GOLDEN("baked_character_behind_wall");
    const std::vector<uint8_t> baked = shot();

    // the red control: the light Realtime (no tile, no shadow) lights the character
    light.getComponent<LightComponent>().bakeMode = LightBakeMode::REALTIME;
    ASSERT_TRUE(render());
    EXPECT_GT(darkerPixels(baked, shot(), 30), 2000u) << "the character behind the wall is lit through it";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {
    // a baked floor lit from above with nothing in the bake shadowing it, a light with an empty
    // depth tile (nothing within its range) and Dynamic Shadows on, every frame redrawn
    void casterRoom(Scene& scene, Mesh& floor, Light& light, HandBake& bake){
        bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
        light.setType(LightType::POINT);
        light.setPosition(0.0f, 3.0f, 0.0f);
        light.setRange(10.0f);
        light.setIntensity(14.0f);
        light.setShadows(true);
        light.setShadowUpdateMode(ShadowUpdateMode::EVERY_FRAME);
        bake.light(light, 0);
        bake.mask(bake.receiver(floor, 0, 0, ROOM_SIZE), 0, [](float, float){ return 1.0f; });
        bake.depthTile(0, 32, [](const Vector3&){ return 1.0f; });
    }

    uint32_t shadowDraws(const RenderSystem& renderSystem){
        uint32_t draws = 0;
        for (uint32_t count : renderSystem.getShadowStats().drawCalls)
            draws += count;
        return draws;
    }

    // the shadow map views a loaded shadowed variant ('Shw') of the mesh binds that are no longer
    // alive: its draw would be dropped (sokol's validation layer, on in Debug builds, reports it)
    size_t deadShadowBindings(MeshComponent& mesh){
        size_t dead = 0;
        for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
            Submesh& submesh = mesh.submeshes[s];
            if (!mesh.loaded || !submesh.shader || !(submesh.shaderProperties & (1u << 4)))
                continue;
            for (TextureShaderType type : {TextureShaderType::SHADOWATLAS, TextureShaderType::SHADOWATLASRAW, TextureShaderType::SHADOWPOINTATLAS}){
                uint32_t view = 0, sampler = 0;
                submesh.render.getTextureBinding(submesh.shader->shaderData.getTextureIndex(type), view, sampler);
                if (view != 0 && sg_query_view_state(sg_view{view}) != SG_RESOURCESTATE_VALID)
                    dead++;
            }
        }
        return dead;
    }
}

// AC14, R39: a moving caster (not a contributor) casts on the baked floor through the light's slot,
// which draws it alone
TEST_F(BakedLightingGpu, BakedDynamicCasterOnBakedFloor){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    Light light(&scene);
    HandBake bake(ROOM_PAGE, 1, 0);
    casterRoom(scene, floor, light, bake);
    floor.getComponent<MeshComponent>().contributeBakedLighting = true;
    Primitive caster(&scene);
    caster.createBox(1.0f, 0.3f, 1.0f);
    caster.setPosition(0.8f, 1.5f, 0.8f);
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    EXPECT_TRUE(renderSystem().isBakedShadowSlot(light.getEntity()));
    EXPECT_GE(light.getComponent<LightComponent>().shadowMapIndex, 0);
    EXPECT_GOLDEN("baked_dynamic_caster_on_baked_floor");
    const std::vector<uint8_t> shadowed = shot();
    light.setShadows(false);
    // the last shadowed light gone, its atlas is freed while the shadowed variants draw on until the
    // ones without shadows are built: they sample the stand-ins meanwhile
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(deadShadowBindings(floor.getComponent<MeshComponent>()) + deadShadowBindings(caster.getComponent<MeshComponent>()), 0u);
    ASSERT_TRUE(render());
    EXPECT_GT(darkerPixels(shadowed, shot(), 20), 1000u) << "no shadow of the caster on the baked floor";
    EXPECT_NO_ENGINE_ERRORS();
}

// R39, R64: with no caster outside the bake within its range, the light holds no slot and draws no shadow
TEST_F(BakedLightingGpu, NoSlotWithoutMovingCasterInRange){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    Light light(&scene);
    HandBake bake(ROOM_PAGE, 1, 0);
    casterRoom(scene, floor, light, bake);
    floor.getComponent<MeshComponent>().contributeBakedLighting = true;
    Primitive caster(&scene);
    caster.createBox(1.0f, 0.3f, 1.0f);
    caster.setPosition(40.0f, 1.5f, 0.0f);
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    EXPECT_FALSE(renderSystem().isBakedShadowSlot(light.getEntity()));
    EXPECT_EQ(light.getComponent<LightComponent>().shadowMapIndex, -1);
    EXPECT_EQ(shadowDraws(renderSystem()), 0u);

    // the caster comes within range: a slot, and draws again
    caster.setPosition(0.8f, 1.5f, 0.8f);
    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    EXPECT_GE(light.getComponent<LightComponent>().shadowMapIndex, 0);
    EXPECT_GT(shadowDraws(renderSystem()), 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// R39: the slot of a BAKED light with a tile draws the casters that are not contributors alone; the
// same light Realtime draws the contributors too
TEST_F(BakedLightingGpu, ShadowPassDrawsOnlyNonContributors){
    JASPER_REQUIRE_GPU();
    const bool batching = Engine::isDynamicBatching();
    const bool instancing = Engine::isGpuInstancingEnabled();
    Engine::setDynamicBatching(false);
    Engine::setGpuInstancingEnabled(false);
    Mesh floor(&scene);
    Light light(&scene);
    HandBake bake(ROOM_PAGE, 1, 0);
    casterRoom(scene, floor, light, bake);
    floor.getComponent<MeshComponent>().contributeBakedLighting = true;
    std::vector<std::unique_ptr<Primitive>> pillars;
    for (int i = 0; i < 4; i++){
        auto pillar = std::make_unique<Primitive>(&scene);
        pillar->createBox(0.3f, 1.0f, 0.3f);
        pillar->setPosition(-2.0f + (float)i * 1.3f, 0.5f, -2.0f);
        pillar->getComponent<MeshComponent>().contributeBakedLighting = true;
        pillars.push_back(std::move(pillar));
    }
    Primitive caster(&scene);
    caster.createBox(1.0f, 0.3f, 1.0f);
    caster.setPosition(0.8f, 1.5f, 0.8f);
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    ASSERT_TRUE(renderSystem().isBakedShadowSlot(light.getEntity()));
    const uint32_t baked = shadowDraws(renderSystem());

    light.getComponent<LightComponent>().bakeMode = LightBakeMode::REALTIME;
    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    EXPECT_FALSE(renderSystem().isBakedShadowSlot(light.getEntity()));
    const uint32_t realtime = shadowDraws(renderSystem());
    std::printf("[baked] shadow draws: %u through the baked slot, %u through the full one\n", baked, realtime);
    EXPECT_GT(baked, 0u);
    EXPECT_LT(baked, realtime);
    Engine::setDynamicBatching(batching);
    Engine::setGpuInstancingEnabled(instancing);
    EXPECT_NO_ENGINE_ERRORS();
}

// R13, R39: a BAKED light without a depth tile keeps a full slot (its shadows come from S10 for
// what is not a receiver)
TEST_F(BakedLightingGpu, LightWithoutTileKeepsAFullSlot){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    Light light(&scene);
    HandBake bake(ROOM_PAGE, 1, 0);
    casterRoom(scene, floor, light, bake);
    floor.getComponent<MeshComponent>().contributeBakedLighting = true;
    bake.data->lights[0].depthTile = -1;
    bake.data->depth.clear();
    bake.data->depthAtlasSize = 0;
    bake.data->depthTileSize = 0;
    scene.getBakedLightingRuntime().setData(bake.data);

    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    EXPECT_FALSE(renderSystem().isBakedShadowSlot(light.getEntity()));
    EXPECT_GE(light.getComponent<LightComponent>().shadowMapIndex, 0);
    EXPECT_GT(shadowDraws(renderSystem()), 0u) << "the floor, a contributor, is drawn into the full slot";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC14, R40: a BAKED fog light with a tile does not scatter through the wall, with light shafts on and
// Dynamic Shadows off
TEST_F(BakedLightingGpu, BakedFogLightWall){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Primitive wall(&scene);
    roomWall(wall);
    Light light(&scene);
    roomLight(light, false);
    light.setIntensity(4.0f);
    HandBake bake(ROOM_PAGE, 1, 0);
    bake.light(light, 0);
    bake.mask(bake.receiver(floor, 0, 0, ROOM_SIZE), 0, roomCoverage);
    bake.depthTile(0, 64, [](const Vector3& direction){ return roomDepth(direction, 10.0f); });
    scene.getBakedLightingRuntime().setData(bake.data);
    Fog fog(&scene);
    fog.setType(FogType::HEIGHT);
    fog.setColor(0.01f, 0.01f, 0.015f);
    fog.setAttenuationDistance(40.0f);
    fog.setBaseHeight(4.0f);
    fog.setMaximumHeight(20.0f);
    fog.setDirectionalInscattering(0.0f);
    fog.setAnisotropy(0.0f);
    fog.setVolumetric(true);
    fog.setVolumetricDistance(30.0f);
    fog.setSkyFill(false);
    fog.setLightShafts(true);

    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    const AtmosphereInfo& info = renderSystem().getAtmosphereInfo(0);
    ASSERT_EQ(info.fogLights.size(), 1u);
    EXPECT_TRUE(info.fogLights[0].scattered);
    EXPECT_TRUE(info.fogLights[0].shadowed) << "the tile shadows it in the fog";
    EXPECT_GOLDEN("baked_fog_light_wall");
    const std::vector<uint8_t> baked = shot();

    // the red control: Realtime and unshadowed, the light scatters on the wall's far side too
    light.getComponent<LightComponent>().bakeMode = LightBakeMode::REALTIME;
    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(2);
    EXPECT_GT(darkerPixels(baked, shot(), 8), 2000u);
    EXPECT_NO_ENGINE_ERRORS();
}

// R69: the Scene view's baked Draw Modes on a room of two Mixed lights either side of the wall (the
// right one short: the floor's left part is out of its range). Baked Shadow Mask without a selection
// shows the mean coverage of the lights reaching a texel (left: white, the left light alone; right:
// mid grey, the left light behind the wall), with the right light selected its coverage alone (black
// out of its range); a mesh that does not receive draws slate. Baked Bounce and Lightmap Texel
// Density draw the bake too
TEST_F(BakedLightingGpu, BakedDrawModes){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Primitive wall(&scene);
    roomWall(wall);
    Light left(&scene);
    roomLight(left, false);
    Light right(&scene);
    right.setType(LightType::POINT);
    right.setPosition(2.0f, 2.5f, 0.0f);
    right.setRange(3.5f);
    right.setIntensity(8.0f);
    right.setShadows(false);
    HandBake bake(ROOM_PAGE, 1, 1);
    bake.light(left, 0, 0, 0.04f);
    bake.light(right, 1);
    const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
    bake.mask(receiver, 0, roomCoverage);
    // the right light sees its own side: 1 within its range there, 0 elsewhere (as the baker leaves a
    // channel out of its light's range)
    bake.mask(receiver, 1, [](float u, float v){
        const Vector3 point(u * 8.0f - 4.0f, 0.0f, v * 8.0f - 4.0f);
        return (point.x > 0.1f && (point - Vector3(2.0f, 2.5f, 0.0f)).length() < 3.5f) ? 1.0f : 0.0f;
    });
    bake.bounce(receiver, 0, 0.04f, [](float u, float v){ return 0.04f * v * (0.5f + 0.5f * u); });
    scene.getBakedLightingRuntime().setData(bake.data);

    renderSystem().setDrawMode(ViewDrawMode::BAKED_SHADOW_MASK);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_mask_view_all");
    const std::vector<uint8_t> all = shot();
    EXPECT_GT(luma(all, pixelAt(160, 300)), 200) << "the left light alone reaches the floor's left: white";
    const int mid = luma(all, pixelAt(470, 220));
    EXPECT_GT(mid, 60) << "the right side: the right light lit, the left behind the wall";
    EXPECT_LT(mid, 200);

    renderSystem().setBakedViewLight(right.getEntity());
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_mask_view_selected");
    const std::vector<uint8_t> selected = shot();
    EXPECT_LT(luma(selected, pixelAt(160, 300)), 20) << "out of the selected light's range: black";
    EXPECT_GT(luma(selected, pixelAt(470, 220)), 200);
    renderSystem().setBakedViewLight(NULL_ENTITY);

    renderSystem().setDrawMode(ViewDrawMode::BAKED_BOUNCE);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_bounce_view");
    const std::vector<uint8_t> bounce = shot();
    EXPECT_GT(luma(bounce, pixelAt(220, 330)), luma(bounce, pixelAt(240, 100)) + 10) << "the bounce grows towards +z";

    renderSystem().setDrawMode(ViewDrawMode::LIGHTMAP_TEXEL_DENSITY);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_texel_density_view");
    const std::vector<uint8_t> density = shot();
    // a checker: neighbouring texels differ
    int changes = 0;
    for (int x = 150; x < 450; x++)
        changes += std::abs(luma(density, pixelAt(x, 250)) - luma(density, pixelAt(x + 1, 250))) > 20 ? 1 : 0;
    EXPECT_GT(changes, 10);
    renderSystem().setDrawMode(ViewDrawMode::SHADED);
    EXPECT_NO_ENGINE_ERRORS();
}

class LightPatternsGpu : public BakedLightingGpu {};

// AC15, R42: the eight patterns on a plain lit floor at a fixed phase (no bake needed: R43)
TEST_F(LightPatternsGpu, EachPatternDraws){
    JASPER_REQUIRE_GPU();
    Primitive floor(&scene);
    floor.createPlane(10.0f, 10.0f);
    floor.setColor(0.8f, 0.8f, 0.8f);
    Light light(&scene);
    light.setType(LightType::POINT);
    // pointing along +x, its up axis vertical: the rotor's blades, the disco's spots and the discoball's
    // beams turn about the vertical, so the floor shows them
    light.setPosition(0.0f, 2.5f, 0.0f);
    light.setDirection(1.0f, 0.0f, 0.0f);
    light.setRange(10.0f);
    light.setIntensity(14.0f);
    light.setShadows(false);
    LightComponent& component = light.getComponent<LightComponent>();
    component.patternSpeed = 0.0f;
    component.patternPhase = 0.2f;
    component.patternFrequency = 3.0f;
    component.discoVerticalSpeed = 0.0f;
    component.shimmerScale = 2.0f;
    component.shimmerMinimum = 0.3f;
    component.innerConeCos = 0.97f;
    component.outerConeCos = 0.94f;
    const char* names[LIGHT_PATTERN_COUNT] = {"none", "wave", "interference", "rotor", "shock", "disco", "discoball",
                                              "water_shimmer", "fire_shimmer"};
    ASSERT_TRUE(render());
    const std::vector<uint8_t> plain = shot();
    for (int pattern = 1; pattern < LIGHT_PATTERN_COUNT; pattern++){
        component.pattern = (LightPattern)pattern;
        ASSERT_TRUE(render()) << names[pattern];
        GpuEnvironment::drawFrames(1);
        EXPECT_NE(floor.getComponent<MeshComponent>().submeshes[0].shaderProperties & ShaderPool::getLightPatternsProperty(), 0u);
        EXPECT_GOLDEN(std::string("light_pattern_") + names[pattern]);
        EXPECT_GT(darkerPixels(shot(), plain, 10), 1000u) << names[pattern] << " draws the plain light";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// ---- docs/specs/baked-probes-and-indirect.md AC9, AC10, AC12

class BakedIndirectGpu : public BakedLightingGpu {};

namespace {

    // the floor of the room as a receiver of an indirect bake alone (no Mixed light, no light at all)
    std::shared_ptr<BakedLightingData> indirectFloorBake(Mesh& floor, const std::function<Vector3(float, float)>& light,
                                                         const std::function<float(float, float)>& visibility){
        HandBake bake(ROOM_PAGE, 0, 0);
        const int receiver = bake.receiver(floor, 0, 0, ROOM_SIZE);
        bake.indirect(receiver, 1.0f, light, visibility);
        return bake.data;
    }

    // the mean of the largest channel difference over the pixels whose luma differs from the
    // background's (the floor), out of 255
    double floorDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, const std::vector<uint8_t>& background){
        double sum = 0.0;
        size_t count = 0;
        for (size_t p = 0; p * 4 < a.size(); p++){
            bool floor = false;
            for (int c = 0; c < 3; c++) floor = floor || std::abs((int)background[p * 4 + c] - (int)a[p * 4 + c]) > 2;
            if (!floor) continue;
            int largest = 0;
            for (int c = 0; c < 3; c++) largest = std::max(largest, std::abs((int)a[p * 4 + c] - (int)b[p * 4 + c]));
            sum += largest;
            count++;
        }
        return count ? sum / (double)count : 255.0;
    }

    void writeFacePng(const std::string& path, uint8_t r, uint8_t g, uint8_t b){
        std::vector<uint8_t> pixels(16 * 16 * 4);
        for (size_t i = 0; i < pixels.size(); i += 4){
            pixels[i] = r;
            pixels[i + 1] = g;
            pixels[i + 2] = b;
            pixels[i + 3] = 255;
        }
        ASSERT_TRUE(stbi_write_png(path.c_str(), 16, 16, 4, pixels.data(), 16 * 4)) << path;
    }

}

// R7, R8, R21: a receiver lit by its baked indirect light alone, in a scene with no light: red on its
// -x half, near black on its +x half, where the scene ambient would light it grey
TEST_F(BakedIndirectGpu, IndirectRoom){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    floor.setColor(1.0f, 1.0f, 1.0f);
    // the red control: the scene ambient alone (no bake; lit with no light, as the bake draws it)
    scene.setLightState(LightState::ON);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> ambient = shot();
    scene.getBakedLightingRuntime().setData(indirectFloorBake(floor,
        [](float u, float){ return u < 0.5f ? Vector3(0.6f, 0.08f, 0.08f) : Vector3(0.01f, 0.01f, 0.02f); },
        [](float, float){ return 1.0f; }));
    ASSERT_TRUE(render());
    EXPECT_EQ(ShaderPool::getBakedLighting(meshOf(floor).submeshes[0].shaderProperties), ShaderPool::BakedLighting::MASKS);
    EXPECT_GOLDEN("baked_indirect_room");
    const std::vector<uint8_t> image = shot();
    const size_t left = pixelAt(200, 220), right = pixelAt(440, 220);
    EXPECT_GT(image[left * 4], image[left * 4 + 2] + 40) << "the -x half takes the red indirect light";
    EXPECT_LT(luma(image, right) + 10, luma(ambient, right)) << "the +x half is darker than the scene ambient made it";
    EXPECT_LE(std::abs((int)ambient[left * 4] - (int)ambient[left * 4 + 2]), 4) << "without the bake the floor is grey";
    EXPECT_NO_ENGINE_ERRORS();
}

// R8: a baked indirect light equal to the scene ambient draws the floor as the scene ambient does
TEST_F(BakedIndirectGpu, IndirectMatchesSceneAmbient){
    JASPER_REQUIRE_GPU();
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    // lit with no light: the control shows the scene ambient (Auto would draw a scene without lights unlit)
    scene.setLightState(LightState::ON);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> ambient = shot();
    const Vector3 sceneAmbient = scene.getGlobalIlluminationColorLinear() * scene.getGlobalIlluminationIntensity();
    scene.getBakedLightingRuntime().setData(indirectFloorBake(floor, [sceneAmbient](float, float){ return sceneAmbient; },
                                                              [](float, float){ return 1.0f; }));
    ASSERT_TRUE(render());
    const std::vector<uint8_t> baked = shot();
    // the background: the floor moved out of view
    floor.setPosition(0.0f, -100.0f, 0.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> background = shot();
    EXPECT_LT(floorDifference(baked, ambient, background), 2.0) << "the same light, the same pixels (8-bit storage aside)";
    EXPECT_NO_ENGINE_ERRORS();
}

// R8: the environment specular (here a Static probe's reflection) is scaled by the sky visibility: a
// metal floor whose -x half sees no sky reflects nothing there
TEST_F(BakedIndirectGpu, SpecularScaledBySkyVisibility){
    JASPER_REQUIRE_GPU();
    test::TempDir dir;
    const std::string face = dir.file("white.png").generic_string();
    writeFacePng(face, 240, 240, 240);
    ReflectionProbe probe(&scene);
    probe.setMode(ReflectionProbeMode::STATIC);
    probe.setBoxSize(40.0f, 40.0f, 40.0f);
    probe.setTextures(face, face, face, face, face, face);
    Mesh floor(&scene);
    bakedFloor(floor, scene, 8.0f, 0.0f, 0.0f);
    Material material = floor.getMaterial();
    material.metallicFactor = 1.0f;
    material.roughnessFactor = 0.2f;
    floor.setMaterial(material);
    floor.getComponent<MeshComponent>().receiveIBL = true;
    scene.getBakedLightingRuntime().setData(indirectFloorBake(floor, [](float, float){ return Vector3(0.0f, 0.0f, 0.0f); },
                                                              [](float u, float){ return u < 0.5f ? 0.0f : 1.0f; }));
    ASSERT_TRUE(render());
    const std::vector<uint8_t> image = shot();
    const size_t left = pixelAt(200, 220), right = pixelAt(440, 220);
    EXPECT_GT(luma(image, right), luma(image, left) + 40) << "the half that sees the sky reflects the probe";
    // the red control: every texel sees the sky
    scene.getBakedLightingRuntime().setData(indirectFloorBake(floor, [](float, float){ return Vector3(0.0f, 0.0f, 0.0f); },
                                                              [](float, float){ return 1.0f; }));
    ASSERT_TRUE(render());
    const std::vector<uint8_t> open = shot();
    EXPECT_LE(std::abs(luma(open, right) - luma(open, left)), 12);
    EXPECT_NO_ENGINE_ERRORS();
}

// R16-R18, R20: a sphere near a dark probe takes its dark ambient; one out of every probe's reach
// keeps the scene ambient; still, neither blends again; moved, the one in reach does
TEST_F(BakedIndirectGpu, ProbeDarkensRoom){
    JASPER_REQUIRE_GPU();
    Primitive inside(&scene);
    inside.createSphere(0.8f);
    inside.setPosition(-2.0f, 1.0f, 0.0f);
    inside.setColor(0.9f, 0.9f, 0.9f);
    Primitive outside(&scene);
    outside.createSphere(0.8f);
    outside.setPosition(2.0f, 1.0f, 0.0f);
    outside.setColor(0.9f, 0.9f, 0.9f);
    auto data = std::make_shared<BakedLightingData>();
    BakedLightProbe probe;
    probe.position = Vector3(-2.0f, 1.0f, 0.0f);
    for (int c = 0; c < 3; c++) probe.sh[c] = Vector4(0.0f, 0.0f, 0.0f, 0.01f);
    probe.skyVisibility = 0.0f;
    data->probes.push_back(probe);
    data->probeSpacing = 1.0f;
    scene.getBakedLightingRuntime().setData(data);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN("baked_probe_darkens");
    const std::vector<uint8_t> image = shot();
    // the spheres' centres in the 640 x 360 frame
    const int dark = luma(image, pixelAt(220, 145)), lit = luma(image, pixelAt(420, 145));
    EXPECT_LT(dark + 30, lit) << "the probed sphere is darker than the one in the scene ambient";
    EXPECT_TRUE(meshOf(inside).lights.environmentFromSh);
    EXPECT_FALSE(meshOf(outside).lights.environmentFromSh);

    // AC9: a still mesh does not blend again
    const uint64_t blends = scene.getBakedLightingRuntime().getProbeBlends();
    ASSERT_TRUE(render());
    ASSERT_TRUE(render());
    EXPECT_EQ(scene.getBakedLightingRuntime().getProbeBlends(), blends) << "nothing moved: no blend";
    inside.setPosition(-2.1f, 1.0f, 0.0f);
    ASSERT_TRUE(render());
    EXPECT_GT(scene.getBakedLightingRuntime().getProbeBlends(), blends) << "it moved: it blends again";
    EXPECT_NO_ENGINE_ERRORS();
}

// R45, measured: the receiver's indirect read, the frame time of a floor filling most of the view drawn
// as a receiver of masks alone and as one with an indirect layer (and of its bounce colour), the same
// frames each, a readback after each batch so the device has finished. On the test device (a software
// rasteriser in CI's image) the difference is an upper bound of a GPU's; printed with "R45 receiver:"
TEST_F(BakedIndirectGpu, DISABLED_ReceiverFragmentCost){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 3.0f, 0.5f);
    Mesh floor(&scene);
    bakedFloor(floor, scene, 30.0f, 0.0f, 0.0f);
    auto framesMs = [&](){
        EXPECT_TRUE(render());
        shot();
        const auto start = std::chrono::steady_clock::now();
        GpuEnvironment::drawFrames(60);
        shot();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 60.0;
    };
    auto masksOnly = [&](){
        HandBake bake(ROOM_PAGE, 1, 0);
        bake.receiver(floor, 0, 0, ROOM_SIZE);
        return bake.data;
    };
    double plain = 0.0, indirect = 0.0;
    scene.getBakedLightingRuntime().setData(masksOnly());
    plain = framesMs();
    scene.getBakedLightingRuntime().setData(indirectFloorBake(floor, [](float, float){ return Vector3(0.2f, 0.2f, 0.2f); },
                                                              [](float, float){ return 1.0f; }));
    indirect = framesMs();
    std::printf("R45 receiver: %.3f ms a frame with masks alone, %.3f ms with the indirect layer: %+.3f ms\n", plain, indirect, indirect - plain);
    EXPECT_NO_ENGINE_ERRORS();
}

class BakedReflectionGpu : public BakedLightingGpu {};

// R28: a Baked probe with its texture is bound as its maps with no capture; a metal plane in its box
// reflects it. The red control: a Static probe without a texture captures at load
TEST_F(BakedReflectionGpu, BakedProbeDoesNoCapture){
    JASPER_REQUIRE_GPU();
    test::TempDir dir;
    const std::string face = dir.file("red.png").generic_string();
    writeFacePng(face, 230, 30, 30);
    ReflectionProbe probe(&scene);
    probe.setMode(ReflectionProbeMode::BAKED);
    probe.setBoxSize(40.0f, 40.0f, 40.0f);
    probe.getComponent<ReflectionProbeComponent>().bakedTexture.setCubePaths(face, face, face, face, face, face);
    Primitive plane(&scene);
    plane.createPlane(6.0f, 6.0f);
    Material material;
    material.baseColorFactor = Vector4(0.9f, 0.9f, 0.9f, 1.0f);
    material.metallicFactor = 1.0f;
    material.roughnessFactor = 0.25f;
    plane.setMaterial(material);
    plane.getComponent<MeshComponent>().receiveIBL = true;
    ASSERT_TRUE(render());
    ASSERT_TRUE(render());
    EXPECT_TRUE(renderSystem().isReflectionProbeReady(probe.getEntity()));
    EXPECT_EQ(renderSystem().getReflectionProbeCaptureFaces(), 0u) << "no capture at load";
    EXPECT_GOLDEN("baked_reflection_probe");
    const std::vector<uint8_t> image = shot();
    const size_t centre = pixelAt(320, 220);
    EXPECT_GT(image[centre * 4], image[centre * 4 + 1] + 30) << "the plane reflects the red cube";

    probe.setMode(ReflectionProbeMode::STATIC);
    ASSERT_TRUE(render());
    ASSERT_TRUE(render());
    EXPECT_GT(renderSystem().getReflectionProbeCaptureFaces(), 0u) << "a Static probe without a cube captures";
    EXPECT_NO_ENGINE_ERRORS();
}

// R28: a Baked probe without its texture is never selected and never captures
TEST_F(BakedReflectionGpu, BakedWithoutTextureIsNotSelected){
    JASPER_REQUIRE_GPU();
    ReflectionProbe probe(&scene);
    probe.setMode(ReflectionProbeMode::BAKED);
    probe.setBoxSize(40.0f, 40.0f, 40.0f);
    Primitive plane(&scene);
    plane.createPlane(6.0f, 6.0f);
    plane.getComponent<MeshComponent>().receiveIBL = true;
    ASSERT_TRUE(render());
    ASSERT_TRUE(render());
    EXPECT_FALSE(renderSystem().isReflectionProbeReady(probe.getEntity()));
    EXPECT_EQ(renderSystem().getReflectionProbeCaptureFaces(), 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace BakedLightingGpuTest_cpp
