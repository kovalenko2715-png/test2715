// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The generated tilemap colliders in real Box2D (docs/specs/S50-grid-tilemap.md AC7): a box slides
// over a floor of 64 chunks without catching at their borders, one-way platforms and sensors
// behave. Only the builder and Box2D: TilemapColliderSceneTest.cpp covers the PhysicsSystem side.
// S106 AC7 (R6): source Values builds the same from a Values layer's cells by their value's
// collision: the union of the solid cells, one-way cells passing from below and blocking from
// above, sensor cells raising events.

#include <gtest/gtest.h>

#include "box2d/box2d.h"
#include "tilemap/TileColliderBuilder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace TilemapColliderTest_cpp {

using namespace jasperengine;

namespace {

    constexpr float TilemapColliderM = 64.0f;       // pixels per metre, the engine's default
    constexpr float TILEMAP_COLLIDER_DT = 1.0f / 60.0f;
    constexpr int CHUNK_CELLS = 8;
    constexpr int CHUNKS = 64;
    constexpr int TILEMAP_COLLIDER_CELL = 16;

    enum TilemapColliderTestTile : int32_t { COLLIDER_TILE_FULL = 0, COLLIDER_TILE_ONE_WAY = 1, COLLIDER_TILE_SENSOR = 2 };

    TilesetData tilemapColliderMakeTileset() {
        TilesetData data;
        data.tileWidth = TILEMAP_COLLIDER_CELL;
        data.tileHeight = TILEMAP_COLLIDER_CELL;
        TilesetSource source;
        source.id = 0;
        data.sources.push_back(source);
        auto add = [&](TileCollisionKind kind) {
            TileDef& tile = data.addTile(0, (int)data.tiles.size(), 0);
            tile.collision.mode = TileCollisionMode::Full;
            tile.collision.kind = kind;
        };
        add(TileCollisionKind::Solid);
        add(TileCollisionKind::OneWay);
        add(TileCollisionKind::Sensor);
        return data;
    }

    struct TilemapColliderWorld {
        b2WorldId id;
        b2BodyId ground;

        TilemapColliderWorld() {
            b2WorldDef def = b2DefaultWorldDef();
            def.gravity = {0.0f, -10.0f};
            id = b2CreateWorld(&def);
            b2BodyDef body = b2DefaultBodyDef();
            ground = b2CreateBody(id, &body);
        }

        ~TilemapColliderWorld() {
            b2DestroyWorld(id);
        }

        void addChain(const std::vector<TilePoint>& points, bool loop) {
            std::vector<b2Vec2> vertices(points.size());
            for (size_t i = 0; i < points.size(); i++) {
                vertices[i] = {(float)points[i].x / TilemapColliderM, (float)points[i].y / TilemapColliderM};
            }
            b2ChainDef def = b2DefaultChainDef();
            def.points = vertices.data();
            def.count = (int)vertices.size();
            def.isLoop = loop;
            def.friction = 0.0f;
            b2CreateChain(ground, &def);
        }

        void addPolygon(const std::vector<TilePoint>& points, bool sensor) {
            std::vector<b2Vec2> vertices(points.size());
            for (size_t i = 0; i < points.size(); i++) {
                vertices[i] = {(float)points[i].x / TilemapColliderM, (float)points[i].y / TilemapColliderM};
            }
            b2Hull hull = b2ComputeHull(vertices.data(), (int)vertices.size());
            ASSERT_TRUE(b2ValidateHull(&hull));
            b2ShapeDef def = b2DefaultShapeDef();
            def.friction = 0.0f;
            def.isSensor = sensor;
            def.enableSensorEvents = sensor;
            const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
            b2CreatePolygonShape(ground, &def, &polygon);
        }

        void addChunk(const TileColliderChunk& chunk) {
            for (const TileColliderChain& chain : chunk.loops) addChain(chain.points, true);
            for (const TileColliderChain& chain : chunk.chains) addChain(chain.points, false);
            for (const TileColliderChain& chain : chunk.oneWay) addChain(chain.points, false);
            for (const TileColliderPolygon& polygon : chunk.polygons) addPolygon(polygon.points, false);
            for (const TileColliderPolygon& polygon : chunk.sensors) addPolygon(polygon.points, true);
        }

        b2BodyId addBox(float xPx, float yPx, float sizePx) {
            b2BodyDef def = b2DefaultBodyDef();
            def.type = b2_dynamicBody;
            def.position = {xPx / TilemapColliderM, yPx / TilemapColliderM};
            def.enableSleep = false;
            const b2BodyId body = b2CreateBody(id, &def);
            b2ShapeDef shape = b2DefaultShapeDef();
            shape.friction = 0.0f;
            shape.enableSensorEvents = true;
            const float half = sizePx * 0.5f / TilemapColliderM;
            const b2Polygon polygon = b2MakeBox(half, half);
            b2CreatePolygonShape(body, &shape, &polygon);
            return body;
        }

        void step() {
            b2World_Step(id, TILEMAP_COLLIDER_DT, 4);
        }
    };

    // a floor two cells high across CHUNKS chunks, its top at y = 32 px
    TileCells makeFloor() {
        TileCells cells(CHUNK_CELLS);
        for (int x = 0; x < CHUNK_CELLS * CHUNKS; x++) {
            cells.setTile(CellCoord{x, 0}, COLLIDER_TILE_FULL);
            cells.setTile(CellCoord{x, 1}, COLLIDER_TILE_FULL);
        }
        return cells;
    }

    // the box slides across the floor at a speed; returns the worst speed loss, as a fraction
    double worstSpeedLoss(TilemapColliderWorld& world, double speedPxPerSecond, double* fell = nullptr) {
        const float floorEndPx = (float)(CHUNK_CELLS * CHUNKS * TILEMAP_COLLIDER_CELL);
        const float sizePx = 20.0f;
        const b2BodyId box = world.addBox(20.0f, 32.0f + sizePx * 0.5f, sizePx);
        // settle on the floor before the push
        for (int i = 0; i < 30; i++) {
            world.step();
        }
        const float speed = (float)speedPxPerSecond / TilemapColliderM;
        b2Body_SetLinearVelocity(box, {speed, 0.0f});
        double worst = 0.0;
        const int maxSteps = (int)(floorEndPx / TilemapColliderM / speed / TILEMAP_COLLIDER_DT) + 120;
        for (int i = 0; i < maxSteps; i++) {
            world.step();
            const b2Vec2 velocity = b2Body_GetLinearVelocity(box);
            worst = std::max(worst, std::fabs((double)velocity.x - speed) / speed);
            const b2Vec2 position = b2Body_GetPosition(box);
            if (fell) {
                *fell = std::min(*fell, (double)position.y * TilemapColliderM);
            }
            if (position.x * TilemapColliderM > floorEndPx - 3.0f * sizePx) {
                break;
            }
        }
        return worst;
    }

}

TEST(TilemapColliderSlide, BoxKeepsItsSpeedAcrossSixtyFourChunks) {
    const TilesetData tileset = tilemapColliderMakeTileset();
    const TileCells cells = makeFloor();
    TileColliderSettings settings;
    settings.cells = &cells;
    settings.tileset = &tileset;
    const TileColliderBuilder builder(settings);
    std::vector<TileColliderChunk> chunks;
    for (int x = -1; x <= CHUNKS; x++) {
        chunks.push_back(builder.build(ChunkCoord{x, 0}));
    }

    for (double pxPerSecond : {128.0, 640.0, 2560.0}) {
        TilemapColliderWorld world;
        for (const TileColliderChunk& chunk : chunks) {
            world.addChunk(chunk);
        }
        double lowest = 1e9;
        const double loss = worstSpeedLoss(world, pxPerSecond, &lowest);
        EXPECT_LT(loss, 0.01) << "speed " << pxPerSecond;
        EXPECT_GT(lowest, 32.0) << "speed " << pxPerSecond;
        std::printf("[slide] %.0f px/s: speed loss %.5f, lowest %.3f px\n", pxPerSecond, loss, lowest);
    }
}

// The control for the test above (AC7's red control): each chunk closes its own outline at its
// border instead of sharing three points with its neighbour, so the walls of the neighbouring
// loops meet under the surface and a slow box catches on their corners. Keeps the harness honest:
// the same measure has to see that catch.
TEST(TilemapColliderSlide, ChunksClosingTheirOwnOutlineCatchTheBox) {
    double worst = 0.0;
    for (double pxPerSecond : {128.0, 640.0, 2560.0}) {
        TilemapColliderWorld world;
        const double topPx = 32.0;
        for (int chunk = 0; chunk < CHUNKS; chunk++) {
            const double right = (double)((chunk + 1) * CHUNK_CELLS * TILEMAP_COLLIDER_CELL);
            const double left = (double)(chunk * CHUNK_CELLS * TILEMAP_COLLIDER_CELL);
            world.addChain({{right, 0.0}, {right, topPx}, {left, topPx}, {left, 0.0}}, true);
        }
        const double loss = worstSpeedLoss(world, pxPerSecond);
        std::printf("[slide-red] %.0f px/s, chunks closed at their borders: speed loss %.5f\n", pxPerSecond, loss);
        worst = std::max(worst, loss);
    }
    EXPECT_GT(worst, 0.5);
}

// #445: a capsule landing fast on an outline stops at its surface when the world sweeps chain landings
// (Box2D's chain test skipped the time of impact whenever the capsule's centre ended above the floor's
// line, so its bottom sank up to half its height in for a step: the "chain continuous" patch,
// README.jasper.md), with and without being a bullet, and on a floor of polygons either way. Without
// the sweep (Box2D's default and the scene setting's, as scenes stepped before it) it still sinks into
// the outline for a step.
TEST(TilemapColliderLanding, FastCapsuleStopsAtTheSurface) {
    const TilesetData tileset = tilemapColliderMakeTileset();
    const TileCells cells = makeFloor();
    for (TileColliderGeometry geometry : {TileColliderGeometry::Outlines, TileColliderGeometry::Polygons}) {
        TileColliderSettings settings;
        settings.cells = &cells;
        settings.tileset = &tileset;
        settings.geometry = geometry;
        const TileColliderBuilder builder(settings);
        for (bool sweep : {true, false}) {
            for (bool bullet : {false, true}) {
                TilemapColliderWorld world;
                b2World_EnableChainSweep(world.id, sweep);
                for (int x = 0; x < 3; x++) {
                    world.addChunk(builder.build(ChunkCoord{x, 0}));
                }
                // 0.3 m radius, 1.1 m tall, its bottom 1.05 m over the floor (y = 0.5 m) at 10 m/s: the
                // step before it lands leaves 0.05 m, past the speculative reach
                b2BodyDef def = b2DefaultBodyDef();
                def.type = b2_dynamicBody;
                def.gravityScale = 0.0f;
                def.isBullet = bullet;
                def.fixedRotation = true;
                def.position = {3.0f, 0.5f + 1.05f + 0.55f};
                const b2BodyId body = b2CreateBody(world.id, &def);
                b2ShapeDef shape = b2DefaultShapeDef();
                shape.friction = 0.0f;
                const b2Capsule capsule = {{0.0f, -0.25f}, {0.0f, 0.25f}, 0.3f};
                b2CreateCapsuleShape(body, &shape, &capsule);
                b2Body_SetLinearVelocity(body, {0.0f, -10.0f});
                float lowest = 1e9f;
                for (int i = 0; i < 30; i++) {
                    world.step();
                    lowest = std::min(lowest, b2Body_GetPosition(body).y - 0.55f - 0.5f);
                }
                const bool outlines = geometry == TileColliderGeometry::Outlines;
                if (sweep || !outlines) {
                    EXPECT_GT(lowest, -0.02f) << (outlines ? "outlines" : "polygons") << (bullet ? ", bullet" : "") << (sweep ? ", swept" : "")
                                              << ": the capsule's bottom went this far (m) into the floor";
                } else {
                    EXPECT_LT(lowest, -0.02f) << "outlines" << (bullet ? ", bullet" : "")
                                              << ", not swept: Box2D 3.1's step, as scenes stepped before the setting";
                }
            }
        }
    }
}

namespace {

    constexpr int PINNED_LEVEL_STEPS = 60;
    // Measured (3 December 2026) over these 60 steps: Linux GCC and macOS arm64 Apple Clang both 0 m
    // from the reference; their whole 240-step runs differ in the last bits (the old hash of every
    // position and velocity: 29febd90a128b35f on Linux and Windows MSVC, 5be2e075ac4f35c5 on macOS). The
    // sweeps move the level 0.10 m (bullets) and 0.16 m (chains): 1e-4 m sits three orders below that.
    constexpr float PINNED_LEVEL_TOLERANCE = 1e-4f;

    // The pinned level's positions after every second step (steps 2, 4, ... 60; runner, follower,
    // slammer, resting, ball, x then y) as Box2D 3.1 steps them, without the sweeps: 3f86234104's
    // Box2D and this one with both sweeps off give these, built for Linux (GCC), Windows (MSVC) and
    // macOS arm64 (Apple Clang, the bodies alone).
    const float PINNED_LEVEL_REFERENCE[PINNED_LEVEL_STEPS / 2][10] = {
        {1.0999999f, 1.99374998f, 2.5666666f, 1.19375002f, 7.0f, 3.99374986f, 13.0f, 2.0537498f, 13.0f, 3.94999981f},
        {1.19999981f, 1.97638881f, 2.63333321f, 1.17638886f, 7.0f, 3.97638893f, 13.0f, 2.04997468f, 13.0f, 3.94999981f},
        {1.29999971f, 1.94791663f, 2.69999981f, 1.14791667f, 7.0f, 3.94791675f, 13.0f, 2.04995465f, 13.0f, 3.94999981f},
        {1.39999962f, 1.9083333f, 2.76666641f, 1.10833335f, 7.0f, 3.9083333f, 13.0f, 2.04994345f, 13.0f, 3.94999981f},
        {1.49999952f, 1.85763884f, 2.83333302f, 1.05763888f, 7.0f, 3.85763884f, 13.0f, 2.04993725f, 13.0f, 3.94999981f},
        {1.59999943f, 1.79583335f, 2.89999962f, 1.0499717f, 7.03333378f, 3.38472199f, 13.0f, 2.04993391f, 13.0f, 3.94999981f},
        {1.69999933f, 1.72291672f, 2.96666622f, 1.04995298f, 7.06666756f, 2.90069389f, 13.0f, 2.049932f, 13.0f, 3.94999981f},
        {1.79999924f, 1.63888896f, 3.03333282f, 1.04994261f, 7.10000134f, 2.40555477f, 13.0f, 2.04993081f, 13.0f, 3.94999981f},
        {1.89999914f, 1.54375005f, 3.09999943f, 1.04993677f, 7.13333511f, 1.89930451f, 13.0f, 2.04993033f, 13.0f, 3.94999981f},
        {1.99999905f, 1.4375f, 3.16666603f, 1.04993355f, 7.16666889f, 1.38194299f, 13.0f, 2.04992986f, 13.0f, 3.94999981f},
        {2.09999895f, 1.66458344f, 3.23333263f, 1.04993188f, 7.20000267f, 1.45539868f, 13.0f, 2.04992986f, 13.0f, 3.94999981f},
        {2.19999886f, 1.88055575f, 3.29999924f, 1.04993081f, 7.23333645f, 1.4973644f, 13.0f, 2.04992986f, 13.0f, 3.94999981f},
        {2.29999876f, 2.08541703f, 3.36666584f, 1.04993021f, 7.26667023f, 1.52069998f, 13.0f, 2.04992986f, 13.0f, 3.94999981f},
        {2.39999866f, 2.27916718f, 3.43333244f, 1.04992998f, 7.30000401f, 1.53367603f, 13.0f, 2.04992986f, 13.0f, 3.94999981f},
        {2.49999857f, 2.4618063f, 3.49999905f, 1.04992974f, 7.33333778f, 1.54089153f, 13.0f, 2.04992986f, 13.0f, 3.94999981f},
        {2.59999847f, 2.6333344f, 3.56666565f, 1.04992974f, 7.36667156f, 1.54490387f, 13.0f, 2.04992986f, 13.0f, 3.61666632f},
        {2.69999838f, 2.79375124f, 3.63333225f, 1.04992974f, 7.40000534f, 1.547135f, 13.0f, 2.04992986f, 13.0f, 3.28333282f},
        {2.79999828f, 2.9430573f, 3.69999886f, 1.04992974f, 7.43333912f, 1.54837561f, 13.0f, 2.04992986f, 13.0f, 2.94999933f},
        {2.89999819f, 3.0812521f, 3.76666546f, 1.04992974f, 7.4666729f, 1.54906547f, 13.0f, 2.0493598f, 13.0f, 2.7948513f},
        {2.99999809f, 3.20833564f, 3.83333206f, 1.04992974f, 7.50000668f, 1.54944909f, 13.0f, 2.04961276f, 13.0f, 2.82765675f},
        {3.099998f, 3.3243084f, 3.89999866f, 1.04992974f, 7.53334045f, 1.54966235f, 13.0f, 2.04975343f, 13.0f, 2.86046219f},
        {3.1999979f, 3.42916989f, 3.96666527f, 1.04992974f, 7.56667423f, 1.54978096f, 13.0f, 2.04983163f, 13.0f, 2.89326763f},
        {3.29999781f, 3.52292013f, 4.03333187f, 1.04992974f, 7.60000801f, 1.54984689f, 13.0f, 2.04987526f, 13.0f, 2.92607307f},
        {3.39999771f, 3.60555911f, 4.09999847f, 1.04992974f, 7.63334179f, 1.5498836f, 13.0f, 2.04989934f, 13.0f, 2.95887852f},
        {3.49999762f, 3.67708731f, 4.16666508f, 1.04992974f, 7.66667557f, 1.54990399f, 13.0f, 2.04991269f, 13.0f, 2.99168396f},
        {3.59999752f, 3.73750424f, 4.23333168f, 1.27701306f, 7.70000935f, 1.54991543f, 13.0f, 2.04992008f, 13.0f, 3.0244894f},
        {3.69999743f, 3.78680992f, 4.29999828f, 1.49298537f, 7.73334312f, 1.54992175f, 13.0f, 2.04992437f, 13.0f, 3.05729485f},
        {3.79999733f, 3.82500482f, 4.36666489f, 1.69784665f, 7.7666769f, 1.54992521f, 13.0f, 2.04992676f, 13.0f, 3.09010029f},
        {3.89999723f, 3.85208845f, 4.43333149f, 1.89159679f, 7.80001068f, 1.54992712f, 13.0f, 2.04992795f, 13.0f, 3.12290573f},
        {3.99999714f, 3.86806083f, 4.49999809f, 2.07423592f, 7.83334446f, 1.54992819f, 13.0f, 2.04992867f, 13.0f, 3.15571117f},
    };

    // largest distance (m) of a trace from the reference, over every position
    float pinnedLevelDeviation(const std::vector<float>& trace) {
        float worst = 0.0f;
        for (int row = 0; row < PINNED_LEVEL_STEPS / 2; row++) {
            for (int i = 0; i < 10; i++) {
                worst = std::max(worst, std::fabs(trace[(size_t)(row * 2 + 1) * 10 + i] - PINNED_LEVEL_REFERENCE[row][i]));
            }
        }
        return worst;
    }

    // The pinned level: tile-outline chains (a floor with two stairs, as a Tilemap Collider 2D's Outlines
    // make them), two Continuous capsules running and jumping on them, a third Discrete one slammed onto
    // them, and a Continuous ball dropped fast onto a Continuous capsule. Returns the five bodies'
    // positions (metres, x and y) after each of 60 steps at 1/60 s, 4 sub-steps: the landings the
    // sweeps change happen in them (the chain sweep's from step 19, the bullet sweep's from step 36).
    std::vector<float> pinnedLevelTrace(void (*configure)(b2WorldId)) {
        b2WorldDef worldDef = b2DefaultWorldDef();
        worldDef.gravity = {0.0f, -10.0f};
        const b2WorldId world = b2CreateWorld(&worldDef);
        if (configure) configure(world);
        b2BodyDef groundDef = b2DefaultBodyDef();
        const b2BodyId ground = b2CreateBody(world, &groundDef);
        // counter-clockwise outline (px, 64 a metre): solid below y = 32, 64 and 96 px
        const float outline[][2] = {{0, 0}, {960, 0}, {960, 96}, {640, 96}, {640, 64}, {320, 64}, {320, 32}, {0, 32}};
        b2Vec2 points[8];
        for (int i = 0; i < 8; i++) points[i] = {outline[i][0] / 64.0f, outline[i][1] / 64.0f};
        b2ChainDef chain = b2DefaultChainDef();
        chain.points = points;
        chain.count = 8;
        chain.isLoop = true;
        chain.friction = 0.4f;
        b2CreateChain(ground, &chain);

        const b2Capsule capsule = {{0.0f, -0.25f}, {0.0f, 0.25f}, 0.3f};
        auto addCapsule = [&](float x, float y, bool bullet) {
            b2BodyDef def = b2DefaultBodyDef();
            def.type = b2_dynamicBody;
            def.isBullet = bullet;
            def.fixedRotation = true;
            def.enableSleep = false;
            def.position = {x, y};
            const b2BodyId body = b2CreateBody(world, &def);
            b2ShapeDef shape = b2DefaultShapeDef();
            shape.friction = 0.0f;
            b2CreateCapsuleShape(body, &shape, &capsule);
            return body;
        };
        const b2BodyId runner = addCapsule(1.0f, 2.0f, true);
        const b2BodyId follower = addCapsule(2.5f, 1.2f, true);
        const b2BodyId slammer = addCapsule(7.0f, 4.0f, false);
        const b2BodyId resting = addCapsule(13.0f, 2.06f, true);
        b2BodyDef ballDef = b2DefaultBodyDef();
        ballDef.type = b2_dynamicBody;
        ballDef.isBullet = true;
        ballDef.gravityScale = 0.0f;
        ballDef.position = {13.0f, 1.5f + 0.55f + 0.55f + 1.05f + 0.3f};
        const b2BodyId ball = b2CreateBody(world, &ballDef);
        b2ShapeDef ballShape = b2DefaultShapeDef();
        const b2Circle circle = {{0.0f, 0.0f}, 0.3f};
        b2CreateCircleShape(ball, &ballShape, &circle);

        const b2BodyId bodies[] = {runner, follower, slammer, resting, ball};
        std::vector<float> trace;
        for (int step = 0; step < PINNED_LEVEL_STEPS; step++) {
            auto run = [&](b2BodyId body, float speed, bool jump) {
                b2Vec2 velocity = b2Body_GetLinearVelocity(body);
                velocity.x = speed;
                if (jump) velocity.y = 7.0f;
                b2Body_SetLinearVelocity(body, velocity);
            };
            run(runner, 3.0f, step % 45 == 20);
            run(follower, 2.0f, step % 60 == 50);
            if (step == 10 || step == 120) {
                b2Body_SetLinearVelocity(slammer, {1.0f, -14.0f});
            }
            if (step == 30) {
                b2Body_SetLinearVelocity(ball, {0.0f, -10.0f});
            }
            b2World_Step(world, 1.0f / 60.0f, 4);
            for (b2BodyId body : bodies) {
                const b2Vec2 position = b2Body_GetPosition(body);
                trace.push_back(position.x);
                trace.push_back(position.y);
            }
        }
        b2DestroyWorld(world);
        return trace;
    }

    void enableChainSweep(b2WorldId world) { b2World_EnableChainSweep(world, true); }
    void enableBulletSweep(b2WorldId world) { b2World_EnableBulletSweep(world, true); }
    // what every world did before the settings (main before #744): the red run, in process
    void enableBothSweeps(b2WorldId world) { enableChainSweep(world); enableBulletSweep(world); }

}

// A level made before the chain and bullet sweeps steps as it did: with both off (Box2D's defaults and
// the scene settings') its positions are the ones 3f86234104's Box2D gives, and each sweep alone moves
// them by a tenth of a metre or more (the chain sweep stops a landing on the outline, the bullet sweep a
// ball on a capsule). The engine promises the same result from the same binary, not the same bits on
// every compiler and CPU, so the reference allows PINNED_LEVEL_TOLERANCE: far above the drift measured
// between platforms, far below the sweeps' effect. Red: the sweeps always on (main before the settings): `both` below,
// and main's Box2D from before #744, built alone with this level, deviates 0.163 m.
TEST(TilemapColliderLanding, ALevelStepsAsBeforeTheSweeps) {
    const std::vector<float> before = pinnedLevelTrace(nullptr);
    ASSERT_EQ(before.size(), (size_t)PINNED_LEVEL_STEPS * 10);
    const float off = pinnedLevelDeviation(before);
    const float chain = pinnedLevelDeviation(pinnedLevelTrace(enableChainSweep));
    const float bullets = pinnedLevelDeviation(pinnedLevelTrace(enableBulletSweep));
    const float both = pinnedLevelDeviation(pinnedLevelTrace(enableBothSweeps));
    std::printf("[pinned level] from the reference: off %.3g m, chain sweep %.3g m, bullet sweep %.3g m, both %.3g m\n",
                off, chain, bullets, both);
    EXPECT_LE(off, PINNED_LEVEL_TOLERANCE) << "an old level's 2D physics moved this far (m) from how it stepped";
    EXPECT_EQ(pinnedLevelTrace(nullptr), before) << "the same level twice in one process: the same bits";
    EXPECT_GE(chain, 0.05f) << "the level lands on its outline fast enough for the chain sweep";
    EXPECT_GE(bullets, 0.05f) << "the level drops a Continuous body on another fast enough for the bullet sweep";
    EXPECT_GE(both, 0.05f) << "both sweeps, as every world stepped before the settings, fail the comparison";
}

TEST(TilemapColliderOneWay, PassesFromBelowAndBlocksFromAbove) {
    const TilesetData tileset = tilemapColliderMakeTileset();
    TileCells cells(CHUNK_CELLS);
    for (int x = 0; x < 32; x++) {
        cells.setTile(CellCoord{x, 8}, COLLIDER_TILE_ONE_WAY);   // a platform at y = 144 px across the chunk border
    }
    TileColliderSettings settings;
    settings.cells = &cells;
    settings.tileset = &tileset;
    const TileColliderBuilder builder(settings);

    // from below: thrown up through the platform
    {
        TilemapColliderWorld world;
        for (int c = 0; c < 4; c++) {
            world.addChunk(builder.build(ChunkCoord{c, 1}));
        }
        const b2BodyId box = world.addBox(100.0f, 100.0f, 20.0f);
        b2Body_SetLinearVelocity(box, {0.0f, 10.0f});
        bool above = false;
        for (int i = 0; i < 60 && !above; i++) {
            world.step();
            above = b2Body_GetPosition(box).y * TilemapColliderM > 160.0f;
        }
        EXPECT_TRUE(above) << "the one-way platform stopped a box coming from below";
    }

    // from above: it lands on the platform, on either side of the chunk border
    for (float xPx : {100.0f, 120.0f, 136.0f}) {
        TilemapColliderWorld world;
        for (int c = 0; c < 4; c++) {
            world.addChunk(builder.build(ChunkCoord{c, 1}));
        }
        const b2BodyId box = world.addBox(xPx, 200.0f, 20.0f);
        for (int i = 0; i < 120; i++) {
            world.step();
        }
        EXPECT_NEAR(b2Body_GetPosition(box).y * TilemapColliderM, 144.0f + 10.0f, 1.0f) << "x " << xPx;
    }
}

TEST(TilemapColliderSensors, FireEventsOnABodyPassingThrough) {
    const TilesetData tileset = tilemapColliderMakeTileset();
    TileCells cells(CHUNK_CELLS);
    for (int x = 2; x < 6; x++) {
        cells.setTile(CellCoord{x, 1}, COLLIDER_TILE_SENSOR);
    }
    TileColliderSettings settings;
    settings.cells = &cells;
    settings.tileset = &tileset;
    const TileColliderChunk chunk = TileColliderBuilder(settings).build(ChunkCoord{0, 0});
    ASSERT_EQ(chunk.sensors.size(), 4u);
    EXPECT_TRUE(chunk.loops.empty());
    EXPECT_TRUE(chunk.chains.empty());

    TilemapColliderWorld world;
    world.addChunk(chunk);
    const b2BodyId box = world.addBox(32.0f, 100.0f, 10.0f);
    int begun = 0;
    for (int i = 0; i < 120; i++) {
        world.step();
        const b2SensorEvents events = b2World_GetSensorEvents(world.id);
        begun += events.beginCount;
    }
    EXPECT_GT(begun, 0);
    (void)box;
}

namespace {

    // S106: values 1 solid, 2 one way (up), 3 sensor, 4 no collision
    std::vector<TileValueDef> colliderValues() {
        std::vector<TileValueDef> values(4);
        const TileValueCollision kinds[] = {TileValueCollision::Solid, TileValueCollision::OneWay, TileValueCollision::Sensor, TileValueCollision::None};
        for (int i = 0; i < 4; i++) {
            values[(size_t)i].value = i + 1;
            values[(size_t)i].name = "V" + std::to_string(i + 1);
            values[(size_t)i].collision = kinds[i];
        }
        return values;
    }

    TileColliderSettings valuesSettings(const TileCells& cells, const std::vector<TileValueDef>& values) {
        TileColliderSettings settings;
        settings.cells = &cells;
        settings.source = TileColliderSource::Values;
        settings.values = &values;
        settings.grid.cellWidth = TILEMAP_COLLIDER_CELL;
        settings.grid.cellHeight = TILEMAP_COLLIDER_CELL;
        return settings;
    }

    // the area a set of closed loops encloses (shoelace, holes negative)
    double loopsArea(const std::vector<TileColliderChain>& loops) {
        double area = 0.0;
        for (const TileColliderChain& loop : loops) {
            for (size_t i = 0; i < loop.points.size(); i++) {
                const TilePoint& a = loop.points[i];
                const TilePoint& b = loop.points[(i + 1) % loop.points.size()];
                area += a.x * b.y - b.x * a.y;
            }
        }
        return area * 0.5;
    }

}

// R6: the solid cells' union, one closed outline per island inside a chunk; values without a
// collision kind and empty cells add nothing; a value the table lacks collides with nothing
TEST(TilemapColliderValues, SolidValuesGiveTheUnionOfTheirCells) {
    const std::vector<TileValueDef> values = colliderValues();
    TileCells cells(CHUNK_CELLS);
    // an L of solid cells, a no-collision value beside it, and a number the table lacks
    for (int x = 1; x <= 4; x++) cells.setTerrainValue(CellCoord{x, 1}, 1);
    cells.setTerrainValue(CellCoord{1, 2}, 1);
    cells.setTerrainValue(CellCoord{1, 3}, 1);
    cells.setTerrainValue(CellCoord{6, 1}, 4);
    cells.setTerrainValue(CellCoord{6, 3}, 9);
    const TileColliderChunk chunk = TileColliderBuilder(valuesSettings(cells, values)).build(ChunkCoord{0, 0});
    ASSERT_EQ(chunk.loops.size(), 1u) << "one outline for the L";
    EXPECT_TRUE(chunk.chains.empty());
    EXPECT_TRUE(chunk.oneWay.empty());
    EXPECT_TRUE(chunk.sensors.empty());
    EXPECT_NEAR(loopsArea(chunk.loops), 6.0 * TILEMAP_COLLIDER_CELL * TILEMAP_COLLIDER_CELL, 1e-6) << "six cells, merged";

    // polygons: convex pieces covering the same cells
    TileColliderSettings polygons = valuesSettings(cells, values);
    polygons.geometry = TileColliderGeometry::Polygons;
    const TileColliderChunk pieces = TileColliderBuilder(polygons).build(ChunkCoord{0, 0});
    EXPECT_FALSE(pieces.polygons.empty());

    // the same cells as terrain-plane values read by the Tiles source make nothing (R41: cells only)
    TileColliderSettings tiles = valuesSettings(cells, values);
    tiles.source = TileColliderSource::Tiles;
    EXPECT_TRUE(TileColliderBuilder(tiles).build(ChunkCoord{0, 0}).empty());

    // no table (a missing .tilerules, R136): no shapes
    TileColliderSettings unknown = valuesSettings(cells, values);
    unknown.values = nullptr;
    EXPECT_TRUE(TileColliderBuilder(unknown).build(ChunkCoord{0, 0}).empty());
}

// R6: a floor of solid values across many chunks is as smooth as one of solid tiles
TEST(TilemapColliderValues, BoxSlidesOverASolidValueFloor) {
    const std::vector<TileValueDef> values = colliderValues();
    TileCells cells(CHUNK_CELLS);
    for (int x = 0; x < CHUNK_CELLS * CHUNKS; x++) {
        cells.setTerrainValue(CellCoord{x, 0}, 1);
        cells.setTerrainValue(CellCoord{x, 1}, 1);
    }
    const TileColliderBuilder builder(valuesSettings(cells, values));
    TilemapColliderWorld world;
    for (int x = -1; x <= CHUNKS; x++) world.addChunk(builder.build(ChunkCoord{x, 0}));
    double lowest = 1e9;
    EXPECT_LT(worstSpeedLoss(world, 640.0, &lowest), 0.01);
    EXPECT_GT(lowest, 32.0);
}

// R6: one-way values pass a body from below and hold it from above, across a chunk border
TEST(TilemapColliderValues, OneWayValuesPassFromBelowAndBlockFromAbove) {
    const std::vector<TileValueDef> values = colliderValues();
    TileCells cells(CHUNK_CELLS);
    for (int x = 0; x < 32; x++) cells.setTerrainValue(CellCoord{x, 8}, 2);
    const TileColliderBuilder builder(valuesSettings(cells, values));
    {
        TilemapColliderWorld world;
        for (int c = 0; c < 4; c++) world.addChunk(builder.build(ChunkCoord{c, 1}));
        const b2BodyId box = world.addBox(100.0f, 100.0f, 20.0f);
        b2Body_SetLinearVelocity(box, {0.0f, 10.0f});
        bool above = false;
        for (int i = 0; i < 60 && !above; i++) {
            world.step();
            above = b2Body_GetPosition(box).y * TilemapColliderM > 160.0f;
        }
        EXPECT_TRUE(above) << "a one-way value stopped a box coming from below";
    }
    for (float xPx : {100.0f, 136.0f}) {
        TilemapColliderWorld world;
        for (int c = 0; c < 4; c++) world.addChunk(builder.build(ChunkCoord{c, 1}));
        const b2BodyId box = world.addBox(xPx, 200.0f, 20.0f);
        for (int i = 0; i < 120; i++) world.step();
        EXPECT_NEAR(b2Body_GetPosition(box).y * TilemapColliderM, 144.0f + 10.0f, 1.0f) << "x " << xPx;
    }
}

// R6: sensor values become sensor polygons that raise events
TEST(TilemapColliderValues, SensorValuesRaiseEvents) {
    const std::vector<TileValueDef> values = colliderValues();
    TileCells cells(CHUNK_CELLS);
    for (int x = 2; x < 6; x++) cells.setTerrainValue(CellCoord{x, 1}, 3);
    const TileColliderChunk chunk = TileColliderBuilder(valuesSettings(cells, values)).build(ChunkCoord{0, 0});
    ASSERT_EQ(chunk.sensors.size(), 4u);
    EXPECT_TRUE(chunk.loops.empty());
    EXPECT_TRUE(chunk.chains.empty());
    TilemapColliderWorld world;
    world.addChunk(chunk);
    world.addBox(56.0f, 100.0f, 10.0f);
    int begun = 0;
    for (int i = 0; i < 120; i++) {
        world.step();
        begun += b2World_GetSensorEvents(world.id).beginCount;
    }
    EXPECT_GT(begun, 0);
}

namespace {

    // #450: the JasperArcade port's Duo level 10 (the draft it played on 2026-11-22, QA2a), cells x -1..14,
    // y 24 (top row) down to 8, tile ids of its grass tileset (-1 empty); x -1 is the level's border ring
    constexpr int DUO_ROWS = 17;
    constexpr int DUO_COLUMNS = 16;
    constexpr int DUO_TOP_ROW = 24;
    constexpr int DUO_LEFT_COLUMN = -1;
    constexpr double DUO_TILE_PX = 32.0;
    const int DUO_LEVEL10[DUO_ROWS][DUO_COLUMNS] = {
        {11, 10, 10, 10, 10, 10, 10, 10, 18, 10, 10, 2, 3, -1, -1, -1},
        {11, 10, 10, 10, 18, 18, 18, 19, -1, 17, 18, 18, 19, -1, -1, -1},
        {11, 10, 10, 19, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
        {11, 10, 11, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
        {11, 10, 19, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
        {11, 11, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 1, 2},
        {11, 11, -1, -1, 1, 2, 2, 3, -1, -1, -1, -1, 1, 2, 10, 10},
        {11, 11, -1, 1, 10, 18, 18, 19, -1, -1, -1, -1, 17, 18, 18, 19},
        {11, 11, -1, 17, 19, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
        {11, 11, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
        {11, 11, -1, -1, -1, -1, -1, 1, 2, 3, -1, -1, -1, -1, -1, -1},
        {11, 10, 2, 3, -1, -1, -1, 17, 18, 10, 2, 2, 2, 2, 2, 2},
        {11, 10, 10, 11, -1, -1, -1, -1, -1, 8, 8, 8, 8, 8, 10, 10},
        {11, 18, 10, 10, 3, -1, -1, -1, -1, -1, -1, -1, -1, -1, 9, 10},
        {11, -1, 17, 10, 11, -1, -1, -1, -1, 1, 2, 2, 2, 2, 10, 19},
        {11, -1, -1, 9, 11, -1, -1, -1, -1, 17, 18, 18, 18, 10, 11, -1},
        {11, -1, 1, 10, 11, -1, -1, -1, -1, -1, -1, -1, -1, 17, 19, -1},
    };

    // the port's duo_grass.tileset collision polygons (texels, y up); the other tiles used are full
    std::vector<std::vector<std::array<int32_t, 2>>> duoTilePolygon(int tile) {
        switch (tile) {
            case 1: return {{{0, 0}, {32, 0}, {32, 32}, {30, 32}, {0, 1}}};
            case 3: return {{{0, 0}, {32, 0}, {32, 2}, {3, 32}, {0, 32}}};
            case 8: return {{{0, 11}, {32, 11}, {32, 32}, {0, 32}}};
            case 17: return {{{32, 0}, {32, 32}, {0, 32}, {0, 28}, {13, 28}, {27, 16}}};
            case 19: return {{{0, 0}, {4, 16}, {12, 26}, {28, 26}, {32, 32}, {0, 32}}};
            default: return {{{0, 0}, {32, 0}, {32, 32}, {0, 32}}};
        }
    }

    TilesetData duoTileset() {
        TilesetData data;
        data.tileWidth = (int)DUO_TILE_PX;
        data.tileHeight = (int)DUO_TILE_PX;
        TilesetSource source;
        source.id = 0;
        data.sources.push_back(source);
        for (int id = 0; id < 20; id++) {
            TileDef& tile = data.addTile(0, id % 8, id / 8);
            if (id == 1 || id == 3 || id == 8 || id == 17 || id == 19) {
                tile.collision.mode = TileCollisionMode::Custom;
                for (const auto& points : duoTilePolygon(id)) {
                    TilePolygon polygon;
                    polygon.points = points;
                    tile.collision.polygons.push_back(polygon);
                }
            } else if (id == 2 || id == 9 || id == 10 || id == 11 || id == 18) {
                tile.collision.mode = TileCollisionMode::Full;
            }
        }
        return data;
    }

    int duoTileAt(int x, int y) {
        const int row = DUO_TOP_ROW - y;
        const int column = x - DUO_LEFT_COLUMN;
        if (row < 0 || row >= DUO_ROWS || column < 0 || column >= DUO_COLUMNS) return -1;
        return DUO_LEVEL10[row][column];
    }

    // is a point (metres = tiles) inside a tile's solid shape
    bool duoSolidAt(double x, double y) {
        const int cx = (int)std::floor(x);
        const int cy = (int)std::floor(y);
        const int tile = duoTileAt(cx, cy);
        if (tile < 0) return false;
        const double px = (x - cx) * DUO_TILE_PX;
        const double py = (y - cy) * DUO_TILE_PX;
        for (const auto& polygon : duoTilePolygon(tile)) {
            bool inside = false;
            for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
                const double xi = polygon[i][0], yi = polygon[i][1], xj = polygon[j][0], yj = polygon[j][1];
                if ((yi > py) != (yj > py) && px < (xj - xi) * (py - yi) / (yj - yi) + xi) inside = !inside;
            }
            if (inside) return true;
        }
        return false;
    }

    struct DuoJumpResult {
        int trajectories = 0;
        int entered = 0;               // trajectories whose capsule centre went into solid rock
        std::string first;             // the first one's start and trace
    };

    // Water's capsule (0.6 x 1.7211, Duo's DuoConfig) jumping (vy 14, gravity 9.81 x 3, x 4.5 falling,
    // the run speed held) from standing on the ground left of the rock block rows 16..18 x 2..6, at 60 Hz
    // with Duo's one sub-step, Continuous (a bullet): does the centre ever end a step inside the rock?
    DuoJumpResult duoJumps(TileColliderGeometry geometry, bool chainSweep, bool printOutline, bool reversed = false) {
        const TilesetData tileset = duoTileset();
        TileCells cells(32);
        for (int y = DUO_TOP_ROW - DUO_ROWS + 1; y <= DUO_TOP_ROW; y++) {
            for (int x = DUO_LEFT_COLUMN; x < DUO_LEFT_COLUMN + DUO_COLUMNS; x++) {
                const int tile = duoTileAt(x, y);
                if (tile >= 0) cells.setTile(CellCoord{x, y}, tile);
            }
        }
        TileColliderSettings settings;
        settings.cells = &cells;
        settings.tileset = &tileset;
        settings.grid.cellWidth = DUO_TILE_PX;
        settings.grid.cellHeight = DUO_TILE_PX;
        settings.geometry = geometry;
        const TileColliderBuilder builder(settings);
        std::vector<TileColliderChunk> chunks = {builder.build(ChunkCoord{-1, 0}), builder.build(ChunkCoord{0, 0})};
        if (printOutline) {
            for (const TileColliderChunk& chunk : chunks) {
                for (const auto* list : {&chunk.loops, &chunk.chains}) {
                    for (const TileColliderChain& chain : *list) {
                        bool near = false;
                        for (const TilePoint& p : chain.points) near = near || (p.x / DUO_TILE_PX > 1.9 && p.x / DUO_TILE_PX < 7.1 && p.y / DUO_TILE_PX > 15.9 && p.y / DUO_TILE_PX < 19.1);
                        if (!near) continue;
                        std::printf("[duo outline] %s of %zu points:", chain.loop ? "loop" : "chain", chain.points.size());
                        for (const TilePoint& p : chain.points) std::printf(" (%.4f, %.4f)", p.x / DUO_TILE_PX, p.y / DUO_TILE_PX);
                        std::printf("\n");
                    }
                }
            }
        }

        DuoJumpResult result;
        const float half = (1.7211399f - 0.6f) * 0.5f;
        for (int xi = 0; xi <= 13; xi++) {
            for (float y0 : {14.2f, 14.5f, 14.8f, 15.1f}) {
              for (float vx : {-6.0f, -3.0f, 0.0f, 3.0f, 6.0f, 10.0f}) {
                for (float vy : {6.0f, 10.0f, 14.0f, 18.0f}) {
                    const float x0 = 1.6f + 0.4f * (float)xi;
                    bool startsInRock = false;
                    for (float dx : {-0.3f, 0.0f, 0.3f}) {
                        for (float dy : {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f}) {
                            startsInRock = startsInRock || duoSolidAt(x0 + dx, y0 + dy * (half + 0.3f));
                        }
                    }
                    if (startsInRock) continue;
                    b2WorldDef worldDef = b2DefaultWorldDef();
                    worldDef.gravity = {0.0f, -9.81f};
                    const b2WorldId world = b2CreateWorld(&worldDef);
                    b2World_EnableChainSweep(world, chainSweep);
                    b2BodyDef groundDef = b2DefaultBodyDef();
                    const b2BodyId ground = b2CreateBody(world, &groundDef);
                    for (const TileColliderChunk& chunk : chunks) {
                        for (const auto* list : {&chunk.loops, &chunk.chains}) {
                            for (const TileColliderChain& chain : *list) {
                                std::vector<b2Vec2> points;
                                for (const TilePoint& p : chain.points) points.push_back({(float)(p.x / DUO_TILE_PX), (float)(p.y / DUO_TILE_PX)});
                                if (reversed) std::reverse(points.begin(), points.end());
                                b2ChainDef def = b2DefaultChainDef();
                                def.points = points.data();
                                def.count = (int)points.size();
                                def.isLoop = chain.loop;
                                def.friction = 0.4f;
                                b2CreateChain(ground, &def);
                            }
                        }
                        for (const TileColliderPolygon& piece : chunk.polygons) {
                            std::vector<b2Vec2> points;
                            for (const TilePoint& p : piece.points) points.push_back({(float)(p.x / DUO_TILE_PX), (float)(p.y / DUO_TILE_PX)});
                            const b2Hull hull = b2ComputeHull(points.data(), (int)points.size());
                            b2ShapeDef def = b2DefaultShapeDef();
                            def.friction = 0.4f;
                            const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
                            b2CreatePolygonShape(ground, &def, &polygon);
                        }
                    }
                    b2BodyDef def = b2DefaultBodyDef();
                    def.type = b2_dynamicBody;
                    def.isBullet = true;
                    def.fixedRotation = true;
                    def.enableSleep = false;
                    def.gravityScale = 3.0f;
                    def.position = {x0, y0};
                    const b2BodyId body = b2CreateBody(world, &def);
                    b2ShapeDef shape = b2DefaultShapeDef();
                    shape.friction = 0.0f;
                    const b2Capsule capsule = {{0.0f, -half}, {0.0f, half}, 0.3f};
                    b2CreateCapsuleShape(body, &shape, &capsule);
                    b2Body_SetLinearVelocity(body, {vx, vy});
                    std::string trace;
                    bool entered = false;
                    for (int step = 0; step < 60; step++) {
                        b2Vec2 velocity = b2Body_GetLinearVelocity(body);
                        b2Body_SetGravityScale(body, velocity.y < 0.0f ? 4.5f : 3.0f);
                        velocity.x = vx;
                        b2Body_SetLinearVelocity(body, velocity);
                        b2World_Step(world, 1.0f / 60.0f, 1);
                        const b2Vec2 p = b2Body_GetPosition(body);
                        const b2Vec2 v = b2Body_GetLinearVelocity(body);
                        char line[512];
                        int written = std::snprintf(line, sizeof(line), "  step %d centre (%.4f, %.4f) v (%.3f, %.3f)%s", step + 1, p.x, p.y, v.x, v.y,
                                                    duoSolidAt(p.x, p.y) ? " IN ROCK" : "");
                        b2ContactData contacts[8];
                        const int count = b2Body_GetContactData(body, contacts, 8);
                        for (int c = 0; c < count && written < (int)sizeof(line) - 80; c++) {
                            const b2Manifold& m = contacts[c].manifold;
                            for (int k = 0; k < m.pointCount && written < (int)sizeof(line) - 80; k++) {
                                written += std::snprintf(line + written, sizeof(line) - (size_t)written, " | n (%.3f, %.3f) at (%.3f, %.3f) sep %.4f imp %.3f",
                                                         m.normal.x, m.normal.y, m.points[k].point.x, m.points[k].point.y, m.points[k].separation,
                                                         m.points[k].maxNormalImpulse);
                            }
                        }
                        trace += line;
                        trace += "\n";
                        if (duoSolidAt(p.x, p.y)) entered = true;
                    }
                    b2DestroyWorld(world);
                    result.trajectories++;
                    if (entered) {
                        result.entered++;
                        if (result.first.empty()) {
                            char head[160];
                            std::snprintf(head, sizeof(head), "start (%.2f, %.2f), v (%.0f, %.0f)\n", x0, y0, vx, vy);
                            result.first = head + trace;
                        }
                    }
                }
              }
            }
        }
        return result;
    }

}

// #450 (P244), not reproduced: the merged outline of Duo's level 10 rock block (its sharp vertex at
// (3, 16) where tiles 17 and 19 meet) admits none of Water's capsule jumps around its underside, as
// Outlines (Duo's setting) or Polygons. The control, the same outline wound the other way, admits
// most of them (1441 of 1608 in the first measure): the harness sees a capsule getting into the rock.
TEST(TilemapColliderLanding, CapsuleJumpingAtASharpOutlineVertexStaysOutOfTheRock) {
    struct Variant {
        const char* name;
        TileColliderGeometry geometry;
        bool sweep;
    };
    const Variant variants[] = {
        {"outlines", TileColliderGeometry::Outlines, false},
        {"polygons", TileColliderGeometry::Polygons, false},
    };
    bool printed = false;
    for (const Variant& variant : variants) {
        const DuoJumpResult result = duoJumps(variant.geometry, variant.sweep, !printed);
        printed = true;
        std::printf("[duo jump] %s: %d of %d jumps put the centre in the rock\n", variant.name, result.entered, result.trajectories);
        if (!result.first.empty()) std::printf("[duo jump] %s, first: %s", variant.name, result.first.c_str());
        EXPECT_EQ(result.entered, 0) << variant.name;
    }
    // the harness's control: the same outline wound the other way collides only from inside the rock
    const DuoJumpResult control = duoJumps(TileColliderGeometry::Outlines, false, false, true);
    std::printf("[duo jump] control, outline reversed: %d of %d jumps put the centre in the rock\n", control.entered, control.trajectories);
    EXPECT_GT(control.entered, 0) << "the harness sees a capsule entering the rock";
}

namespace {

    // #438: the JasperArcade port's loop exit quarter (MOUNTAIN RACING, HTerrain before 59498bf9): radius 5
    // on flat ground y = 0 at x = 0, the arc from the bottom (270 deg) to the left side (180 deg) in 4 degree
    // steps, its inner side colliding, ghosts (0.4, 0) and the point at 176 deg; the ground a one-sided chain
    // too. A box chassis 2 x 0.8 m slides on the ground towards it at 26 m/s from the left (50 Hz, 4 sub-steps):
    // it comes at the arc's outer (back) side. Returns the lowest speed and highest centre on the way.
    void loopExitQuarterPass(float halfLength, float halfHeight, float centreY, float& lowestSpeed, float& highestY, std::string& trace, bool reversed = false,
                             float wheelRadius = 0.0f) {
        b2WorldDef worldDef = b2DefaultWorldDef();
        worldDef.gravity = {0.0f, -9.81f};
        const b2WorldId world = b2CreateWorld(&worldDef);
        b2BodyDef groundDef = b2DefaultBodyDef();
        const b2BodyId ground = b2CreateBody(world, &groundDef);
        {
            // right to left: one-sided chains collide on their right, up here
            const b2Vec2 points[] = {{60.0f, 0.0f}, {50.0f, 0.0f}, {-50.0f, 0.0f}, {-60.0f, 0.0f}};
            b2ChainDef def = b2DefaultChainDef();
            def.points = points;
            def.count = 4;
            def.friction = 0.0f;
            b2CreateChain(ground, &def);
        }
        {
            const float r = 5.0f;
            const float cx = 0.0f;
            const float cy = r;
            std::vector<b2Vec2> points;
            points.push_back({cx + 0.4f, 0.0f});
            const int n = 23;    // ceil(90 / 4)
            for (int i = 0; i <= n; i++) {
                const float a = (270.0f - 90.0f * (float)i / (float)n) * 3.14159265f / 180.0f;
                points.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
            }
            const float ghost = 176.0f * 3.14159265f / 180.0f;
            points.push_back({cx + r * std::cos(ghost), cy + r * std::sin(ghost)});
            if (reversed) std::reverse(points.begin(), points.end());
            b2ChainDef def = b2DefaultChainDef();
            def.points = points.data();
            def.count = (int)points.size();
            def.friction = 0.0f;
            b2CreateChain(ground, &def);
        }
        b2BodyDef def = b2DefaultBodyDef();
        def.type = b2_dynamicBody;
        def.fixedRotation = true;
        def.enableSleep = false;
        // held at its height (its wheels' job), so the chassis alone meets the arc
        def.gravityScale = centreY > halfHeight + 0.01f ? 0.0f : 1.0f;
        def.position = {-20.0f, centreY};
        const b2BodyId car = b2CreateBody(world, &def);
        b2ShapeDef shape = b2DefaultShapeDef();
        shape.friction = 0.0f;
        if (wheelRadius > 0.0f) {
            // a wheel on the ground: Box2D decides a circle's side from its centre alone
            const b2Circle wheel = {{0.0f, 0.0f}, wheelRadius};
            b2CreateCircleShape(car, &shape, &wheel);
        } else {
            const b2Polygon box = b2MakeBox(halfLength, halfHeight);
            b2CreatePolygonShape(car, &shape, &box);
        }
        b2Body_SetLinearVelocity(car, {26.0f, 0.0f});
        lowestSpeed = 1e9f;
        highestY = -1e9f;
        for (int step = 0; step < 75; step++) {
            b2World_Step(world, 0.02f, 4);
            const b2Vec2 p = b2Body_GetPosition(car);
            const b2Vec2 v = b2Body_GetLinearVelocity(car);
            lowestSpeed = std::min(lowestSpeed, b2Length(v));
            highestY = std::max(highestY, p.y);
            if (p.x > -6.0f && p.x < 3.0f && trace.size() < 4000) {
                char line[200];
                std::snprintf(line, sizeof(line), "  step %d centre (%.3f, %.3f) v (%.3f, %.3f)\n", step + 1, p.x, p.y, v.x, v.y);
                trace += line;
            }
        }
        b2DestroyWorld(world);
    }

}

// #438 (P100), not reproduced: a loop's bottom quarter wound as the port's HTerrain wound it (its inner side
// colliding) lets a chassis or a wheel on the ground outside it pass at 26 m/s, whatever its centre's height.
// The control, the arc wound the other way, catches the chassis and throws it up (26 down to about
// 10 m/s): the port's symptom. A chain collides on the right of its points' order.
TEST(OneSidedChain2D, ABodyComingFromTheBackSidePassesTheLoopQuarter) {
    int caught = 0;
    int runs = 0;
    std::string first;
    for (float halfLength : {0.6f, 1.0f, 1.5f}) {
        for (float halfHeight : {0.2f, 0.35f, 0.5f}) {
            for (float lift : {0.0f, 0.1f, 0.2f, 0.3f, 0.45f, 0.6f, 0.8f, 1.0f}) {
                float lowestSpeed = 0.0f;
                float highestY = 0.0f;
                std::string trace;
                const float centreY = halfHeight + lift;
                loopExitQuarterPass(halfLength, halfHeight, centreY, lowestSpeed, highestY, trace);
                runs++;
                const bool held = lowestSpeed < 25.0f || highestY > centreY + 0.05f;
                if (held) {
                    std::printf("[loop quarter] chassis %.1f x %.1f m, centre %.2f m: lowest speed %.3f m/s, highest centre %.3f m, CAUGHT\n",
                                2.0f * halfLength, 2.0f * halfHeight, centreY, lowestSpeed, highestY);
                    caught++;
                    if (first.empty()) first = trace;
                }
            }
        }
    }
    std::printf("[loop quarter] %d of %d chassis caught by the back side\n%s", caught, runs, first.c_str());
    // the H car's wheels (0.29 to 0.68 m, HCar.lua) rolling on the ground into the quarter
    for (float radius : {0.3f, 0.45f, 0.68f}) {
        float lowestSpeed = 0.0f;
        float highestY = 0.0f;
        std::string trace;
        loopExitQuarterPass(0.0f, 0.0f, radius, lowestSpeed, highestY, trace, false, radius);
        runs++;
        const bool held = lowestSpeed < 25.0f || highestY > radius + 0.05f;
        std::printf("[loop quarter] wheel radius %.2f m: lowest speed %.3f m/s, highest centre %.3f m%s\n", radius, lowestSpeed, highestY, held ? " CAUGHT" : "");
        if (held) {
            caught++;
            if (first.empty()) first = trace;
        }
    }
    std::printf("[loop quarter] with the wheels: %d of %d caught\n", caught, runs);
    // the harness's control: the arc wound the other way (its outer side colliding) holds the chassis
    int controlCaught = 0;
    for (float lift : {0.0f, 0.3f, 0.6f}) {
        float lowestSpeed = 0.0f;
        float highestY = 0.0f;
        std::string trace;
        loopExitQuarterPass(1.0f, 0.35f, 0.35f + lift, lowestSpeed, highestY, trace, true);
        std::printf("[loop quarter] control, arc reversed, centre %.2f m: lowest speed %.3f m/s, highest centre %.3f m\n", 0.35f + lift, lowestSpeed, highestY);
        if (lowestSpeed < 25.0f || highestY > 0.35f + lift + 0.05f) controlCaught++;
    }
    EXPECT_EQ(controlCaught, 3) << "the harness sees a chassis held by the arc's colliding side";
    EXPECT_EQ(caught, 0) << "a chassis was caught by the back side of the loop's quarter";
}

}  // namespace TilemapColliderTest_cpp
