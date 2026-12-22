// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A reload that keeps a scene's GameObjects (MeshSystem::loadGLTF with skipEntities, as a saved
// scene or prefab loads a model) pairs the saved bone and node GameObjects with the file's nodes
// by name (MeshSystem::remapNodesByName, #588): a re-export that reorders the nodes keeps every
// joint on its bone, on the generated skeleton and on the node hierarchy; a node change the saved
// GameObjects cannot cover is an error. On the skinned strip of fixtures/picking (Strip, Root >
// Tip), with its nodes written again in another order. CPU only.
// A model's generated entities (nodes, bones, clips, tracks) are content: user ids even in a scene
// whose default pool is the system one (an editor preview's), so a file of more than 1000 of them loads whole.

#include "Engine.h"
#include "Scene.h"
#include "component/ActionComponent.h"
#include "component/AnimationComponent.h"
#include "component/BoneComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "ecs/EntityManager.h"
#include "object/Model.h"
#include "subsystem/MeshSystem.h"

#include "LogCapture.h"
#include "TempDir.h"

#include "json.hpp"
#include "tiny_gltf.h"

#include <gtest/gtest.h>

#include <fstream>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace GltfSkinRemapTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    nlohmann::json readStrip(){
        std::ifstream in(JASPER_TEST_ASSET_DIR "/picking/skinned_morph.gltf");
        std::stringstream text;
        text << in.rdbuf();
        return nlohmann::json::parse(text.str());
    }

    // a second skin (the same joints) makes the load build the whole node hierarchy
    nlohmann::json withHierarchy(nlohmann::json gltf){
        gltf["skins"].push_back(gltf["skins"][0]);
        return gltf;
    }

    // the file with node i written at moved[i], every reference to a node renumbered
    nlohmann::json reordered(nlohmann::json gltf, const std::vector<int>& moved){
        nlohmann::json nodes = nlohmann::json::array();
        for (size_t i = 0; i < moved.size(); i++) nodes.push_back(nullptr);
        for (size_t i = 0; i < moved.size(); i++){
            nlohmann::json node = gltf["nodes"][i];
            if (node.contains("children"))
                for (auto& child : node["children"]) child = moved[child.get<int>()];
            nodes[moved[i]] = node;
        }
        gltf["nodes"] = nodes;
        for (auto& skin : gltf["skins"]){
            for (auto& joint : skin["joints"]) joint = moved[joint.get<int>()];
            if (skin.contains("skeleton")) skin["skeleton"] = moved[skin["skeleton"].get<int>()];
        }
        for (auto& scene : gltf["scenes"])
            for (auto& node : scene["nodes"]) node = moved[node.get<int>()];
        return gltf;
    }

    // the strip's nodes: 0 Strip (mesh, skin), 1 Root, 2 Tip; re-exported as 0 Tip, 1 Strip, 2 Root
    const std::vector<int> kMoved = {1, 2, 0};

    class GltfSkinRemap : public ::testing::Test {
    protected:
        Scene scene;
        TempDir dir;

        std::string write(const std::string& name, const nlohmann::json& gltf){
            return dir.write(name, gltf.dump()).generic_string();
        }

        ModelComponent& modelOf(const Model& model){
            return scene.getComponent<ModelComponent>(model.getEntity());
        }

        // the joints the strip's skin binds after a reload of `file` that keeps the GameObjects
        std::vector<Entity> reloadJoints(Model& model, const std::string& file){
            EXPECT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file, false, true, false)) << file;
            const ModelComponent& component = modelOf(model);
            EXPECT_FALSE(component.skinBindings.empty());
            return component.skinBindings.empty() ? std::vector<Entity>() : component.skinBindings[0].joints;
        }
    };

}

TEST_F(GltfSkinRemap, ReorderedNodesKeepTheSkeletonsBones){
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(write("strip.gltf", readStrip())));
    ModelComponent& loaded = modelOf(model);
    ASSERT_TRUE(loaded.nodesIdMapping.empty()) << "one skin, no animation: a generated skeleton";
    ASSERT_EQ(loaded.bonesIdMapping.size(), 2u);
    const Entity root = loaded.bonesIdMapping.at(1), tip = loaded.bonesIdMapping.at(2);
    ASSERT_EQ(loaded.skinBindings.at(0).joints, (std::vector<Entity>{root, tip}));

    LogCapture log;
    EXPECT_EQ(reloadJoints(model, write("reexport.gltf", reordered(readStrip(), kMoved))), (std::vector<Entity>{root, tip}));
    const ModelComponent& reloaded = modelOf(model);
    EXPECT_EQ(reloaded.bonesIdMapping, (std::map<int, Entity>{{0, tip}, {2, root}}));
    EXPECT_EQ(reloaded.bonesNameMapping, (std::map<std::string, Entity>{{"Root", root}, {"Tip", tip}}));
    EXPECT_EQ(scene.getComponent<BoneComponent>(root).index, 0);
    EXPECT_EQ(scene.getComponent<BoneComponent>(tip).index, 1);
    EXPECT_EQ(log.count(D_LOG_WARN, "paired its GameObjects again by name"), 1u);
    EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
}

TEST_F(GltfSkinRemap, ReorderedNodesKeepTheHierarchysNodes){
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(write("strip.gltf", withHierarchy(readStrip()))));
    ModelComponent& loaded = modelOf(model);
    ASSERT_EQ(loaded.nodesIdMapping.size(), 3u) << "two skins: the node hierarchy";
    const Entity strip = loaded.nodesIdMapping.at(0), root = loaded.nodesIdMapping.at(1), tip = loaded.nodesIdMapping.at(2);
    ASSERT_EQ(loaded.meshNodesMapping, (std::map<int, Entity>{{0, strip}}));

    LogCapture log;
    EXPECT_EQ(reloadJoints(model, write("reexport.gltf", reordered(withHierarchy(readStrip()), kMoved))), (std::vector<Entity>{root, tip}));
    const ModelComponent& reloaded = modelOf(model);
    EXPECT_EQ(reloaded.nodesIdMapping, (std::map<int, Entity>{{0, tip}, {1, strip}, {2, root}}));
    EXPECT_EQ(reloaded.meshNodesMapping, (std::map<int, Entity>{{1, strip}}));
    EXPECT_EQ(reloaded.bonesIdMapping, (std::map<int, Entity>{{0, tip}, {2, root}}));
    EXPECT_EQ(reloaded.skinBindings.at(0).mesh, strip);
    EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
}

TEST_F(GltfSkinRemap, ANodeTheSavedBonesCannotCoverIsAnError){
    // the re-export renamed Tip: no saved GameObject is its joint any more
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(write("strip.gltf", readStrip())));
    const Entity root = modelOf(model).bonesIdMapping.at(1);
    nlohmann::json renamed = reordered(readStrip(), kMoved);
    renamed["nodes"][0]["name"] = "Tip_end";

    LogCapture log;
    const std::vector<Entity> joints = reloadJoints(model, write("renamed.gltf", renamed));
    EXPECT_EQ(joints, (std::vector<Entity>{root, NULL_ENTITY}));
    EXPECT_EQ(log.count(D_LOG_ERROR, "its nodes changed since the scene was saved"), 1u) << log.describeErrors();
    EXPECT_EQ(log.count(D_LOG_ERROR, "\"Tip_end\""), 1u) << log.describeErrors();
}

TEST_F(GltfSkinRemap, AnUnchangedFileKeepsItsMappings){
    Model model(&scene);
    const std::string file = write("strip.gltf", readStrip());
    ASSERT_TRUE(model.loadModel(file));
    const std::map<int, Entity> bones = modelOf(model).bonesIdMapping;

    LogCapture log;
    EXPECT_EQ(reloadJoints(model, file), (std::vector<Entity>{bones.at(1), bones.at(2)}));
    EXPECT_EQ(modelOf(model).bonesIdMapping, bones);
    EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
    EXPECT_EQ(log.count(D_LOG_WARN, "paired its GameObjects again"), 0u);
}

namespace {

    // `nodes` nodes under the scene, the first with a triangle, and one clip moving every node:
    // a node entity and a track entity each
    std::string writeManyNodes(const TempDir& dir, int nodes){
        std::string bin(76, '\0');
        const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        const uint16_t indices[4] = {0, 1, 2, 0};
        const float times[2] = {0, 1};
        const float moves[6] = {0, 0, 0, 0, 1, 0};
        std::memcpy(&bin[0], positions, sizeof(positions));
        std::memcpy(&bin[36], indices, sizeof(indices));
        std::memcpy(&bin[44], times, sizeof(times));
        std::memcpy(&bin[52], moves, sizeof(moves));
        dir.write("many.bin", bin);
        nlohmann::json list = nlohmann::json::array();
        nlohmann::json roots = nlohmann::json::array();
        nlohmann::json channels = nlohmann::json::array();
        for (int i = 0; i < nodes; i++){
            nlohmann::json node = {{"name", "Node" + std::to_string(i)}};
            if (i == 0) node["mesh"] = 0;
            list.push_back(node);
            roots.push_back(i);
            channels.push_back({{"sampler", 0}, {"target", {{"node", i}, {"path", "translation"}}}});
        }
        auto view = [](int offset, int length){ return nlohmann::json{{"buffer", 0}, {"byteOffset", offset}, {"byteLength", length}}; };
        const nlohmann::json gltf = {
            {"asset", {{"version", "2.0"}}},
            {"scene", 0},
            {"scenes", {{{"nodes", roots}}}},
            {"nodes", list},
            {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"indices", 1}}}}}}},
            {"animations", {{{"name", "Wave"}, {"samplers", {{{"input", 2}, {"output", 3}}}}, {"channels", channels}}}},
            {"buffers", {{{"uri", "many.bin"}, {"byteLength", bin.size()}}}},
            {"bufferViews", {view(0, 36), view(36, 6), view(44, 8), view(52, 24)}},
            {"accessors", {
                {{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
                {{"bufferView", 1}, {"componentType", 5123}, {"count", 3}, {"type", "SCALAR"}},
                {{"bufferView", 2}, {"componentType", 5126}, {"count", 2}, {"type", "SCALAR"}, {"min", {0}}, {"max", {1}}},
                {{"bufferView", 3}, {"componentType", 5126}, {"count", 2}, {"type", "VEC3"}}}},
        };
        return dir.write("many.gltf", gltf.dump()).generic_string();
    }

}

TEST(GltfModelEntities, AFileOfMoreThanTheSystemIdsLoadsWholeInASystemPoolScene){
    TempDir dir;
    const int nodes = 1100;
    const std::string file = writeManyNodes(dir, nodes);
    Scene scene(EntityPool::System);   // as an editor preview's
    Model model(&scene);
    LogCapture log;
    ASSERT_TRUE(model.loadModel(file));
    EXPECT_EQ(log.count(D_LOG_ERROR, "No free system entity"), 0u);
    const ModelComponent& component = scene.getComponent<ModelComponent>(model.getEntity());
    ASSERT_EQ(component.nodesIdMapping.size(), static_cast<size_t>(nodes));
    size_t systemIds = 0;
    for (const auto& [node, entity] : component.nodesIdMapping)
        if (entity <= EntityManager::lastSystemEntity()) systemIds++;
    EXPECT_EQ(systemIds, 0u) << "the file's nodes take user ids";
    ASSERT_EQ(component.animations.size(), 1u);
    EXPECT_GT(component.animations.front(), EntityManager::lastSystemEntity()) << "and its clip";
}


// Removed Parts (#1061, ModelComponent::removedParts): a model leaves out the nodes its list names
// and everything under them. The loads make no GameObject for them and build none of their meshes,
// in every layout and in the reload a saved scene or a player does; the parse stays the pooled one.

namespace {

    // Car > Body, Spoiler > Wing, Wheel, Bolt, Bolt: four parts drawing a triangle each and two
    // empty nodes of one name; `clip` adds a take moving Spoiler and Body, `marked` makes Car the
    // model's own root (Collapse Single Root)
    std::string writeCar(const TempDir& dir, const std::string& name, bool clip, bool marked = false){
        std::string bin(76, '\0');
        const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        const uint16_t indices[4] = {0, 1, 2, 0};
        const float times[2] = {0, 1};
        const float moves[6] = {0, 0, 0, 0, 1, 0};
        std::memcpy(&bin[0], positions, sizeof(positions));
        std::memcpy(&bin[36], indices, sizeof(indices));
        std::memcpy(&bin[44], times, sizeof(times));
        std::memcpy(&bin[52], moves, sizeof(moves));
        dir.write(name + ".bin", bin);
        auto view = [](int offset, int length){ return nlohmann::json{{"buffer", 0}, {"byteOffset", offset}, {"byteLength", length}}; };
        nlohmann::json root = {{"nodes", {0}}};
        if (marked) root["extras"] = {{"jasperengineModelRoot", true}};
        nlohmann::json gltf = {
            {"asset", {{"version", "2.0"}}},
            {"scene", 0},
            {"scenes", {root}},
            {"nodes", {
                {{"name", "Car"}, {"children", {1, 2, 3, 5, 6}}},
                {{"name", "Body"}, {"mesh", 0}},
                {{"name", "Spoiler"}, {"mesh", 0}, {"translation", {0, 1, 0}}, {"children", {4}}},
                {{"name", "Wheel"}, {"mesh", 0}, {"translation", {1, 0, 0}}},
                {{"name", "Wing"}, {"mesh", 0}, {"translation", {0, 0.5, 0}}},
                {{"name", "Bolt"}},
                {{"name", "Bolt"}}}},
            {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"indices", 1}}}}}}},
            {"buffers", {{{"uri", name + ".bin"}, {"byteLength", bin.size()}}}},
            {"bufferViews", {view(0, 36), view(36, 6), view(44, 8), view(52, 24)}},
            {"accessors", {
                {{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
                {{"bufferView", 1}, {"componentType", 5123}, {"count", 3}, {"type", "SCALAR"}},
                {{"bufferView", 2}, {"componentType", 5126}, {"count", 2}, {"type", "SCALAR"}, {"min", {0}}, {"max", {1}}},
                {{"bufferView", 3}, {"componentType", 5126}, {"count", 2}, {"type", "VEC3"}}}},
        };
        if (clip){
            gltf["animations"] = {{{"name", "Lift"}, {"samplers", {{{"input", 2}, {"output", 3}}}},
                                   {"channels", {{{"sampler", 0}, {"target", {{"node", 2}, {"path", "translation"}}}},
                                                 {{"sampler", 0}, {"target", {{"node", 1}, {"path", "translation"}}}}}}}};
        }
        return dir.write(name + ".gltf", gltf.dump()).generic_string();
    }

    // the GameObjects named `name` at or under `root`
    int namedUnder(Scene& scene, Entity root, const std::string& name){
        int count = scene.getEntityName(root) == name ? 1 : 0;
        auto transforms = scene.getComponentArray<Transform>();
        for (size_t i = 0; i < transforms->size(); i++){
            const Entity entity = transforms->getEntity(i);
            if (entity != root && scene.isParentOf(root, entity) && scene.getEntityName(entity) == name) count++;
        }
        return count;
    }

    // the meshes with geometry the model's GameObjects hold
    int meshesUnder(Scene& scene, Entity root){
        int count = 0;
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++){
            const Entity entity = meshes->getEntity(i);
            if ((entity == root || scene.isParentOf(root, entity)) && meshes->getComponentFromIndex(i).numSubmeshes > 0) count++;
        }
        return count;
    }

    std::vector<std::string> carNames(){ return {"Car", "Body", "Spoiler", "Wheel", "Wing", "Bolt", "Bolt"}; }
    std::vector<std::vector<int>> carChildren(){ return {{1, 2, 3, 5, 6}, {}, {4}, {}, {}, {}, {}}; }

}

TEST(GltfRemovedParts, PathsNamesAndSubtreesNameTheNodes){
    const MeshSystem::RemovedParts parts = MeshSystem::resolveRemovedParts(carNames(), carChildren(), -1,
        {"Car/Spoiler", "Wheel", "Car/Bolt#1", "Bolt", "Car/Nope"});
    EXPECT_EQ(parts.nodes, (std::vector<bool>{false, false, true, true, true, false, true}))
        << "a path, a name the file has once, a duplicate by its #index; Wing goes with Spoiler";
    EXPECT_EQ(parts.matched, (std::vector<int>{2, 3, 6, -1, -1}));
    EXPECT_EQ(parts.unmatched, (std::vector<std::string>{"Bolt", "Car/Nope"})) << "a name twice in the file, and no node";
    // Only the indexed Bolt needs the exact path below the collapsed root. Unique names also match by leaf.
    const MeshSystem::RemovedParts collapsed = MeshSystem::resolveRemovedParts(carNames(), carChildren(), 0, {"Spoiler", "Car/Wheel", "Bolt#1"});
    EXPECT_EQ(collapsed.nodes, (std::vector<bool>{false, false, true, true, true, false, true}));
    EXPECT_TRUE(collapsed.unmatched.empty());
}

TEST(GltfRemovedParts, ALoadMakesNothingForTheRemovedNodesInEveryLayout){
    TempDir dir;
    struct Layout { const char* name; bool clip; bool preserve; };
    for (const Layout& layout : {Layout{"flat parts", false, false}, Layout{"node hierarchy", false, true}, Layout{"a clip's hierarchy", true, false}}){
        SCOPED_TRACE(layout.name);
        const std::string file = writeCar(dir, std::string("car_") + (layout.clip ? "clip" : "plain"), layout.clip);
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(layout.preserve);
        model.setRemovedParts({"Car/Spoiler"});
        LogCapture log;
        ASSERT_TRUE(model.loadModel(file));
        const Entity entity = model.getEntity();
        auto check = [&](const char* when){
            SCOPED_TRACE(when);
            EXPECT_EQ(namedUnder(scene, entity, "Spoiler"), 0) << "no GameObject for the removed node";
            EXPECT_EQ(namedUnder(scene, entity, "Wing"), 0) << "nor for the node under it";
            EXPECT_EQ(namedUnder(scene, entity, "Body"), 1);
            EXPECT_EQ(namedUnder(scene, entity, "Wheel"), 1);
            EXPECT_EQ(meshesUnder(scene, entity), 2) << "only Body's and Wheel's meshes are built";
            const ModelComponent& component = scene.getComponent<ModelComponent>(entity);
            EXPECT_EQ(component.meshNodesMapping.count(2), 0u);
            EXPECT_EQ(component.meshNodesMapping.count(4), 0u);
            EXPECT_EQ(component.removedParts, (std::vector<std::string>{"Car/Spoiler"}));
        };
        check("first load");
        if (layout.clip){
            // the take keeps Body's track; Spoiler's is dropped, never pointed at the model itself
            const ModelComponent& component = scene.getComponent<ModelComponent>(entity);
            ASSERT_EQ(component.animations.size(), 1u);
            const AnimationComponent& take = scene.getComponent<AnimationComponent>(component.animations[0]);
            ASSERT_EQ(take.actions.size(), 1u);
            const Entity target = scene.getComponent<ActionComponent>(take.actions[0].action).target;
            EXPECT_NE(target, entity) << "no track moves the model";
            EXPECT_EQ(scene.getEntityName(target), "Body");
        }
        // what a saved scene and a player do: the reload that keeps the GameObjects it has
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(entity, file, false, true, false));
        check("reload keeping the GameObjects");
        EXPECT_EQ(log.count(D_LOG_WARN, "Removed Parts"), 0u);
        EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
    }
}

TEST(GltfRemovedParts, TwoModelsOfOneFileEachLoadTheirOwnParts){
    TempDir dir;
    const std::string file = writeCar(dir, "shared", false);
    Scene scene;
    Model trimmed(&scene);
    trimmed.setRemovedParts({"Car/Spoiler"});
    ASSERT_TRUE(trimmed.loadModel(file));
    Model whole(&scene);
    ASSERT_TRUE(whole.loadModel(file));
    EXPECT_EQ(scene.getComponent<ModelComponent>(trimmed.getEntity()).gltfModel,
              scene.getComponent<ModelComponent>(whole.getEntity()).gltfModel) << "one pooled parse";
    EXPECT_EQ(namedUnder(scene, trimmed.getEntity(), "Spoiler"), 0);
    EXPECT_EQ(meshesUnder(scene, trimmed.getEntity()), 2);
    EXPECT_EQ(namedUnder(scene, whole.getEntity(), "Spoiler"), 1) << "the other model of the file is whole";
    EXPECT_EQ(namedUnder(scene, whole.getEntity(), "Wing"), 1);
    EXPECT_EQ(meshesUnder(scene, whole.getEntity()), 4);
}

TEST(GltfRemovedParts, APathTheFileLacksIsKeptAndSaidOnce){
    TempDir dir;
    const std::string file = writeCar(dir, "lacks", false);
    Scene scene;
    Model model(&scene);
    model.setRemovedParts({"Car/Nope", "Car/Wheel"});
    LogCapture log;
    ASSERT_TRUE(model.loadModel(file));
    EXPECT_EQ(namedUnder(scene, model.getEntity(), "Wheel"), 0) << "the entry that matches applies";
    EXPECT_EQ(log.count(D_LOG_WARN, "\"Car/Nope\""), 1u);
    ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file, false, true, false));
    EXPECT_EQ(log.count(D_LOG_WARN, "\"Car/Nope\""), 1u) << "said once";
    EXPECT_EQ(model.getRemovedParts(), (std::vector<std::string>{"Car/Nope", "Car/Wheel"})) << "kept: a later file may have it";
    EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
}

TEST(GltfRemovedParts, GameObjectsAnOlderEditorSavedAreShownAndSaidOnce){
    // the list in the file, and the GameObject an editor without Removed Parts made again and saved
    TempDir dir;
    const std::string file = writeCar(dir, "stale", false);
    Scene scene;
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(file));
    const Entity entity = model.getEntity();
    const Entity wheel = scene.getComponent<ModelComponent>(entity).meshNodesMapping.at(3);
    model.setRemovedParts({"Car/Wheel"});
    LogCapture log;
    for (int load = 0; load < 2; load++){
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(entity, file, false, true, false));
        EXPECT_TRUE(scene.isEntityCreated(wheel)) << "the saved GameObject stays";
        EXPECT_EQ(scene.getComponent<ModelComponent>(entity).meshNodesMapping.count(3), 1u);
        EXPECT_GT(scene.getComponent<MeshComponent>(wheel).numSubmeshes, 0u) << "and draws";
    }
    EXPECT_EQ(log.count(D_LOG_WARN, "an editor without Removed Parts saved the scene again"), 1u) << "said once";
    EXPECT_EQ(log.count(D_LOG_WARN, "set model.removedParts again"), 1u) << "with what to do";
    // removed again (the editor's reload does this): nothing more to say
    scene.destroyEntity(wheel);
    scene.getComponent<ModelComponent>(entity).meshNodesMapping.erase(3);
    ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(entity, file, false, true, false));
    EXPECT_EQ(namedUnder(scene, entity, "Wheel"), 0);
    EXPECT_EQ(log.count(D_LOG_WARN, "an editor without Removed Parts"), 1u);
}

TEST(GltfRemovedParts, RefusalsNameTheReasonAndTheRoute){
    TempDir dir;
    tinygltf::Model car, animated, marked, strip;
    std::string error;
    ASSERT_TRUE(MeshSystem::parseGLTFFile(writeCar(dir, "refuse", false), car, &error)) << error;
    ASSERT_TRUE(MeshSystem::parseGLTFFile(writeCar(dir, "refuse_clip", true), animated, &error)) << error;
    ASSERT_TRUE(MeshSystem::parseGLTFFile(writeCar(dir, "refuse_marked", false, true), marked, &error)) << error;
    ASSERT_TRUE(MeshSystem::parseGLTFFile(dir.write("strip.gltf", withHierarchy(readStrip()).dump()).generic_string(), strip, &error)) << error;
    ModelComponent plain;
    ModelComponent merged;
    merged.mergeStaticMeshes = true;
    ModelComponent hierarchy;
    hierarchy.nodesIdMapping = {{0, 1}};
    struct Case { const char* name; const tinygltf::Model* gltf; const ModelComponent* model; std::vector<std::string> parts; bool clips;
                  std::vector<std::string> says; };
    for (const Case& c : {
            Case{"a part", &car, &plain, {"Car/Spoiler"}, false, {}},
            Case{"the last mesh", &car, &plain, {"Car/Body", "Car/Spoiler", "Car/Wheel"}, false, {"no mesh", "delete the model"}},
            Case{"a merged model", &car, &merged, {"Car/Wheel"}, false, {"Merge Static Meshes", "turn Merge Static Meshes off"}},
            Case{"the collapsed root", &marked, &plain, {"Car"}, false, {"own root", "delete the model"}},
            Case{"a part the model's clips animate", &animated, &plain, {"Car/Spoiler"}, true,
                 {"animated by the model's clip \"Lift\"", "set_entity_state", "animationEntities"}},
            Case{"the same, played by an Animation Player", &animated, &plain, {"Car/Spoiler"}, false, {}},
            Case{"a bone of a skin that stays", &strip, &hierarchy, {"Root"}, false, {"bone of the skinned mesh \"Strip\"", "remove that mesh too"}}}){
        SCOPED_TRACE(c.name);
        const MeshSystem::RemovedParts parts = MeshSystem::resolveRemovedParts(*c.gltf, c.parts);
        const std::string refusal = MeshSystem::removedPartsRefusal(*c.gltf, *c.model, parts.nodes, c.clips);
        if (c.says.empty()){
            EXPECT_EQ(refusal, "");
        }
        for (const std::string& text : c.says){
            EXPECT_NE(refusal.find(text), std::string::npos) << refusal;
        }
    }
    // a load leaves a list it cannot apply out, says so once, and loads the model whole
    Scene scene;
    Model model(&scene);
    model.setRemovedParts({"Car/Body", "Car/Spoiler", "Car/Wheel"});
    LogCapture log;
    ASSERT_TRUE(model.loadModel(writeCar(dir, "refuse_load", false)));
    EXPECT_EQ(meshesUnder(scene, model.getEntity()), 4);
    EXPECT_EQ(log.count(D_LOG_WARN, "its Removed Parts are not applied"), 1u);
}

TEST(GltfRemovedParts, KeepOnlyThisPartLeavesOutEveryOtherBranch){
    TempDir dir;
    tinygltf::Model car, marked;
    std::string error;
    ASSERT_TRUE(MeshSystem::parseGLTFFile(writeCar(dir, "keep", false), car, &error)) << error;
    ASSERT_TRUE(MeshSystem::parseGLTFFile(writeCar(dir, "keep_marked", false, true), marked, &error)) << error;
    // Wing: its holders (Car, Spoiler) stay; each other branch goes by its highest node
    EXPECT_EQ(MeshSystem::removedPartsKeepingOnly(car, 4), (std::vector<std::string>{"Car/Body", "Car/Wheel", "Car/Bolt", "Car/Bolt#1"}));
    EXPECT_EQ(MeshSystem::removedPartsKeepingOnly(car, 2), (std::vector<std::string>{"Car/Body", "Car/Wheel", "Car/Bolt", "Car/Bolt#1"}))
        << "Spoiler keeps Wing, under it";
    // collapsed, Car is the model itself: never an entry
    EXPECT_EQ(MeshSystem::removedPartsKeepingOnly(marked, 3), (std::vector<std::string>{"Body", "Spoiler", "Bolt", "Bolt#1"}));
    EXPECT_TRUE(MeshSystem::removedPartsKeepingOnly(car, 99).empty());
    // what it leaves is the list a load applies: Wing's branch alone draws
    const MeshSystem::RemovedParts parts = MeshSystem::resolveRemovedParts(car, MeshSystem::removedPartsKeepingOnly(car, 4));
    EXPECT_EQ(parts.nodes, (std::vector<bool>{false, true, false, true, false, true, true}));
    EXPECT_EQ(MeshSystem::removedPartsRefusal(car, ModelComponent(), parts.nodes, false), "");
}

}  // namespace GltfSkinRemapTest_cpp
