// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The cooked scenes of a prebuilt player (docs/specs/S30-shipping.md AC4): every component's
// saved values (S08 tables) cooked by the editor (SceneCooker) and decoded by the runtime loader
// (CookedSceneLoader) come back equal, compared through the S08 encode of both. Random values
// for the table components; the AllComponents fixture's values for every component, codec ones
// (mesh, tilemap, terrain, particles, UI document, ...) included. RuntimeFields.Generated fails
// when the committed RuntimeFields.gen.inc is not what the editor's tables emit.

#include "support/EditorTestSupport.h"
#include "TempDir.h"
#include "LogCapture.h"
#include "reflect/ReflectTestSupport.h"

#include "Catalog.h"
#include "component/ActionComponent.h"
#include "component/AnimationPlayerComponent.h"
#include "component/ModelComponent.h"
#include "component/SpriteComponent.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "model/MeshAsset.h"
#include "subsystem/MeshSystem.h"
#include "component/AudioSourceComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/SkyboxComponent.h"
#include "component/SplineComponent.h"
#include "component/TerrainComponent.h"
#include "component/Transform.h"
#include "component/TweenComponent.h"
#include "component/GridComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "cook/RuntimeFieldsEmitter.h"
#include "cook/SceneCooker.h"
#include "cook/TileRulesCook.h"
#include "players/ModuleUsage.h"
#include "subsystem/TilemapSystem.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"
#include "log/Logger.h"
#include "object/sound/AudioSourceSlots.h"
#include "reflect/Reflect.h"
#include "serialization/CookedScene.h"
#include "serialization/SceneSettingsCodec.h"
#include "serialization/codecs/CustomCodecs.h"
#include "util/Angle.h"
#include "util/ProjectUtils.h"
#include "math/Ray.h"
#include "object/Primitive.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/TransformPropagation.h"

#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace cooked_scene_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;


    // Keys of a component's encode that a cooked scene does not carry over as they are, each
    // for a reason that holds in the Factory (Compile) path too
    const std::map<std::string, std::set<std::string>>& derivedKeys() {
        static const std::map<std::string, std::set<std::string>> keys = {
            // a build starts every action and audio source stopped; a saved Running, Paused or
            // Playing state is replayed through its triggers (the generated code of the Compile
            // path does the same): checkPlaybackState checks that instead
            {"action", {"state"}},
            {"audiosource", {"state"}},
        };
        return keys;
    }

    YAML::Node withoutDerived(const std::string& component, YAML::Node node) {
        auto it = derivedKeys().find(component);
        if (it == derivedKeys().end() || !node.IsMap()) return node;
        YAML::Node out(YAML::NodeType::Map);
        for (auto item = node.begin(); item != node.end(); ++item)
            if (!it->second.count(item->first.Scalar())) out[item->first] = item->second;
        return out;
    }

    std::string encodeOf(const reflect::ComponentDesc& desc, Scene* scene, Entity entity) {
        // a document's encode, as a .scene holds it (S29: the transform's world values are the
        // engine's to compute, in a cooked scene too)
        reflect::DocumentEncodeScope document;
        void* comp = desc.find(scene, entity);
        if (!comp) return "<missing>";
        reflect::EncodeContext ctx;
        ctx.registry = scene;
        ctx.entity = entity;
        ctx.signature = scene->getSignature(entity);
        YAML::Emitter out;
        out << withoutDerived(desc.key, reflect::encode(desc, comp, ctx));
        return out.c_str();
    }

    DecodedScene emptyScene() {
        return decodeSceneText("formatVersion: 1\nid: 4242\nname: Cooked\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\n"
                               "mainCamera: 0\nentities: []\n",
                               "Cooked.scene");
    }

    // cooks `entities` of `from` and loads the bytes into a fresh scene
    bool roundTrip(Scene* from, const std::vector<Entity>& entities, DecodedScene& to, std::string& error) {
        const std::vector<uint8_t> bytes = editor::cook::SceneCooker::cookScene(from, 4242, entities, NULL_ENTITY, SceneResources{});
        to = emptyScene();
        return CookedSceneLoader::loadScene(to.scene->scene, std::span<const uint8_t>(bytes.data(), bytes.size()), &error);
    }

    // what a saved playback state became after the load (ComponentHooks.cpp afterAction /
    // afterAudioSource): stopped, with the triggers that start (and pause) it
    void checkPlaybackState(const reflect::ComponentDesc& desc, Scene* source, Scene* loaded, Entity entity) {
        if (desc.type == ComponentType::ActionComponent) {
            const ActionComponent& before = source->getComponent<ActionComponent>(entity);
            const ActionComponent& after = loaded->getComponent<ActionComponent>(entity);
            EXPECT_EQ(after.state, ActionComponent().state);
            EXPECT_EQ(after.startTrigger, before.state != ActionState::Stopped) << "action state " << static_cast<int>(before.state);
            EXPECT_EQ(after.pauseTrigger, before.state == ActionState::Paused) << "action state " << static_cast<int>(before.state);
        } else if (desc.type == ComponentType::AudioSourceComponent) {
            const AudioSourceComponent& before = source->getComponent<AudioSourceComponent>(entity);
            const AudioSourceComponent& after = loaded->getComponent<AudioSourceComponent>(entity);
            EXPECT_EQ(after.state, AudioSourceState::Stopped);
            EXPECT_EQ(after.startTrigger, before.state == AudioSourceState::Playing) << "audio state " << static_cast<int>(before.state);
        }
    }

    // the component types whose tables the random values fill (a codec component's state is more
    // than its table: the fixture's values cover those)
    bool randomizable(const reflect::ComponentDesc& desc) {
        return desc.codec == nullptr && desc.type != ComponentType::Transform;
    }

}

namespace cooked_scene_test {

using namespace cooked_scene_test;

TEST(CookedScene, RoundTripEveryComponent) {
    constexpr int SAMPLES = 4;
    OwnedFramebuffers owned;
    size_t checked = 0;
    for (const reflect::ComponentDesc* desc : reflect::all()) {
        if (!randomizable(*desc)) continue;
        for (int sample = 0; sample < SAMPLES; sample++) {
            DecodedScene source = emptyScene();
            Scene* scene = source.scene->scene;
            const Entity entity = scene->createEntity();
            ASSERT_NE(entity, NULL_ENTITY);
            ProjectUtils::addEntityComponent(scene, entity, desc->type, source.scene->entities, YAML::Node());
            void* comp = desc->find(scene, entity);
            ASSERT_NE(comp, nullptr) << desc->cppName;
            RandomValues random(9001u * static_cast<uint32_t>(desc->type) + static_cast<uint32_t>(sample), true);
            random.withoutReferences();
            random.fillStruct(desc->body, comp);
            // what a scene load leaves (the component a cook sees): the invariants its decode keeps
            // (a spline's unit up axis and non-negative radii)
            if (desc->postDecode) desc->postDecode(comp, reflect::DecodeContext{.registry = scene, .entity = entity});
            // and the load's Audio Source slot repair: a random slot on a root is no slot (S97 REQ-29)
            AudioSourceSlots::repair(scene);

            DecodedScene loaded;
            std::string error;
            ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << desc->cppName << " sample " << sample << ": " << error;
            ASSERT_TRUE(loaded.scene->scene->isEntityCreated(entity)) << desc->cppName;
            EXPECT_EQ(encodeOf(*desc, loaded.scene->scene, entity), encodeOf(*desc, scene, entity))
                << desc->cppName << " sample " << sample;
            checkPlaybackState(*desc, scene, loaded.scene->scene, entity);
            checked++;
        }
    }
    EXPECT_GT(checked, 0u);
}

TEST(CookedScene, RoundTripAllComponentsFixture) {
    const fs::path fixture = fs::path(JASPER_TEST_REPO_DIR) / "tools" / "fixtures" / "reflection-parity" / "AllComponents.scene";
    DecodedScene source = decodeSceneFile(fixture);
    Scene* scene = source.scene->scene;
    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, source.scene->entities, loaded, error)) << error;
    std::set<ComponentType> covered;
    for (Entity entity : source.scene->entities) {
        ASSERT_TRUE(loaded.scene->scene->isEntityCreated(entity)) << "entity " << entity;
        EXPECT_EQ(loaded.scene->scene->getEntityName(entity), scene->getEntityName(entity));
        for (ComponentType type : Catalog::findComponents(scene, entity)) {
            const reflect::ComponentDesc* desc = reflect::find(type);
            ASSERT_NE(desc, nullptr);
            EXPECT_EQ(encodeOf(*desc, loaded.scene->scene, entity), encodeOf(*desc, scene, entity)) << desc->cppName;
            covered.insert(type);
        }
    }
    EXPECT_EQ(covered.size(), static_cast<size_t>(LAST_COMPONENT_TYPE) + 1) << "the fixture misses a component type";
}

// a spline's curve is read through SplineData's editable accessors (S18 cppPath fields): the
// knots and settings arrive, and the load bumps the version so the cache and consumers rebuild
TEST(CookedScene, SplineCurveThroughAccessors) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity entity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, entity, ComponentType::SplineComponent, source.scene->entities, YAML::Node());
    SplineComponent& spline = scene->getComponent<SplineComponent>(entity);
    spline.spline.editableType() = spline::SplineType::CubicBezier;
    spline.spline.editableClosed() = true;
    spline.spline.editableUpAxis() = Vector3(0.0f, 0.0f, 1.0f);
    spline.spline.editableKnots() = {{Vector3(0.0f, 0.0f, 0.0f)}, {Vector3(10.0f, 1.0f, 5.0f), Vector3(-2.0f, 0.0f, 0.0f), Vector3(2.0f, 0.0f, 0.0f), 4.5f, 12.0f},
                                     {Vector3(3.0f, 0.0f, -4.0f)}};
    spline.spline.markDirty();

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << error;
    const SplineComponent& after = loaded.scene->scene->getComponent<SplineComponent>(entity);
    EXPECT_EQ(after.spline.type(), spline::SplineType::CubicBezier);
    EXPECT_TRUE(after.spline.closed());
    ASSERT_EQ(after.spline.knots().size(), 3u);
    EXPECT_EQ(after.spline.knots()[1].position, Vector3(10.0f, 1.0f, 5.0f));
    EXPECT_EQ(after.spline.knots()[1].tangentOut, Vector3(2.0f, 0.0f, 0.0f));
    EXPECT_FLOAT_EQ(after.spline.knots()[1].radius, 4.5f);
    EXPECT_FLOAT_EQ(after.spline.knots()[1].rollDeg, 12.0f);
    EXPECT_EQ(after.spline.upAxis(), Vector3(0.0f, 0.0f, 1.0f));
    EXPECT_GT(after.spline.version(), SplineComponent().spline.version()) << "the load must mark the curve dirty";
}

// The default sky of a new 3D scene is six images the editor holds in memory (the Compile path's
// generated code embeds them); a prebuilt player only reads files, so its cooked Skybox names the
// files the build ships (SceneCooker::defaultSkyFiles), or the player has a cube texture with no
// face ("Texture is missing texture for face 0" and no sky: the upgrade test's prebuilt player of
// an origin/main 3D scene)
// T5 AC39: the cooked path carries the Terrain's foliage fields, the prototypes' struct among them
TEST(CookedScene, TerrainFoliageRoundTrip) {
    OwnedFramebuffers owned;
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity entity = scene->createEntity();
    TerrainComponent terrain;
    terrain.treeDistance = 321.0f;
    terrain.billboardStart = 44.0f;
    terrain.maxMeshTrees = 77;
    terrain.windBending = 0.75f;
    terrain.treeData = AssetRef("terrain/island.jetrees");
    TerrainTreePrototype prototype;
    prototype.id = 5;
    prototype.collision = TerrainTreeCollision::Capsule;
    prototype.collisionRadius = 0.75f;
    prototype.navObstacle = true;
    prototype.impostorViews = 8;
    terrain.treePrototypes.push_back(prototype);
    TerrainFoliageLayer layer;
    layer.windBend = 0.5f;
    layer.minDrawDistance = 9.0f;
    terrain.foliageLayers.push_back(layer);
    scene->addComponent<TerrainComponent>(entity, terrain);

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << error;
    const TerrainComponent& back = loaded.scene->scene->getComponent<TerrainComponent>(entity);
    EXPECT_FLOAT_EQ(back.treeDistance, 321.0f);
    EXPECT_FLOAT_EQ(back.billboardStart, 44.0f);
    EXPECT_EQ(back.maxMeshTrees, 77);
    EXPECT_FLOAT_EQ(back.windBending, 0.75f);
    EXPECT_EQ(back.treeData.str(), "terrain/island.jetrees");
    ASSERT_EQ(back.treePrototypes.size(), 1u);
    EXPECT_EQ(back.treePrototypes[0].id, 5u);
    EXPECT_EQ(back.treePrototypes[0].collision, TerrainTreeCollision::Capsule);
    EXPECT_FLOAT_EQ(back.treePrototypes[0].collisionRadius, 0.75f);
    EXPECT_TRUE(back.treePrototypes[0].navObstacle);
    EXPECT_EQ(back.treePrototypes[0].impostorViews, 8);
    ASSERT_EQ(back.foliageLayers.size(), 1u);
    EXPECT_FLOAT_EQ(back.foliageLayers[0].minDrawDistance, 9.0f);
}

TEST(CookedScene, DefaultSkyShipsItsFaces) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity entity = scene->createEntity();
    ASSERT_NE(entity, NULL_ENTITY);
    ProjectUtils::addEntityComponent(scene, entity, ComponentType::SkyboxComponent, source.scene->entities, YAML::Node());
    ProjectUtils::setDefaultSkyTexture(scene->getComponent<SkyboxComponent>(entity).texture);

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << error;
    const Texture& texture = loaded.scene->scene->getComponent<SkyboxComponent>(entity).texture;
    ASSERT_EQ(texture.getNumFaces(), 6u);
    std::set<std::string> shipped;
    for (const editor::cook::CookedFileBytes& file : editor::cook::SceneCooker::defaultSkyFiles()) {
        ASSERT_GT(file.bytes.size(), 8u) << file.relativePath;
        EXPECT_EQ(std::string(file.bytes.begin(), file.bytes.begin() + 4), "\x89PNG") << file.relativePath;
        shipped.insert(file.relativePath);
    }
    for (size_t f = 0; f < 6; f++) {
        const std::string path = texture.getPath(f);
        ASSERT_FALSE(path.empty()) << "face " << f << " names no file";
        EXPECT_TRUE(shipped.count("assets/" + path)) << path << " is not shipped";
    }
}

// A body's colliders keep what their scene codec saves beside the reflected fields (the hooks of
// ComponentHooks.cpp): a 2D polygon's vertex count (a player's vertex array holds its maximum, so
// with no count a polygon fell back to the box of pointA and pointB: the upgrade test's prebuilt
// player let its balls fall through the ground), a 2D collider's collision filter, and a 3D
// body's allowed degrees of freedom and a mesh collider's indices
TEST(CookedScene, RigidBodiesKeepTheirColliders) {
    const char* text = R"(formatVersion: 1
id: 4242
name: Bodies
scene:
  backgroundColor: [0, 0, 0, 1]
sceneType: scene_3d
mainCamera: 0
entities:
  - type: Entity
    entity: 1001
    name: Ground
    components:
      transform:
        position: [30, 20, 0]
      rigidbody2d:
        enabled: true
        type: static
        numColliders: 2
        colliders:
          - type: polygon
            pointA: [450, 20]
            pointB: [0, 0]
            friction: 0.4
            contactEvents: true
            categoryBits: 6
            maskBits: 3
            groupIndex: -2
            vertices: [[0, 0], [900, 0], [900, 40], [0, 40]]
          - type: chain
            loop: true
            categoryBits: 8
            maskBits: 65533
            groupIndex: 5
            vertices: [[0, 0], [10, 0], [10, 10], [0, 10], [-5, 5]]
  - type: Entity
    entity: 1002
    name: Rock
    components:
      transform:
        position: [0, 1, 0]
      rigidbody:
        enabled: true
        type: dynamic
        allowedDOFs:
          translationX: true
          translationY: true
          translationZ: false
          rotationX: false
          rotationY: true
          rotationZ: false
        numColliders: 1
        colliders:
          - type: mesh
            source: raw_mesh
            vertices: [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]]
            indices: [0, 1, 2, 0, 2, 3, 0, 3, 1, 1, 3, 2]
)";
    DecodedScene source = decodeSceneText(text, "Bodies.scene");
    Scene* scene = source.scene->scene;
    ASSERT_EQ(source.scene->entities.size(), 2u);
    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, source.scene->entities, loaded, error)) << error;
    for (ComponentType type : {ComponentType::Rigidbody2DComponent, ComponentType::RigidbodyComponent}) {
        const reflect::ComponentDesc* desc = reflect::find(type);
        ASSERT_NE(desc, nullptr);
        for (Entity entity : source.scene->entities) {
            if (!desc->find(scene, entity)) continue;
            EXPECT_EQ(encodeOf(*desc, loaded.scene->scene, entity), encodeOf(*desc, scene, entity)) << desc->cppName;
        }
    }
    const Collider2D& polygon = loaded.scene->scene->getComponent<Rigidbody2DComponent>(source.scene->entities[0]).colliders[0];
    EXPECT_EQ(polygon.points.size(), 4u);
    EXPECT_EQ(polygon.groupIndex, -2);
}

#ifdef JASPERENGINE_PHYSICS_3D
// #1040's shape: Rigidbodies on the roots of Prefab instances nested in another instance, each
// with a convex hull read from a model node's mesh below it. A prebuilt player makes a scene's
// bodies for its scripts as soon as the cooked scene is loaded, before any frame computed a
// world value (GameRunner: CookedSceneLoader::loadScene, then ScriptRuntime::awakeScene ->
// PhysicsSystem::loadForScripts). The cooked file holds the instances flattened (GameObjects and
// their parents, no prefab data), so the nesting is the moved, turned and scaled parents. Every
// hull is where its mesh is drawn, none at the world origin; the editor's Play decodes the scene
// with its world values computed and never showed it.
TEST(CookedScene, ChildMeshHullsAreWhereTheMeshesAre) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    std::vector<Entity> entities;
    auto object = [&](const Vector3& position, float yaw, const Vector3& scale, Entity parent) {
        const Entity entity = scene->createUserEntity();
        scene->addComponent<Transform>(entity, Transform());
        if (parent != NULL_ENTITY) scene->addEntityChild(parent, entity, false);
        Transform& transform = scene->getComponent<Transform>(entity);
        transform.position = position;
        transform.rotation = Quaternion(Angle::radToDefault(yaw), Vector3(0, 1, 0));
        transform.scale = scale;
        transform.needUpdate = true;
        entities.push_back(entity);
        return entity;
    };
    // two instances of the outer prefab, the second one turned and scaled, each holding three
    // nested instances
    struct Body {
        Entity root;
        Entity node;
    };
    std::vector<Body> bodies;
    // an instance's root, its model's GameObject and the node holding the mesh
    auto instance = [&](const Vector3& position, float yaw, Entity parent, BodyType type) {
        const Entity root = object(position, yaw, Vector3(1, 1, 1), parent);
        const Entity model = object(Vector3(0, 0, 0), 0.0f, Vector3(1, 1, 1), root);
        const Entity node = object(Vector3(1.5f, 0.5f, 0), 0.0f, Vector3(1, 2, 1), model);
        scene->addComponent<MeshComponent>(node, MeshComponent());
        Primitive(scene, node).createBox(1, 1, 1);
        RigidbodyComponent body;
        body.type = type;
        body.gravityFactor = 0.0f;
        Collider3D hull;
        hull.type = Collider3DType::CONVEX_HULL;
        hull.source = Collider3DSource::ENTITY_MESH;
        hull.sourceEntity = node;
        body.colliders.push_back(hull);
        scene->addComponent<RigidbodyComponent>(root, body);
        bodies.push_back({root, node});
    };
    const BodyType types[] = {BodyType::KINEMATIC, BodyType::STATIC, BodyType::DYNAMIC};
    for (int outerIndex = 0; outerIndex < 2; outerIndex++) {
        const Entity outer = object(Vector3(-30.0f + 60.0f * outerIndex, 2, 12), 0.6f * outerIndex,
                                    outerIndex ? Vector3(2, 2, 2) : Vector3(1, 1, 1), NULL_ENTITY);
        for (int i = 0; i < 3; i++) {
            instance(Vector3(6.0f - 8.0f * i, 1, -4), -0.9f + 0.5f * i, outer, types[i]);
        }
    }
    // and one placed in the scene itself
    instance(Vector3(8, 1, -25), 0.3f, NULL_ENTITY, BodyType::KINEMATIC);

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, entities, loaded, error)) << error;
    Scene* player = loaded.scene->scene;
    player->getSystem<PhysicsSystem>()->loadForScripts();

    // where the source scene draws them
    updateWorldTransforms(*scene);
    for (const Body& body : bodies) {
        ASSERT_TRUE(player->findComponent<RigidbodyComponent>(body.root));
        // the top of the drawn box (turned about y only: its top face is level)
        const Vector3 top = scene->getComponent<Transform>(body.node).modelMatrix * Vector3(0, 0.5f, 0);
        RayReturn hit = Ray(Vector3(top.x, top.y + 20.0f, top.z), Vector3(0, -40.0f, 0)).intersects(player, RayFilter::BODY_3D);
        EXPECT_TRUE(hit.hit) << "body " << body.root;
        if (hit.hit) {
            EXPECT_EQ(hit.body, body.root);
            EXPECT_NEAR(hit.point.y, top.y, 0.02f) << "body " << body.root;
        }
    }
    RayReturn origin = Ray(Vector3(0, 20.0f, 0), Vector3(0, -40.0f, 0)).intersects(player, RayFilter::BODY_3D);
    EXPECT_FALSE(origin.hit) << "a hull at (" << origin.point.x << ", " << origin.point.y << ", " << origin.point.z << ") of body " << origin.body;
}
#endif

// A prebuilt player keeps the scene's hierarchy: a child stays under its parent with its local
// pose (S96 AC-32: a Wheel Collider finds its car's Rigidbody through it)
TEST(CookedScene, SceneKeepsItsHierarchy) {
    const char* text = R"(formatVersion: 1
id: 4242
name: Hierarchy
scene:
  backgroundColor: [0, 0, 0, 1]
sceneType: scene_3d
mainCamera: 0
entities:
  - type: Entity
    entity: 1001
    name: Car
    components:
      transform:
        position: [0, 1, 0]
    children:
      - type: Entity
        entity: 1002
        name: Axle
        components:
          transform:
            position: [0, -0.25, 1.3]
        children:
          - type: Entity
            entity: 1003
            name: Wheel
            components:
              transform:
                position: [-0.8, 0, 0]
  - type: Entity
    entity: 1004
    name: Floor
    components:
      transform:
        position: [0, -0.5, 0]
)";
    DecodedScene source = decodeSceneText(text, "Hierarchy.scene");
    Scene* scene = source.scene->scene;
    ASSERT_EQ(source.scene->entities.size(), 4u);
    const Entity car = source.scene->entities[0], axle = source.scene->entities[1], wheel = source.scene->entities[2],
                 floor = source.scene->entities[3];
    ASSERT_EQ(scene->getComponent<Transform>(wheel).parent, axle);
    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, source.scene->entities, loaded, error)) << error;
    Scene* game = loaded.scene->scene;
    EXPECT_EQ(game->getComponent<Transform>(car).parent, NULL_ENTITY);
    EXPECT_EQ(game->getComponent<Transform>(axle).parent, car);
    EXPECT_EQ(game->getComponent<Transform>(wheel).parent, axle);
    EXPECT_EQ(game->getComponent<Transform>(floor).parent, NULL_ENTITY);
    EXPECT_EQ(game->getComponent<Transform>(wheel).position, Vector3(-0.8f, 0.0f, 0.0f));
    // parents before their children in the Transform array, as the runtime keeps them
    auto transforms = game->getComponentArray<Transform>();
    EXPECT_LT(transforms->getIndex(car), transforms->getIndex(axle));
    EXPECT_LT(transforms->getIndex(axle), transforms->getIndex(wheel));
}

// The hierarchy record is read from a 1.6 file only (an older minor's records after the resources are
// not it), and a link naming a GameObject the file did not make, or closing a loop, fails the load
// as corrupt rather than reaching the registry, which checks neither. Red before the minor gate: the
// 1.5 file got the link, and both corrupt files loaded
TEST(CookedScene, HierarchyNeedsItsMinorAndTheScenesGameObjects) {
    using namespace jasperengine::cook;
    const char* text = R"(formatVersion: 1
id: 4242
name: Hierarchy
scene:
  backgroundColor: [0, 0, 0, 1]
sceneType: scene_3d
mainCamera: 0
entities:
  - type: Entity
    entity: 1001
    name: Car
    components:
      transform: {}
    children:
      - type: Entity
        entity: 1002
        name: Axle
        components:
          transform: {}
        children:
          - type: Entity
            entity: 1003
            name: Wheel
            components:
              transform: {}
)";
    DecodedScene source = decodeSceneText(text, "Hierarchy.scene");
    ASSERT_EQ(source.scene->entities.size(), 3u);
    const std::vector<uint8_t> bytes =
        editor::cook::SceneCooker::cookScene(source.scene->scene, 4242, source.scene->entities, NULL_ENTITY, SceneResources{});
    // the body ends with the hierarchy record: 2 links, (1002 under 1001) then (1003 under 1002), each
    // GameObject a 2-byte varint
    uint64_t stringsOffset = 0;
    for (int i = 0; i < 8; i++) stringsOffset |= uint64_t(bytes[20 + i]) << (8 * i);
    const size_t links = static_cast<size_t>(stringsOffset) - 9;
    auto varintAt = [&](const std::vector<uint8_t>& in, size_t at) { return uint32_t(in[at] & 0x7F) | uint32_t(in[at + 1]) << 7; };
    ASSERT_EQ(bytes[links], 2u);
    ASSERT_EQ(varintAt(bytes, links + 1), 1002u);
    ASSERT_EQ(varintAt(bytes, links + 3), 1001u);
    ASSERT_EQ(varintAt(bytes, links + 7), 1002u);
    auto withFirstParent = [&](uint32_t parent) {
        std::vector<uint8_t> out = bytes;
        out[links + 3] = static_cast<uint8_t>((parent & 0x7F) | 0x80);
        out[links + 4] = static_cast<uint8_t>(parent >> 7);
        return out;
    };
    // a scene of its own for each load (a DecodedScene assigned over keeps the old one's Scene)
    auto load = [](const std::vector<uint8_t>& in, DecodedScene& to, std::string& error) {
        return CookedSceneLoader::loadScene(to.scene->scene, std::span<const uint8_t>(in.data(), in.size()), &error);
    };

    std::vector<uint8_t> v15 = bytes;
    v15[6] = 5;
    v15[7] = 0;
    DecodedScene older = emptyScene();
    std::string error;
    ASSERT_TRUE(load(v15, older, error)) << error;
    EXPECT_EQ(older.scene->scene->getComponent<Transform>(1002).parent, NULL_ENTITY) << "a 1.5 file has no hierarchy record";
    EXPECT_EQ(older.scene->scene->getComponent<Transform>(1003).parent, NULL_ENTITY);

    DecodedScene unknown = emptyScene();
    EXPECT_FALSE(load(withFirstParent(1009), unknown, error)) << "1009 is no GameObject of the file";
    EXPECT_NE(error.find("corrupt scene hierarchy"), std::string::npos) << error;

    DecodedScene loop = emptyScene();
    error.clear();
    EXPECT_FALSE(load(withFirstParent(1003), loop, error)) << "1002 under 1003 under 1002";
    EXPECT_NE(error.find("makes a loop"), std::string::npos) << error;

    DecodedScene loaded = emptyScene();
    error.clear();
    ASSERT_TRUE(load(bytes, loaded, error)) << error;
    EXPECT_EQ(loaded.scene->scene->getComponent<Transform>(1003).parent, 1002u);
}

// S27: a Tween eased along its curve keeps the curve whole in a cooked scene (keys, tangent
// modes, wraps), and a curve cooked before the modes (keys only) reads as clamp, free tangents
TEST(CookedScene, TweenCurveKeepsModesAndWraps) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity entity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, entity, ComponentType::TweenComponent, source.scene->entities, YAML::Node());
    TweenComponent& tween = scene->getComponent<TweenComponent>(entity);
    tween.function = EaseType::CURVE;
    tween.curve = Curve({CurveKey{0.0f, 0.0f, 0.0f, 0.0f}, CurveKey{0.5f, 1.0f, 0.0f, INFINITY}, CurveKey{1.0f, 0.25f, 2.0f, 2.0f}});
    tween.curve.keys[0].setBothModes(CurveTangentMode::ClampedAuto);
    tween.curve.keys[1].setInMode(CurveTangentMode::Linear);
    tween.curve.keys[1].setOutMode(CurveTangentMode::Constant);
    tween.curve.keys[1].setBroken(true);
    tween.curve.preWrapMode = CurveWrapMode::PingPong;
    tween.curve.postWrapMode = CurveWrapMode::LoopWithOffset;

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << error;
    const TweenComponent& after = loaded.scene->scene->getComponent<TweenComponent>(entity);
    EXPECT_EQ(after.function.getType(), EaseType::CURVE);
    EXPECT_EQ(after.curve, tween.curve);

    // the keys alone, as a cook before S27 wrote them
    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::Codec<std::vector<CurveKey>>::write(w, tween.curve.keys);
    const std::vector<std::string> names;
    jasperengine::cook::Reader r(std::span<const uint8_t>(w.data().data(), w.data().size()), names, [](uint32_t id) { return static_cast<Entity>(id); });
    Curve old;
    jasperengine::cook::Codec<Curve>::read(r, old);
    ASSERT_EQ(old.keys.size(), 3u);
    EXPECT_EQ(old.keys[1].value, 1.0f);
    EXPECT_EQ(old.keys[1].mode, 0u);
    EXPECT_EQ(old.postWrapMode, CurveWrapMode::Clamp);
}

// S43: a material's Palette Swap bindings survive a cook (a prebuilt player draws the swap)
// S94's values a scene ships as data since S98 (the per-scene C++ that set them is gone): Blend Mode
// Custom's factors, the Mesh's and a submesh's Property Overrides, Sprite Flip X and Size, Preserve
// Hierarchy and the Animation Player's Apply Root Motion and Legacy Root Drift survive the cook
TEST(CookedScene, S94ValuesShipAsData) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity meshEntity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, meshEntity, ComponentType::MeshComponent, source.scene->entities, YAML::Node());
    MeshComponent& mesh = scene->getComponent<MeshComponent>(meshEntity);
    mesh.numSubmeshes = 1;
    Material& material = mesh.submeshes[0].material;
    material.blendMode = MaterialBlendMode::CUSTOM;
    material.blendSrc = MaterialBlendFactor::DST_COLOR;
    material.blendDst = MaterialBlendFactor::SRC_COLOR;
    material.blendOp = MaterialBlendOp::REVERSE_SUBTRACT;
    mesh.propertyOverrides.edit().values = {{"baseColor", Vector4(1.0f, 0.0f, 0.0f, 1.0f)}};
    mesh.submeshes[0].propertyOverrides.edit().values = {{"speed", Vector4(2.0f, 0.0f, 0.0f, 0.0f)}};

    const Entity spriteEntity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, spriteEntity, ComponentType::SpriteComponent, source.scene->entities, YAML::Node());
    scene->getComponent<SpriteComponent>(spriteEntity).flipX = true;
    scene->getComponent<SpriteComponent>(spriteEntity).size = Vector2(2.0f, 3.0f);

    const Entity playerEntity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, playerEntity, ComponentType::AnimationPlayerComponent, source.scene->entities, YAML::Node());
    scene->getComponent<AnimationPlayerComponent>(playerEntity).legacyRootDrift = true;
    ProjectUtils::addEntityComponent(scene, playerEntity, ComponentType::ModelComponent, source.scene->entities, YAML::Node());
    scene->getComponent<ModelComponent>(playerEntity).preserveHierarchy = true;
    const Entity rootMotionEntity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, rootMotionEntity, ComponentType::AnimationPlayerComponent, source.scene->entities, YAML::Node());
    scene->getComponent<AnimationPlayerComponent>(rootMotionEntity).applyRootMotion = true;

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {meshEntity, spriteEntity, playerEntity, rootMotionEntity}, loaded, error)) << error;
    Scene* after = loaded.scene->scene;
    const MeshComponent& cookedMesh = after->getComponent<MeshComponent>(meshEntity);
    ASSERT_GE(cookedMesh.numSubmeshes, 1u);
    EXPECT_EQ(cookedMesh.submeshes[0].material.blendMode, MaterialBlendMode::CUSTOM);
    EXPECT_TRUE(cookedMesh.submeshes[0].material.getBlendFactors() == material.getBlendFactors());
    ASSERT_EQ(cookedMesh.propertyOverrides->values.size(), 1u);
    EXPECT_EQ(cookedMesh.propertyOverrides->values[0].first, "baseColor");
    ASSERT_EQ(cookedMesh.submeshes[0].propertyOverrides->values.size(), 1u);
    EXPECT_FLOAT_EQ(cookedMesh.submeshes[0].propertyOverrides->values[0].second.x, 2.0f);
    EXPECT_TRUE(after->getComponent<SpriteComponent>(spriteEntity).flipX);
    EXPECT_FLOAT_EQ(after->getComponent<SpriteComponent>(spriteEntity).size.y, 3.0f);
    EXPECT_TRUE(after->getComponent<AnimationPlayerComponent>(playerEntity).legacyRootDrift);
    EXPECT_FALSE(after->getComponent<AnimationPlayerComponent>(playerEntity).applyRootMotion);
    EXPECT_TRUE(after->getComponent<ModelComponent>(playerEntity).preserveHierarchy);
    EXPECT_TRUE(after->getComponent<AnimationPlayerComponent>(rootMotionEntity).applyRootMotion);
    EXPECT_FALSE(after->getComponent<AnimationPlayerComponent>(rootMotionEntity).legacyRootDrift);
}

TEST(CookedScene, MaterialKeepsPaletteBindings) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity entity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, entity, ComponentType::MeshComponent, source.scene->entities, YAML::Node());
    MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
    mesh.numSubmeshes = 1;
    jasperengine::pixelart::PaletteBinding binding;
    binding.source = AssetRef("Palettes/hero.palette", Guid::parse("0123456789abcdef0123456789abcdef"));
    binding.targets.push_back(jasperengine::pixelart::PaletteTarget::parse("Palettes/enemy.palette#Night"));
    binding.targets.push_back(jasperengine::pixelart::PaletteTarget::parse("Palettes/gray.palette"));
    binding.useVariants = false;
    mesh.submeshes[0].material.shaderPalettes.edit().push_back({"u_palette", binding});
    mesh.submeshes[0].material.shaderFeatures = {"PALETTE_SWAP"};

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << error;
    const MeshComponent& after = loaded.scene->scene->getComponent<MeshComponent>(entity);
    ASSERT_GE(after.numSubmeshes, 1u);
    const jasperengine::pixelart::ShaderPalettes& palettes = after.submeshes[0].material.shaderPalettes.get();
    ASSERT_EQ(palettes.size(), 1u);
    EXPECT_EQ(palettes[0].first, "u_palette");
    EXPECT_EQ(palettes[0].second, binding);
    EXPECT_EQ(palettes[0].second.source.guid.str(), "0123456789abcdef0123456789abcdef");
    EXPECT_EQ(after.submeshes[0].material, mesh.submeshes[0].material);
}

// #592: Tiling and Offset ship in the cooked scene; a material at the defaults reads none back
// (the out-of-line value's flag: nothing allocated)
TEST(CookedScene, MaterialKeepsItsTilingAndOffsetAndAllocatesNoneAtTheDefaults) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity tiled = scene->createEntity();
    const Entity plain = scene->createEntity();
    for (Entity entity : {tiled, plain}) {
        ProjectUtils::addEntityComponent(scene, entity, ComponentType::MeshComponent, source.scene->entities, YAML::Node());
        scene->getComponent<MeshComponent>(entity).numSubmeshes = 1;
    }
    MaterialUvTransform& uv = scene->getComponent<MeshComponent>(tiled).submeshes[0].material.uvTransform.edit();
    uv.scale = Vector2(4.0f, 2.0f);
    uv.offset = Vector2(0.25f, -0.5f);

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {tiled, plain}, loaded, error)) << error;
    const Material& after = loaded.scene->scene->getComponent<MeshComponent>(tiled).submeshes[0].material;
    ASSERT_TRUE(after.uvTransform.isSet());
    EXPECT_EQ(after.uvTransform->scale, Vector2(4.0f, 2.0f));
    EXPECT_EQ(after.uvTransform->offset, Vector2(0.25f, -0.5f));
    EXPECT_FALSE(loaded.scene->scene->getComponent<MeshComponent>(plain).submeshes[0].material.uvTransform.isSet());
}

// V1 R70: the Lit's Vertex Color section ships in the cooked scene, which every build reads
// (S98: Compile builds too, where Factory wrote it as C++ before)
TEST(CookedScene, MaterialKeepsItsVertexColorSection) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity entity = scene->createEntity();
    ProjectUtils::addEntityComponent(scene, entity, ComponentType::MeshComponent, source.scene->entities, YAML::Node());
    MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
    mesh.numSubmeshes = 1;
    MaterialPbrExtensions::VertexColor& vertexColor = mesh.submeshes[0].material.pbr.edit().vertexColor;
    vertexColor.use = VertexColorUse::MASKS;
    vertexColor.alphaOpacity = false;
    vertexColor.r = VertexColorTarget::ROUGHNESS_MULTIPLY;
    vertexColor.g = VertexColorTarget::EMISSION;
    vertexColor.a = VertexColorTarget::OPACITY;

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {entity}, loaded, error)) << error;
    const MeshComponent& after = loaded.scene->scene->getComponent<MeshComponent>(entity);
    ASSERT_GE(after.numSubmeshes, 1u);
    const MaterialPbrExtensions::VertexColor& read = after.submeshes[0].material.pbr->vertexColor;
    EXPECT_EQ(read.use, VertexColorUse::MASKS);
    EXPECT_FALSE(read.alphaOpacity);
    EXPECT_EQ(read.r, VertexColorTarget::ROUGHNESS_MULTIPLY);
    EXPECT_EQ(read.g, VertexColorTarget::EMISSION);
    EXPECT_EQ(read.b, VertexColorTarget::NONE);
    EXPECT_EQ(read.a, VertexColorTarget::OPACITY);
}

namespace {
    // the bytes format 1.4 appends to a scene's settings (its planar reflections)
    size_t planarReflectionTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.u8(static_cast<uint8_t>(scene.getPlanarReflectionResolution()));
        tail.u32(scene.getPlanarReflectionLayers());
        tail.boolean(scene.getPlanarReflectionShadows());
        tail.f32(scene.getPlanarReflectionFarClip());
        tail.f32(scene.getPlanarReflectionClipOffset());
        tail.svarint(scene.getMaxPlanarReflections());
        return tail.data().size();
    }

    // the bytes format 1.5 appends after them (the Water Wakes' map)
    size_t waterWakeTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.u8(static_cast<uint8_t>(scene.getWaterWakeResolution()));
        tail.f32(scene.getWaterWakeArea());
        tail.f32(scene.getWaterWakeFade());
        return tail.data().size();
    }

    // the bytes format 1.6 appends after them (the Box2D sub-steps and the physics world
    // settings, a record per field and a 0 ending them)
    size_t physicsWorldTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.svarint(scene.getPhysics2DSubSteps());
        for (const PhysicsWorldSettingField& field : physicsWorldSettingFields()) {
            tail.u32(1);
            tail.u8(0);
            const size_t at = tail.beginLength();
            const double value = getPhysicsWorldSetting(field, scene.getPhysics2DWorldSettings(), scene.getPhysics3DWorldSettings());
            if (field.type == PhysicsWorldSettingField::Type::Float) tail.f32(static_cast<float>(value));
            else if (field.type == PhysicsWorldSettingField::Type::Int) tail.svarint(static_cast<int>(value));
            else tail.boolean(value != 0.0);
            tail.endLength(at);
        }
        tail.u32(0);
        return tail.data().size();
    }

    // the bytes format 1.7 appends after them (the scene's Canvas Scaler)
    size_t canvasScalerTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        const CanvasScalerSettings& scaler = scene.getCanvasScaler();
        tail.boolean(scene.isCanvasScalerUseProjectDefault());
        tail.u8(static_cast<uint8_t>(scaler.mode));
        tail.f32(scaler.scaleFactor);
        jasperengine::cook::write(tail, scaler.referenceResolution);
        tail.u8(static_cast<uint8_t>(scaler.screenMatchMode));
        tail.f32(scaler.matchWidthOrHeight);
        tail.u8(static_cast<uint8_t>(scaler.physicalUnit));
        tail.f32(scaler.fallbackScreenDPI);
        return tail.data().size();
    }

    // the bytes format 1.8 appends after them (S78's Light Steps and Ambient Without Lights)
    size_t lightStepsTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.svarint(scene.getLight2DSteps());
        tail.boolean(scene.isAmbientLight2DWithoutLights());
        return tail.data().size();
    }

    // the bytes format 1.9 appends after them (S92: the screen HTML UI documents)
    size_t htmlUiTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.u8(static_cast<uint8_t>(scene.getHtmlUiRenderMode()));
        tail.u8(static_cast<uint8_t>(scene.getHtmlUiMsaaSamples()));
        return tail.data().size();
    }

    // the bytes format 1.10 appends after them (Environment Lighting's ambientMode and gradient)
    size_t ambientTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.u8(static_cast<uint8_t>(scene.getAmbientMode()));
        jasperengine::cook::write(tail, scene.getAmbientSkyColor());
        jasperengine::cook::write(tail, scene.getAmbientEquatorColor());
        jasperengine::cook::write(tail, scene.getAmbientGroundColor());
        return tail.data().size();
    }

    // the bytes format 1.13 appends after them (the Fixed Timestep override)
    size_t fixedTimestepTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        tail.f32(scene.getFixedTimestep());
        return tail.data().size();
    }

    // the bytes format 1.14 appends after them (S105: the scene's .lightbake and bake settings)
    size_t bakedLightingTailBytes(const Scene& scene) {
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer tail(none, [](Entity e) { return static_cast<uint32_t>(e); });
        jasperengine::cook::write(tail, scene.getBakedLighting());
        tail.f32(scene.getBakeTexelsPerMeter());
        tail.svarint(scene.getBakeMaxAtlasSize());
        tail.svarint(scene.getBakeMaskChannels());
        tail.svarint(scene.getBakeBounceChannels());
        tail.svarint(scene.getBakeBounceSamples());
        tail.svarint(scene.getBakeDepthTileSize());
        return tail.data().size();
    }

    constexpr uint32_t kSSAOTailBytes = 7;  // 1.16 adds three u8 enums and four booleans

    // The bytes to remove for each older record. Keep the additions in wire order.
    size_t settingsTailAfter(const Scene& scene, unsigned minor) {
        size_t bytes = 0;
        if (minor < 4) bytes += planarReflectionTailBytes(scene);
        if (minor < 5) bytes += waterWakeTailBytes(scene);
        if (minor < 6) bytes += physicsWorldTailBytes(scene);
        if (minor < 7) bytes += canvasScalerTailBytes(scene);
        if (minor < 8) bytes += lightStepsTailBytes(scene);
        if (minor < 9) bytes += htmlUiTailBytes(scene);
        if (minor < 10) bytes += ambientTailBytes(scene);
        if (minor < 13) bytes += fixedTimestepTailBytes(scene);
        if (minor < 14) bytes += bakedLightingTailBytes(scene);
        if (minor < 16) bytes += kSSAOTailBytes;
        return bytes;
    }
}

// S57: the scene's capsule shadows survive a cook (format 1.1), and S54's LOD cross-fade after
// them (1.2); a 1.0 record (without either) and a 1.1 record (without the cross-fade) leave what
// they lack at its defaults
TEST(CookedScene, SceneSettingsKeepCapsuleShadows) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setCapsuleShadowsEnabled(true);
    scene->setCapsuleShadowIntensity(0.6f);
    scene->setCapsuleShadowSoftness(1.25f);
    scene->setMeshLodCrossFade(false);
    scene->setMeshLodCrossFadeDuration(1.5f);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(loaded.scene->scene->isCapsuleShadowsEnabled());
    EXPECT_FLOAT_EQ(loaded.scene->scene->getCapsuleShadowIntensity(), 0.6f);
    EXPECT_FLOAT_EQ(loaded.scene->scene->getCapsuleShadowSoftness(), 1.25f);
    EXPECT_FALSE(loaded.scene->scene->isMeshLodCrossFade());
    EXPECT_FLOAT_EQ(loaded.scene->scene->getMeshLodCrossFadeDuration(), 1.5f);

    // the sizes of each format's appended values: a bool and two floats (1.1), a bool and a float (1.2)
    jasperengine::cook::StringTable none;
    jasperengine::cook::Writer v11(none, [](Entity e) { return static_cast<uint32_t>(e); });
    v11.boolean(true);
    v11.f32(0.0f);
    v11.f32(0.0f);
    jasperengine::cook::Writer v12(none, [](Entity e) { return static_cast<uint32_t>(e); });
    v12.boolean(true);
    v12.f32(0.0f);
    // (1.3) the five default shaders' property values, none set here
    jasperengine::cook::Writer v13(none, [](Entity e) { return static_cast<uint32_t>(e); });
    for (int type = 0; type < 5; type++) jasperengine::cook::write(v13, ShaderUniformValues());
    // The planar reflections (1.4) and everything after them.
    const size_t v14 = settingsTailAfter(*scene, 3);
    ASSERT_GT(bytes.size(), v11.data().size() + v12.data().size() + v13.data().size() + v14);

    // the 1.1 record: the same bytes without the cross-fade (and the 1.3 and 1.4 values)
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r11(std::span<const uint8_t>(bytes.data(), bytes.size() - v12.data().size() - v13.data().size() - v14),
                                   strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r11, *older.scene->scene);
    ASSERT_FALSE(r11.failed()) << r11.error();
    EXPECT_TRUE(older.scene->scene->isCapsuleShadowsEnabled());
    EXPECT_FLOAT_EQ(older.scene->scene->getCapsuleShadowSoftness(), 1.25f);
    EXPECT_TRUE(older.scene->scene->isMeshLodCrossFade());
    EXPECT_FLOAT_EQ(older.scene->scene->getMeshLodCrossFadeDuration(), 0.5f);

    // the 1.0 record: without either
    {
        DecodedScene old = emptyScene();
        jasperengine::cook::Reader r10(std::span<const uint8_t>(bytes.data(), bytes.size() - v11.data().size() - v12.data().size() - v13.data().size() - v14),
                                       strings.strings(), entityOf);
        jasperengine::cook::readSceneSettings(r10, *old.scene->scene);
        ASSERT_FALSE(r10.failed()) << r10.error();
        EXPECT_FALSE(old.scene->scene->isCapsuleShadowsEnabled());
        EXPECT_FLOAT_EQ(old.scene->scene->getCapsuleShadowIntensity(), 1.0f);
        EXPECT_FLOAT_EQ(old.scene->scene->getCapsuleShadowSoftness(), 0.25f);
        EXPECT_TRUE(old.scene->scene->isMeshLodCrossFade());
        EXPECT_FLOAT_EQ(old.scene->scene->getMeshLodCrossFadeDuration(), 0.5f);
    }

    // A frozen 1.0 record checks compatibility independently of the current writer.
    // Genuine 1.0 settings, written by Git 9d73bc4cdb2a14ab2a8debfb6ff5769dc27b3211.
    // Record SHA256: eb6977686fe55cb10fc29b59c21feef5db19a2eb6ad35d5f6b9e1229f04c295e.
    static constexpr char legacySettings[] =
        "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f\x08\x00\x00\x00\x00\xcd\xcc\xcc\x3d\x01\x00\x00\x00\x80\x3f\x00"
        "\x02\xcd\xcc\xcc\x3d\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x80\x3f\x10\x02\x00\x00\x70\x41\x00\x00\x80\x3f\x00\x00\x80\x3f\x00"
        "\x00\x80\x3f\x00\x00\x80\x3f\x02\x00\x00\x00\x00\xc3\xf5\x1c\xc1\x00\x00\x00\x00\xc3\xf5\x1c\xc1\x00\x00\x00\x00\x01\x04\x00\x00"
        "\x00\x00\x3f\x00\x00\x80\x3f\xcd\xcc\xcc\x3c\x00\x00\x00\x00\x41\x00\x00\x00\x3f\x60\x00\x00\x80\x3f\x00\x00\x00\x00\x80\x05\xe8"
        "\x02\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x5d\x14\x01\x02\x04\x00\x00\x00\x00\x00\x00"
        "\x00\x9d\xd4\x58\x56\x04\x01\x00\x00\x00\x00\x79\xc5\xf0\xe7\x00\x01\x00\x00\x00\x00\x35\xa9\xf2\xe9\x02\x04\x00\x00\x00\x00\x00"
        "\x00\x00\x8c\xde\x35\x5c\x02\x04\x00\x00\x00\x00\x00\x00\x00\x73\x61\x85\x2a\x02\x04\x00\x00\x00\x00\x00\x80\x3f\x89\xe2\xa2\xf5"
        "\x02\x04\x00\x00\x00\x00\x00\x80\x3f\x7c\x5a\xc7\xf6\x03\x0c\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x0a\x14"
        "\x29\xd0\x03\x0c\x00\x00\x00\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x80\x3f\xfe\x26\x54\x1b\x03\x0c\x00\x00\x00\x00\x00\x80\x3f"
        "\x00\x00\x80\x3f\x00\x00\x80\x3f\xfd\x13\xf0\xa9\x06\x12\x00\x00\x00\x00\x10\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x00\x08\x50\xe2\xc5\x02\x04\x00\x00\x00\x00\x00\x80\x3f\x0f\x2e\x00\x23\x04\x01\x00\x00\x00\x00\x33\x1b\xca\x32\x01\x01"
        "\x00\x00\x00\x40\x11\x88\x2d\xcf\x00\x01\x00\x00\x00\x00\x03\x85\xfc\xda\x04\x01\x00\x00\x00\x00\x71\x37\xde\xac\x02\x04\x00\x00"
        "\x00\x00\x00\x80\x3f\xa8\x13\xbd\x20\x00\x01\x00\x00\x00\x00\x50\x97\xbe\x19\x02\x04\x00\x00\x00\x33\x33\xb3\x3e\x06\x1b\xb2\xc6"
        "\x02\x04\x00\x00\x00\x00\x00\x00\x3f\xfe\xd3\xce\x51\x02\x04\x00\x00\x00\x00\x00\x80\x3f\xf2\xe7\x18\x30\x03\x0c\x00\x00\x00\x00"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x3e\x17\x7a\xf8\x00\x01\x00\x00\x00\x00\xae\x6a\x57\x4a\x00\x01\x00\x00\x00\x00\xdf"
        "\x92\x74\xb2\x00\x01\x00\x00\x00\x00\x43\xe9\x86\xad\x02\x04\x00\x00\x00\x00\x00\x00\x3f\x1e\x38\x36\x69\x00\x01\x00\x00\x00\x00"
        "\xdc\x16\x31\x84\x02\x04\x00\x00\x00\x00\x00\x80\x40\xcd\x6f\x6f\x7e\x00\x01\x00\x00\x00\x00\x94\xd2\x0d\x72\x02\x04\x00\x00\x00"
        "\x00\x00\x00\x3f\xec\x83\x91\x1c\x02\x04\x00\x00\x00\x9a\x99\x99\x3e\xd1\x54\x94\xdb\x02\x04\x00\x00\x00\xcd\xcc\x4c\x3e\x36\x68"
        "\x02\x54\x02\x04\x00\x00\x00\x9a\x99\x99\x3e\xa8\x70\xb2\x17\x00\x01\x00\x00\x00\x00\x1e\x3c\x41\x6a\x02\x04\x00\x00\x00\xcd\xcc"
        "\xcc\x3d\x50\xbc\xb3\x0c\x02\x04\x00\x00\x00\x00\x00\x80\x3f\xf2\xbc\xd5\xe2\x03\x0c\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x00\x00\x67\x5b\x50\x4d\x00\x01\x00\x00\x00\x00\x3b\x14\xff\x83\x02\x04\x00\x00\x00\xcd\xcc\x4c\x3e\xdd\x41\x57\x28\x02"
        "\x04\x00\x00\x00\xcd\xcc\x4c\x3f\x4a\x8b\x4c\xe0\x04\x01\x00\x00\x00\x00\xd3\x54\xac\xe5\x02\x04\x00\x00\x00\x00\x00\xc0\x3f\xc4"
        "\xa2\x63\x38\x00\x01\x00\x00\x00\x00\x82\x40\xbd\x72\x02\x04\x00\x00\x00\x00\x00\xc0\x41\x21\x24\x0c\xed\x00\x01\x00\x00\x00\x00"
        "\x01\xcc\x01\xce\x02\x04\x00\x00\x00\x00\x00\x80\x3f\x0d\x28\x83\xde\x02\x04\x00\x00\x00\x00\x00\x00\x3f\x31\x44\x22\x59\x02\x04"
        "\x00\x00\x00\x00\x00\x00\x3f\x85\x0b\xbb\xd9\x02\x04\x00\x00\x00\x00\x00\x80\x3f\x02\x52\x7a\xe0\x02\x04\x00\x00\x00\x9a\x99\x19"
        "\x3f\x35\xe9\xe6\xe7\x02\x04\x00\x00\x00\xcd\xcc\xcc\x3e\x5c\xe8\xd6\xa8\x02\x04\x00\x00\x00\x9a\x99\x99\x3e\x70\x30\xb2\x18\x02"
        "\x04\x00\x00\x00\x00\x00\x00\x3f\x80\xa5\x82\xb6\x02\x04\x00\x00\x00\x00\x00\x00\x00\x09\x51\xe5\x60\x02\x04\x00\x00\x00\x00\x00"
        "\x00\x00\x6b\x85\x90\xe0\x02\x04\x00\x00\x00\x00\x00\x80\x3f\x77\x3b\xda\x65\x00\x01\x00\x00\x00\x00\x8b\xbb\x84\xf8\x02\x04\x00"
        "\x00\x00\x00\x00\x80\x3f\x27\x90\x35\x84\x02\x04\x00\x00\x00\xcd\xcc\xcc\x3d\x33\xad\x3a\x42\x02\x04\x00\x00\x00\x00\x00\x80\x3e"
        "\xfb\x31\x13\x47\x02\x04\x00\x00\x00\x00\x00\x20\x40\xa6\xf5\x03\x7e\x02\x04\x00\x00\x00\x00\x00\x40\x40\xe2\xc9\xb2\x42\x02\x04"
        "\x00\x00\x00\x9a\x99\x99\x3e\x7c\x56\x51\x2e\x04\x01\x00\x00\x00\x00\x5b\xea\x0f\x72\x02\x04\x00\x00\x00\x00\x00\x40\x40\xc9\x42"
        "\x80\x5c\x00\x01\x00\x00\x00\x00\xb9\xf9\xb9\x11\x02\x04\x00\x00\x00\x00\x00\x00\x3f\xed\xbb\x5f\xbd\x00\x01\x00\x00\x00\x00\x5f"
        "\x66\x50\xaa\x02\x04\x00\x00\x00\xcd\xcc\x4c\x3f\xeb\x9d\xca\x83\x02\x04\x00\x00\x00\x00\x00\x00\x3f\xed\xdf\x41\xb1\x02\x04\x00"
        "\x00\x00\x00\x00\x80\x3f\x39\x7e\x9a\x51\x03\x0c\x00\x00\x00\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x80\x3f\x5a\x79\x45\x57\x02"
        "\x04\x00\x00\x00\x33\x33\x33\x3f\xe9\x96\xaf\xd2\x00\x01\x00\x00\x00\x00\xce\x34\x56\x80\x02\x04\x00\x00\x00\x00\x00\x80\x3f\xd9"
        "\xa7\x51\xd0\x02\x04\x00\x00\x00\x00\x00\x80\x3f\xa0\x31\xea\xe9\x00\x01\x00\x00\x00\x00\xb8\xf4\x19\x0f\x02\x04\x00\x00\x00\x9a"
        "\x99\x19\x3f\xb6\xce\x45\x61\x02\x04\x00\x00\x00\x9a\x99\x59\x3f\x59\x19\x6e\x85\x02\x04\x00\x00\x00\x00\x00\x00\x3f\xe6\x50\x22"
        "\xeb\x03\x0c\x00\x00\x00\x00\x00\x80\x3f\x00\x00\x80\x3e\x0a\xd7\xa3\x3d\xd9\xcd\x5c\x18\x02\x04\x00\x00\x00\x00\x00\x80\x3f\xde"
        "\x4d\x7f\x77\x01\x01\x00\x00\x00\x02\x5d\x9e\xd6\x50\x00\x01\x00\x00\x00\x00\xa2\x04\x06\x30\x02\x04\x00\x00\x00\x9a\x99\x19\x3f"
        "\x38\x49\x73\xec\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00";
    const std::vector<std::string> legacyStrings{""};
    ASSERT_GT(bytes.size(), sizeof(legacySettings) - 1);
    DecodedScene old = emptyScene();
    jasperengine::cook::Reader r10(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(legacySettings), sizeof(legacySettings) - 1), legacyStrings, entityOf);
    old.scene->scene->setSSAOMethod(SSAOMethod::CORTAO);
    old.scene->scene->setSSAOQuality(SSAOQuality::HIGH);
    jasperengine::cook::readSceneSettings(r10, *old.scene->scene);
    ASSERT_FALSE(r10.failed()) << r10.error();
    EXPECT_EQ(old.scene->scene->getSSAOMethod(), SSAOMethod::CLASSIC);
    EXPECT_EQ(old.scene->scene->getSSAOQuality(), SSAOQuality::MEDIUM);
    EXPECT_FLOAT_EQ(old.scene->scene->getSSAORadius(), 0.5f);
    EXPECT_FLOAT_EQ(old.scene->scene->getSSAOIntensity(), 1.0f);
    EXPECT_FLOAT_EQ(old.scene->scene->getSSAOBias(), 0.025f);
    EXPECT_FALSE(old.scene->scene->isCapsuleShadowsEnabled());
    EXPECT_FLOAT_EQ(old.scene->scene->getCapsuleShadowIntensity(), 1.0f);
    EXPECT_FLOAT_EQ(old.scene->scene->getCapsuleShadowSoftness(), 0.25f);

}

// water-reflections: the scene's six planar reflection settings survive a cook (format 1.4); a 1.3
// record leaves them at their defaults
TEST(CookedScene, SceneSettingsKeepPlanarReflections) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setPlanarReflectionResolution(PlanarReflectionResolution::QUARTER);
    scene->setPlanarReflectionLayers(0x5u);
    scene->setPlanarReflectionShadows(false);
    scene->setPlanarReflectionFarClip(60.0f);
    scene->setPlanarReflectionClipOffset(0.2f);
    scene->setMaxPlanarReflections(3);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(r.atEnd());
    const Scene& got = *loaded.scene->scene;
    EXPECT_EQ(got.getPlanarReflectionResolution(), PlanarReflectionResolution::QUARTER);
    EXPECT_EQ(got.getPlanarReflectionLayers(), 0x5u);
    EXPECT_FALSE(got.getPlanarReflectionShadows());
    EXPECT_FLOAT_EQ(got.getPlanarReflectionFarClip(), 60.0f);
    EXPECT_FLOAT_EQ(got.getPlanarReflectionClipOffset(), 0.2f);
    EXPECT_EQ(got.getMaxPlanarReflections(), 3);

    // the prebuilt player's path: the whole scene cooked and loaded by CookedSceneLoader
    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_EQ(player.scene->scene->getPlanarReflectionResolution(), PlanarReflectionResolution::QUARTER);
    EXPECT_EQ(player.scene->scene->getPlanarReflectionLayers(), 0x5u);
    EXPECT_FALSE(player.scene->scene->getPlanarReflectionShadows());
    EXPECT_FLOAT_EQ(player.scene->scene->getPlanarReflectionFarClip(), 60.0f);
    EXPECT_FLOAT_EQ(player.scene->scene->getPlanarReflectionClipOffset(), 0.2f);
    EXPECT_EQ(player.scene->scene->getMaxPlanarReflections(), 3);

    // the 1.3 record: the same bytes without the planar reflections (and the newer values)
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r13(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 3)),
                                   strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r13, *older.scene->scene);
    ASSERT_FALSE(r13.failed()) << r13.error();
    const SceneSettings defaults;
    const Scene& old = *older.scene->scene;
    EXPECT_EQ(old.getPlanarReflectionResolution(), defaults.planarReflectionResolution);
    EXPECT_EQ(old.getPlanarReflectionLayers(), defaults.planarReflectionLayers);
    EXPECT_EQ(old.getPlanarReflectionShadows(), defaults.planarReflectionShadows);
    EXPECT_FLOAT_EQ(old.getPlanarReflectionFarClip(), defaults.planarReflectionFarClip);
    EXPECT_FLOAT_EQ(old.getPlanarReflectionClipOffset(), defaults.planarReflectionClipOffset);
    EXPECT_EQ(old.getMaxPlanarReflections(), defaults.maxPlanarReflections);
}

// water-boats: the scene's Water Wakes map settings survive a cook (format 1.5, after the planar
// reflections); a 1.4 record (without them) leaves them at their defaults
TEST(CookedScene, SceneSettingsKeepWaterWakes) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setPlanarReflectionFarClip(60.0f);
    scene->setWaterWakeResolution(WaterWakeResolution::HIGH);
    scene->setWaterWakeArea(32.0f);
    scene->setWaterWakeFade(4.0f);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(r.atEnd());
    EXPECT_EQ(loaded.scene->scene->getWaterWakeResolution(), WaterWakeResolution::HIGH);
    EXPECT_FLOAT_EQ(loaded.scene->scene->getWaterWakeArea(), 32.0f);
    EXPECT_FLOAT_EQ(loaded.scene->scene->getWaterWakeFade(), 4.0f);

    // the prebuilt player's path: the whole scene cooked and loaded by CookedSceneLoader
    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_EQ(player.scene->scene->getWaterWakeResolution(), WaterWakeResolution::HIGH);
    EXPECT_FLOAT_EQ(player.scene->scene->getWaterWakeArea(), 32.0f);
    EXPECT_FLOAT_EQ(player.scene->scene->getWaterWakeFade(), 4.0f);

    // the 1.4 record: the same bytes without the wake settings (and the newer values); the planar
    // reflections still read
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r14(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 4)),
                                   strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r14, *older.scene->scene);
    ASSERT_FALSE(r14.failed()) << r14.error();
    const SceneSettings defaults;
    const Scene& old = *older.scene->scene;
    EXPECT_FLOAT_EQ(old.getPlanarReflectionFarClip(), 60.0f);
    EXPECT_EQ(old.getWaterWakeResolution(), defaults.waterWakeResolution);
    EXPECT_FLOAT_EQ(old.getWaterWakeArea(), defaults.waterWakeArea);
    EXPECT_FLOAT_EQ(old.getWaterWakeFade(), defaults.waterWakeFade);
}

// S105 R83, R86: the scene's .lightbake reference and its bake settings survive a cook (format
// 1.14, after the Fixed Timestep), so a player finds the bake; a 1.13 record has none
TEST(CookedScene, SceneSettingsKeepBakedLighting) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setFixedTimestep(1.0f / 400.0f);
    const Guid guid = Guid::parse("0123456789abcdef0123456789abcdef");
    scene->setBakedLighting(AssetRef("Main/LightBake-Main.lightbake", guid));
    scene->setBakeTexelsPerMeter(12.5f);
    scene->setBakeMaxAtlasSize(1024);
    scene->setBakeMaskChannels(16);
    scene->setBakeBounceChannels(0);
    scene->setBakeBounceSamples(64);
    scene->setBakeDepthTileSize(128);

    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    const Scene& read = *player.scene->scene;
    EXPECT_EQ(read.getBakedLighting().path, "Main/LightBake-Main.lightbake");
    EXPECT_EQ(read.getBakedLighting().guid, guid);
    EXPECT_FLOAT_EQ(read.getBakeTexelsPerMeter(), 12.5f);
    EXPECT_EQ(read.getBakeMaxAtlasSize(), 1024);
    EXPECT_EQ(read.getBakeMaskChannels(), 16);
    EXPECT_EQ(read.getBakeBounceChannels(), 0);
    EXPECT_EQ(read.getBakeBounceSamples(), 64);
    EXPECT_EQ(read.getBakeDepthTileSize(), 128);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r13(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 13)),
                                   strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r13, *older.scene->scene);
    ASSERT_FALSE(r13.failed()) << r13.error();
    EXPECT_EQ(older.scene->scene->getFixedTimestep(), 1.0f / 400.0f);
    EXPECT_TRUE(older.scene->scene->getBakedLighting().empty());
    EXPECT_EQ(older.scene->scene->getBakeMaxAtlasSize(), SceneSettings().bakeMaxAtlasSize);
}

// S95 REQ-13: the scene's Fixed Timestep survives a cook (format 1.13, after the Canvas Scaler); a
// 1.6 to 1.12 record leaves the project's (0)
TEST(CookedScene, SceneSettingsKeepFixedTimestep) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setWaterWakeArea(32.0f);
    scene->setFixedTimestep(1.0f / 400.0f);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(r.atEnd());
    EXPECT_EQ(loaded.scene->scene->getFixedTimestep(), 1.0f / 400.0f);

    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_EQ(player.scene->scene->getFixedTimestep(), 1.0f / 400.0f);

    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r17(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 12)),
                                   strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r17, *older.scene->scene);
    ASSERT_FALSE(r17.failed()) << r17.error();
    EXPECT_FLOAT_EQ(older.scene->scene->getWaterWakeArea(), 32.0f);
    EXPECT_EQ(older.scene->scene->getFixedTimestep(), 0.0f);
}

// S96 (format 1.6): the Box2D sub-steps and the physics world settings reach a prebuilt player; a 1.5
// record (without them) leaves them at their defaults
TEST(CookedScene, SceneSettingsKeepPhysicsWorld) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setPhysics2DSubSteps(8);
    scene->setPhysics2DPointsPerMeter(100.0f);
    scene->setPhysics2DMaxRotation(Angle::degToDefault(360.0f));
    scene->setPhysics2DBounceThreshold(5.0f);
    scene->setPhysics2DWarmStarting(false);
    // a new project's scenes (physics2d-new-scene-defaults): the player reads the sweeps on
    scene->setPhysics2DContinuousChains(true);
    scene->setPhysics2DContinuousPairs(true);
    scene->setPhysics3DVelocityIterations(4);
    scene->setPhysics3DCollisionSteps(2);
    scene->setPhysics3DSpeculativeDistance(0.05f);

    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    const Scene& loaded = *player.scene->scene;
    EXPECT_EQ(loaded.getPhysics2DSubSteps(), 8);
    EXPECT_TRUE(loaded.getPhysics2DWorldSettings() == scene->getPhysics2DWorldSettings());
    EXPECT_TRUE(loaded.getPhysics3DWorldSettings() == scene->getPhysics3DWorldSettings());
    EXPECT_FLOAT_EQ(loaded.getPhysics2DPointsPerMeter(), 100.0f);
    EXPECT_EQ(loaded.getPhysics3DCollisionSteps(), 2);
    EXPECT_TRUE(loaded.isPhysics2DContinuousChains());
    EXPECT_TRUE(loaded.isPhysics2DContinuousPairs());

    // the 1.5 record: the same bytes without the physics world tail (and the newer values)
    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r15(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 5)),
                                   strings.strings(), [](uint32_t id) { return static_cast<Entity>(id); });
    jasperengine::cook::readSceneSettings(r15, *older.scene->scene);
    ASSERT_FALSE(r15.failed()) << r15.error();
    const SceneSettings defaults;
    EXPECT_EQ(older.scene->scene->getPhysics2DSubSteps(), defaults.physics2DSubSteps);
    EXPECT_TRUE(older.scene->scene->getPhysics2DWorldSettings() == defaults.physics2DWorld);
    EXPECT_TRUE(older.scene->scene->getPhysics3DWorldSettings() == defaults.physics3DWorld);
}

// S98 D1: the scene's own Canvas Scaler survives a cook (format 1.7, after S96's physics world), as
// a Compile build's generated scene code set it; a 1.6 record leaves the project's
TEST(CookedScene, SceneSettingsKeepCanvasScaler) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    CanvasScalerSettings scaler;
    scaler.mode = UIScaleMode::ScaleWithScreenSize;
    scaler.referenceResolution = Vector2(1280, 720);
    scaler.screenMatchMode = ScreenMatchMode::Expand;
    scaler.matchWidthOrHeight = 0.5f;
    scaler.physicalUnit = PhysicalUnit::Millimeters;
    scaler.fallbackScreenDPI = 160.0f;
    scaler.scaleFactor = 2.0f;
    scene->setCanvasScaler(scaler);
    scene->setCanvasScalerUseProjectDefault(false);
    scene->setPhysics2DSubSteps(9);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();

    // the Compile and prebuilt builds' path: the whole scene cooked and loaded by CookedSceneLoader
    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    const Scene& got = *player.scene->scene;
    EXPECT_FALSE(got.isCanvasScalerUseProjectDefault());
    EXPECT_EQ(got.getCanvasScaler(), scaler);
    EXPECT_EQ(got.getPhysics2DSubSteps(), 9);

    // the 1.6 record: the same bytes without it (and the newer values); the physics world still reads
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r16(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 6)), strings.strings(),
                                   [](uint32_t id) { return static_cast<Entity>(id); });
    jasperengine::cook::readSceneSettings(r16, *older.scene->scene);
    ASSERT_FALSE(r16.failed()) << r16.error();
    const SceneSettings defaults;
    const Scene& old = *older.scene->scene;
    EXPECT_EQ(old.getPhysics2DSubSteps(), 9);
    EXPECT_EQ(old.isCanvasScalerUseProjectDefault(), defaults.canvasScalerUseProjectDefault);
    EXPECT_EQ(old.getCanvasScaler(), defaults.canvasScaler);
}

// S78 R1, R26: the scene's Light Steps and Ambient Without Lights survive a cook (format 1.8, after
// the Canvas Scaler); a 1.7 record (without them) has the steps off and draws its 2D ambient as
// before S78 (Ambient Without Lights off)
TEST(CookedScene, SceneSettingsKeepLightSteps) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setPhysics2DSubSteps(9);
    scene->setLight2DSteps(6);
    // (emptyScene is a file without the key, which reads off: on, as a new scene)
    scene->setAmbientLight2DWithoutLights(true);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(r.atEnd());
    EXPECT_EQ(loaded.scene->scene->getLight2DSteps(), 6);
    EXPECT_TRUE(loaded.scene->scene->isAmbientLight2DWithoutLights());

    // the prebuilt player's path: the whole scene cooked and loaded by CookedSceneLoader
    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_EQ(player.scene->scene->getLight2DSteps(), 6);
    EXPECT_TRUE(player.scene->scene->isAmbientLight2DWithoutLights());
    // off (a scene saved before S78) is kept
    scene->setAmbientLight2DWithoutLights(false);
    DecodedScene migrated;
    ASSERT_TRUE(roundTrip(scene, {}, migrated, error)) << error;
    EXPECT_FALSE(migrated.scene->scene->isAmbientLight2DWithoutLights());
    scene->setAmbientLight2DWithoutLights(true);

    // the 1.7 record: the same bytes without them (and the newer values); the physics world still reads
    DecodedScene older = emptyScene();
    older.scene->scene->setAmbientLight2DWithoutLights(true);
    jasperengine::cook::Reader r17(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 7)),
                                   strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r17, *older.scene->scene);
    ASSERT_FALSE(r17.failed()) << r17.error();
    EXPECT_EQ(older.scene->scene->getPhysics2DSubSteps(), 9);
    EXPECT_EQ(older.scene->scene->getLight2DSteps(), 0);
    EXPECT_FALSE(older.scene->scene->isAmbientLight2DWithoutLights());
}

// S92: the screen HTML UI documents' render mode and MSAA samples survive a cook (format 1.9, the
// settings record's last values); an older record (without them) keeps Screen Space - Camera, the mode it drew in,
// and the default samples
TEST(CookedScene, SceneSettingsKeepHtmlUi) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setWaterWakeArea(32.0f);
    scene->setHtmlUiRenderMode(UIRenderMode::CAMERA);
    scene->setHtmlUiMsaaSamples(2);

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(r.atEnd());
    EXPECT_EQ(loaded.scene->scene->getHtmlUiRenderMode(), UIRenderMode::CAMERA);
    EXPECT_EQ(loaded.scene->scene->getHtmlUiMsaaSamples(), 2);

    // the prebuilt player's path: the whole scene cooked and loaded by CookedSceneLoader
    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_EQ(player.scene->scene->getHtmlUiRenderMode(), UIRenderMode::CAMERA);
    EXPECT_EQ(player.scene->scene->getHtmlUiMsaaSamples(), 2);

    // the 1.8 record: the same bytes without them (and the 1.13 value); the Water Wakes still read
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader r15(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 8)), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r15, *older.scene->scene);
    ASSERT_FALSE(r15.failed()) << r15.error();
    const SceneSettings defaults;
    EXPECT_FLOAT_EQ(older.scene->scene->getWaterWakeArea(), 32.0f);
    ASSERT_EQ(defaults.htmlUiRenderMode, UIRenderMode::OVERLAY) << "the older record must not just read the default";
    EXPECT_EQ(older.scene->scene->getHtmlUiRenderMode(), UIRenderMode::CAMERA);
    EXPECT_EQ(older.scene->scene->getHtmlUiMsaaSamples(), defaults.htmlUiMsaaSamples);
}

// S99 R30: Environment Lighting's ambientMode and the Gradient's colours survive a cook (format 1.10,
// after S92's HTML UI render mode); an older record (without them) keeps the Color source and the default gradient
TEST(CookedScene, SceneSettingsKeepAmbientGradient) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setPhysics2DSubSteps(9);
    scene->setAmbientMode(AmbientMode::GRADIENT);
    scene->setAmbientSkyColor(Vector3(0.2f, 0.4f, 0.9f));
    scene->setAmbientEquatorColor(Vector3(0.5f, 0.5f, 0.5f));
    scene->setAmbientGroundColor(Vector3(0.3f, 0.2f, 0.1f));

    jasperengine::cook::StringTable strings;
    jasperengine::cook::Writer w(strings, [](Entity e) { return static_cast<uint32_t>(e); });
    jasperengine::cook::writeSceneSettings(w, *scene);
    const std::vector<uint8_t>& bytes = w.data();
    auto entityOf = [](uint32_t id) { return static_cast<Entity>(id); };
    auto expectNear = [](const Vector3& a, const Vector3& b) {
        EXPECT_NEAR(a.x, b.x, 1e-4f);
        EXPECT_NEAR(a.y, b.y, 1e-4f);
        EXPECT_NEAR(a.z, b.z, 1e-4f);
    };

    DecodedScene loaded = emptyScene();
    jasperengine::cook::Reader r(std::span<const uint8_t>(bytes.data(), bytes.size()), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(r, *loaded.scene->scene);
    ASSERT_FALSE(r.failed()) << r.error();
    EXPECT_TRUE(r.atEnd());
    EXPECT_EQ(loaded.scene->scene->getAmbientMode(), AmbientMode::GRADIENT);
    expectNear(loaded.scene->scene->getAmbientSkyColor(), Vector3(0.2f, 0.4f, 0.9f));
    expectNear(loaded.scene->scene->getAmbientEquatorColor(), Vector3(0.5f, 0.5f, 0.5f));
    expectNear(loaded.scene->scene->getAmbientGroundColor(), Vector3(0.3f, 0.2f, 0.1f));

    // the prebuilt player's path
    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_EQ(player.scene->scene->getAmbientMode(), AmbientMode::GRADIENT);
    expectNear(player.scene->scene->getAmbientGroundColor(), Vector3(0.3f, 0.2f, 0.1f));

    // the older record: the same bytes without them; the settings before them still read
    DecodedScene older = emptyScene();
    jasperengine::cook::Reader rOld(std::span<const uint8_t>(bytes.data(), bytes.size() - settingsTailAfter(*scene, 9)), strings.strings(), entityOf);
    jasperengine::cook::readSceneSettings(rOld, *older.scene->scene);
    ASSERT_FALSE(rOld.failed()) << rOld.error();
    const SceneSettings defaults;
    const Scene& old = *older.scene->scene;
    EXPECT_EQ(old.getPhysics2DSubSteps(), 9);
    EXPECT_EQ(old.getAmbientMode(), AmbientMode::COLOR);
    expectNear(old.getAmbientSkyColorLinear(), defaults.ambientSkyColor);
}

// S97 REQ-29: the cook writes the editor's scene as it is, and an edit after the editor's load can
// leave a broken Audio Source slot in it (here a slot number on a root GameObject); the player's
// loader repairs it as the editor's decode does (the renumbering of shared slots is
// AudioSourceSlotsEditorTest.BrokenSlotsLoadWithAWarning's)
TEST(CookedScene, BrokenAudioSourceSlotsLoadRepaired) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity stray = scene->createUserEntity();
    scene->setEntityName(stray, "Stray");
    scene->addComponent<Transform>(stray, Transform());
    AudioSourceComponent audio;
    audio.slot = 3;
    scene->addComponent<AudioSourceComponent>(stray, audio);

    jasperengine::test::LogCapture log;
    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {stray}, loaded, error)) << error;
    jasperengine::Logger::flush();
    EXPECT_EQ(loaded.scene->scene->getComponent<AudioSourceComponent>(stray).slot, 0) << "an ordinary GameObject now";
    EXPECT_EQ(log.count(D_LOG_WARN, "'Stray'"), 1u) << "named in a warning";
}

// S100: Cavity's post-processing fields reach a build in its cooked scene (the field table's records,
// keyed by name hash): a Compile build loads the same cooked scene, no scene code is generated (S98 D1)
TEST(CookedScene, SceneSettingsKeepCavity) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    PostProcessingSettings settings;
    settings.cavityEnabled = true;
    settings.cavityType = CavityType::WORLD;
    settings.cavityScreenWidth = 3.0f;
    settings.cavityWorldRadius = 0.5f;
    settings.cavityWorldSamples = 16;
    settings.cavityMaxPixelRadius = 0.0f;
    settings.cavityDebug = true;
    scene->setPostProcessing(settings);

    DecodedScene player;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
    EXPECT_TRUE(player.scene->scene->getPostProcessing() == settings);
}

// A newer minor adds only length-prefixed fields: a player reads its content without them and warns
// once; another major is refused, naming the fix
// S98 F1 (format 1.7): a mesh showing a .mesh asset ships the reference, not the buffers, and the
// game's MeshSystem reads the shipped file; a mesh of its own still ships its buffers
TEST(CookedScene, MeshAssetShipsTheReferenceNotTheBuffers) {
    jasperengine::test::TempDir dir;
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity shown = scene->createUserEntity();
    scene->addComponent<Transform>(shown, {});
    scene->addComponent<MeshComponent>(shown, {});
    MeshComponent& mesh = scene->getComponent<MeshComponent>(shown);
    scene->getSystem<MeshSystem>()->createSphere(mesh, 1.0f, 12, 8);
    const fs::path file = dir.file("ball.mesh");
    std::string error;
    ASSERT_TRUE(MeshAsset::save(file, mesh, &error)) << error;
    mesh.meshAsset = file.generic_string();
    mesh.loadedMeshAsset = file.generic_string();
    const MeshComponent geometry = mesh;
    const Entity own = scene->createUserEntity();
    scene->addComponent<Transform>(own, {});
    scene->addComponent<MeshComponent>(own, {});
    scene->getSystem<MeshSystem>()->createBox(scene->getComponent<MeshComponent>(own), 1, 1, 1);

    const std::vector<uint8_t> bytes = editor::cook::SceneCooker::cookScene(scene, 4242, {shown, own}, NULL_ENTITY, SceneResources{});
    DecodedScene loaded = emptyScene();
    ASSERT_TRUE(CookedSceneLoader::loadScene(loaded.scene->scene, std::span<const uint8_t>(bytes.data(), bytes.size()), &error)) << error;
    Scene* game = loaded.scene->scene;
    MeshComponent& read = game->getComponent<MeshComponent>(shown);
    EXPECT_EQ(read.meshAsset.path, file.generic_string());
    EXPECT_EQ(read.buffer.getSize(), 0u) << "the buffers stay in the file";
    EXPECT_GT(game->getComponent<MeshComponent>(own).buffer.getSize(), 0u) << "a mesh of its own ships them";

    game->getSystem<MeshSystem>()->update(0);
    ASSERT_EQ(read.buffer.getSize(), geometry.buffer.getSize());
    EXPECT_EQ(std::memcmp(read.buffer.getData(), geometry.buffer.getData(), geometry.buffer.getSize()), 0);
    EXPECT_EQ(read.indices.getSize(), geometry.indices.getSize());
}

// A model's bone and node mappings ship (ComponentHooks.cpp writeModel): without them a prebuilt
// player's load rebuilt a second node hierarchy or bound no bone (#346, #343's skinned characters)
TEST(CookedScene, ModelKeepsItsBoneAndNodeMappings) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    auto make = [&](Entity parent) {
        const Entity entity = scene->createUserEntity();
        scene->addComponent<Transform>(entity, {});
        if (parent != NULL_ENTITY) scene->addEntityChild(parent, entity, false);
        return entity;
    };
    const Entity root = make(NULL_ENTITY);
    const Entity hips = make(root), spine = make(hips), body = make(root);
    scene->addComponent<ModelComponent>(root, {});
    ModelComponent& model = scene->getComponent<ModelComponent>(root);
    model.nodesIdMapping = {{0, hips}, {1, spine}, {2, body}};
    model.bonesIdMapping = {{0, hips}, {1, spine}};
    model.bonesNameMapping = {{"mixamorig:Hips", hips}, {"mixamorig:Spine", spine}};
    model.meshNodesMapping = {{2, body}};

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {root, hips, spine, body}, loaded, error)) << error;
    const ModelComponent& read = loaded.scene->scene->getComponent<ModelComponent>(root);
    EXPECT_EQ(read.nodesIdMapping, model.nodesIdMapping);
    EXPECT_EQ(read.bonesIdMapping, model.bonesIdMapping);
    EXPECT_EQ(read.bonesNameMapping, model.bonesNameMapping);
    EXPECT_EQ(read.meshNodesMapping, model.meshNodesMapping);
}

// Removed Parts (#1061) ship: the cooked scene carries the list, and a player's load of it (the
// reload that keeps the scene's GameObjects) builds no GameObject or mesh for the parts it names
TEST(CookedScene, ModelShipsItsRemovedParts) {
    jasperengine::test::TempDir dir;
    // Car > Body, Spoiler > Wing, Wheel: a triangle each
    const fs::path file = dir.write("car.gltf",
        R"gltf({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
        "nodes":[{"name":"Car","children":[1,2,3]},{"name":"Body","mesh":0},{"name":"Spoiler","mesh":0,"children":[4]},
                 {"name":"Wheel","mesh":0,"translation":[1,0,0]},{"name":"Wing","mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
        "buffers":[{"byteLength":44,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA="}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                     {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})gltf");
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    const Entity root = scene->createUserEntity();
    scene->addComponent<Transform>(root, {});
    scene->addComponent<MeshComponent>(root, {});
    scene->addComponent<ModelComponent>(root, {});
    scene->getComponent<ModelComponent>(root).removedParts = {"Car/Spoiler"};
    ASSERT_TRUE(scene->getSystem<MeshSystem>()->loadGLTF(root, file.generic_string()));
    std::vector<Entity> entities = {root};
    auto transforms = scene->getComponentArray<Transform>();
    for (size_t i = 0; i < transforms->size(); i++) {
        if (scene->isParentOf(root, transforms->getEntity(i))) entities.push_back(transforms->getEntity(i));
    }
    ASSERT_EQ(entities.size(), 3u) << "the model, Body and Wheel";

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, entities, loaded, error)) << error;
    Scene* player = loaded.scene->scene;
    EXPECT_EQ(player->getComponent<ModelComponent>(root).removedParts, (std::vector<std::string>{"Car/Spoiler"}));
    ASSERT_TRUE(player->getSystem<MeshSystem>()->loadGLTF(root, file.generic_string(), false, true, false));
    int parts = 0, meshes = 0;
    auto shipped = player->getComponentArray<Transform>();
    for (size_t i = 0; i < shipped->size(); i++) {
        const Entity entity = shipped->getEntity(i);
        if (!player->isParentOf(root, entity)) continue;
        parts++;
        EXPECT_NE(player->getEntityName(entity), "Spoiler");
        EXPECT_NE(player->getEntityName(entity), "Wing");
        const MeshComponent* mesh = player->findComponent<MeshComponent>(entity);
        if (mesh && mesh->numSubmeshes > 0) meshes++;
    }
    EXPECT_EQ(parts, 2) << "Body and Wheel, the GameObjects the scene shipped";
    EXPECT_EQ(meshes, 2);
}

TEST(CookedScene, ReadsANewerMinorAndRefusesAnotherMajor) {
    using namespace jasperengine::cook;
    DecodedScene source = emptyScene();
    const std::vector<uint8_t> bytes = editor::cook::SceneCooker::cookScene(source.scene->scene, 4242, {}, NULL_ENTITY, SceneResources{});
    ASSERT_GE(bytes.size(), HEADER_BYTES);
    auto withVersion = [&](uint16_t major, uint16_t minor) {
        std::vector<uint8_t> out = bytes;
        out[4] = static_cast<uint8_t>(major);
        out[5] = static_cast<uint8_t>(major >> 8);
        out[6] = static_cast<uint8_t>(minor);
        out[7] = static_cast<uint8_t>(minor >> 8);
        return out;
    };
    // newer than any content this player reads (CONTENT_MINOR: the cooked files' layout and what game.json adds)
    const std::string newerVersion = std::to_string(FORMAT_MAJOR) + "." + std::to_string(CONTENT_MINOR + 1);
    const std::string warning = "content " + newerVersion + " was made by a newer editor; features newer than " + contentFormatVersion() + " are skipped";
    const std::vector<uint8_t> newer = withVersion(FORMAT_MAJOR, static_cast<uint16_t>(CONTENT_MINOR + 1));
    std::string error;
    for (int i = 0; i < 2; i++) {
        DecodedScene loaded = emptyScene();
        EXPECT_TRUE(CookedSceneLoader::loadScene(loaded.scene->scene, std::span<const uint8_t>(newer.data(), newer.size()), &error)) << error;
    }
    EXPECT_EQ(jasperengine::test::LogCapture::sinceTestStart().count(D_LOG_WARN, warning), 1u) << "one warning per version";

    const std::vector<uint8_t> otherMajor = withVersion(static_cast<uint16_t>(FORMAT_MAJOR + 1), 0);
    DecodedScene refused = emptyScene();
    EXPECT_FALSE(CookedSceneLoader::loadScene(refused.scene->scene, std::span<const uint8_t>(otherMajor.data(), otherMajor.size()), &error));
    EXPECT_NE(error.find("content format " + std::to_string(FORMAT_MAJOR + 1) + ".0"), std::string::npos) << error;
    EXPECT_NE(error.find("build the game with the editor of this player's version"), std::string::npos) << error;
}

namespace {

    uint32_t readLe32(const uint8_t* at) { return uint32_t(at[0]) | uint32_t(at[1]) << 8 | uint32_t(at[2]) << 16 | uint32_t(at[3]) << 24; }

    void writeLe32(uint8_t* at, uint32_t value) {
        for (int i = 0; i < 4; i++) at[i] = static_cast<uint8_t>(value >> (8 * i));
    }

    // Cuts the last `cut` bytes of the record at `at`, with its length and the string table offset
    void cutRecordTail(std::vector<uint8_t>& bytes, size_t at, uint32_t cut) {
        const uint32_t length = readLe32(bytes.data() + at);
        bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at + 4 + length - cut), bytes.begin() + static_cast<std::ptrdiff_t>(at + 4 + length));
        writeLe32(bytes.data() + at, length - cut);
        uint64_t stringsOffset = 0;
        for (int i = 0; i < 8; i++) stringsOffset |= uint64_t(bytes[20 + i]) << (8 * i);
        stringsOffset -= cut;
        for (int i = 0; i < 8; i++) bytes[20 + i] = static_cast<uint8_t>(stringsOffset >> (8 * i));
    }

    // A scene with no VATs, masks, controllers or bitmap fonts as a 1.6 editor laid it out.
    // Cut the 1.7 and later settings, then the four empty lists at the end of the resources
    // record (the fourth). The hierarchy record after it is 1.6's.
    std::vector<uint8_t> asMinor6(std::vector<uint8_t> bytes, size_t settingsTail) {
        using namespace jasperengine::cook;
        cutRecordTail(bytes, HEADER_BYTES, static_cast<uint32_t>(settingsTail));
        size_t at = HEADER_BYTES;
        for (int record = 0; record < 3; record++) at += 4 + readLe32(bytes.data() + at);
        const uint32_t length = readLe32(bytes.data() + at);
        constexpr uint32_t tail = 4;   // four empty lists, a varint 0 each
        for (size_t i = at + 4 + length - tail; i < at + 4 + length; i++) EXPECT_EQ(bytes[i], 0u) << "the new lists are empty";
        cutRecordTail(bytes, at, tail);
        bytes[6] = 6;
        bytes[7] = 0;
        return bytes;
    }

}

// docs/specs/cortao.md R15. A player can switch methods without losing the inactive settings.
TEST(CookedScene, SceneSettingsKeepSSAO) {
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setSSAOEnabled(true);
    scene->setSSAODebug(true);
    scene->setSSAORadius(3.0f);
    scene->setSSAOIntensity(1.75f);
    scene->setSSAOBias(0.125f);
    scene->setSSAOCombine(SSAOCombine::MINIMUM);
    scene->setSSRMaxDistance(42.0f);
    scene->setBakeDepthTileSize(128);
    for (SSAOMethod method : {SSAOMethod::CLASSIC, SSAOMethod::CORTAO}) {
        scene->setSSAOMethod(method);
        const bool cortao = method == SSAOMethod::CORTAO;
        scene->setSSAOQuality(cortao ? SSAOQuality::HIGH : SSAOQuality::LOW);
        scene->setSSAOBentNormals(cortao);
        scene->setSSAOTemporal(!cortao);
        scene->setSSAOHalfResolution(true);
        scene->setSSAODepthPyramid(cortao);
        DecodedScene player;
        std::string error;
        ASSERT_TRUE(roundTrip(scene, {}, player, error)) << error;
        const Scene& read = *player.scene->scene;
        EXPECT_TRUE(read.isSSAOEnabled());
        EXPECT_FALSE(read.isSSAODebug());
        EXPECT_FLOAT_EQ(read.getSSAORadius(), 3.0f);
        EXPECT_FLOAT_EQ(read.getSSAOIntensity(), 1.75f);
        EXPECT_FLOAT_EQ(read.getSSAOBias(), 0.125f);
        EXPECT_EQ(read.getSSAOMethod(), method);
        EXPECT_EQ(read.getSSAOQuality(), scene->getSSAOQuality());
        EXPECT_EQ(read.getSSAOCombine(), SSAOCombine::MINIMUM);
        EXPECT_EQ(read.isSSAOBentNormals(), cortao);
        EXPECT_EQ(read.isSSAOTemporal(), !cortao);
        EXPECT_TRUE(read.isSSAOHalfResolution());
        EXPECT_EQ(read.isSSAODepthPyramid(), cortao);
        EXPECT_FLOAT_EQ(read.getSSRMaxDistance(), 42.0f);
        EXPECT_EQ(read.getBakeDepthTileSize(), 128);
    }
}

TEST(CookedScene, ReadsSSAOBeforeAndAfterTheNewOptions) {
    using namespace jasperengine::cook;
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setSSAOEnabled(true);
    scene->setSSAORadius(33.0f);
    scene->setSSAOIntensity(5.5f);
    scene->setSSAOBias(-0.25f);
    scene->setSSAOMethod(SSAOMethod::CORTAO);
    scene->setSSAOQuality(SSAOQuality::HIGH);
    scene->setSSAOCombine(SSAOCombine::MINIMUM);
    scene->setSSAOBentNormals(true);
    scene->setSSAOTemporal(true);
    scene->setSSAOHalfResolution(true);
    scene->setSSAODepthPyramid(true);
    scene->setSSRMaxSteps(29);
    scene->setBakeDepthTileSize(128);
    std::vector<uint8_t> bytes = editor::cook::SceneCooker::cookScene(scene, 4242, {}, NULL_ENTITY, SceneResources{});
    const uint32_t length = readLe32(bytes.data() + HEADER_BYTES);
    ASSERT_GT(length, kSSAOTailBytes);
    const size_t tail = HEADER_BYTES + 4 + length - kSSAOTailBytes;
    ASSERT_LE(tail + kSSAOTailBytes, bytes.size());
    EXPECT_EQ(bytes[tail], 1u);
    EXPECT_EQ(bytes[tail + 1], 2u);
    EXPECT_EQ(bytes[tail + 2], 1u);

    // Unknown enum bytes should not shift the following flags or escape to the renderer.
    bytes[tail] = bytes[tail + 1] = bytes[tail + 2] = 255;
    DecodedScene loaded = emptyScene();
    Scene& read = *loaded.scene->scene;
    std::string error;
    ASSERT_TRUE(CookedSceneLoader::loadScene(&read, bytes, &error)) << error;
    EXPECT_EQ(read.getSSAOMethod(), SSAOMethod::CLASSIC);
    EXPECT_EQ(read.getSSAOQuality(), SSAOQuality::MEDIUM);
    EXPECT_EQ(read.getSSAOCombine(), SSAOCombine::MULTIPLY);
    EXPECT_TRUE(read.isSSAOBentNormals());
    EXPECT_TRUE(read.isSSAOTemporal());
    EXPECT_TRUE(read.isSSAOHalfResolution());
    EXPECT_TRUE(read.isSSAODepthPyramid());

    // A partial tail is corrupt. Only an absent tail is an older record.
    std::vector<uint8_t> incomplete = bytes;
    cutRecordTail(incomplete, HEADER_BYTES, 1);
    DecodedScene truncated = emptyScene();
    EXPECT_FALSE(CookedSceneLoader::loadScene(truncated.scene->scene, incomplete, &error));
    EXPECT_NE(error.find("corrupt scene settings"), std::string::npos) << error;

    // A 1.15 file ends at the last bake setting. Load it over nondefault values.
    cutRecordTail(bytes, HEADER_BYTES, kSSAOTailBytes);
    bytes[6] = 15;
    bytes[7] = 0;
    read.setSSAOMethod(SSAOMethod::CORTAO);
    read.setSSAOQuality(SSAOQuality::HIGH);
    read.setSSAOCombine(SSAOCombine::MINIMUM);
    ASSERT_TRUE(CookedSceneLoader::loadScene(&read, bytes, &error)) << error;
    EXPECT_TRUE(read.isSSAOEnabled());
    EXPECT_FLOAT_EQ(read.getSSAORadius(), 33.0f);
    EXPECT_FLOAT_EQ(read.getSSAOIntensity(), 5.5f);
    EXPECT_FLOAT_EQ(read.getSSAOBias(), -0.25f);
    EXPECT_EQ(read.getSSAOMethod(), SSAOMethod::CLASSIC);
    EXPECT_EQ(read.getSSAOQuality(), SSAOQuality::MEDIUM);
    EXPECT_EQ(read.getSSAOCombine(), SSAOCombine::MULTIPLY);
    EXPECT_FALSE(read.isSSAOBentNormals());
    EXPECT_FALSE(read.isSSAOTemporal());
    EXPECT_FALSE(read.isSSAOHalfResolution());
    EXPECT_FALSE(read.isSSAODepthPyramid());
    EXPECT_EQ(read.getSSRMaxSteps(), 29);
    EXPECT_EQ(read.getBakeDepthTileSize(), 128);
}

// What a 1.4 editor cooked loads: the file as its writer laid it out (1.6's without the Water Wakes
// and physics world values that end the settings record, the record's length and the string table
// offset with them)
TEST(CookedScene, ReadsAnOlderMinorsContent) {
    using namespace jasperengine::cook;
    // 1.12 (S95 REQ-20) adds only to Script components, which this scene has none of; 1.15 (prefabs by
    // GUID) changes no scene record
    ASSERT_EQ(FORMAT_MINOR, 16) << "the 1.4 layout below is 1.16's without its Water Wakes and physics world values and the additions of 1.7 "
                                   "and later (asMinor6): cut the newer minor's values too";
    DecodedScene source = emptyScene();
    Scene* scene = source.scene->scene;
    scene->setPlanarReflectionFarClip(60.0f);
    scene->setWaterWakeResolution(WaterWakeResolution::HIGH);
    scene->setWaterWakeArea(32.0f);
    scene->setFixedTimestep(0.01f);
    scene->setLight2DSteps(6);
    const std::vector<uint8_t> bytes = asMinor6(editor::cook::SceneCooker::cookScene(scene, 4242, {}, NULL_ENTITY, SceneResources{}), settingsTailAfter(*scene, 6));
    const size_t cut = waterWakeTailBytes(*scene) + physicsWorldTailBytes(*scene);
    const uint32_t settingsLength = readLe32(bytes.data() + HEADER_BYTES);
    ASSERT_GT(settingsLength, cut);

    std::vector<uint8_t> v14(bytes.begin(), bytes.begin() + HEADER_BYTES);
    v14[6] = 4;
    v14[7] = 0;
    uint64_t stringsOffset = 0;
    for (int i = 0; i < 8; i++) stringsOffset |= uint64_t(bytes[20 + i]) << (8 * i);
    stringsOffset -= cut;
    for (int i = 0; i < 8; i++) v14[20 + i] = static_cast<uint8_t>(stringsOffset >> (8 * i));
    const uint32_t length = settingsLength - static_cast<uint32_t>(cut);
    for (int i = 0; i < 4; i++) v14.push_back(static_cast<uint8_t>(length >> (8 * i)));
    const size_t settingsEnd = HEADER_BYTES + 4 + settingsLength;
    v14.insert(v14.end(), bytes.begin() + HEADER_BYTES + 4, bytes.begin() + static_cast<std::ptrdiff_t>(settingsEnd - cut));
    v14.insert(v14.end(), bytes.begin() + static_cast<std::ptrdiff_t>(settingsEnd), bytes.end());
    ASSERT_EQ(v14.size(), bytes.size() - cut);

    DecodedScene loaded = emptyScene();
    // (a scene the loader fills: on, as a new one, so the record's own reading shows)
    loaded.scene->scene->setAmbientLight2DWithoutLights(true);
    std::string error;
    ASSERT_TRUE(CookedSceneLoader::loadScene(loaded.scene->scene, std::span<const uint8_t>(v14.data(), v14.size()), &error)) << error;
    const SceneSettings defaults;
    EXPECT_FLOAT_EQ(loaded.scene->scene->getPlanarReflectionFarClip(), 60.0f);
    EXPECT_EQ(loaded.scene->scene->getWaterWakeResolution(), defaults.waterWakeResolution);
    EXPECT_FLOAT_EQ(loaded.scene->scene->getWaterWakeArea(), defaults.waterWakeArea);
    EXPECT_EQ(loaded.scene->scene->getFixedTimestep(), defaults.fixedTimestep);
    EXPECT_EQ(loaded.scene->scene->getLight2DSteps(), 0);
    EXPECT_FALSE(loaded.scene->scene->isAmbientLight2DWithoutLights()) << "cooked before S78: drawn as it was";
    EXPECT_EQ(loaded.scene->scene->getHtmlUiRenderMode(), UIRenderMode::CAMERA) << "a 1.4 scene drew its UI in the camera pass";
    EXPECT_EQ(jasperengine::test::LogCapture::sinceTestStart().count(D_LOG_WARN, "newer editor"), 0u);
}

// Every list a scene preloads ships (S98 REQ-52: the cooked scene is every build's), and a 1.6
// file, which had the first four only, still gives them
TEST(CookedScene, SceneResourcesKeepEveryList) {
    DecodedScene source = emptyScene();
    SceneResources resources;
    resources.models = {"models/hero.gltf"};
    resources.clips = {"anim/walk.anim", "models/hero.gltf#Hit"};
    resources.vats = {"crowd/walk.vat"};
    resources.masks = {"anim/arm.mask"};
    resources.controllers = {"anim/granjero.controller"};
    resources.bitmapFonts = {"fonts/pixel.fnt"};
    const std::vector<uint8_t> bytes = editor::cook::SceneCooker::cookScene(source.scene->scene, 4242, {}, NULL_ENTITY, resources);
    const SceneResources read = CookedSceneLoader::sceneResources(std::span<const uint8_t>(bytes.data(), bytes.size()));
    EXPECT_EQ(read.models, resources.models);
    EXPECT_EQ(read.clips, resources.clips);
    EXPECT_EQ(read.vats, resources.vats);
    EXPECT_EQ(read.masks, resources.masks);
    EXPECT_EQ(read.controllers, resources.controllers);
    EXPECT_EQ(read.bitmapFonts, resources.bitmapFonts);

    SceneResources older = resources;
    older.vats.clear();
    older.masks.clear();
    older.controllers.clear();
    older.bitmapFonts.clear();
    const std::vector<uint8_t> v16 = asMinor6(editor::cook::SceneCooker::cookScene(source.scene->scene, 4242, {}, NULL_ENTITY, older),
                                             settingsTailAfter(*source.scene->scene, 6));
    const SceneResources readOlder = CookedSceneLoader::sceneResources(std::span<const uint8_t>(v16.data(), v16.size()));
    EXPECT_EQ(readOlder.models, resources.models);
    EXPECT_EQ(readOlder.clips, resources.clips);
    EXPECT_TRUE(readOlder.masks.empty());
    EXPECT_NO_ENGINE_ERRORS();
}

// S106 AC28 (R84, R91, R138): the cook solves a Rule layer into its cooked bakedTiles and gives a
// Values layer its value table, neither written into the scene itself; the loaded scene draws the
// same entries and builds its Values collider with no .tilerules to load; and a build ships a
// .tilerules only for a Values layer with Runtime Rules on
TEST(CookedScene, TileRulesShipCookedAndPlayWithoutTheAsset) {
    const char* const rulesPath = "cook-values.tilerules";
    const char* const tilesetPath = "cook-values.tileset";
    auto rules = std::make_shared<TileRulesData>();
    TileValueDef* solid = rules->addValue("Solid");
    solid->collision = TileValueCollision::Solid;
    solid->navArea = 2;
    TileRuleLayer walls;
    walls.name = "Walls";
    walls.groups.push_back(TileRuleGroup{});
    walls.groups[0].name = "Main";
    rules->layers.push_back(walls);
    TileRule* rule = rules->addRule(0, 0, 0x4242u);
    rule->pattern.cells[0] = TilePatternCell{TilePatternKind::Value, 1, ""};
    rule->tiles.push_back(TileRuleTile{TileRef{1, ""}, 1.0f});
    rule->offsetX = 2;
    TileRulesPool::set(rulesPath, rules);
    auto tiles = std::make_shared<TilesetData>();
    tiles->tileWidth = 16;
    tiles->tileHeight = 16;
    TilesetSource source;
    source.id = 0;
    tiles->sources.push_back(source);
    for (int i = 0; i < 2; i++) tiles->addTile(0, i, 0);
    TilesetPool::set(tilesetPath, tiles);

    DecodedScene from = emptyScene();
    Scene* scene = from.scene->scene;
    auto entityUnder = [&](Entity parent) {
        const Entity entity = scene->createEntity();
        scene->addComponent<Transform>(entity, Transform());
        if (parent != NULL_ENTITY) scene->addEntityChild(parent, entity, false);
        return entity;
    };
    const Entity grid = entityUnder(NULL_ENTITY);
    GridComponent cells;
    cells.cellSize = Vector2(16.0f, 16.0f);
    scene->addComponent<GridComponent>(grid, cells);
    const Entity values = entityUnder(grid);
    TilemapLayerComponent valuesLayer;
    valuesLayer.tileRules = AssetRef(rulesPath);
    valuesLayer.chunkSize = 8;
    for (int x = 0; x < 6; x++) valuesLayer.cells.edit().setTerrainValue(CellCoord{x, 0}, 1);
    scene->addComponent<TilemapLayerComponent>(values, valuesLayer);
    Rigidbody2DComponent body;
    body.type = BodyType::STATIC;
    scene->addComponent<Rigidbody2DComponent>(values, body);
    TilemapCollider2DComponent collider;
    collider.source = TileColliderSource::Values;
    scene->addComponent<TilemapCollider2DComponent>(values, collider);
    const Entity art = entityUnder(grid);
    TilemapLayerComponent ruleLayer;
    ruleLayer.tileset = AssetRef(tilesetPath);
    ruleLayer.tileRules = AssetRef(rulesPath);
    ruleLayer.ruleLayer = "Walls";
    ruleLayer.valueSource = values;
    ruleLayer.chunkSize = 8;
    scene->addComponent<TilemapLayerComponent>(art, ruleLayer);

    DecodedScene loaded;
    std::string error;
    ASSERT_TRUE(roundTrip(scene, {grid, values, art}, loaded, error)) << error;
    Scene* game = loaded.scene->scene;
    const TilemapLayerComponent& cookedValues = game->getComponent<TilemapLayerComponent>(values);
    const TilemapLayerComponent& cookedArt = game->getComponent<TilemapLayerComponent>(art);
    ASSERT_TRUE(cookedValues.valueTable.cooked) << "R138: the value table ships";
    ASSERT_EQ(cookedValues.valueTable.values.size(), 1u);
    EXPECT_EQ(cookedValues.valueTable.values[0].name, "Solid");
    EXPECT_EQ(cookedValues.valueTable.values[0].collision, TileValueCollision::Solid);
    EXPECT_EQ(cookedValues.valueTable.values[0].navArea, 2);
    ASSERT_TRUE(cookedArt.bakedTiles.isSet()) << "R138: the solved tiles ship";
    EXPECT_EQ(cookedArt.bakedTiles.read().entryCount(), 6u);
    ASSERT_EQ(cookedArt.bakedTiles.read().at(CellCoord{3, 0}).size(), 1u);
    EXPECT_EQ(cookedArt.bakedTiles.read().at(CellCoord{3, 0})[0].value, makeCellValue(1, 0));
    EXPECT_EQ(cookedArt.bakedTiles.read().at(CellCoord{3, 0})[0].offsetX, 2);
    EXPECT_EQ(cookedArt.valueSource, values);
    // the editor's own components gain nothing (D3: a scene stores values, never the output)
    EXPECT_FALSE(scene->getComponent<TilemapLayerComponent>(art).bakedTiles.isSet());
    EXPECT_FALSE(scene->getComponent<TilemapLayerComponent>(values).valueTable.isSet());
    const std::string saved = encodeSceneText(from);
    EXPECT_EQ(saved.find("bakedTiles"), std::string::npos);
    EXPECT_EQ(saved.find("valueTable"), std::string::npos);

    // a player: no .tilerules, and it never asks for one (R91); the art and the collider are there
    TileRulesPool::invalidate(rulesPath);
    const size_t warningsBefore = jasperengine::test::LogCapture::sinceTestStart().count(D_LOG_WARN, rulesPath);
    std::shared_ptr<TilemapSystem> tilemaps = game->getSystem<TilemapSystem>();
    tilemaps->update(1.0 / 60.0);
    tilemaps->update(1.0 / 60.0);
    EXPECT_EQ(game->getComponent<TilemapLayerComponent>(art).generatedTiles, 6u) << "the cooked entries are drawn as loaded";
    EXPECT_EQ(game->getComponent<TilemapLayerComponent>(art).ruleSolves, 0u) << "nothing solves at load";
    const TilemapCollider2DComponent& cookedCollider = game->getComponent<TilemapCollider2DComponent>(values);
    EXPECT_GT(cookedCollider.generatedChains + cookedCollider.generatedPolygons, 0u) << "its Values collider still blocks";
    EXPECT_EQ(TileRulesPool::find(rulesPath), nullptr);
    EXPECT_EQ(jasperengine::test::LogCapture::sinceTestStart().count(D_LOG_WARN, rulesPath), warningsBefore) << "no load was tried";

    // what ships: no .tilerules with Runtime Rules off; with it on, the asset of the layers reading it
    ModuleScan scan;
    scan.contents.push_back(ModuleContent{"scene Cooked", scene, {grid, values, art}});
    EXPECT_TRUE(editor::cook::tileRulesShippedAtRuntime(scan).empty());
    scene->getComponent<TilemapLayerComponent>(values).runtimeRules = true;
    const std::set<std::string> shipped = editor::cook::tileRulesShippedAtRuntime(scan);
    EXPECT_EQ(shipped, std::set<std::string>{rulesPath});
    TilesetPool::invalidate(tilesetPath);
}

TEST(RuntimeFields, Generated) {
    std::vector<std::string> errors;
    const std::string emitted = editor::cook::emitRuntimeFields(errors);
    for (const std::string& error : errors) {
        ADD_FAILURE() << error;
    }
    const fs::path committed = fs::path(JASPER_TEST_REPO_DIR) / "engine" / "core" / "serialization" / "RuntimeFields.gen.inc";
    std::ifstream in(committed, std::ios::binary);
    ASSERT_TRUE(in) << committed;
    std::stringstream text;
    text << in.rdbuf();
    EXPECT_TRUE(text.str() == emitted) << "engine/core/serialization/RuntimeFields.gen.inc is stale: regenerate it with "
                                          "jasperengine-editor reflect --emit-runtime-fields engine/core/serialization/RuntimeFields.gen.inc";
}

}  // namespace cooked_scene_test
