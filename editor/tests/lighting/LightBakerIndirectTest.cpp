// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The light baker's indirect light, light probes and reflection captures
// (docs/specs/baked-probes-and-indirect.md AC3-AC8, AC11) on small scenes whose values can be
// derived: a closed box whose walls all emit (every path sees the same radiance), a closed box with
// one emissive wall and an open box under a uniform sky (the view factor of a floor element to a
// parallel square), and a red wall standing on a floor under a uniform sky (half the hemisphere each).

#include <gtest/gtest.h>

#include "lighting/LightBakeInternal.h"
#include "lighting/LightBaker.h"
#include "lighting/LightProbes.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace LightBakerIndirectTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // A quad of n x n cells: corner + a * edgeU + b * edgeV, its normal cross(edgeU, edgeV), its
    // lightmap UVs the rect (u0, v0)-(u1, v1)
    void addQuad(LightBakeContributor& contributor, LightBakeSubmesh& submesh, const Vector3& corner, const Vector3& edgeU,
                 const Vector3& edgeV, float u0, float v0, float u1, float v1, int n = 1){
        const uint32_t base = (uint32_t)contributor.positions.size();
        const Vector3 normal = lightbake::normalizeOr(lightbake::cross(edgeU, edgeV), Vector3(0, 1, 0));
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

    LightBakeSubmesh material(bool receives, const Vector3& albedo, const Vector3& emission = Vector3(0, 0, 0)){
        LightBakeSubmesh submesh;
        submesh.occludes = true;
        submesh.receives = receives;
        submesh.albedo = albedo;
        submesh.albedoLuminance = 0.2126f * albedo.x + 0.7152f * albedo.y + 0.0722f * albedo.z;
        submesh.emission = emission;
        return submesh;
    }

    // The six faces of a box as six submeshes, each with its own material; normals inward with `inside`. Face order: +x, -x, +y (ceiling), -y (floor), +z, -z
    LightBakeContributor box(Entity entity, const Vector3& centre, const Vector3& half, const LightBakeSubmesh (&faces)[6], bool inside, int n = 4,
                             bool open[6] = nullptr){
        struct Face { Vector3 corner, u, v; };
        const Vector3 h = half;
        const Face layout[6] = {
            {Vector3(h.x, -h.y, h.z), Vector3(0, 0, -2 * h.z), Vector3(0, 2 * h.y, 0)},
            {Vector3(-h.x, -h.y, -h.z), Vector3(0, 0, 2 * h.z), Vector3(0, 2 * h.y, 0)},
            {Vector3(-h.x, h.y, h.z), Vector3(2 * h.x, 0, 0), Vector3(0, 0, -2 * h.z)},
            {Vector3(-h.x, -h.y, -h.z), Vector3(2 * h.x, 0, 0), Vector3(0, 0, 2 * h.z)},
            {Vector3(-h.x, -h.y, h.z), Vector3(2 * h.x, 0, 0), Vector3(0, 2 * h.y, 0)},
            {Vector3(h.x, -h.y, -h.z), Vector3(-2 * h.x, 0, 0), Vector3(0, 2 * h.y, 0)},
        };
        LightBakeContributor c;
        c.entity = entity;
        for (int f = 0; f < 6; f++){
            LightBakeSubmesh s = faces[f];
            // each face a receiver of its own (one per submesh), its lightmap UVs the whole square
            if (!(open && open[f])){
                if (inside) addQuad(c, s, centre + layout[f].corner, layout[f].v, layout[f].u, 0, 0, 1, 1, n);
                else addQuad(c, s, centre + layout[f].corner, layout[f].u, layout[f].v, 0, 0, 1, 1, n);
            }
            c.submeshes.push_back(s);
        }
        return c;
    }

    // A horizontal square facing up, centred at (cx, y, cz): lightmap u along +x, v along -z
    LightBakeContributor floorAt(Entity entity, float cx, float y, float cz, float sizeX, float sizeZ, const LightBakeSubmesh& m, int n = 4){
        LightBakeContributor c;
        c.entity = entity;
        LightBakeSubmesh s = m;
        addQuad(c, s, Vector3(cx - sizeX / 2, y, cz + sizeZ / 2), Vector3(sizeX, 0, 0), Vector3(0, 0, -sizeZ), 0, 0, 1, 1, n);
        c.submeshes.push_back(s);
        return c;
    }

    LightBakeInput indirectInput(float texelsPerMeter, int skySamples, int bounces){
        LightBakeInput input;
        input.settings.texelsPerMeter = texelsPerMeter;
        input.settings.indirect = true;
        input.settings.skySamples = skySamples;
        input.settings.indirectBounces = bounces;
        input.settings.indirectResolution = texelsPerMeter / 2.0f;
        input.sky.kind = LightBakeSky::Kind::COLOR;
        input.sky.color = Vector3(0, 0, 0);
        return input;
    }

    LightBakeResult bakeOk(const LightBakeInput& input, const LightBakeOptions& options = {}){
        LightBakeResult result = LightBaker::bake(input, options);
        EXPECT_TRUE(result.ok()) << result.message;
        return result;
    }

    int receiverOf(const BakedLightingData& data, Entity entity, uint32_t submesh){
        for (size_t r = 0; r < data.receivers.size(); r++){
            if (data.receivers[r].entity == entity && data.receivers[r].submesh == submesh) return (int)r;
        }
        return -1;
    }

    // the indirect light (rgb) and sky visibility (w) at a receiver's inner texel
    Vector4 indirectTexel(const BakedLightingData& data, const BakedReceiver& receiver, int i, int j){
        const size_t X = (size_t)(receiver.x + bakedlighting::RECEIVER_PADDING + i), Y = (size_t)(receiver.y + bakedlighting::RECEIVER_PADDING + j);
        const uint8_t* t = &data.layers[((size_t)data.indirectLayer(receiver.page) * (size_t)data.pageSize * (size_t)data.pageSize +
                                         Y * (size_t)data.pageSize + X) * 4];
        return Vector4(bakedlighting::decodeIndirect(t[0], data.indirectScale), bakedlighting::decodeIndirect(t[1], data.indirectScale),
                       bakedlighting::decodeIndirect(t[2], data.indirectScale), (float)t[3] / 255.0f);
    }

    // the mean over the receiver's inner texels holding lightmap UVs within `radius` of (u, v)
    Vector4 indirectNear(const BakedLightingData& data, const BakedReceiver& receiver, float u, float v, float radius){
        Vector4 sum(0, 0, 0, 0);
        int count = 0;
        for (int j = 0; j < receiver.size; j++){
            for (int i = 0; i < receiver.size; i++){
                const float tu = ((float)i + 0.5f) / (float)receiver.size, tv = ((float)j + 0.5f) / (float)receiver.size;
                if (std::fabs(tu - u) > radius || std::fabs(tv - v) > radius) continue;
                const Vector4 t = indirectTexel(data, receiver, i, j);
                sum = Vector4(sum.x + t.x, sum.y + t.y, sum.z + t.z, sum.w + t.w);
                count++;
            }
        }
        return count ? Vector4(sum.x / count, sum.y / count, sum.z / count, sum.w / count) : sum;
    }

    // the view factor from a floor element to a parallel a x b rectangle at height c whose corner is
    // straight above it (the corner-rectangle formula), and to one centred above it (four of them)
    double cornerViewFactor(double a, double b, double c){
        const double x = a / c, y = b / c;
        const double pi = 3.14159265358979323846;
        return (1.0 / (2.0 * pi)) * (x / std::sqrt(1.0 + x * x) * std::atan(y / std::sqrt(1.0 + x * x)) +
                                     y / std::sqrt(1.0 + y * y) * std::atan(x / std::sqrt(1.0 + y * y)));
    }
    double centredViewFactor(double a, double b, double c){
        return 4.0 * cornerViewFactor(a / 2.0, b / 2.0, c);
    }

    void expectNear(double value, double expected, double relative, const char* what){
        EXPECT_NEAR(value, expected, std::fabs(expected) * relative) << what;
    }

}

// AC3: a closed 2 m box whose six walls emit 0.5 with albedo 0.6: every path sees the same radiance,
// so every texel's indirect light is 0.5 (1 - 0.6^(N+1)) / (1 - 0.6) after N bounces, and none sees the sky
TEST(LightBakerIndirectTest, ClosedEmissiveBoxBounces){
    const float emission = 0.5f, rho = 0.6f;
    const LightBakeSubmesh wall = material(true, Vector3(rho, rho, rho), Vector3(emission, emission, emission));
    const LightBakeSubmesh faces[6] = {wall, wall, wall, wall, wall, wall};
    for (int bounces = 0; bounces <= 4; bounces++){
        LightBakeInput input = indirectInput(4.0f, 64, bounces);
        input.sky.color = Vector3(5.0f, 5.0f, 5.0f);   // never seen
        input.contributors.push_back(box(1, Vector3(0, 1, 0), Vector3(1, 1, 1), faces, true));
        const LightBakeResult result = bakeOk(input);
        const BakedLightingData& data = result.data;
        ASSERT_TRUE(data.hasIndirect());
        const double expected = emission * (1.0 - std::pow(rho, bounces + 1)) / (1.0 - rho);
        for (const BakedReceiver& receiver : data.receivers){
            for (int j = 0; j < receiver.size; j++){
                for (int i = 0; i < receiver.size; i++){
                    const Vector4 t = indirectTexel(data, receiver, i, j);
                    EXPECT_NEAR(t.x, expected, expected * 0.015) << "bounces " << bounces << " receiver " << receiver.submesh;
                    EXPECT_NEAR(t.y, expected, expected * 0.015);
                    EXPECT_LE(t.w, 1.0f / 255.0f) << "a closed box sees no sky";
                }
            }
        }
    }
}

// AC4: a 1 m cube whose ceiling emits 1, black walls, no bounce: the floor centre's indirect light is
// the view factor to the ceiling (0.2394), and its corner is darker
TEST(LightBakerIndirectTest, ClosedBoxOneEmissiveWall){
    const LightBakeSubmesh black = material(true, Vector3(0, 0, 0));
    const LightBakeSubmesh ceiling = material(false, Vector3(0, 0, 0), Vector3(1, 1, 1));
    const LightBakeSubmesh faces[6] = {black, black, ceiling, black, black, black};
    LightBakeInput input = indirectInput(32.0f, 1024, 0);
    input.contributors.push_back(box(1, Vector3(0, 0.5f, 0), Vector3(0.5f, 0.5f, 0.5f), faces, true));
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const int floor = receiverOf(data, 1, 3);
    ASSERT_GE(floor, 0);
    const double expected = centredViewFactor(1.0, 1.0, 1.0);
    EXPECT_NEAR(expected, 0.2394, 0.0005);
    const Vector4 centre = indirectNear(data, data.receivers[(size_t)floor], 0.5f, 0.5f, 0.05f);
    expectNear(centre.x, expected, 0.05, "the floor centre sees the ceiling over its view factor");
    const Vector4 corner = indirectNear(data, data.receivers[(size_t)floor], 0.05f, 0.05f, 0.04f);
    EXPECT_LT(corner.x, centre.x * 0.8f) << "a corner sees less of the ceiling";
    EXPECT_LE(centre.w, 1.0f / 255.0f);
}

// AC5: a 1 m box without a lid, black walls, under a uniform sky of 1, no bounce: the floor centre's
// sky visibility and indirect light are the view factor to the opening; a floor far outside sees all of it
TEST(LightBakerIndirectTest, OpenBoxUnderUniformSky){
    const LightBakeSubmesh black = material(true, Vector3(0, 0, 0));
    const LightBakeSubmesh faces[6] = {black, black, black, black, black, black};
    bool open[6] = {false, false, true, false, false, false};
    LightBakeInput input = indirectInput(32.0f, 1024, 0);
    input.sky.color = Vector3(1, 1, 1);
    input.contributors.push_back(box(1, Vector3(0, 0.5f, 0), Vector3(0.5f, 0.5f, 0.5f), faces, true, 4, open));
    input.contributors.push_back(floorAt(2, 20.0f, 0.0f, 0.0f, 1.0f, 1.0f, material(true, Vector3(0, 0, 0))));
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const double expected = centredViewFactor(1.0, 1.0, 1.0);
    const int floor = receiverOf(data, 1, 3);
    ASSERT_GE(floor, 0);
    const Vector4 centre = indirectNear(data, data.receivers[(size_t)floor], 0.5f, 0.5f, 0.05f);
    expectNear(centre.x, expected, 0.05, "the floor's indirect light is the opening's view factor");
    expectNear(centre.w, expected, 0.05, "so is its sky visibility");
    const int outside = receiverOf(data, 2, 0);
    ASSERT_GE(outside, 0);
    const Vector4 open4 = indirectNear(data, data.receivers[(size_t)outside], 0.5f, 0.5f, 0.3f);
    expectNear(open4.x, 1.0, 0.02, "a floor outside sees the whole sky");
    EXPECT_GE(open4.w, 0.98f);
}

// AC6: a red wall (0.8, 0.1, 0.1) standing on a large floor under a uniform sky of 1, 1 bounce: beside
// the wall a floor point sees half sky and half wall, and the wall sends back half its albedo:
// 0.5 + 0.25 rho per channel
TEST(LightBakerIndirectTest, RedWallTintsWhiteFloor){
    LightBakeInput input = indirectInput(16.0f, 1024, 1);
    input.sky.color = Vector3(1, 1, 1);
    // the wall in the plane x = 0 facing +x, 40 m long and 20 m high: an occluder that bounces
    LightBakeContributor wall;
    wall.entity = 1;
    LightBakeSubmesh red = material(false, Vector3(0.8f, 0.1f, 0.1f));
    addQuad(wall, red, Vector3(0, 0, 20), Vector3(0, 0, -40), Vector3(0, 20, 0), 0, 0, 1, 1, 4);
    wall.submeshes.push_back(red);
    input.contributors.push_back(wall);
    // the large floor (an occluder: its own bounce is a second bounce, past the one asked for)
    input.contributors.push_back(floorAt(2, 0.0f, 0.0f, 0.0f, 400.0f, 400.0f, material(false, Vector3(0.8f, 0.8f, 0.8f)), 8));
    // the white receiving patch beside the wall's middle, from x = 0.05 to 2.05
    input.contributors.push_back(floorAt(3, 1.05f, 0.0f, 0.0f, 2.0f, 2.0f, material(true, Vector3(0.8f, 0.8f, 0.8f))));
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const int patch = receiverOf(data, 3, 0);
    ASSERT_GE(patch, 0);
    // x = 0.1 to 0.4 m from the wall (the patch's u 0.025 to 0.175)
    const Vector4 near = indirectNear(data, data.receivers[(size_t)patch], 0.1f, 0.5f, 0.075f);
    expectNear(near.x, 0.5 + 0.25 * 0.8, 0.05, "red: half sky and half a wall sending 0.4");
    expectNear(near.y, 0.5 + 0.25 * 0.1, 0.05, "green: half sky and half a wall sending 0.05");
    EXPECT_GT(near.x / near.y, 1.25f) << "the floor beside the red wall is red";
}

namespace {

    // the AC6 scene without a sky: the red wall in the plane x = 0 facing +x (40 m long, 20 m high), a
    // large black floor (an occluder) and the white receiving patch from x = 0.05 to 2.05
    LightBakeInput redWallScene(int samples, int bounces, const Vector3& floorAlbedo){
        LightBakeInput input = indirectInput(16.0f, samples, bounces);
        LightBakeContributor wall;
        wall.entity = 1;
        LightBakeSubmesh red = material(false, Vector3(0.8f, 0.1f, 0.1f));
        addQuad(wall, red, Vector3(0, 0, 20), Vector3(0, 0, -40), Vector3(0, 20, 0), 0, 0, 1, 1, 4);
        wall.submeshes.push_back(red);
        input.contributors.push_back(wall);
        input.contributors.push_back(floorAt(2, 0.0f, 0.0f, 0.0f, 400.0f, 400.0f, material(false, floorAlbedo), 8));
        input.contributors.push_back(floorAt(3, 1.05f, 0.0f, 0.0f, 2.0f, 2.0f, material(true, Vector3(0.8f, 0.8f, 0.8f))));
        return input;
    }

    // a texel's bounce colour (decoded), at the receiver's lightmap UV
    Vector3 bounceColourNear(const BakedLightingData& data, const BakedReceiver& receiver, float u, float v){
        const int i = std::clamp((int)(u * (float)receiver.size), 0, receiver.size - 1);
        const int j = std::clamp((int)(v * (float)receiver.size), 0, receiver.size - 1);
        const size_t X = (size_t)(receiver.x + bakedlighting::RECEIVER_PADDING + i), Y = (size_t)(receiver.y + bakedlighting::RECEIVER_PADDING + j);
        const uint8_t* t = &data.layers[((size_t)data.bounceColourLayer(receiver.page) * (size_t)data.pageSize * (size_t)data.pageSize +
                                         Y * (size_t)data.pageSize + X) * 4];
        auto decode = [](uint8_t b){ const float s = (float)b / 255.0f; return s * s; };
        return Vector3(decode(t[0]), decode(t[1]), decode(t[2]));
    }

    // a light's bounce factor at a receiver's lightmap UV (decoded)
    float bounceNear(const BakedLightingData& data, const BakedReceiver& receiver, Entity light, float u, float v){
        for (const BakedLight& baked : data.lights){
            if (baked.entity != light || baked.bounceChannel < 0) continue;
            const int i = std::clamp((int)(u * (float)receiver.size), 0, receiver.size - 1);
            const int j = std::clamp((int)(v * (float)receiver.size), 0, receiver.size - 1);
            const size_t X = (size_t)(receiver.x + bakedlighting::RECEIVER_PADDING + i), Y = (size_t)(receiver.y + bakedlighting::RECEIVER_PADDING + j);
            const uint8_t* t = &data.layers[((size_t)data.bounceLayer(receiver.page, baked.bounceChannel) * (size_t)data.pageSize * (size_t)data.pageSize +
                                             Y * (size_t)data.pageSize + X) * 4];
            return bakedlighting::decodeBounce(t[baked.bounceChannel % 4], baked.bounceScale);
        }
        return -1.0f;
    }

}

// R3, R63 (review: lights' coloured bounce): the sun lighting the red wall face-on with an irradiance of
// pi, no sky and no further bounce: the wall sends its albedo back, so a floor point at the wall's foot,
// which sees the wall over half its cosine-weighted hemisphere, takes I = 0.5 * albedo = (0.4, 0.05,
// 0.05), within 5 % at 0.1 to 0.4 m from the wall (the view factor there is 0.49 to 0.5)
TEST(LightBakerIndirectTest, SunlitRedWallTintsWhiteFloor){
    LightBakeInput input = redWallScene(1024, 0, Vector3(0, 0, 0));
    LightBakeCaptureLight sun;
    sun.entity = 50;
    sun.type = LightBakeCaptureLight::Type::DIRECTIONAL;
    sun.direction = Vector3(-1.0f, 0.0f, 0.0f);
    sun.color = Vector3(3.14159265f, 3.14159265f, 3.14159265f);
    input.captureLights.push_back(sun);
    const LightBakeResult result = bakeOk(input);
    const BakedLightingData& data = result.data;
    const int patch = receiverOf(data, 3, 0);
    ASSERT_GE(patch, 0);
    const Vector4 near = indirectNear(data, data.receivers[(size_t)patch], 0.1f, 0.5f, 0.075f);
    expectNear(near.x, 0.4, 0.05, "red: half the hemisphere is the wall sending 0.8");
    expectNear(near.y, 0.05, 0.05, "green: the wall sends 0.1");
    EXPECT_NEAR(near.w, 0.5f, 0.05f) << "no sky light, but the open half still counts as visible sky";
}

// R14, R63: a probe beside the sunlit red wall holds the wall's red bounce, toward the wall
TEST(LightBakerProbesTest, ProbeHoldsTheSunsBounce){
    LightBakeInput input = redWallScene(256, 0, Vector3(0, 0, 0));
    input.settings.indirect = false;
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    input.probeGroups.push_back({7, Vector3(0.5f, 0.5f, -0.5f), Vector3(1.5f, 1.5f, 0.5f), 1.0f});
    LightBakeCaptureLight sun;
    sun.entity = 50;
    sun.type = LightBakeCaptureLight::Type::DIRECTIONAL;
    sun.direction = Vector3(-1.0f, 0.0f, 0.0f);
    sun.color = Vector3(3.14159265f, 3.14159265f, 3.14159265f);
    input.captureLights.push_back(sun);
    const LightBakeResult result = bakeOk(input);
    ASSERT_FALSE(result.data.probes.empty());
    for (const BakedLightProbe& probe : result.data.probes){
        const Vector3 towardWall = bakedlighting::evaluateSh(probe.sh, Vector3(-1, 0, 0));
        EXPECT_GT(towardWall.x, 0.2f) << "the wall's red, from the sun";
        EXPECT_GT(towardWall.x, 4.0f * towardWall.y);
    }
}

// R63 (review: S105's bounce was one grey bounce): a Mixed lamp's bounce off the red wall is red on the
// white floor: the page's bounce colour is the wall's albedo over its largest component, (1, 0.125,
// 0.125), and the light's channel holds the bounce; with Baked Indirect's two more bounces off a white
// floor the channel holds more light than with S105's one
TEST(LightBakerIndirectTest, LampBounceTakesTheWallsColour){
    auto bakeWith = [](bool indirect, const Vector3& floorAlbedo){
        LightBakeInput input = redWallScene(256, 2, floorAlbedo);
        input.settings.indirect = indirect;
        input.settings.bounceChannels = 4;
        LightBakeLight lamp;
        lamp.entity = 60;
        lamp.position = Vector3(1.5f, 2.0f, 0.0f);
        lamp.range = 12.0f;
        lamp.bakeBounce = true;
        input.lights.push_back(lamp);
        return bakeOk(input);
    };
    const LightBakeResult result = bakeWith(false, Vector3(0, 0, 0));
    const BakedLightingData& data = result.data;
    const int patch = receiverOf(data, 3, 0);
    ASSERT_GE(patch, 0);
    ASSERT_EQ(data.bounceColourLayersPerPage, 1);
    const BakedReceiver& receiver = data.receivers[(size_t)patch];
    const Vector3 colour = bounceColourNear(data, receiver, 0.1f, 0.5f);
    EXPECT_NEAR(colour.x, 1.0f, 0.01f);
    EXPECT_NEAR(colour.y, 0.125f, 0.01f) << "the wall's green over its red";
    EXPECT_NEAR(colour.z, 0.125f, 0.01f);
    const float single = bounceNear(data, receiver, 60, 0.1f, 0.5f);
    EXPECT_GT(single, 0.0f);

    const LightBakeResult white = bakeWith(false, Vector3(0.8f, 0.8f, 0.8f));
    const LightBakeResult multi = bakeWith(true, Vector3(0.8f, 0.8f, 0.8f));
    const float one = bounceNear(white.data, white.data.receivers[(size_t)receiverOf(white.data, 3, 0)], 60, 0.1f, 0.5f);
    const float three = bounceNear(multi.data, multi.data.receivers[(size_t)receiverOf(multi.data, 3, 0)], 60, 0.1f, 0.5f);
    EXPECT_GT(three, one * 1.1f) << "Indirect Bounces add the light the white floor and the wall send each other";
}

// AC7: a material whose emission does not light the bake (its collector leaves the emission 0) adds
// nothing; a blended surface neither occludes nor bounces; the bytes do not depend on the workers
TEST(LightBakerIndirectTest, EmissionNoneDoesNotLight){
    const LightBakeSubmesh black = material(true, Vector3(0, 0, 0));
    const LightBakeSubmesh faces[6] = {black, black, black, black, black, black};
    LightBakeInput input = indirectInput(8.0f, 64, 2);
    input.contributors.push_back(box(1, Vector3(0, 0.5f, 0), Vector3(0.5f, 0.5f, 0.5f), faces, true));
    const LightBakeResult result = bakeOk(input);
    for (const BakedReceiver& receiver : result.data.receivers){
        const Vector4 t = indirectNear(result.data, receiver, 0.5f, 0.5f, 0.5f);
        EXPECT_EQ(t.x, 0.0f);
    }
}

TEST(LightBakerIndirectTest, BlendedNeitherOccludesNorBounces){
    LightBakeInput input = indirectInput(8.0f, 128, 1);
    input.sky.color = Vector3(1, 1, 1);
    input.contributors.push_back(floorAt(1, 0, 0, 0, 2, 2, material(true, Vector3(0.5f, 0.5f, 0.5f))));
    LightBakeSubmesh glass = material(false, Vector3(1, 0, 0));
    glass.alphaMode = LightBakeAlphaMode::BLEND;
    LightBakeContributor roof = floorAt(2, 0, 1, 0, 4, 4, glass);
    input.contributors.push_back(roof);
    const LightBakeResult result = bakeOk(input);
    const Vector4 t = indirectNear(result.data, result.data.receivers[(size_t)receiverOf(result.data, 1, 0)], 0.5f, 0.5f, 0.3f);
    EXPECT_NEAR(t.x, 1.0f, 0.02f);
    EXPECT_NEAR(t.y, 1.0f, 0.02f) << "a blended roof tints nothing";
    EXPECT_GE(t.w, 0.98f);
}

TEST(LightBakerIndirectTest, SameBytesWithOneAndEightWorkers){
    const LightBakeSubmesh black = material(true, Vector3(0.3f, 0.6f, 0.2f));
    const LightBakeSubmesh lit = material(true, Vector3(0.5f, 0.5f, 0.5f), Vector3(2, 1, 0.5f));
    const LightBakeSubmesh faces[6] = {black, black, lit, black, black, black};
    LightBakeInput input = indirectInput(8.0f, 32, 2);
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    input.probeGroups.push_back({7, Vector3(-0.4f, 0.1f, -0.4f), Vector3(0.4f, 0.9f, 0.4f), 0.4f});
    input.contributors.push_back(box(1, Vector3(0, 0.5f, 0), Vector3(0.5f, 0.5f, 0.5f), faces, true));
    LightBakeOptions one;
    one.workers = 1;
    LightBakeOptions eight;
    eight.workers = 8;
    const LightBakeResult a = bakeOk(input, one);
    const LightBakeResult b = bakeOk(input, eight);
    EXPECT_EQ(a.data.layers, b.data.layers);
    ASSERT_EQ(a.data.probes.size(), b.data.probes.size());
    for (size_t p = 0; p < a.data.probes.size(); p++){
        for (int c = 0; c < 3; c++) EXPECT_EQ(a.data.probes[p].sh[c], b.data.probes[p].sh[c]);
    }
}

// R9: a first preview traces neither the indirect light nor the probes; over a final bake whose
// layout it packs again it keeps that bake's when nothing they depend on changed, else drops them
TEST(LightBakerIndirectTest, PreviewSkipsIndirect){
    LightBakeInput input = indirectInput(8.0f, 32, 1);
    input.sky.color = Vector3(1, 1, 1);
    input.settings.lightProbes = LightProbeBakeMode::AUTO;
    input.contributors.push_back(floorAt(1, 0, 0, 0, 2, 2, material(true, Vector3(0.5f, 0.5f, 0.5f))));
    input.contributorHashes.push_back({1, 11});
    const LightBakeResult finalBake = bakeOk(input);
    ASSERT_TRUE(finalBake.data.hasIndirect());
    ASSERT_FALSE(finalBake.data.probes.empty());

    input.quality = LightBakeQuality::PREVIEW;
    const LightBakeResult first = bakeOk(input);
    EXPECT_FALSE(first.data.hasIndirect());
    EXPECT_TRUE(first.data.probes.empty());

    input.previous = std::make_shared<const BakedLightingData>(finalBake.data);
    input.keepIndirect = true;
    const LightBakeResult kept = bakeOk(input);
    ASSERT_TRUE(kept.data.hasIndirect());
    EXPECT_TRUE(kept.report.indirectKept);
    EXPECT_FALSE(kept.report.indirectBaked);
    EXPECT_EQ(kept.data.indirectScale, finalBake.data.indirectScale);
    ASSERT_EQ(kept.data.pageSize, finalBake.data.pageSize);
    ASSERT_EQ(kept.data.pageCount, finalBake.data.pageCount);
    auto indirectLayers = [](const BakedLightingData& data){
        const size_t layerBytes = (size_t)data.pageSize * (size_t)data.pageSize * 4;
        const auto begin = data.layers.begin() + (std::ptrdiff_t)((size_t)data.indirectLayer(0) * layerBytes);
        return std::vector<uint8_t>(begin, begin + (std::ptrdiff_t)((size_t)data.pageCount * layerBytes));
    };
    EXPECT_EQ(indirectLayers(kept.data), indirectLayers(finalBake.data)) << "the final bake's indirect layers, byte for byte";
    ASSERT_EQ(kept.data.probes.size(), finalBake.data.probes.size());
    for (size_t p = 0; p < kept.data.probes.size(); p++){
        for (int c = 0; c < 3; c++) EXPECT_EQ(kept.data.probes[p].sh[c], finalBake.data.probes[p].sh[c]);
    }

    // a material changed since the final bake: the preview has neither
    input.keepIndirect = false;
    input.materialHashes.push_back({1, 22});
    const LightBakeResult dropped = bakeOk(input);
    EXPECT_FALSE(dropped.data.hasIndirect());
    EXPECT_TRUE(dropped.data.probes.empty());
}

// ---- light probes (AC8)

// a probe in the AC3 box sees the same radiance everywhere: its constant term is that radiance and
// its linear terms vanish
TEST(LightBakerProbesTest, ProbeInEmissiveBoxIsUniform){
    const float emission = 0.5f, rho = 0.6f;
    const LightBakeSubmesh wall = material(false, Vector3(rho, rho, rho), Vector3(emission, emission, emission));
    const LightBakeSubmesh faces[6] = {wall, wall, wall, wall, wall, wall};
    LightBakeInput input = indirectInput(4.0f, 256, 2);
    input.settings.indirect = false;
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    input.probeGroups.push_back({7, Vector3(-0.5f, 0.5f, -0.5f), Vector3(0.5f, 1.5f, 0.5f), 0.5f});
    input.contributors.push_back(box(1, Vector3(0, 1, 0), Vector3(1, 1, 1), faces, true));
    const LightBakeResult result = bakeOk(input);
    ASSERT_FALSE(result.data.probes.empty());
    const double expected = emission * (1.0 - std::pow(rho, 3)) / (1.0 - rho);
    for (const BakedLightProbe& probe : result.data.probes){
        for (int c = 0; c < 3; c++){
            EXPECT_NEAR(probe.sh[c].w, expected, expected * 0.015);
            const float linear = std::sqrt(probe.sh[c].x * probe.sh[c].x + probe.sh[c].y * probe.sh[c].y + probe.sh[c].z * probe.sh[c].z);
            EXPECT_LT(linear, expected * 0.01);
        }
        EXPECT_EQ(probe.skyVisibility, 0.0f);
        EXPECT_TRUE(probe.group);
    }
}

// a probe 0.5 m over a black 100 m floor under a uniform sky of 1: an up-facing surface takes 1, a
// down-facing one about 0
TEST(LightBakerProbesTest, ProbeUnderOpenSkyFacesUp){
    LightBakeInput input = indirectInput(2.0f, 512, 1);
    input.settings.indirect = false;
    input.sky.color = Vector3(1, 1, 1);
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    input.probeGroups.push_back({7, Vector3(-0.1f, 0.4f, -0.1f), Vector3(0.1f, 0.6f, 0.1f), 1.0f});
    input.contributors.push_back(floorAt(1, 0, 0, 0, 100, 100, material(false, Vector3(0, 0, 0))));
    const LightBakeResult result = bakeOk(input);
    ASSERT_EQ(result.data.probes.size(), 1u);
    const BakedLightProbe& probe = result.data.probes[0];
    const Vector3 up = bakedlighting::evaluateSh(probe.sh, Vector3(0, 1, 0));
    const Vector3 down = bakedlighting::evaluateSh(probe.sh, Vector3(0, -1, 0));
    EXPECT_NEAR(up.x, 1.0f, 0.05f);
    EXPECT_NEAR(down.x, 0.0f, 0.05f);
    EXPECT_NEAR(probe.skyVisibility, 0.5f, 0.05f);
}

// candidates inside a closed solid box (outward faces) are dropped
TEST(LightBakerProbesTest, ProbesInsideGeometryDropped){
    const LightBakeSubmesh grey = material(false, Vector3(0.5f, 0.5f, 0.5f));
    const LightBakeSubmesh faces[6] = {grey, grey, grey, grey, grey, grey};
    LightBakeInput input = indirectInput(2.0f, 16, 0);
    input.settings.indirect = false;
    input.sky.color = Vector3(1, 1, 1);
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    // a 4 m group across a 2 m solid box at its middle: 4 x 4 x 4 candidates 1 m apart, 8 inside it
    input.probeGroups.push_back({7, Vector3(-2, -2, -2), Vector3(2, 2, 2), 1.0f});
    input.contributors.push_back(box(1, Vector3(0, 0, 0), Vector3(1, 1, 1), faces, false));
    const LightBakeResult result = bakeOk(input);
    EXPECT_EQ(result.data.probesDropped, 8u);
    EXPECT_EQ(result.data.probes.size(), 56u);
    for (const BakedLightProbe& probe : result.data.probes){
        const bool inside = std::fabs(probe.position.x) < 1 && std::fabs(probe.position.y) < 1 && std::fabs(probe.position.z) < 1;
        EXPECT_FALSE(inside);
    }
}

// R15 on a field that varies: a black floor under a uniform sky of 1 with a 4 m tall, 16 m long black
// wall along its -x side, so the light falls off toward the wall and is nearly constant far from it.
// The same grid baked as a Light Probe Group (never pruned) is the reference: its probes are the
// automatic candidates with the same positions and seeds, so they carry the same SH, and any
// difference between the two blends comes from the pruning alone. Points between the probes, not
// the places R15 checks, must keep the reference's light.
TEST(LightBakerProbesTest, RedundantProbesPruned){
    // LightBakeProbes.cpp's PROBE_GRID_LIFT: the automatic grid reaches this far above the contributors
    constexpr float GRID_LIFT = 0.5f;
    const LightBakeSubmesh black = material(false, Vector3(0, 0, 0));
    const LightBakeSubmesh faces[6] = {black, black, black, black, black, black};
    LightBakeInput input = indirectInput(1.0f, 512, 0);
    input.settings.indirect = false;
    input.sky.color = Vector3(1, 1, 1);
    input.settings.lightProbes = LightProbeBakeMode::AUTO;
    input.settings.probeSpacing = 2.0f;
    // the wall a solid box from x = -1 to 1 (the candidates inside it are dropped in both bakes), the
    // floor from x = -1 to 23: a 24 x 4.5 x 16 m grid of 12 x 3 x 8 candidates
    input.contributors.push_back(box(1, Vector3(0, 2, 0), Vector3(1, 2, 8), faces, false));
    input.contributors.push_back(floorAt(2, 11, 0, 0, 24, 16, black));
    std::vector<BakedLightProbe> candidates;
    float spacing = 0.0f;
    std::vector<Entity> overMax;
    ASSERT_TRUE(lightbake::placeProbes(input, candidates, spacing, overMax));
    ASSERT_EQ(spacing, 2.0f);
    const LightBakeResult pruned = bakeOk(input);

    LightBakeInput groupInput = input;
    groupInput.settings.lightProbes = LightProbeBakeMode::GROUPS;
    Vector3 lo, hi;
    ASSERT_TRUE(lightbake::contributorBounds(input, lo, hi));
    groupInput.probeGroups.push_back({7, lo, Vector3(hi.x, hi.y + GRID_LIFT, hi.z), spacing});
    const LightBakeResult reference = bakeOk(groupInput);
    EXPECT_EQ(reference.data.probesPruned, 0u);
    ASSERT_EQ(reference.data.probes.size() + reference.data.probesDropped, candidates.size());
    ASSERT_EQ(pruned.data.probesDropped, reference.data.probesDropped);
    EXPECT_GT(pruned.data.probesDropped, 0u) << "the wall's column of candidates";

    // the pruned bake keeps a subset of the reference's probes, each unchanged
    std::vector<uint8_t> kept(reference.data.probes.size(), 0);
    size_t next = 0;
    for (const BakedLightProbe& probe : pruned.data.probes){
        while (next < reference.data.probes.size() && reference.data.probes[next].position != probe.position) next++;
        ASSERT_LT(next, reference.data.probes.size()) << "a pruned bake's probe is one of the reference's, in order";
        for (int c = 0; c < 3; c++) EXPECT_EQ(probe.sh[c], reference.data.probes[next].sh[c]);
        kept[next++] = 1;
    }
    EXPECT_GT(pruned.data.probesPruned, 0u);
    EXPECT_EQ(pruned.data.probes.size() + pruned.data.probesPruned, reference.data.probes.size());

    lightprobes::Index prunedIndex, referenceIndex;
    prunedIndex.build(pruned.data.probes, pruned.data.probeSpacing);
    referenceIndex.build(reference.data.probes, reference.data.probeSpacing);
    const float reach = referenceIndex.getReach();
    const Vector3 axes[6] = {Vector3(1, 0, 0), Vector3(-1, 0, 0), Vector3(0, 1, 0), Vector3(0, -1, 0), Vector3(0, 0, 1), Vector3(0, 0, -1)};
    // two lines across the grid from the wall's face to the far edge, between the probe layers
    // (y 0.75, 2.25, 3.75) and rows (z -7, -5, ..., 7), at quarter steps between the columns (x 2, 4, ...)
    struct Line { float y, z; };
    const Line lines[2] = {{1.5f, 0.0f}, {3.0f, 4.0f}};
    size_t prunedInReach = 0;
    std::vector<uint8_t> counted(reference.data.probes.size(), 0);
    float nearWallUp = 0.0f, farUp = 0.0f;
    for (const Line& line : lines){
        for (float x = 1.25f; x <= 22.5f; x += 0.25f){
            const Vector3 at(x, line.y, line.z);
            lightprobes::Blend expected, actual;
            ASSERT_TRUE(referenceIndex.blend(reference.data.probes, at, expected));
            ASSERT_TRUE(prunedIndex.blend(pruned.data.probes, at, actual)) << "x " << x << ": a probe stays in reach";
            // R15 holds a pruned place's light within 5 % (0.002 absolute) at the six axis normals;
            // it checks the places only, so between them allow twice that for the field's curvature,
            // and 0.01 absolute for the dark downward light. Sampling noise does not enter: both
            // blends read the same probes' SH
            for (const Vector3& n : axes){
                const Vector3 e = bakedlighting::evaluateSh(expected.sh, n);
                const Vector3 a = bakedlighting::evaluateSh(actual.sh, n);
                const float ev[3] = {e.x, e.y, e.z}, av[3] = {a.x, a.y, a.z};
                for (int c = 0; c < 3; c++){
                    const float tolerance = std::max(0.10f * std::max(std::fabs(ev[c]), std::fabs(av[c])), 0.01f);
                    EXPECT_NEAR(av[c], ev[c], tolerance) << "at (" << x << ", " << line.y << ", " << line.z << ") normal (" << n.x << ", " << n.y
                                                         << ", " << n.z << ")";
                }
            }
            if (line.z == 0.0f && x == 1.25f) nearWallUp = bakedlighting::evaluateSh(expected.sh, Vector3(0, 1, 0)).x;
            if (line.z == 0.0f && x == 22.5f) farUp = bakedlighting::evaluateSh(expected.sh, Vector3(0, 1, 0)).x;
            for (size_t p = 0; p < reference.data.probes.size(); p++){
                const Vector3 d = reference.data.probes[p].position - at;
                if (kept[p] || counted[p] || d.x * d.x + d.y * d.y + d.z * d.z >= reach * reach) continue;
                counted[p] = 1;
                prunedInReach++;
            }
        }
    }
    // the comparison means something only if the light varies and the lines pass pruned probes
    EXPECT_LT(nearWallUp, 0.85f * farUp) << "the wall darkens the floor beside it";
    EXPECT_GT(prunedInReach, 0u) << "some pruned probes lie within reach of the lines";
}

TEST(LightBakerProbesTest, GroupsAreNeverPruned){
    LightBakeInput input = indirectInput(1.0f, 64, 0);
    input.settings.indirect = false;
    input.sky.color = Vector3(1, 1, 1);
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    input.probeGroups.push_back({7, Vector3(-3, 0.5f, -3), Vector3(3, 1.5f, 3), 1.0f});
    input.contributors.push_back(floorAt(1, 0, 0, 0, 20, 20, material(false, Vector3(0, 0, 0))));
    const LightBakeResult result = bakeOk(input);
    EXPECT_EQ(result.data.probesPruned, 0u);
    EXPECT_EQ(result.data.probes.size(), 36u);
}

TEST(LightBakerProbesTest, OverMaxDoublesSpacing){
    LightBakeInput input = indirectInput(1.0f, 16, 0);
    input.settings.indirect = false;
    input.settings.lightProbes = LightProbeBakeMode::AUTO;
    input.settings.probeSpacing = 0.5f;
    input.settings.maxProbes = 64;
    input.contributors.push_back(floorAt(1, 0, 0, 0, 20, 20, material(false, Vector3(0, 0, 0))));
    std::vector<BakedLightProbe> candidates;
    float spacing = 0.0f;
    std::vector<Entity> overMax;
    ASSERT_TRUE(lightbake::placeProbes(input, candidates, spacing, overMax));
    EXPECT_LE(candidates.size(), 64u);
    EXPECT_EQ(spacing, 4.0f) << "0.5 doubled until 20 m by 20 m fit in 64";
}

TEST(LightBakerProbesTest, GroupsOverMaxFail){
    LightBakeInput input = indirectInput(1.0f, 16, 0);
    input.settings.indirect = false;
    input.settings.lightProbes = LightProbeBakeMode::GROUPS;
    input.settings.maxProbes = 64;
    input.probeGroups.push_back({9, Vector3(0, 0, 0), Vector3(10, 1, 10), 1.0f});
    input.contributors.push_back(floorAt(1, 0, 0, 0, 2, 2, material(false, Vector3(0, 0, 0))));
    const LightBakeResult result = LightBaker::bake(input);
    EXPECT_EQ(result.error, LightBakeError::PROBES_OVER_MAX);
    ASSERT_EQ(result.findings.probeGroupsOverMax.size(), 1u);
    EXPECT_EQ(result.findings.probeGroupsOverMax[0], 9u);
}

// ---- reflection captures (AC11)

namespace {

    LightBakeReflectionProbe captureAt(Entity entity, const Vector3& position, int resolution, const Vector3& boxMin, const Vector3& boxMax){
        LightBakeReflectionProbe probe;
        probe.entity = entity;
        probe.position = position;
        probe.resolution = resolution;
        probe.nearClip = 0.01f;
        probe.farClip = 1000.0f;
        probe.boxMin = boxMin;
        probe.boxMax = boxMax;
        return probe;
    }

    // a face's texel in linear (the capture's 2.2 curve undone)
    float captureTexel(const LightBakeReflectionCapture& capture, int face, int x, int y, int channel){
        const uint8_t stored = capture.faces[face][((size_t)y * (size_t)capture.resolution + (size_t)x) * 4 + (size_t)channel];
        return std::pow((float)stored / 255.0f, 2.2f);
    }

    const LightBakeReflectionCapture* captureOf(const LightBakeResult& result, Entity entity){
        for (const LightBakeReflectionCapture& capture : result.reflectionCaptures){
            if (capture.entity == entity) return &capture;
        }
        return nullptr;
    }

}

// inside a box whose walls emit 0.5 and reflect nothing, every texel of a probe shows 0.5
TEST(LightBakerReflectionTest, CaptureInEmissiveBoxIsUniform){
    const LightBakeSubmesh wall = material(false, Vector3(0, 0, 0), Vector3(0.5f, 0.5f, 0.5f));
    const LightBakeSubmesh faces[6] = {wall, wall, wall, wall, wall, wall};
    LightBakeInput input = indirectInput(2.0f, 16, 0);
    input.settings.indirect = false;
    input.contributors.push_back(box(1, Vector3(0, 1, 0), Vector3(1, 1, 1), faces, true));
    // (off the centre: a texel's ray through the centre runs exactly along a wall triangle's diagonal)
    input.reflectionProbes.push_back(captureAt(5, Vector3(0.013f, 1.007f, -0.011f), 16, Vector3(-1, 0, -1), Vector3(1, 2, 1)));
    const LightBakeResult result = bakeOk(input);
    const LightBakeReflectionCapture* capture = captureOf(result, 5);
    ASSERT_NE(capture, nullptr);
    for (int f = 0; f < 6; f++){
        for (int y = 0; y < 16; y++){
            for (int x = 0; x < 16; x++) EXPECT_NEAR(captureTexel(*capture, f, x, y, 0), 0.5f, 0.01f);
        }
    }
    ASSERT_EQ(result.data.reflectionProbes.size(), 1u);
    EXPECT_EQ(result.data.reflectionProbes[0].entity, 5u);
}

// in the open box under a sky of 0.8, the up face's centre shows the sky and a side face's lower
// texels the black wall
TEST(LightBakerReflectionTest, SkyThroughOpening){
    const LightBakeSubmesh black = material(false, Vector3(0, 0, 0));
    const LightBakeSubmesh faces[6] = {black, black, black, black, black, black};
    bool open[6] = {false, false, true, false, false, false};
    LightBakeInput input = indirectInput(2.0f, 16, 0);
    input.settings.indirect = false;
    input.sky.color = Vector3(0.8f, 0.8f, 0.8f);
    input.contributors.push_back(box(1, Vector3(0, 1, 0), Vector3(1, 1, 1), faces, true, 4, open));
    input.reflectionProbes.push_back(captureAt(5, Vector3(0, 0.5f, 0), 16, Vector3(-1, 0, -1), Vector3(1, 2, 1)));
    const LightBakeResult result = bakeOk(input);
    const LightBakeReflectionCapture* capture = captureOf(result, 5);
    ASSERT_NE(capture, nullptr);
    EXPECT_NEAR(captureTexel(*capture, 2, 8, 8, 0), 0.8f, 0.02f) << "+Y sees the sky";
    EXPECT_NEAR(captureTexel(*capture, 0, 8, 15, 0), 0.0f, 0.01f) << "+X low sees the wall";
    // include sky off: black
    input.reflectionProbes[0].includeSky = false;
    const LightBakeResult dark = bakeOk(input);
    EXPECT_NEAR(captureTexel(*captureOf(dark, 5), 2, 8, 8, 0), 0.0f, 0.01f);
}

// a contributor without Render In Probes, or out of the culling mask, is not in the capture
TEST(LightBakerReflectionTest, OnlyRenderInProbesContributors){
    LightBakeInput input = indirectInput(2.0f, 16, 0);
    input.settings.indirect = false;
    input.sky.color = Vector3(1, 1, 1);
    LightBakeContributor roof = floorAt(1, 0, 3, 0, 4, 4, material(false, Vector3(0, 0, 0)));
    input.contributors.push_back(roof);
    input.reflectionProbes.push_back(captureAt(5, Vector3(0, 1, 0), 16, Vector3(-5, -5, -5), Vector3(5, 5, 5)));
    EXPECT_NEAR(captureTexel(*captureOf(bakeOk(input), 5), 2, 8, 8, 0), 0.0f, 0.01f) << "the roof hides the sky";
    input.contributors[0].renderInProbes = false;
    EXPECT_NEAR(captureTexel(*captureOf(bakeOk(input), 5), 2, 8, 8, 0), 1.0f, 0.02f) << "a roof not rendered in probes does not";
    input.contributors[0].renderInProbes = true;
    input.contributors[0].layerBit = 1u << 4;
    input.reflectionProbes[0].cullingMask = ~(1u << 4);
    EXPECT_NEAR(captureTexel(*captureOf(bakeOk(input), 5), 2, 8, 8, 0), 1.0f, 0.02f) << "nor one out of the culling mask";
}

// a mirror floor is black in the first pass (no probe to reflect) and shows the probe's own sky in
// the second: reflective surfaces see the previous pass's probe
TEST(LightBakerReflectionTest, SecondPassShowsPreviousProbeInMirror){
    LightBakeInput input = indirectInput(2.0f, 16, 0);
    input.settings.indirect = false;
    input.sky.color = Vector3(0.6f, 0.6f, 0.6f);
    LightBakeSubmesh mirror = material(false, Vector3(1, 1, 1));
    mirror.metallic = 1.0f;
    mirror.roughness = 0.0f;
    input.contributors.push_back(floorAt(1, 0, 0, 0, 40, 40, mirror));
    input.reflectionProbes.push_back(captureAt(5, Vector3(0, 1, 0), 16, Vector3(-20, -1, -20), Vector3(20, 20, 20)));
    input.settings.reflectionBounces = 1;
    const float first = captureTexel(*captureOf(bakeOk(input), 5), 3, 8, 8, 0);
    EXPECT_NEAR(first, 0.0f, 0.01f) << "a metal mirror lit by nothing";
    input.settings.reflectionBounces = 2;
    const float second = captureTexel(*captureOf(bakeOk(input), 5), 3, 8, 8, 0);
    EXPECT_GT(second, 0.4f) << "the mirror shows the sky the first pass captured";
}

// a light's direct light lights what it sees and not what a wall hides from it
TEST(LightBakerReflectionTest, DirectLightShadowed){
    LightBakeInput input = indirectInput(2.0f, 16, 0);
    input.settings.indirect = false;
    input.contributors.push_back(floorAt(1, 0, 0, 0, 20, 20, material(false, Vector3(1, 1, 1))));
    LightBakeCaptureLight sun;
    sun.type = LightBakeCaptureLight::Type::DIRECTIONAL;
    sun.direction = Vector3(0, -1, 0);
    sun.color = Vector3(3.14159265f, 3.14159265f, 3.14159265f);
    input.captureLights.push_back(sun);
    input.reflectionProbes.push_back(captureAt(5, Vector3(0, 1, 0), 16, Vector3(-10, -1, -10), Vector3(10, 10, 10)));
    EXPECT_NEAR(captureTexel(*captureOf(bakeOk(input), 5), 3, 8, 8, 0), 1.0f, 0.02f) << "pi over pi: a white floor under the sun";
    // a roof between the sun and the floor
    input.contributors.push_back(floorAt(2, 0, 5, 0, 30, 30, material(false, Vector3(0, 0, 0))));
    input.contributors[1].renderInProbes = false;
    EXPECT_NEAR(captureTexel(*captureOf(bakeOk(input), 5), 3, 8, 8, 0), 0.0f, 0.01f) << "shadowed by the roof";
}

}  // namespace LightBakerIndirectTest_cpp
