// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The light baker (docs/specs/S105-baked-dynamic-lighting.md AC6-AC9, AC16, the baker's part of
// AC10, R37's depth tiles): occlusion, packing, coverage, channels, receiver lists, determinism,
// dirty re-traces, depth tiles and bounce, each on a small input built by hand.

#include <gtest/gtest.h>

#include "lighting/LightBakeInternal.h"
#include "lighting/LightBaker.h"

#include "jobs/JobSystem.h"
#include "picking/MeshBvh.h"
#include "texture/TexturePrepare.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <sys/resource.h>
#endif

namespace LightBakerTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    constexpr float kLightBakerTestPi = 3.14159265358979323846f;

    // A quad of n x n cells: corner + a * edgeU + b * edgeV, its normal cross(edgeU, edgeV), its
    // lightmap UVs the rect (u0, v0)-(u1, v1) and UV0 the unit square
    void addQuad(LightBakeContributor& contributor, LightBakeSubmesh& submesh, const Vector3& corner, const Vector3& edgeU,
                 const Vector3& edgeV, float u0, float v0, float u1, float v1, int n = 1){
        const uint32_t base = (uint32_t)contributor.positions.size();
        const Vector3 normal = editor::lightbake::normalizeOr(editor::lightbake::cross(edgeU, edgeV), Vector3(0, 1, 0));
        for (int b = 0; b <= n; b++){
            for (int a = 0; a <= n; a++){
                const float fa = (float)a / (float)n, fb = (float)b / (float)n;
                contributor.positions.push_back(corner + edgeU * fa + edgeV * fb);
                contributor.normals.push_back(normal);
                contributor.lightmapUVs.push_back(Vector2(u0 + (u1 - u0) * fa, v0 + (v1 - v0) * fb));
                contributor.uvs.push_back(Vector2(fa, fb));
            }
        }
        for (int b = 0; b < n; b++){
            for (int a = 0; a < n; a++){
                const uint32_t v00 = base + (uint32_t)(b * (n + 1) + a), v10 = v00 + 1;
                const uint32_t v01 = v00 + (uint32_t)(n + 1), v11 = v01 + 1;
                submesh.indices.insert(submesh.indices.end(), {v00, v10, v11, v00, v11, v01});
            }
        }
    }

    LightBakeSubmesh surface(bool occludes, bool receives){
        LightBakeSubmesh submesh;
        submesh.occludes = occludes;
        submesh.receives = receives;
        return submesh;
    }

    // A horizontal square facing up, centred at (cx, y, cz): lightmap u along +x, v along -z
    LightBakeContributor floorAt(Entity entity, float cx, float y, float cz, float size, int n = 1, bool occludes = true){
        LightBakeContributor c;
        c.entity = entity;
        LightBakeSubmesh s = surface(occludes, true);
        addQuad(c, s, Vector3(cx - size / 2, y, cz + size / 2), Vector3(size, 0, 0), Vector3(0, 0, -size), 0, 0, 1, 1, n);
        c.submeshes.push_back(s);
        return c;
    }

    // A wall in the plane x = x0, from z0 to z1 and y0 to y1; facing -x, or +x when flipped
    LightBakeContributor wallAt(Entity entity, float x0, float z0, float z1, float y0, float y1, bool facingPlusX = false,
                                LightBakeAlphaMode alpha = LightBakeAlphaMode::SOLID){
        LightBakeContributor c;
        c.entity = entity;
        LightBakeSubmesh s = surface(true, false);
        s.alphaMode = alpha;
        if (facingPlusX){
            addQuad(c, s, Vector3(x0, y0, z1), Vector3(0, 0, z0 - z1), Vector3(0, y1 - y0, 0), 0, 0, 1, 1);
        }else{
            addQuad(c, s, Vector3(x0, y0, z0), Vector3(0, 0, z1 - z0), Vector3(0, y1 - y0, 0), 0, 0, 1, 1);
        }
        c.submeshes.push_back(s);
        return c;
    }

    // A box with its six faces as charts of a 3 x 2 layout, normals outward (inward with `inside`)
    void addBox(LightBakeContributor& c, LightBakeSubmesh& s, const Vector3& centre, const Vector3& half, int n, bool inside = false){
        struct Face { Vector3 corner, u, v; };
        const Vector3 h = half;
        const Face faces[6] = {
            {Vector3(h.x, -h.y, h.z), Vector3(0, 0, -2 * h.z), Vector3(0, 2 * h.y, 0)},
            {Vector3(-h.x, -h.y, -h.z), Vector3(0, 0, 2 * h.z), Vector3(0, 2 * h.y, 0)},
            {Vector3(-h.x, h.y, h.z), Vector3(2 * h.x, 0, 0), Vector3(0, 0, -2 * h.z)},
            {Vector3(-h.x, -h.y, -h.z), Vector3(2 * h.x, 0, 0), Vector3(0, 0, 2 * h.z)},
            {Vector3(-h.x, -h.y, h.z), Vector3(2 * h.x, 0, 0), Vector3(0, 2 * h.y, 0)},
            {Vector3(h.x, -h.y, -h.z), Vector3(-2 * h.x, 0, 0), Vector3(0, 2 * h.y, 0)},
        };
        for (int f = 0; f < 6; f++){
            const float u0 = (float)(f % 3) / 3.0f + 0.02f, v0 = (float)(f / 3) / 2.0f + 0.02f;
            const float u1 = u0 + 1.0f / 3.0f - 0.04f, v1 = v0 + 0.5f - 0.04f;
            if (inside){
                addQuad(c, s, centre + faces[f].corner, faces[f].v, faces[f].u, u0, v0, u1, v1, n);
            }else{
                addQuad(c, s, centre + faces[f].corner, faces[f].u, faces[f].v, u0, v0, u1, v1, n);
            }
        }
    }

    LightBakeLight pointLight(Entity entity, const Vector3& position, float range, float sourceRadius = 0.0f){
        LightBakeLight light;
        light.entity = entity;
        light.position = position;
        light.range = range;
        light.softShadows = sourceRadius > 0.0f;
        light.sourceRadius = sourceRadius;
        return light;
    }

    LightBakeInput baseInput(float texelsPerMeter, LightBakeQuality quality = LightBakeQuality::FINAL){
        LightBakeInput input;
        input.settings.texelsPerMeter = texelsPerMeter;
        input.quality = quality;
        return input;
    }

    int lightIndex(const BakedLightingData& data, Entity entity){
        for (size_t l = 0; l < data.lights.size(); l++){
            if (data.lights[l].entity == entity) return (int)l;
        }
        return -1;
    }

    int receiverIndex(const BakedLightingData& data, Entity entity, uint32_t submesh = 0){
        for (size_t r = 0; r < data.receivers.size(); r++){
            if (data.receivers[r].entity == entity && data.receivers[r].submesh == submesh) return (int)r;
        }
        return -1;
    }

    // a component of a layer at the receiver's padded block cell (bx, by)
    uint8_t blockByte(const BakedLightingData& data, const BakedReceiver& receiver, int layer, int bx, int by, int channel){
        const size_t X = (size_t)(receiver.x + bx), Y = (size_t)(receiver.y + by);
        return data.layers[(size_t)layer * (size_t)data.pageSize * (size_t)data.pageSize * 4 + (Y * (size_t)data.pageSize + X) * 4 + (size_t)(channel % 4)];
    }

    // the coverage of a light at the receiver's inner texel holding lightmap UV (u, v)
    int coverageAt(const BakedLightingData& data, Entity receiverEntity, Entity lightEntity, float u, float v){
        const BakedReceiver& receiver = data.receivers[(size_t)receiverIndex(data, receiverEntity)];
        const BakedLight& light = data.lights[(size_t)lightIndex(data, lightEntity)];
        if (light.maskChannel < 0) return -1;
        const int i = std::clamp((int)(u * (float)receiver.size), 0, receiver.size - 1);
        const int j = std::clamp((int)(v * (float)receiver.size), 0, receiver.size - 1);
        return blockByte(data, receiver, data.maskLayer(receiver.page, light.maskChannel), i + bakedlighting::RECEIVER_PADDING,
                         j + bakedlighting::RECEIVER_PADDING, light.maskChannel);
    }

    float bounceAt(const BakedLightingData& data, const BakedReceiver& receiver, const BakedLight& light, int i, int j){
        const uint8_t stored = blockByte(data, receiver, data.bounceLayer(receiver.page, light.bounceChannel), i + bakedlighting::RECEIVER_PADDING,
                                         j + bakedlighting::RECEIVER_PADDING, light.bounceChannel);
        return bakedlighting::decodeBounce(stored, light.bounceScale);
    }

    // the floor's UV of a world point (floorAt's mapping)
    float floorU(float x, float cx, float size){ return (x - (cx - size / 2)) / size; }
    float floorV(float z, float cz, float size){ return ((cz + size / 2) - z) / size; }

    LightBakeResult bakeOk(const LightBakeInput& input, const LightBakeOptions& options = {}){
        LightBakeResult result = LightBaker::bake(input, options);
        EXPECT_TRUE(result.ok()) << result.message;
        return result;
    }

    // the room of the occlusion tests: an 8 m floor, a 3 m wall at x = 0 across it, a light at x = -2
    LightBakeInput wallRoom(LightBakeAlphaMode alpha = LightBakeAlphaMode::SOLID, bool facingPlusX = false){
        LightBakeInput input = baseInput(4.0f, LightBakeQuality::PREVIEW);
        input.contributors.push_back(floorAt(1, 0, 0, 0, 8.0f));
        input.contributors.push_back(wallAt(2, 0.0f, -4.0f, 4.0f, 0.0f, 3.0f, facingPlusX, alpha));
        input.lights.push_back(pointLight(10, Vector3(-2.0f, 1.5f, 0.0f), 12.0f));
        return input;
    }

}

// ---- MeshBvh's part of AC6 is MeshBvhTest.AnyHitAgreesWithClosestHit (engine tests)

TEST(LightBakerTest, WallBlocksLight){
    const LightBakeResult result = bakeOk(wallRoom());
    const BakedLightingData& data = result.data;
    ASSERT_EQ(data.receivers.size(), 1u);
    for (float z : {-3.0f, 0.0f, 3.0f}){
        EXPECT_EQ(coverageAt(data, 1, 10, floorU(-1.5f, 0, 8), floorV(z, 0, 8)), 255) << z;
        EXPECT_EQ(coverageAt(data, 1, 10, floorU(1.5f, 0, 8), floorV(z, 0, 8)), 0) << z;
        EXPECT_EQ(coverageAt(data, 1, 10, floorU(3.5f, 0, 8), floorV(z, 0, 8)), 0) << z;
    }
    EXPECT_GT(result.report.raysCast, 0u);
}

TEST(LightBakerTest, DoubleSided){
    // the wall's front faces the light, then away from it: it blocks either way
    for (bool facingPlusX : {false, true}){
        const LightBakeResult result = bakeOk(wallRoom(LightBakeAlphaMode::SOLID, facingPlusX));
        EXPECT_EQ(coverageAt(result.data, 1, 10, floorU(2.0f, 0, 8), floorV(0.0f, 0, 8)), 0) << facingPlusX;
        EXPECT_EQ(coverageAt(result.data, 1, 10, floorU(-1.0f, 0, 8), floorV(0.0f, 0, 8)), 255) << facingPlusX;
    }
}

TEST(LightBakerTest, AlphaTestedLeavesPassLight){
    LightBakeInput input = wallRoom(LightBakeAlphaMode::MASK);
    // UV0's u runs along the wall from z = -4 to z = 4: clear over z < 0, opaque over z > 0
    auto texture = std::make_shared<LightBakeAlphaTexture>();
    texture->width = 8;
    texture->height = 2;
    texture->alpha.assign(16, 0);
    for (int y = 0; y < 2; y++){
        for (int x = 4; x < 8; x++) texture->alpha[(size_t)(y * 8 + x)] = 255;
    }
    input.contributors[1].submeshes[0].alphaTexture = texture;
    input.contributors[1].submeshes[0].alphaCutoff = 0.5f;
    const LightBakeResult result = bakeOk(input);
    EXPECT_EQ(coverageAt(result.data, 1, 10, floorU(2.0f, 0, 8), floorV(-2.5f, 0, 8)), 255);
    EXPECT_EQ(coverageAt(result.data, 1, 10, floorU(2.0f, 0, 8), floorV(2.5f, 0, 8)), 0);
}

TEST(LightBakerTest, BlendedDoesNotOcclude){
    const LightBakeResult result = bakeOk(wallRoom(LightBakeAlphaMode::BLEND));
    for (float z : {-3.0f, 0.0f, 3.0f}){
        EXPECT_EQ(coverageAt(result.data, 1, 10, floorU(2.0f, 0, 8), floorV(z, 0, 8)), 255) << z;
    }
}

TEST(LightBakerTest, NoSelfShadowAcneOnAFlatFloor){
    // a finely cut floor far from the origin, lit at a grazing angle: every texel sees the light
    LightBakeInput input = baseInput(4.0f);
    input.settings.bounceChannels = 0;
    input.contributors.push_back(floorAt(1, 500.0f, 3.0f, -700.0f, 12.0f, 24));
    input.lights.push_back(pointLight(10, Vector3(500.0f - 7.0f, 3.15f, -700.0f), 20.0f, 0.05f));
    const LightBakeResult result = bakeOk(input);
    const BakedReceiver& receiver = result.data.receivers[0];
    for (int j = 0; j < receiver.size; j++){
        for (int i = 0; i < receiver.size; i++){
            ASSERT_EQ(blockByte(result.data, receiver, 0, i + 2, j + 2, 0), 255) << i << "," << j;
        }
    }
}

TEST(LightBakerTest, LeakFreeWallFloorSeam){
    // a thin wall standing on the floor: the texels just past it stay dark at 16 samples
    LightBakeInput input = wallRoom();
    input.quality = LightBakeQuality::FINAL;
    input.settings.bounceChannels = 0;
    input.lights[0].position = Vector3(-1.0f, 2.5f, 0.0f);
    const LightBakeResult result = bakeOk(input);
    const BakedReceiver& receiver = result.data.receivers[0];
    // the first column whose texel centre lies past the wall (x > 0)
    const int first = (int)std::ceil(floorU(0.0f, 0, 8) * (float)receiver.size - 0.5f);
    for (int j = 2; j < receiver.size - 2; j++){
        EXPECT_EQ(blockByte(result.data, receiver, 0, first + 2, j + 2, 0), 0) << j;
        EXPECT_EQ(blockByte(result.data, receiver, 0, first - 1 + 2, j + 2, 0), 255) << j;
    }
}

// ---- packing and coverage (AC7)

TEST(LightBakerTest, RectSizeFollowsDensityAndScale){
    using editor::lightbake::receiverSize;
    EXPECT_EQ(receiverSize(16.0, 8.0f, 1.0f, 0, 2048), 32);      // 4 m x 4 m at 8 texels a metre
    EXPECT_EQ(receiverSize(16.0, 16.0f, 1.0f, 0, 2048), 64);
    EXPECT_EQ(receiverSize(16.0, 8.0f, 2.0f, 0, 2048), 64);      // Scale In Lightmap
    EXPECT_EQ(receiverSize(16.0, 8.0f, 0.01f, 0, 2048), 4);      // at least 4
    EXPECT_EQ(receiverSize(1e6, 256.0f, 1.0f, 0, 512), 508);     // at most maxAtlasSize - 4
    EXPECT_EQ(receiverSize(16.0, 8.0f, 1.0f, 64, 2048), 16);     // R17: a quarter of 64 levels
    EXPECT_EQ(receiverSize(2.0, 8.0f, 1.0f, 0, 2048), 12);       // ceil(8 * 1.414)

    LightBakeInput input = baseInput(8.0f, LightBakeQuality::PREVIEW);
    input.contributors.push_back(floorAt(1, 0, 0, 0, 4.0f));
    input.contributors.push_back(floorAt(2, 10, 0, 0, 4.0f));
    input.contributors[1].lightmapScale = 2.0f;
    input.lights.push_back(pointLight(10, Vector3(0, 2, 0), 3.0f));
    const LightBakeResult result = bakeOk(input);
    ASSERT_EQ(result.data.receivers.size(), 2u);
    EXPECT_EQ(result.data.receivers[0].size, 32);
    EXPECT_EQ(result.data.receivers[1].size, 64);
    // blocks do not overlap and stay inside their page
    const BakedReceiver& a = result.data.receivers[0];
    const BakedReceiver& b = result.data.receivers[1];
    const int sa = a.size + 4, sb = b.size + 4;
    EXPECT_TRUE(a.page != b.page || a.x + sa <= b.x || b.x + sb <= a.x || a.y + sa <= b.y || b.y + sb <= a.y);
    EXPECT_LE(std::max(a.x + sa, b.x + sb), result.data.pageSize);
    EXPECT_EQ(result.data.pageCount, 1);
    EXPECT_EQ(result.data.pageSize, 128);
}

TEST(LightBakerTest, AtlasFullFailsBeforeTracingAndSuggestsDensity){
    // nine 20 m floors at 32 texels a metre: nine 508-texel squares, one a 512 page, past 8 pages
    LightBakeInput input = baseInput(32.0f);
    input.settings.maxAtlasSize = 512;
    for (Entity e = 1; e <= 9; e++) input.contributors.push_back(floorAt(e, (float)e * 30.0f, 0, 0, 20.0f));
    input.lights.push_back(pointLight(100, Vector3(30, 2, 0), 5.0f));
    std::vector<LightBakePhase> phases;
    LightBakeOptions options;
    options.progress = [&](LightBakePhase phase, float){ phases.push_back(phase); };
    const LightBakeResult result = LightBaker::bake(input, options);
    EXPECT_EQ(result.error, LightBakeError::ATLAS_FULL);
    EXPECT_TRUE(result.findings.atlasFull);
    EXPECT_EQ(result.report.raysCast, 0u);
    EXPECT_TRUE(std::none_of(phases.begin(), phases.end(), [](LightBakePhase p){ return p == LightBakePhase::DIRECT; }));
    EXPECT_NE(result.message.find("texels_per_meter"), std::string::npos) << result.message;
    // four 256 blocks a page fit (252 texels: 12.6 a metre); any larger is one a page
    EXPECT_GE(result.findings.suggestedTexelsPerMeter, 12.4f);
    EXPECT_LE(result.findings.suggestedTexelsPerMeter, 12.6f);
    input.settings.texelsPerMeter = result.findings.suggestedTexelsPerMeter;
    input.quality = LightBakeQuality::PREVIEW;
    EXPECT_TRUE(LightBaker::bake(input).ok());
}

namespace {
    // the width in texels of the penumbra along a row of the wall room's floor
    int penumbraWidth(float sourceRadius){
        LightBakeInput input = baseInput(8.0f);
        input.settings.bounceChannels = 0;
        input.contributors.push_back(floorAt(1, 0, 0, 0, 8.0f));
        input.contributors.push_back(wallAt(2, 0.0f, -4.0f, 4.0f, 0.0f, 1.0f));
        input.lights.push_back(pointLight(10, Vector3(-1.0f, 2.0f, 0.0f), 12.0f, sourceRadius));
        const LightBakeResult result = bakeOk(input);
        const BakedReceiver& receiver = result.data.receivers[0];
        const int j = receiver.size / 2;
        int width = 0;
        for (int i = 0; i < receiver.size; i++){
            const uint8_t c = blockByte(result.data, receiver, 0, i + 2, j + 2, 0);
            if (c > 8 && c < 247) width++;
        }
        return width;
    }
}

TEST(LightBakerTest, SoftEdgeWidensWithSourceRadius){
    const int hard = penumbraWidth(0.0f);
    const int small = penumbraWidth(0.2f);
    const int large = penumbraWidth(0.5f);
    EXPECT_LE(hard, 2);
    EXPECT_GT(small, hard);
    EXPECT_GT(large, small + 2) << hard << " " << small << " " << large;
}

TEST(LightBakerTest, UncoveredTexelsTakeTheirChart){
    // one receiver of two charts: A (u 0.1..0.45) under a roof, B (u 0.6..1) in the light
    LightBakeInput input = baseInput(8.0f, LightBakeQuality::PREVIEW);
    LightBakeContributor c;
    c.entity = 1;
    LightBakeSubmesh s = surface(true, true);
    addQuad(c, s, Vector3(-6, 0, 2), Vector3(4, 0, 0), Vector3(0, 0, -4), 0.1f, 0.0f, 0.45f, 1.0f);
    addQuad(c, s, Vector3(2, 0, 2), Vector3(4, 0, 0), Vector3(0, 0, -4), 0.6f, 0.0f, 1.0f, 1.0f);
    c.submeshes.push_back(s);
    input.contributors.push_back(c);
    LightBakeContributor roof;
    roof.entity = 2;
    LightBakeSubmesh rs = surface(true, false);
    addQuad(roof, rs, Vector3(-7, 1, -3), Vector3(6, 0, 0), Vector3(0, 0, 6), 0, 0, 1, 1);
    roof.submeshes.push_back(rs);
    input.contributors.push_back(roof);
    input.lights.push_back(pointLight(10, Vector3(0, 4, 0), 20.0f));
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const BakedReceiver& receiver = data.receivers[0];
    const int size = receiver.size;
    const int j = size / 2 + 2;
    // A's last covered column and B's first, in block cells
    const int aLast = (int)std::ceil(0.45f * (float)size - 0.5f) - 1 + 2;
    const int bFirst = (int)std::ceil(0.6f * (float)size - 0.5f) + 2;
    ASSERT_EQ(blockByte(data, receiver, 0, aLast, j, 0), 0);
    ASSERT_EQ(blockByte(data, receiver, 0, bFirst, j, 0), 255);
    // out to the padding, each gap texel takes its own chart's value
    EXPECT_EQ(blockByte(data, receiver, 0, aLast + 1, j, 0), 0);
    EXPECT_EQ(blockByte(data, receiver, 0, aLast + 2, j, 0), 0);
    EXPECT_EQ(blockByte(data, receiver, 0, bFirst - 1, j, 0), 255);
    EXPECT_EQ(blockByte(data, receiver, 0, bFirst - 2, j, 0), 255);
    EXPECT_EQ(blockByte(data, receiver, 0, bFirst - 3, j, 0), 0);   // beyond the padding: nothing
    // B reaches the square's right edge: the padding past it takes B
    EXPECT_EQ(blockByte(data, receiver, 0, size + 2, j, 0), 255);
    EXPECT_EQ(blockByte(data, receiver, 0, size + 3, j, 0), 255);
}

// ---- channels and lists (AC8)

// R14, R38: a scene whose contributors only occlude (every lit mesh moves) bakes no page and gives
// no light a channel, but each light its depth tile, and its lights are BAKED: a file the writer takes
TEST(LightBakerTest, NoReceiversBakesDepthTilesOnly){
    LightBakeInput input = baseInput(4.0f, LightBakeQuality::FINAL);
    LightBakeContributor wall;
    wall.entity = 1;
    LightBakeSubmesh occluder = surface(true, false);
    addQuad(wall, occluder, Vector3(0, 0, 2), Vector3(0, 0, -4), Vector3(0, 3, 0), 0, 0, 1, 1);
    wall.submeshes.push_back(occluder);
    input.contributors.push_back(wall);
    input.lights.push_back(pointLight(10, Vector3(-2, 1, 0), 6.0f));
    input.lights.back().bakeBounce = true;
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    EXPECT_EQ(data.pageCount, 0);
    EXPECT_TRUE(data.layers.empty());
    EXPECT_TRUE(data.receivers.empty());
    ASSERT_EQ(data.lights.size(), 1u);
    EXPECT_EQ(data.lights[0].maskChannel, -1);
    EXPECT_EQ(data.lights[0].bounceChannel, -1);
    EXPECT_EQ(data.lights[0].state, LightBakeState::BAKED);
    EXPECT_EQ(data.lights[0].depthTile, 0);
    EXPECT_GT(data.depthAtlasSize, 0);
    EXPECT_EQ(result.report.channelsUsed, 0);
    EXPECT_TRUE(result.findings.channelOverflows.empty());
    std::string error;
    EXPECT_TRUE(bakedlighting::validate(data, error)) << error;
}

TEST(LightBakerTest, DisjointLightsShareAChannel){
    LightBakeInput input = baseInput(4.0f, LightBakeQuality::PREVIEW);
    LightBakeContributor strip = floorAt(1, 0, 0, 0, 40.0f);
    input.contributors.push_back(strip);
    input.lights.push_back(pointLight(10, Vector3(-15, 1, 0), 4.0f));
    input.lights.push_back(pointLight(11, Vector3(15, 1, 0), 4.0f));
    input.lights.push_back(pointLight(12, Vector3(-13, 1, 0), 3.0f));   // overlaps light 10
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    EXPECT_EQ(data.lights[(size_t)lightIndex(data, 10)].maskChannel, 0);
    EXPECT_EQ(data.lights[(size_t)lightIndex(data, 11)].maskChannel, 0);
    EXPECT_EQ(data.lights[(size_t)lightIndex(data, 12)].maskChannel, 1);
    EXPECT_EQ(result.report.channelsUsed, 2);
    EXPECT_EQ(data.maskLayersPerPage, 1);
    // the shared channel holds each light inside its own range
    EXPECT_EQ(coverageAt(data, 1, 10, floorU(-15, 0, 40), floorV(0, 0, 40)), 255);
    EXPECT_EQ(coverageAt(data, 1, 11, floorU(15, 0, 40), floorV(0, 0, 40)), 255);
    EXPECT_EQ(coverageAt(data, 1, 10, floorU(0, 0, 40), floorV(0, 0, 40)), 0);
}

TEST(LightBakerTest, NinthOverlappingLightOverflowsAndIsNamed){
    LightBakeInput input = baseInput(2.0f, LightBakeQuality::PREVIEW);
    input.contributors.push_back(floorAt(1, 0, 0, 0, 10.0f));
    // nine lights over one spot; the smallest range comes last in R22's order
    for (int k = 0; k < 9; k++){
        input.lights.push_back(pointLight((Entity)(20 + k), Vector3((float)k * 0.2f, 1, 0), 10.0f - (float)k * 0.1f));
    }
    const LightBakeResult result = bakeOk(input);
    ASSERT_EQ(result.findings.channelOverflows.size(), 1u);
    const LightBakeChannelOverflow& overflow = result.findings.channelOverflows[0];
    EXPECT_EQ(overflow.light, 28u);
    EXPECT_EQ(overflow.collidedWith, (std::vector<Entity>{20, 21, 22, 23, 24, 25, 26, 27}));
    EXPECT_LE(std::fabs(overflow.position.x), 5.0f);
    EXPECT_LE(std::fabs(overflow.position.z), 5.0f);
    const BakedLight& light = result.data.lights[(size_t)lightIndex(result.data, 28)];
    EXPECT_EQ(light.state, LightBakeState::OVERFLOWED);
    EXPECT_EQ(light.maskChannel, -1);
    EXPECT_EQ(light.depthTile, -1);
    EXPECT_EQ(result.report.lightsOverflowed, 1u);
    EXPECT_EQ(result.report.lightsBaked, 8u);
    EXPECT_EQ(result.report.channelsUsed, 8);
    EXPECT_EQ(result.data.maskLayersPerPage, 2);
    for (const BakedReceiverLight& entry : result.data.receivers[0].lights){
        EXPECT_NE(result.data.lights[entry.light].entity, 28u);
    }
}

TEST(LightBakerTest, ZeroCoverageLightNotInReceiverList){
    LightBakeInput input = baseInput(4.0f, LightBakeQuality::PREVIEW);
    input.contributors.push_back(floorAt(1, 0, 0, 0, 4.0f));
    // floor 2 lies inside a closed box: in range, never reached
    input.contributors.push_back(floorAt(2, 5, 0.1f, 0, 1.0f));
    LightBakeContributor box;
    box.entity = 3;
    LightBakeSubmesh bs = surface(true, false);
    addBox(box, bs, Vector3(5, 0.5f, 0), Vector3(0.8f, 0.6f, 0.8f), 1);
    box.submeshes.push_back(bs);
    input.contributors.push_back(box);
    input.lights.push_back(pointLight(10, Vector3(1, 2, 0), 10.0f));
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const BakedReceiver& lit = data.receivers[(size_t)receiverIndex(data, 1)];
    const BakedReceiver& boxed = data.receivers[(size_t)receiverIndex(data, 2)];
    ASSERT_EQ(lit.lights.size(), 1u);
    EXPECT_EQ(lit.lights[0].light, (uint32_t)lightIndex(data, 10));
    EXPECT_EQ(lit.lights[0].meanCoverage, 255);
    EXPECT_TRUE(boxed.lights.empty());
    EXPECT_EQ(data.lights[0].receivers, 1u);
}

// ---- determinism (AC9)

namespace {
    LightBakeInput determinismScene(){
        LightBakeInput input = baseInput(6.0f);
        input.settings.bounceSamples = 16;
        input.contributors.push_back(floorAt(1, 0, 0, 0, 6.0f, 4));
        input.contributors.push_back(wallAt(2, 0.5f, -1.0f, 2.0f, 0.0f, 1.5f));
        LightBakeContributor box;
        box.entity = 3;
        box.lightmapScale = 1.5f;
        LightBakeSubmesh bs = surface(true, true);
        addBox(box, bs, Vector3(-1.5f, 0.5f, 1.0f), Vector3(0.5f, 0.5f, 0.5f), 2);
        box.submeshes.push_back(bs);
        input.contributors.push_back(box);
        LightBakeLight a = pointLight(10, Vector3(-1.0f, 2.0f, -1.0f), 6.0f, 0.2f);
        a.bakeBounce = true;
        LightBakeLight b = pointLight(11, Vector3(2.0f, 1.5f, 1.0f), 5.0f, 0.1f);
        b.spot = true;
        b.bakeBounce = true;
        b.direction = Vector3(-0.5f, -1.0f, 0.0f);
        b.outerConeCos = 0.5f;
        input.lights.push_back(a);
        input.lights.push_back(b);
        input.lights.push_back(pointLight(12, Vector3(0.0f, 1.0f, 2.5f), 3.0f));
        return input;
    }
}

TEST(LightBakerTest, SameBytesWithOneAndEightWorkers){
    const LightBakeInput input = determinismScene();
    LightBakeOptions one;
    one.workers = 1;
    LightBakeOptions eight;
    eight.workers = 8;
    const LightBakeResult a = bakeOk(input, one);
    const LightBakeResult b = bakeOk(input, eight);
    ASSERT_GT(a.data.bounceLayersPerPage, 0);
    ASSERT_GT(a.data.depthAtlasSize, 0);
    EXPECT_TRUE(a.data.layers == b.data.layers);
    EXPECT_TRUE(a.data.depth == b.data.depth);
    ASSERT_EQ(a.data.lights.size(), b.data.lights.size());
    for (size_t l = 0; l < a.data.lights.size(); l++){
        EXPECT_EQ(std::memcmp(&a.data.lights[l].bounceScale, &b.data.lights[l].bounceScale, sizeof(float)), 0);
        EXPECT_EQ(a.data.lights[l].maskChannel, b.data.lights[l].maskChannel);
        EXPECT_EQ(std::memcmp(&a.data.lights[l].meanCoverage, &b.data.lights[l].meanCoverage, sizeof(float)), 0);
    }
    ASSERT_EQ(a.data.receivers.size(), b.data.receivers.size());
    for (size_t r = 0; r < a.data.receivers.size(); r++){
        ASSERT_EQ(a.data.receivers[r].lights.size(), b.data.receivers[r].lights.size());
        for (size_t k = 0; k < a.data.receivers[r].lights.size(); k++){
            EXPECT_EQ(a.data.receivers[r].lights[k].light, b.data.receivers[r].lights[k].light);
            EXPECT_EQ(a.data.receivers[r].lights[k].meanCoverage, b.data.receivers[r].lights[k].meanCoverage);
        }
    }
    EXPECT_EQ(a.report.raysCast, b.report.raysCast);
}

// ---- dirty (R25, the baker's part of AC10)

TEST(LightBakerTest, DirtyRetracesOnlyTheMovedLight){
    LightBakeInput input = determinismScene();
    const LightBakeResult first = bakeOk(input);
    // light 11 moves; lights 10 and 12 keep every byte of their channels
    input.previous = std::make_shared<BakedLightingData>(first.data);
    input.staleLights = {11};
    input.lights[1].position = Vector3(2.0f, 1.5f, -1.5f);
    const LightBakeResult dirty = bakeOk(input);
    EXPECT_TRUE(dirty.report.ranDirty) << dirty.report.reason;
    EXPECT_EQ(dirty.report.lightsRetraced, 1u);
    const BakedLightingData& before = first.data;
    const BakedLightingData& after = dirty.data;
    ASSERT_EQ(after.pageSize, before.pageSize);
    ASSERT_EQ(after.receivers.size(), before.receivers.size());
    for (Entity kept : {10u, 12u}){
        const BakedLight& light = after.lights[(size_t)lightIndex(after, kept)];
        const BakedLight& old = before.lights[(size_t)lightIndex(before, kept)];
        EXPECT_EQ(light.maskChannel, old.maskChannel);
        EXPECT_EQ(light.depthTile, old.depthTile);
        for (size_t r = 0; r < after.receivers.size(); r++){
            const BakedReceiver& receiver = after.receivers[r];
            EXPECT_EQ(receiver.x, before.receivers[r].x);
            EXPECT_EQ(receiver.y, before.receivers[r].y);
            const int side = receiver.size + 4;
            for (int by = 0; by < side; by++){
                for (int bx = 0; bx < side; bx++){
                    ASSERT_EQ(blockByte(after, receiver, after.maskLayer(receiver.page, light.maskChannel), bx, by, light.maskChannel),
                              blockByte(before, receiver, before.maskLayer(receiver.page, old.maskChannel), bx, by, old.maskChannel));
                    if (light.bounceChannel >= 0){
                        ASSERT_EQ(blockByte(after, receiver, after.bounceLayer(receiver.page, light.bounceChannel), bx, by, light.bounceChannel),
                                  blockByte(before, receiver, before.bounceLayer(receiver.page, old.bounceChannel), bx, by, old.bounceChannel));
                    }
                }
            }
        }
        const int stride = after.depthTileSize + 2, perRow = after.depthTilesPerRow();
        const int ox = (light.depthTile % perRow) * stride, oy = (light.depthTile / perRow) * stride;
        for (int y = 0; y < stride; y++){
            for (int x = 0; x < stride; x++){
                const size_t at = (size_t)(oy + y) * (size_t)after.depthAtlasSize + (size_t)(ox + x);
                ASSERT_EQ(after.depth[at], before.depth[at]);
            }
        }
    }
    // the moved light matches what a full bake of the new scene gives it
    LightBakeInput full = input;
    full.previous.reset();
    full.staleLights.clear();
    const LightBakeResult fresh = bakeOk(full);
    EXPECT_FALSE(fresh.report.ranDirty);
    const BakedLight& moved = after.lights[(size_t)lightIndex(after, 11)];
    const BakedLight& reference = fresh.data.lights[(size_t)lightIndex(fresh.data, 11)];
    EXPECT_EQ(moved.position, Vector3(2.0f, 1.5f, -1.5f));
    // on the floor (6 m, centred at the origin), every texel the moved light reaches
    size_t compared = 0;
    const int floorIndex = receiverIndex(after, 1);
    const BakedReceiver& floorAfter = after.receivers[(size_t)floorIndex];
    const BakedReceiver& floorFresh = fresh.data.receivers[(size_t)receiverIndex(fresh.data, 1)];
    for (int j = 0; j < floorAfter.size; j++){
        for (int i = 0; i < floorAfter.size; i++){
            const float x = -3.0f + 6.0f * ((float)i + 0.5f) / (float)floorAfter.size;
            const float z = 3.0f - 6.0f * ((float)j + 0.5f) / (float)floorAfter.size;
            const Vector3 d = Vector3(x, 0.0f, z) - moved.position;
            if (editor::lightbake::dot(d, d) >= moved.range * moved.range * 0.95f) continue;
            const uint8_t a = blockByte(after, floorAfter, after.maskLayer(floorAfter.page, moved.maskChannel), i + 2, j + 2, moved.maskChannel);
            const uint8_t b = blockByte(fresh.data, floorFresh, fresh.data.maskLayer(floorFresh.page, reference.maskChannel), i + 2, j + 2, reference.maskChannel);
            ASSERT_EQ(a, b) << i << "," << j;
            compared++;
        }
    }
    EXPECT_GT(compared, 100u);
}

TEST(LightBakerTest, DirtyRunsFullWhenReceiversChange){
    LightBakeInput input = determinismScene();
    input.quality = LightBakeQuality::PREVIEW;
    const LightBakeResult first = bakeOk(input);
    input.previous = std::make_shared<BakedLightingData>(first.data);
    input.staleLights = {11};
    input.contributors[0].worldTransform[12] = 0.5f;   // the floor moved
    const LightBakeResult again = bakeOk(input);
    EXPECT_FALSE(again.report.ranDirty);
    EXPECT_EQ(again.report.reason, "the receivers changed");
    EXPECT_EQ(again.report.lightsRetraced, 3u);

    input.contributors[0].worldTransform[12] = 0.0f;
    input.settings.texelsPerMeter = 7.0f;
    const LightBakeResult settings = bakeOk(input);
    EXPECT_FALSE(settings.report.ranDirty);
    EXPECT_EQ(settings.report.reason, "the bake settings changed");
}

// ---- depth tiles (R37)

namespace {
    float depthValue(const BakedLightingData& data, const BakedLight& light, int i, int j){
        const int stride = data.depthTileSize + 2, perRow = data.depthTilesPerRow();
        const int ox = (light.depthTile % perRow) * stride, oy = (light.depthTile / perRow) * stride;
        return halfToFloat(data.depth[(size_t)(oy + 1 + j) * (size_t)data.depthAtlasSize + (size_t)(ox + 1 + i)]);
    }
}

TEST(LightBakerTest, DepthTileHoldsTheWallDistance){
    for (LightBakeQuality quality : {LightBakeQuality::PREVIEW, LightBakeQuality::FINAL}){
        LightBakeInput input = baseInput(2.0f, quality);
        input.settings.depthTileSize = 32;
        input.contributors.push_back(wallAt(2, 2.0f, -20.0f, 20.0f, -20.0f, 20.0f));
        input.lights.push_back(pointLight(10, Vector3(0, 0, 0), 10.0f));
        const LightBakeResult result = bakeOk(input);
        const BakedLightingData& data = result.data;
        ASSERT_EQ(data.depthTileSize, 32);
        ASSERT_GT(data.depthAtlasSize, 0);
        const BakedLight& light = data.lights[0];
        ASSERT_EQ(light.depthTile, 0);
        const int tile = data.depthTileSize;
        int checked = 0;
        for (int j = 0; j < tile; j++){
            for (int i = 0; i < tile; i++){
                const Vector3 d = bakedlighting::octDecode(Vector2(((float)i + 0.5f) / (float)tile, ((float)j + 0.5f) / (float)tile));
                const float value = depthValue(data, light, i, j);
                const float expected = d.x > 0.0f ? std::min(2.0f / d.x / 10.0f, 1.0f) : 1.0f;
                ASSERT_NEAR(value, expected, 2e-3f) << i << "," << j;
                checked += d.x > 0.3f ? 1 : 0;
            }
        }
        EXPECT_GT(checked, 50);
    }
}

TEST(LightBakerTest, DepthTileBorderWrapsTheOctahedron){
    LightBakeInput input = baseInput(2.0f, LightBakeQuality::PREVIEW);
    input.settings.depthTileSize = 32;
    input.contributors.push_back(floorAt(1, 0, -1.0f, 0, 6.0f));
    input.contributors.push_back(wallAt(2, 1.5f, -3.0f, 1.0f, -1.0f, 2.0f));
    input.lights.push_back(pointLight(10, Vector3(0, 0, 0), 4.0f));
    input.lights.push_back(pointLight(11, Vector3(0.5f, 0.5f, 0), 6.0f));
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const int tile = data.depthTileSize, stride = tile + 2, perRow = data.depthTilesPerRow();
    // the larger range takes the first tile
    EXPECT_EQ(data.lights[(size_t)lightIndex(data, 11)].depthTile, 0);
    EXPECT_EQ(data.lights[(size_t)lightIndex(data, 10)].depthTile, 1);
    for (const BakedLight& light : data.lights){
        const int ox = (light.depthTile % perRow) * stride, oy = (light.depthTile / perRow) * stride;
        for (int bj = -1; bj <= tile; bj++){
            for (int bi = -1; bi <= tile; bi++){
                if (bi >= 0 && bj >= 0 && bi < tile && bj < tile) continue;
                const Vector2 w = bakedlighting::octWrap(Vector2(((float)bi + 0.5f) / (float)tile, ((float)bj + 0.5f) / (float)tile));
                const int si = std::clamp((int)std::floor(w.x * (float)tile), 0, tile - 1);
                const int sj = std::clamp((int)std::floor(w.y * (float)tile), 0, tile - 1);
                ASSERT_EQ(data.depth[(size_t)(oy + 1 + bj) * (size_t)data.depthAtlasSize + (size_t)(ox + 1 + bi)],
                          data.depth[(size_t)(oy + 1 + sj) * (size_t)data.depthAtlasSize + (size_t)(ox + 1 + si)]) << bi << "," << bj;
            }
        }
    }
    // the floor below the first light: straight down is 1 m of a 4 m range
    const BakedLight& low = data.lights[(size_t)lightIndex(data, 10)];
    const Vector2 down = bakedlighting::octEncode(Vector3(0.01f, -1.0f, 0.02f).normalized());
    EXPECT_NEAR(depthValue(data, low, (int)(down.x * (float)tile), (int)(down.y * (float)tile)), 0.25f, 0.01f);
}

TEST(LightBakerTest, DepthTilesKeepTheLargestRangesWhenFull){
    // 128-texel tiles: 15 a row of a 2048 atlas, 225 in all; 226 lights, no geometry
    LightBakeInput input = baseInput(2.0f, LightBakeQuality::PREVIEW);
    input.settings.depthTileSize = 128;
    for (int k = 0; k < 226; k++){
        input.lights.push_back(pointLight((Entity)(1000 + k), Vector3((float)k * 100.0f, 0, 0), 5.0f + (float)k * 0.01f));
    }
    const LightBakeResult result = bakeOk(input);
    EXPECT_EQ(result.data.depthAtlasSize, 2048);
    ASSERT_EQ(result.findings.depthTileOverflows, (std::vector<Entity>{1000}));
    EXPECT_EQ(result.data.lights[0].depthTile, -1);
    EXPECT_EQ(result.data.lights[0].state, LightBakeState::BAKED);
    EXPECT_EQ(result.data.lights[225].depthTile, 0);
    EXPECT_EQ(result.report.depthTiles, 225);
    EXPECT_EQ(result.data.pageCount, 0);
}

// ---- bounce (AC16)

TEST(LightBakerTest, BounceDoesNotCrossCharts){
    // chart A (u 0..0.48): a floor beside a lit white wall; chart B (u 0.52..1): a floor facing down
    // over nothing, so no ray it gathers comes back
    LightBakeInput input = baseInput(8.0f);
    input.settings.bounceSamples = 16;
    LightBakeContributor c;
    c.entity = 1;
    LightBakeSubmesh s = surface(false, true);
    addQuad(c, s, Vector3(-2, 0, 1), Vector3(2, 0, 0), Vector3(0, 0, -2), 0.0f, 0.0f, 0.48f, 1.0f);
    addQuad(c, s, Vector3(20, -0.5f, 1), Vector3(0, 0, -2), Vector3(2, 0, 0), 0.52f, 0.0f, 1.0f, 1.0f);
    c.submeshes.push_back(s);
    input.contributors.push_back(c);
    LightBakeContributor wall = wallAt(2, 0.1f, -3.0f, 3.0f, 0.0f, 3.0f);
    wall.submeshes[0].albedoLuminance = 0.9f;
    wall.submeshes[0].albedo = Vector3(0.9f, 0.9f, 0.9f);   // (the bounce takes the colour, R63)
    input.contributors.push_back(wall);
    LightBakeLight light = pointLight(10, Vector3(-1.0f, 1.0f, 0.0f), 40.0f);
    light.bakeBounce = true;
    input.lights.push_back(light);
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const BakedLight& baked = data.lights[0];
    ASSERT_GE(baked.bounceChannel, 0);
    ASSERT_GT(baked.bounceScale, 0.0f);
    const BakedReceiver& receiver = data.receivers[0];
    const int size = receiver.size;
    float aMax = 0.0f;
    for (int j = 0; j < size; j++){
        for (int i = 0; i < size; i++){
            const float u = ((float)i + 0.5f) / (float)size;
            const float value = bounceAt(data, receiver, baked, i, j);
            if (u < 0.48f) aMax = std::max(aMax, value);
            if (u > 0.52f){
                ASSERT_EQ(value, 0.0f) << i << "," << j;
            }
        }
    }
    EXPECT_GT(aMax, 0.0f);
}

namespace {
    // the summed bounce factor over the floor of a room with one white wall at x = 3
    double floorBounce(const Vector3& spotDirection, bool spot){
        LightBakeInput input = baseInput(4.0f);
        input.settings.bounceSamples = 16;
        LightBakeContributor floor = floorAt(1, 0, 0, 0, 6.0f);
        floor.submeshes[0].albedoLuminance = 0.0f;
        floor.submeshes[0].albedo = Vector3(0.0f, 0.0f, 0.0f);   // (the bounce takes the colour, R63)
        input.contributors.push_back(floor);
        LightBakeContributor wall = wallAt(2, 3.0f, -3.0f, 3.0f, 0.0f, 3.0f);
        wall.submeshes[0].albedoLuminance = 1.0f;
        wall.submeshes[0].albedo = Vector3(1.0f, 1.0f, 1.0f);   // (the bounce takes the colour, R63)
        input.contributors.push_back(wall);
        LightBakeLight light = pointLight(10, Vector3(0.0f, 1.0f, 0.0f), 10.0f);
        light.bakeBounce = true;
        light.spot = spot;
        light.direction = spotDirection;
        light.outerConeCos = std::cos(30.0f * kLightBakerTestPi / 180.0f);
        input.lights.push_back(light);
        const LightBakeResult result = bakeOk(input);
        const BakedLightingData& data = result.data;
        const BakedLight& baked = data.lights[0];
        if (baked.bounceChannel < 0) return -1.0;
        double sum = 0.0;
        const BakedReceiver& receiver = data.receivers[0];
        for (int j = 0; j < receiver.size; j++){
            for (int i = 0; i < receiver.size; i++) sum += bounceAt(data, receiver, baked, i, j);
        }
        return sum;
    }
}

TEST(LightBakerTest, SpotBounceFollowsItsCone){
    const double point = floorBounce(Vector3(1, 0, 0), false);
    const double toWall = floorBounce(Vector3(1, 0, 0), true);
    const double away = floorBounce(Vector3(-1, 0, 0), true);
    EXPECT_GT(point, 0.0);
    EXPECT_GT(toWall, 0.0);
    EXPECT_LT(toWall, point);
    EXPECT_EQ(away, 0.0);
}

TEST(LightBakerTest, BounceOnlyLightIsInReceiverList){
    // a small panel facing a white wall, its back to the light: the panel occludes, so no ray of
    // its front reaches the light, but the lit wall bounces light onto it
    LightBakeInput input = baseInput(16.0f);
    input.settings.bounceSamples = 32;
    LightBakeContributor panel;
    panel.entity = 1;
    LightBakeSubmesh ps = surface(true, true);
    addQuad(panel, ps, Vector3(2.0f, 0.75f, 0.25f), Vector3(0, 0, -0.5f), Vector3(0, 0.5f, 0), 0, 0, 1, 1);
    panel.submeshes.push_back(ps);
    input.contributors.push_back(panel);
    LightBakeContributor wall = wallAt(2, 3.0f, -3.0f, 3.0f, 0.0f, 3.0f);
    wall.submeshes[0].albedoLuminance = 1.0f;
    wall.submeshes[0].albedo = Vector3(1.0f, 1.0f, 1.0f);   // (the bounce takes the colour, R63)
    input.contributors.push_back(wall);
    LightBakeLight light = pointLight(10, Vector3(0.0f, 1.0f, 0.0f), 10.0f);
    light.bakeBounce = true;
    input.lights.push_back(light);
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    ASSERT_EQ(data.receivers.size(), 1u);
    const BakedReceiver& receiver = data.receivers[0];
    const BakedLight& baked = data.lights[0];
    ASSERT_GE(baked.bounceChannel, 0);
    int direct = 0;
    float bounce = 0.0f;
    for (int j = 0; j < receiver.size; j++){
        for (int i = 0; i < receiver.size; i++){
            direct = std::max(direct, (int)blockByte(data, receiver, data.maskLayer(receiver.page, baked.maskChannel), i + 2, j + 2, baked.maskChannel));
            bounce = std::max(bounce, bounceAt(data, receiver, baked, i, j));
        }
    }
    ASSERT_EQ(direct, 0);
    ASSERT_GT(bounce, 0.0f);
    ASSERT_EQ(receiver.lights.size(), 1u);
    EXPECT_EQ(receiver.lights[0].light, 0u);
    EXPECT_EQ(receiver.lights[0].meanCoverage, 0);
    EXPECT_EQ(baked.receivers, 1u);

    // a dirty re-trace that takes the light out of reach drops it from the list
    input.previous = std::make_shared<BakedLightingData>(data);
    input.staleLights = {10};
    input.lights[0].position = Vector3(-20.0f, 1.0f, 0.0f);
    const LightBakeResult moved = bakeOk(input);
    EXPECT_TRUE(moved.report.ranDirty) << moved.report.reason;
    EXPECT_TRUE(moved.data.receivers[0].lights.empty());
    EXPECT_EQ(moved.data.lights[0].receivers, 0u);
}

TEST(LightBakerTest, PreviewBakesOneSampleAndNoBounce){
    LightBakeInput input = determinismScene();
    input.quality = LightBakeQuality::PREVIEW;
    const LightBakeResult result = bakeOk(input);
    EXPECT_EQ(result.data.quality, LightBakeQuality::PREVIEW);
    EXPECT_EQ(result.data.bounceLayersPerPage, 0);
    for (const BakedLight& light : result.data.lights){
        EXPECT_EQ(light.bounceChannel, -1);
        EXPECT_GE(light.depthTile, 0);
    }
    // one ray a texel and light, plus the depth tiles
    uint64_t pairs = 0;
    for (const BakedLight& light : result.data.lights) pairs += light.texels;
    const uint64_t tiles = (uint64_t)result.data.lights.size() * (uint64_t)input.settings.depthTileSize * (uint64_t)input.settings.depthTileSize;
    EXPECT_EQ(result.report.raysCast, pairs + tiles);
    EXPECT_EQ(result.report.bounceChannelsMax, 0);
}

TEST(LightBakerTest, CancelLeavesNoData){
    std::atomic<bool> cancel{false};
    LightBakeOptions options;
    options.cancel = &cancel;
    options.progress = [&](LightBakePhase phase, float){
        if (phase == LightBakePhase::DIRECT) cancel = true;
    };
    const LightBakeResult result = LightBaker::bake(determinismScene(), options);
    EXPECT_EQ(result.error, LightBakeError::CANCELLED);
    EXPECT_TRUE(result.data.empty());
    EXPECT_TRUE(result.data.layers.empty());
}

TEST(LightBakerTest, LightmapUvProblemsAreReported){
    LightBakeInput input = baseInput(4.0f, LightBakeQuality::PREVIEW);
    LightBakeContributor missing = floorAt(1, 0, 0, 0, 2.0f);
    missing.lightmapUVs.clear();
    input.contributors.push_back(missing);
    LightBakeContributor outside = floorAt(2, 3, 0, 0, 2.0f);
    outside.lightmapUVs[3] = Vector2(1.2f, 1.0f);
    input.contributors.push_back(outside);
    LightBakeContributor overlapping;
    overlapping.entity = 3;
    LightBakeSubmesh s = surface(true, true);
    addQuad(overlapping, s, Vector3(5, 0, 1), Vector3(2, 0, 0), Vector3(0, 0, -2), 0, 0, 1, 1);
    addQuad(overlapping, s, Vector3(8, 0, 1), Vector3(2, 0, 0), Vector3(0, 0, -2), 0.25f, 0.25f, 0.75f, 0.75f);
    overlapping.submeshes.push_back(s);
    input.contributors.push_back(overlapping);
    input.contributors.push_back(floorAt(4, -3, 0, 0, 2.0f));
    input.lights.push_back(pointLight(10, Vector3(0, 2, 0), 20.0f));
    const LightBakeResult result = bakeOk(input);
    ASSERT_EQ(result.findings.uvProblems.size(), 3u);
    EXPECT_EQ(result.findings.uvProblems[0].entity, 1u);
    EXPECT_EQ(result.findings.uvProblems[0].problem, LightBakeUvProblem::MISSING);
    EXPECT_EQ(result.findings.uvProblems[1].entity, 2u);
    EXPECT_EQ(result.findings.uvProblems[1].problem, LightBakeUvProblem::OUT_OF_RANGE);
    EXPECT_EQ(result.findings.uvProblems[2].entity, 3u);
    EXPECT_EQ(result.findings.uvProblems[2].problem, LightBakeUvProblem::OVERLAP);
    ASSERT_EQ(result.data.receivers.size(), 1u);
    EXPECT_EQ(result.data.receivers[0].entity, 4u);
}

TEST(LightBakerTest, InvalidInputIsRefused){
    LightBakeInput input = baseInput(4.0f);
    input.lights.push_back(pointLight(10, Vector3(0, 2, 0), 0.0f));
    LightBakeResult result = LightBaker::bake(input);
    EXPECT_EQ(result.error, LightBakeError::INVALID_INPUT);
    EXPECT_NE(result.message.find("10"), std::string::npos);
    input.lights[0].range = 5.0f;
    input.settings.maskChannels = 6;
    result = LightBaker::bake(input);
    EXPECT_EQ(result.error, LightBakeError::INVALID_INPUT);
    EXPECT_NE(result.message.find("mask_channels"), std::string::npos);
}

// ---- the reference gather (AC16): 32 samples against 4,096 in a closed box

namespace {

    struct RoomFace {
        Vector3 corner, u, v;   // inward normal cross(u, v)
        Entity entity;
    };

    std::vector<RoomFace> roomFaces(const Vector3& half){
        const Vector3 h = half;
        // addBox's faces, inward: corner, then its v and u swapped
        const RoomFace faces[6] = {
            {Vector3(h.x, -h.y, h.z), Vector3(0, 2 * h.y, 0), Vector3(0, 0, -2 * h.z), 1},
            {Vector3(-h.x, -h.y, -h.z), Vector3(0, 2 * h.y, 0), Vector3(0, 0, 2 * h.z), 2},
            {Vector3(-h.x, h.y, h.z), Vector3(0, 0, -2 * h.z), Vector3(2 * h.x, 0, 0), 3},
            {Vector3(-h.x, -h.y, -h.z), Vector3(0, 0, 2 * h.z), Vector3(2 * h.x, 0, 0), 4},
            {Vector3(-h.x, -h.y, h.z), Vector3(0, 2 * h.y, 0), Vector3(2 * h.x, 0, 0), 5},
            {Vector3(h.x, -h.y, -h.z), Vector3(0, 2 * h.y, 0), Vector3(-2 * h.x, 0, 0), 6},
        };
        return std::vector<RoomFace>(faces, faces + 6);
    }

    float referenceAttenuation(float range, float distance){
        const float r = distance / range;
        return std::clamp(1.0f - r * r * r * r, 0.0f, 1.0f) / std::max(distance * distance, 1e-4f);
    }

}

TEST(LightBakerSlow, BounceMatchesReferenceGather){
    const Vector3 half(2.0f, 1.5f, 2.0f);
    const float albedo = 0.8f;
    const Vector3 lightPosition(0.4f, 0.6f, -0.3f);
    const float range = 8.0f;
    LightBakeInput input = baseInput(8.0f);
    input.settings.bounceSamples = 32;
    const std::vector<RoomFace> faces = roomFaces(half);
    for (const RoomFace& face : faces){
        LightBakeContributor c;
        c.entity = face.entity;
        LightBakeSubmesh s = surface(true, true);
        s.albedoLuminance = albedo;
        s.albedo = Vector3(albedo, albedo, albedo);   // (the bounce takes the colour, R63)
        addQuad(c, s, face.corner, face.u, face.v, 0, 0, 1, 1);
        c.submeshes.push_back(s);
        input.contributors.push_back(c);
    }
    LightBakeLight light = pointLight(10, lightPosition, range);
    light.bakeBounce = true;
    input.lights.push_back(light);
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const BakedLight& baked = data.lights[0];
    ASSERT_GE(baked.bounceChannel, 0);

    // the reference: 4,096 cosine-weighted samples a texel against the box's quads, no denoise
    std::vector<std::array<Vector3, 3>> triangles;
    std::vector<Vector3> normals;
    for (const RoomFace& face : faces){
        const Vector3 n = editor::lightbake::normalizeOr(editor::lightbake::cross(face.u, face.v), Vector3(0, 1, 0));
        triangles.push_back({face.corner, face.corner + face.u, face.corner + face.u + face.v});
        triangles.push_back({face.corner, face.corner + face.u + face.v, face.corner + face.v});
        normals.push_back(n);
        normals.push_back(n);
    }
    constexpr int REFERENCE_SAMPLES = 4096;
    double squared = 0.0, total = 0.0;
    size_t count = 0;
    for (const RoomFace& face : faces){
        const BakedReceiver& receiver = data.receivers[(size_t)receiverIndex(data, face.entity)];
        const Vector3 n = editor::lightbake::normalizeOr(editor::lightbake::cross(face.u, face.v), Vector3(0, 1, 0));
        Vector3 b1, b2;
        editor::lightbake::basis(n, b1, b2);
        for (int j = 0; j < receiver.size; j += 2){
            for (int i = 0; i < receiver.size; i += 2){
                const float u = ((float)i + 0.5f) / (float)receiver.size, v = ((float)j + 0.5f) / (float)receiver.size;
                const Vector3 x = face.corner + face.u * u + face.v * v + n * 1e-3f;
                double sum = 0.0;
                for (int s = 0; s < REFERENCE_SAMPLES; s++){
                    // a stratified 64 x 64 grid on the disc, lifted to the cosine lobe
                    const float a = ((float)(s % 64) + 0.5f) / 64.0f, b = ((float)(s / 64) + 0.5f) / 64.0f;
                    const float r = std::sqrt(a), phi = 2.0f * kLightBakerTestPi * b;
                    const float dx = r * std::cos(phi), dy = r * std::sin(phi), dz = std::sqrt(std::max(0.0f, 1.0f - a));
                    const Vector3 direction = b1 * dx + b2 * dy + n * dz;
                    float best = 1e30f;
                    size_t hitTriangle = 0;
                    for (size_t t = 0; t < triangles.size(); t++){
                        float tt, bu, bv, det;
                        if (rayTriangle(x, direction, triangles[t][0], triangles[t][1], triangles[t][2], tt, bu, bv, det) && tt < best){
                            best = tt;
                            hitTriangle = t;
                        }
                    }
                    if (best >= 1e30f) continue;
                    const Vector3 y = x + direction * best;
                    const Vector3 toLight = lightPosition - y;
                    const float d = std::sqrt(editor::lightbake::dot(toLight, toLight));
                    const float cosine = editor::lightbake::dot(normals[hitTriangle], toLight) / d;
                    if (cosine <= 0.0f || d >= range) continue;
                    sum += (double)(albedo * referenceAttenuation(range, d) * cosine);
                }
                const double reference = sum / ((double)REFERENCE_SAMPLES * (double)kLightBakerTestPi);
                const double baked32 = (double)bounceAt(data, receiver, baked, i, j);
                squared += (baked32 - reference) * (baked32 - reference);
                total += reference;
                count++;
            }
        }
    }
    ASSERT_GT(count, 1000u);
    const double mean = total / (double)count;
    const double rmse = std::sqrt(squared / (double)count) / mean;
    std::printf("[bench] LightBakerSlow.BounceMatchesReferenceGather: relative RMSE %.4f over %zu texels\n", rmse, count);
    EXPECT_LT(rmse, 0.05);
}

// ---- the bench scene of the spec's Performance section (R63): run by hand, reports the times

namespace {

    LightBakeInput benchScene(LightBakeQuality quality, bool withBounce){
        LightBakeInput input = baseInput(19.0f, quality);
        Entity entity = 1;
        // a 40 m floor of 16 tiles, each 20 x 20 cells
        for (int tz = 0; tz < 4; tz++){
            for (int tx = 0; tx < 4; tx++){
                input.contributors.push_back(floorAt(entity++, -15.0f + 10.0f * (float)tx, 0.0f, -15.0f + 10.0f * (float)tz, 10.0f, 20));
            }
        }
        // 200 boxes of 432 triangles
        for (int bz = 0; bz < 10; bz++){
            for (int bx = 0; bx < 20; bx++){
                LightBakeContributor box;
                box.entity = entity++;
                LightBakeSubmesh s = surface(true, true);
                addBox(box, s, Vector3(-19.0f + 2.0f * (float)bx, 0.5f, -18.0f + 4.0f * (float)bz), Vector3(0.5f, 0.5f, 0.5f), 6);
                box.submeshes.push_back(s);
                input.contributors.push_back(box);
            }
        }
        // 32 lights on an 8 x 4 grid: at most 6 overlap
        for (int lz = 0; lz < 4; lz++){
            for (int lx = 0; lx < 8; lx++){
                const int k = lz * 8 + lx;
                LightBakeLight light = pointLight((Entity)(10000 + k), Vector3(-17.5f + 5.0f * (float)lx, 2.5f, -15.0f + 10.0f * (float)lz), 7.0f, 0.1f);
                if (k % 4 == 1){
                    light.spot = true;
                    light.direction = Vector3(0.0f, -1.0f, 0.2f);
                    light.outerConeCos = 0.5f;
                }
                light.bakeBounce = withBounce && (k % 8 == 3);
                input.lights.push_back(light);
            }
        }
        return input;
    }

    long peakResidentMegabytes(){
#if defined(__linux__)
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        return usage.ru_maxrss / 1024;
#else
        return -1;
#endif
    }

    void printBench(const char* name, const LightBakeResult& result, double wall){
        std::printf("[bench] LightBaker %s: %.2f s wall, ok %d%s, %llu receiver texels, %u receivers, %d pages of %d, "
                    "%d of %d channels, %d bounce channels, %llu rays, peak RSS %ld MB\n",
                    name, wall, result.ok() ? 1 : 0, result.report.ranDirty ? " (dirty)" : "", (unsigned long long)result.report.texels,
                    result.report.receivers, result.report.pages, result.report.pageSize, result.report.channelsUsed, result.report.channelsMax,
                    result.report.bounceChannelsUsed, (unsigned long long)result.report.raysCast, peakResidentMegabytes());
        for (int p = 0; p < LIGHT_BAKE_PHASE_COUNT; p++){
            std::printf("[bench]   %-12s %.3f s\n", lightBakePhaseName((LightBakePhase)p), result.report.seconds[p]);
        }
    }

}

TEST(LightBakerBench, DISABLED_BenchScene){
    std::printf("[bench] LightBaker: %u hardware threads, %d job workers\n", std::thread::hardware_concurrency(), jobs::system().getWorkerCount());
    auto timed = [](const LightBakeInput& input, LightBakeResult& result){
        const auto start = std::chrono::steady_clock::now();
        result = LightBaker::bake(input);
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    LightBakeResult result;
    double wall = timed(benchScene(LightBakeQuality::PREVIEW, false), result);
    printBench("preview", result, wall);
    wall = timed(benchScene(LightBakeQuality::FINAL, false), result);
    printBench("final without bounce", result, wall);
    LightBakeInput bounce = benchScene(LightBakeQuality::FINAL, true);
    wall = timed(bounce, result);
    printBench("final with bounce", result, wall);
    ASSERT_TRUE(result.ok());
    bounce.previous = std::make_shared<BakedLightingData>(result.data);
    bounce.lights[5].position = bounce.lights[5].position + Vector3(0.5f, 0.0f, 0.0f);
    bounce.staleLights = {bounce.lights[5].entity};
    wall = timed(bounce, result);
    printBench("dirty after one light", result, wall);
    EXPECT_TRUE(result.report.ranDirty);
}

// R46 (docs/specs/baked-probes-and-indirect.md), by hand: the bench scene with Baked Indirect at its
// default settings (2 bounces, 128 sky samples, 4 gather points a metre), Auto light probes up to
// 2,048 and one Baked Reflection Probe of 128 texels a face. Each line starts "R46 bench:" for grepping
TEST(LightBakerBench, DISABLED_BenchSceneIndirectProbes){
    LightBakeInput input = benchScene(LightBakeQuality::FINAL, true);
    const BakedLightingSettings defaults;
    input.settings.indirect = true;
    input.settings.indirectBounces = defaults.indirectBounces;
    input.settings.skySamples = defaults.skySamples;
    input.settings.indirectResolution = defaults.indirectResolution;
    input.settings.lightProbes = LightProbeBakeMode::AUTO;
    input.settings.maxProbes = 2048;
    input.sky.kind = LightBakeSky::Kind::COLOR;
    input.sky.color = Vector3(0.4f, 0.5f, 0.7f);
    for (const LightBakeLight& light : input.lights){
        LightBakeCaptureLight capture;
        capture.type = light.spot ? LightBakeCaptureLight::Type::SPOT : LightBakeCaptureLight::Type::POINT;
        capture.position = light.position;
        capture.direction = light.direction;
        capture.color = Vector3(1.0f, 1.0f, 1.0f);
        capture.range = light.range;
        if (light.spot){
            capture.outerConeCos = light.outerConeCos;
            capture.innerConeCos = light.outerConeCos + 0.05f;
        }
        input.captureLights.push_back(capture);
    }
    LightBakeReflectionProbe probe;
    probe.entity = 20000;
    probe.position = Vector3(0.0f, 1.5f, 0.0f);
    probe.resolution = 128;
    probe.boxMin = Vector3(-20.0f, -1.0f, -20.0f);
    probe.boxMax = Vector3(20.0f, 10.0f, 20.0f);
    input.reflectionProbes.push_back(probe);

    const auto start = std::chrono::steady_clock::now();
    const LightBakeResult result = LightBaker::bake(input);
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("R46 bench: %u hardware threads, %d job workers, %.2f s wall, ok %d, %d indirect layers, "
                "%u probes kept (%u pruned, %u dropped), %u reflection probes captured\n",
                std::thread::hardware_concurrency(), jobs::system().getWorkerCount(), wall, result.ok() ? 1 : 0,
                result.report.indirectLayers, result.report.probesKept, result.report.probesPruned, result.report.probesDropped,
                result.report.reflectionProbesCaptured);
    for (int p = 0; p < LIGHT_BAKE_PHASE_COUNT; p++){
        std::printf("R46 bench:   %-18s %.3f s\n", lightBakePhaseName((LightBakePhase)p), result.report.seconds[p]);
    }
    ASSERT_TRUE(result.ok()) << result.message;
    EXPECT_TRUE(result.report.indirectBaked);
    EXPECT_GT(result.report.probesKept, 0u);
    EXPECT_EQ(result.report.reflectionProbesCaptured, 1u);
}

}
