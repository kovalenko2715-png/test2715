// SPDX-License-Identifier: MIT
//
// The scene's own (play-mode) 3D physics over the shared Jolt shape builders
// (engine/core/physics/JoltShapeBuilder): every collider type and source settles where it
// should, so moving the builders out of PhysicsSystem changed nothing.

#include <gtest/gtest.h>

#include "PhysicsTestScene.h"
#include "component/ModelComponent.h"
#include "component/TerrainComponent.h"
#include "math/Ray.h"
#include "physics/ColliderMeshSource.h"
#include "physics/JoltShapeBuilder.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/PhysicsSystem.h"

#ifdef JASPERENGINE_PHYSICS_3D
#include "Jolt/Physics/Collision/TransformedShape.h"
#endif

#include <cstdio>
#include <string>

namespace JoltShapeBuilderTest_cpp {

using namespace jasperengine;
using namespace jasperengine::physicstest;

#ifdef JASPERENGINE_PHYSICS_3D

namespace {

    void runScene(TestScene& t, int steps) {
        t.resolve();
        PhysicsSystem* physics = t.scene.getSystem<PhysicsSystem>().get();
        physics->load();
        for (int i = 0; i < steps; i++) {
            physics->fixedUpdate(1.0 / 60.0);
            t.resolve();
        }
    }

    void print(const char* name, TestScene& t, Entity e) {
        const Transform& tr = t.transform(e);
        std::printf("[scene-physics] %s p=(%.9g, %.9g, %.9g) q=(%.9g, %.9g, %.9g, %.9g)\n", name,
                    tr.position.x, tr.position.y, tr.position.z, tr.rotation.w, tr.rotation.x, tr.rotation.y, tr.rotation.z);
    }

}

// Primitive colliders: a 1 m box on a static box floor rests on its face
TEST(ScenePhysics, BoxOnBoxFloor) {
    TestScene t;
    const Entity floor = t.box(Vector3(10, 1, 10), Vector3(0, -0.5f, 0));
    Collider3D& floorCollider = t.collider(floor, Collider3DType::BOX);
    floorCollider.width = 10; floorCollider.height = 1; floorCollider.depth = 10;

    const Entity crate = t.box(Vector3(1, 1, 1), Vector3(0.2f, 2.0f, -0.1f));
    Collider3D& crateCollider = t.collider(crate, Collider3DType::BOX, BodyType::DYNAMIC);
    crateCollider.width = 1; crateCollider.height = 1; crateCollider.depth = 1;

    runScene(t, 240);
    print("box-on-box", t, crate);
    EXPECT_NEAR(t.transform(crate).position.y, 0.5f, 0.03f);
    EXPECT_NEAR(t.transform(crate).position.x, 0.2f, 1e-3f);
}

// A convex hull with Source=None (falls back to the entity's own mesh) on a triangle-mesh floor
// read from a scaled child entity's mesh
TEST(ScenePhysics, HullOnChildMeshFloor) {
    TestScene t;
    const Entity ground = t.entity(Vector3(0, 0, 0));
    const Entity floorMesh = t.box(Vector3(1, 1, 1), Vector3(0, -0.5f, 0), ground);
    t.setScale(floorMesh, Vector3(10, 1, 10));
    Collider3D& floorCollider = t.collider(ground, Collider3DType::MESH);
    floorCollider.source = Collider3DSource::ENTITY_MESH;
    floorCollider.sourceEntity = floorMesh;

    const Entity crate = t.box(Vector3(1, 0.5f, 1), Vector3(0, 1.5f, 0));
    t.setRotation(crate, axisAngle(Vector3(0, 1, 0), 0.3f));
    t.collider(crate, Collider3DType::CONVEX_HULL, BodyType::DYNAMIC);

    runScene(t, 240);
    print("hull-on-mesh", t, crate);
    EXPECT_NEAR(t.transform(crate).position.y, 0.25f, 0.03f);
}

// Raw vertices (scaled by the entity) on a raw triangle mesh
TEST(ScenePhysics, RawHullOnRawMesh) {
    TestScene t;
    const Entity ground = t.entity(Vector3(0, 0, 0));
    Collider3D& mesh = t.collider(ground, Collider3DType::MESH);
    mesh.source = Collider3DSource::RAW_MESH;
    const Vector3 corners[4] = {Vector3(-5, 0, -5), Vector3(5, 0, -5), Vector3(5, 0, 5), Vector3(-5, 0, 5)};
    for (const Vector3& c : corners) mesh.vertices.push_back(c);
    const uint16_t tris[6] = {0, 2, 1, 0, 3, 2};
    for (uint16_t i : tris) mesh.indices.push_back(i);

    const Entity body = t.entity(Vector3(0, 1, 0));
    t.setScale(body, Vector3(2, 1, 2));
    Collider3D& hull = t.collider(body, Collider3DType::CONVEX_HULL, BodyType::DYNAMIC);
    hull.source = Collider3DSource::RAW_VERTICES;
    for (int i = 0; i < 8; i++) {
        hull.vertices.push_back(Vector3((i & 1) ? 0.25f : -0.25f, (i & 2) ? 0.25f : -0.25f, (i & 4) ? 0.25f : -0.25f));
    }

    runScene(t, 240);
    print("raw-hull-on-raw-mesh", t, body);
    EXPECT_NEAR(t.transform(body).position.y, 0.25f, 0.03f);
}

// A hull read from a child's mesh, its body made before any transform pass ran, as a prebuilt
// player makes a cooked scene's bodies (the scene's start loads them for the scripts before its
// first frame, ScriptRuntime::awakeScene): the hull is where the mesh is drawn, under moved,
// turned and scaled parents (a Prefab instance nested in another's, #1040), for every body type,
// on a child attached to its parent's body, and one level down. Nothing is left at the origin,
// where a hull built from the mesh's unresolved matrix went.
TEST(ScenePhysics, ChildMeshHullBeforeAnyTransformPass) {
    struct Case {
        const char* name;
        bool nested;
        BodyType type;
        bool attached;
        bool later;
    };
    const Case cases[] = {
        {"kinematic, nested", true, BodyType::KINEMATIC, false, false},
        {"static, nested", true, BodyType::STATIC, false, false},
        {"dynamic, nested", true, BodyType::DYNAMIC, false, false},
        {"attached to the kinematic root's body, nested", true, BodyType::KINEMATIC, true, false},
        {"kinematic, one level", false, BodyType::KINEMATIC, false, false},
        // made after frames ran (a pooled GameObject enabled again): right before the fix too
        {"kinematic, nested, made after a transform pass", true, BodyType::KINEMATIC, false, true},
        {"kinematic, one level, made after a transform pass", false, BodyType::KINEMATIC, false, true},
    };
    for (const Case& c : cases) {
        TestScene t;
        // the scene's instance of the outer prefab
        Entity outer = NULL_ENTITY;
        if (c.nested) {
            outer = t.entity(Vector3(-30, 2, 12));
            t.setRotation(outer, axisAngle(Vector3(0, 1, 0), 0.6f));
            t.setScale(outer, Vector3(2, 2, 2));
        }
        // the inner instance's root, with the body
        const Entity root = t.entity(Vector3(6, 1, -4), outer);
        t.setRotation(root, axisAngle(Vector3(0, 1, 0), -0.9f));
        Entity owner = root;
        if (c.attached) {
            Collider3D& own = t.collider(root, Collider3DType::BOX, c.type);
            own.width = 0.2f; own.height = 0.2f; own.depth = 0.2f;
            owner = t.entity(Vector3(0, 0, 0), root);
        }
        // the model's GameObject and the node whose mesh the hull reads
        const Entity model = t.entity(Vector3(0, 0, 0), owner);
        const Entity node = t.box(Vector3(1, 1, 1), Vector3(1.5f, 0.5f, 0), model);
        t.setScale(node, Vector3(1, 2, 1));
        t.collider(owner, Collider3DType::CONVEX_HULL, c.type);
        RigidbodyComponent& body = t.scene.getComponent<RigidbodyComponent>(owner);
        body.colliders.back().source = Collider3DSource::ENTITY_MESH;
        body.colliders.back().sourceEntity = node;
        body.gravityFactor = 0.0f;
        body.attachToParentBody = c.attached;

        PhysicsSystem* physics = t.scene.getSystem<PhysicsSystem>().get();
        if (c.later) {
            t.resolve();
        }
        physics->loadForScripts();
        physics->fixedUpdate(1.0 / 60.0);
        t.resolve();

        // the hull's world bounds are the drawn box's (one body, one collider)
        if (!c.attached) {
            const Matrix4& drawn = t.transform(node).modelMatrix;
            Vector3 low(1e9f, 1e9f, 1e9f);
            Vector3 high(-1e9f, -1e9f, -1e9f);
            for (int i = 0; i < 8; i++) {
                const Vector3 corner = drawn * Vector3((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f);
                low = Vector3(std::fmin(low.x, corner.x), std::fmin(low.y, corner.y), std::fmin(low.z, corner.z));
                high = Vector3(std::fmax(high.x, corner.x), std::fmax(high.y, corner.y), std::fmax(high.z, corner.z));
            }
            const JPH::BodyID id = t.scene.getComponent<RigidbodyComponent>(owner).body;
            const JPH::AABox bounds = physics->getWorld3D()->GetBodyInterface().GetTransformedShape(id).GetWorldSpaceBounds();
            const Vector3 hullLow(bounds.mMin.GetX(), bounds.mMin.GetY(), bounds.mMin.GetZ());
            const Vector3 hullHigh(bounds.mMax.GetX(), bounds.mMax.GetY(), bounds.mMax.GetZ());
            const float tolerance = 0.03f;
            EXPECT_TRUE((hullLow - low).length() < tolerance && (hullHigh - high).length() < tolerance)
                << c.name << ": hull bounds (" << hullLow.x << ", " << hullLow.y << ", " << hullLow.z << ") - (" << hullHigh.x << ", "
                << hullHigh.y << ", " << hullHigh.z << "), drawn mesh (" << low.x << ", " << low.y << ", " << low.z << ") - (" << high.x
                << ", " << high.y << ", " << high.z << ")";
        }

        // the top of the drawn box (turned about y only, so its top face is level)
        const Vector3 top = t.transform(node).modelMatrix * Vector3(0, 0.5f, 0);
        RayReturn hit = Ray(Vector3(top.x, top.y + 20.0f, top.z), Vector3(0, -40.0f, 0)).intersects(&t.scene, RayFilter::BODY_3D);
        EXPECT_TRUE(hit.hit) << c.name;
        if (hit.hit) {
            EXPECT_NEAR(hit.point.y, top.y, 0.02f) << c.name;
            // the body (an attached child's collider is its ancestor's body's)
            EXPECT_TRUE(hit.body == root || hit.body == owner) << c.name << ": hit " << hit.body;
        }
        RayReturn origin = Ray(Vector3(0, 20.0f, 0), Vector3(0, -40.0f, 0)).intersects(&t.scene, RayFilter::BODY_3D);
        EXPECT_FALSE(origin.hit) << c.name << ": a hull at (" << origin.point.x << ", " << origin.point.y << ", " << origin.point.z << ")";
    }
}

// A box on a child attached to its parent's body, made before any transform pass ran (a prebuilt
// player's start), takes the child's world scale (here the outer instance's 2): the size it is
// drawn at, not the unit scale of a Transform no pass resolved yet
TEST(ScenePhysics, AttachedChildBoxBeforeAnyTransformPass) {
    TestScene t;
    const Entity outer = t.entity(Vector3(-30, 2, 12));
    t.setRotation(outer, axisAngle(Vector3(0, 1, 0), 0.6f));
    t.setScale(outer, Vector3(2, 2, 2));
    const Entity root = t.entity(Vector3(6, 1, -4), outer);
    t.setRotation(root, axisAngle(Vector3(0, 1, 0), -0.9f));
    Collider3D& own = t.collider(root, Collider3DType::BOX, BodyType::KINEMATIC);
    own.width = 0.2f; own.height = 0.2f; own.depth = 0.2f;
    const Entity child = t.entity(Vector3(1.5f, 0, 0), root);
    Collider3D& box = t.collider(child, Collider3DType::BOX, BodyType::KINEMATIC);
    box.width = 1; box.height = 1; box.depth = 1;
    t.scene.getComponent<RigidbodyComponent>(child).attachToParentBody = true;

    PhysicsSystem* physics = t.scene.getSystem<PhysicsSystem>().get();
    physics->loadForScripts();
    physics->fixedUpdate(1.0 / 60.0);
    t.resolve();

    const Vector3 top = t.transform(child).modelMatrix * Vector3(0, 0.5f, 0);
    RayReturn hit = Ray(Vector3(top.x, top.y + 20.0f, top.z), Vector3(0, -40.0f, 0)).intersects(&t.scene, RayFilter::BODY_3D);
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.point.y, top.y, 0.02f);
}

// Plates and discs thinner than Jolt's 5 cm convex radius build (they used to fail): a thin
// cylinder coin lands on a 6 cm box plate
TEST(ScenePhysics, ThinBoxAndCylinder) {
    TestScene t;
    const Entity plate = t.entity(Vector3(0, -0.03f, 0));
    Collider3D& plateCollider = t.collider(plate, Collider3DType::BOX);
    plateCollider.width = 4; plateCollider.height = 0.06f; plateCollider.depth = 4;

    const Entity coin = t.entity(Vector3(0.1f, 1.0f, 0));
    Collider3D& coinCollider = t.collider(coin, Collider3DType::CYLINDER, BodyType::DYNAMIC);
    coinCollider.radius = 0.3f; coinCollider.halfHeight = 0.02f;

    runScene(t, 240);
    print("coin-on-plate", t, coin);
    EXPECT_NEAR(t.transform(coin).position.y, 0.02f, 0.03f);
    EXPECT_GT(t.transform(coin).position.y, -0.01f);   // on the plate (Jolt's 2 cm slop), not through it
}

// A mirrored (negative scale) triangle-mesh floor still faces up: its winding is flipped back
TEST(ScenePhysics, MirroredMeshFloor) {
    TestScene t;
    const Entity floor = t.box(Vector3(10, 1, 10), Vector3(0, -0.5f, 0));
    t.setScale(floor, Vector3(-1, 1, 1));
    t.collider(floor, Collider3DType::MESH).source = Collider3DSource::ENTITY_MESH;
    const Entity raw = t.entity(Vector3(20, 0, 0));
    t.setScale(raw, Vector3(1, 1, -1));
    Collider3D& mesh = t.collider(raw, Collider3DType::MESH);
    mesh.source = Collider3DSource::RAW_MESH;
    const Vector3 corners[4] = {Vector3(-5, 0, -5), Vector3(5, 0, -5), Vector3(5, 0, 5), Vector3(-5, 0, 5)};
    for (const Vector3& c : corners) mesh.vertices.push_back(c);
    const uint16_t tris[6] = {0, 2, 1, 0, 3, 2};
    for (uint16_t i : tris) mesh.indices.push_back(i);

    std::vector<Entity> crates;
    for (const Vector3& at : {Vector3(0.5f, 2, 0.3f), Vector3(20.5f, 2, 0.3f)}) {
        crates.push_back(t.box(Vector3(1, 1, 1), at));
        Collider3D& c = t.collider(crates.back(), Collider3DType::BOX, BodyType::DYNAMIC);
        c.width = 1; c.height = 1; c.depth = 1;
    }
    runScene(t, 240);
    for (Entity crate : crates) EXPECT_NEAR(t.transform(crate).position.y, 0.5f, 0.03f) << crate;
}

// A box falls on a flat-topped terrain heightfield
TEST(ScenePhysics, BoxOnHeightfield) {
    TestScene t;
    const Entity terrain = t.terrain(64, 40.0f, 4.0f, Vector3(0, 0, 0), [](float, float) { return 0.5f; });
    t.collider(terrain, Collider3DType::HEIGHTFIELD);

    const Entity crate = t.box(Vector3(1, 1, 1), Vector3(1.0f, 4.0f, 2.0f));
    Collider3D& c = t.collider(crate, Collider3DType::BOX, BodyType::DYNAMIC);
    c.width = 1; c.height = 1; c.depth = 1;

    runScene(t, 240);
    print("box-on-heightfield", t, crate);
    EXPECT_NEAR(t.transform(crate).position.y, 2.0f + 0.5f, 0.05f);
}

// The heightfield collider is the rendered surface on a moved, scaled terrain (an odd-sized
// 16-bit heightmap). At the collider's samples (one per texel, edge to edge) a ray cast down
// lands on MeshSystem::sampleTerrainSurface's height (the shader's texel-centre lookup) to
// Jolt's 8-bit-per-block height quantisation; anywhere else, within the resampling between the
// collider's grid and the texel-centre grid. It used to sit about a cell short, with no
// last-texel row and no entity scale.
TEST(ScenePhysics, HeightfieldMatchesTerrainSurface) {
    TestScene t;
    const float terrainSize = 40.0f;
    const float maxHeight = 6.0f;
    const Vector3 origin(3.0f, -1.0f, -2.0f);
    const Vector3 scale(1.5f, 0.75f, 1.25f);
    const Entity terrain = t.terrain(33, terrainSize, maxHeight, origin, [](float u, float v) {
        return 0.4f + 0.12f * std::sin(4.0f * u) + 0.1f * v * v;
    }, true);
    t.setScale(terrain, scale);
    t.collider(terrain, Collider3DType::HEIGHTFIELD);
    runScene(t, 0);

    TerrainComponent& component = t.scene.getComponent<TerrainComponent>(terrain);
    MeshSystem* meshSystem = t.scene.getSystem<MeshSystem>().get();
    // the collider's sample grid: one sample per texel of the 33-wide map, edge to edge
    const int samples = 33;
    const float spacing = terrainSize / float(samples - 1);
    float maxError = 0.0f;
    int hits = 0;
    for (int i = 0; i < 40; i++) {
        // 20 points on the collider's samples (edges included), then 20 anywhere
        const bool onSample = i < 20;
        const float localX = onSample ? -terrainSize * 0.5f + spacing * float((i * 7) % samples)
                                      : -terrainSize * 0.5f + terrainSize * std::fmod(0.05f + i * 0.618034f, 1.0f);
        const float localZ = onSample ? -terrainSize * 0.5f + spacing * float((i * 13 + (i == 19 ? 7 : 0)) % samples)
                                      : -terrainSize * 0.5f + terrainSize * ((i - 20) / 19.0f);
        float height = 0.0f;
        Vector3 normal;
        meshSystem->sampleTerrainSurface(component, localX, localZ, height, normal);
        const Vector3 world = origin + Vector3(localX * scale.x, height * scale.y, localZ * scale.z);

        const float inX = std::fmin(std::fmax(world.x, origin.x - terrainSize * 0.5f * scale.x + 1e-3f), origin.x + terrainSize * 0.5f * scale.x - 1e-3f);
        const float inZ = std::fmin(std::fmax(world.z, origin.z - terrainSize * 0.5f * scale.z + 1e-3f), origin.z + terrainSize * 0.5f * scale.z - 1e-3f);
        Ray ray(Vector3(inX, 20.0f, inZ), Vector3(0, -40.0f, 0));
        RayReturn hit = ray.intersects(&t.scene, RayFilter::BODY_3D);
        ASSERT_TRUE(hit.hit) << "point " << i;
        hits++;
        maxError = std::fmax(maxError, std::fabs(hit.point.y - world.y));
        EXPECT_NEAR(hit.point.y, world.y, onSample ? 2e-3f : 1e-2f) << "point " << i << " local (" << localX << ", " << localZ << ")";
    }
    EXPECT_EQ(hits, 40);

    // mirrored along x, the collider mirrors with the rendered surface
    t.setScale(terrain, Vector3(-scale.x, scale.y, scale.z));
    t.scene.getComponent<RigidbodyComponent>(terrain).needReloadBody = true;
    runScene(t, 1);
    for (int i = 0; i < 20; i++) {
        // on the collider's samples, across the terrain
        const float localX = -terrainSize * 0.5f + spacing * float(2 + i * 3 / 2);
        const float localZ = -terrainSize * 0.5f + spacing * 18.0f;
        float height = 0.0f;
        Vector3 normal;
        meshSystem->sampleTerrainSurface(component, localX, localZ, height, normal);
        const Vector3 world = origin + Vector3(-localX * scale.x, height * scale.y, localZ * scale.z);
        Ray ray(Vector3(world.x, 20.0f, world.z), Vector3(0, -40.0f, 0));
        RayReturn hit = ray.intersects(&t.scene, RayFilter::BODY_3D);
        ASSERT_TRUE(hit.hit) << "mirrored point " << i;
        EXPECT_NEAR(hit.point.y, world.y, 2e-3f) << "mirrored point " << i;
    }
    std::printf("[scene-physics] heightfield max error %.6f m\n", maxError);
}

// A model of three mesh nodes (the Dou port's iceberg FBX, #1041): the physics reads every node of
// a model source, so a new hull or mesh collider's default source skips the switched-off variants
namespace {

    struct VariantModel {
        Entity model = NULL_ENTITY;
        Entity nodes[3] = {NULL_ENTITY, NULL_ENTITY, NULL_ENTITY};
        Entity group = NULL_ENTITY;   // the third node's parent
    };

    // a 1 m cube at x = -3, a 2 m cube at x = 3 and, under a group, a 2 m cube at z = 6
    VariantModel variantModel(TestScene& t) {
        VariantModel v;
        v.model = t.entity();
        t.scene.addComponent<MeshComponent>(v.model, {});
        v.nodes[0] = t.box(Vector3(1, 1, 1), Vector3(-3, 0, 0), v.model);
        v.nodes[1] = t.box(Vector3(2, 2, 2), Vector3(3, 0, 0), v.model);
        v.group = t.entity(Vector3(0, 0, 0), v.model);
        v.nodes[2] = t.box(Vector3(2, 2, 2), Vector3(0, 0, 6), v.group);
        ModelComponent model;
        for (int i = 0; i < 3; i++) model.meshNodesMapping[i + 1] = v.nodes[i];
        t.scene.addComponent<ModelComponent>(v.model, model);
        t.resolve();
        return v;
    }

}

// One active node of three (one off itself, one under an off parent): the collider takes that
// node, and its hull and mass are the 1 m cube's alone
TEST(ColliderMeshSource, OneActiveNodeIsTheSource) {
    TestScene t;
    const VariantModel v = variantModel(t);
    t.scene.setEntityActive(v.nodes[1], false);
    t.scene.setEntityActive(v.group, false);

    const jasperengine::editor::ColliderMeshSource picked = jasperengine::editor::defaultColliderMeshSource(&t.scene, v.model);
    EXPECT_EQ(picked.source, v.nodes[0]);
    EXPECT_EQ(picked.meshes, 3u);
    EXPECT_EQ(picked.inactive, 2u);
    const std::string hint = jasperengine::editor::colliderMeshSourceHint(&t.scene, v.model, picked, "source");
    EXPECT_NE(hint.find("2 inactive mesh node(s)"), std::string::npos) << hint;
    EXPECT_NE(hint.find("set source"), std::string::npos) << hint;

    std::vector<Vector3> points;
    ASSERT_TRUE(JoltShapeBuilder::appendHullPoints(&t.scene, v.model, picked.source, points));
    ASSERT_FALSE(points.empty());
    Vector3 lo = points[0], hi = points[0];
    for (const Vector3& p : points) {
        lo = Vector3(std::fmin(lo.x, p.x), std::fmin(lo.y, p.y), std::fmin(lo.z, p.z));
        hi = Vector3(std::fmax(hi.x, p.x), std::fmax(hi.y, p.y), std::fmax(hi.z, p.z));
    }
    EXPECT_NEAR(lo.x, -3.5f, 1e-4f);
    EXPECT_NEAR(hi.x, -2.5f, 1e-4f);
    EXPECT_NEAR(hi.z, 0.5f, 1e-4f);

    Collider3D& hull = t.collider(v.model, Collider3DType::CONVEX_HULL, BodyType::DYNAMIC);
    hull.source = Collider3DSource::ENTITY_MESH;
    hull.sourceEntity = picked.source;
    PhysicsSystem::MassInfo3D info;
    ASSERT_TRUE(t.scene.getSystem<PhysicsSystem>()->computeMassProperties3D(v.model, t.scene.getComponent<RigidbodyComponent>(v.model), info));
    EXPECT_NEAR(info.mass, 1000.0f, 20.0f);   // 1 m3 at the default 1000 kg/m3
}

// Two active of three: no single node stands for the model, so it stays the source and the hint
// counts the inactive one; with none off, or all off, the model stays the source too
TEST(ColliderMeshSource, SeveralActiveNodesKeepTheModel) {
    TestScene t;
    const VariantModel v = variantModel(t);

    jasperengine::editor::ColliderMeshSource picked = jasperengine::editor::defaultColliderMeshSource(&t.scene, v.model);
    EXPECT_EQ(picked.source, v.model);
    EXPECT_EQ(picked.inactive, 0u);
    EXPECT_EQ(jasperengine::editor::colliderMeshSourceHint(&t.scene, v.model, picked, "source"), "");

    t.scene.setEntityActive(v.nodes[1], false);
    picked = jasperengine::editor::defaultColliderMeshSource(&t.scene, v.model);
    EXPECT_EQ(picked.source, v.model);
    EXPECT_EQ(picked.meshes, 3u);
    EXPECT_EQ(picked.inactive, 1u);
    const std::string hint = jasperengine::editor::colliderMeshSourceHint(&t.scene, v.model, picked, "source");
    EXPECT_NE(hint.find("1 inactive mesh node(s)"), std::string::npos) << hint;
    EXPECT_NE(hint.find("set source"), std::string::npos) << hint;

    t.scene.setEntityActive(v.nodes[0], false);
    t.scene.setEntityActive(v.group, false);
    picked = jasperengine::editor::defaultColliderMeshSource(&t.scene, v.model);
    EXPECT_EQ(picked.source, v.model);
    EXPECT_EQ(picked.inactive, 3u);
    EXPECT_NE(jasperengine::editor::colliderMeshSourceHint(&t.scene, v.model, picked, "source"), "");

    // a model off as a whole (a pooled object) counts its nodes as they are
    t.scene.setEntityActive(v.nodes[0], true);
    t.scene.setEntityActive(v.nodes[1], true);
    t.scene.setEntityActive(v.group, true);
    t.scene.setEntityActive(v.model, false);
    picked = jasperengine::editor::defaultColliderMeshSource(&t.scene, v.model);
    EXPECT_EQ(picked.source, v.model);
    EXPECT_EQ(picked.inactive, 0u);
}

#endif

}  // namespace JoltShapeBuilderTest_cpp
