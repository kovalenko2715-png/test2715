// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The editor side of Spring Bones and Wear on Skeleton (docs/specs/skeleton-sharing-spring-bones-
// variations.md AC6, AC7, AC13; R11, R12, R16, R34, R40): the Spring Bones rows and labels, Add
// Component > Animation, a chains or colliders edit as one undo step and the YAML round trip with
// nothing runtime saved; Wear on Selected Character's plan (the character is the one with an
// Animator, else the last selected) and its one undo step named "Wear on <character>"; the Model's
// rootBoneSource written only when set and read back, a missing key read as none.

#include "Project.h"
#include "Stream.h"
#include "animation/ModelWearEdit.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "command/UndoFakeCommand.h"
#include "component/AnimatorComponent.h"
#include "component/MeshComponent.h"
#include "subsystem/MeshSystem.h"
#include "component/ModelComponent.h"
#include "component/SpringBonesComponent.h"
#include "component/Transform.h"
#include "reflect/Reflect.h"
#include "window/dialog/ComponentAddDialog.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace SpringBonesWearEditTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace fs = std::filesystem;

TEST(SpringBonesEdit, RowsLabelsAndAddComponent) {
    const reflect::ComponentDesc& desc = *reflect::find(ComponentType::SpringBonesComponent);
    EXPECT_STREQ(desc.displayName, "Spring Bones");
    EXPECT_EQ(reflect::findByKey("spring_bones"), &desc) << "the MCP spelling";
    EXPECT_TRUE(ComponentAddDialog::isListed(ComponentType::SpringBonesComponent));
    for (const char* name : {"enabled", "chains", "colliders", "teleportDistance"}) EXPECT_NE(reflect::findField(desc, name), nullptr) << name;
    EXPECT_EQ(reflect::label(*reflect::findField(desc, "teleportDistance")), "Teleport Distance");

    // the YAML round trip keeps the settings and saves nothing of the runtime
    SpringBonesComponent component;
    SpringBoneChain chain;
    chain.name = "Tail";
    chain.rootBone = "Tail1";
    chain.stiffness = 0.3f;
    chain.angleLimit = 45.0f;
    component.chains.push_back(chain);
    SpringBoneCollider collider;
    collider.shape = SpringColliderShape::CAPSULE;
    collider.bone = "Spine";
    collider.length = 0.4f;
    component.colliders.push_back(collider);
    component.resetRequested = true;
    component.pendingImpulse = Vector3(1, 2, 3);
    const YAML::Node encoded = reflect::encode(desc, &component, reflect::EncodeContext{});
    const std::string text = YAML::Dump(encoded);
    EXPECT_EQ(text.find("resetRequested"), std::string::npos) << text;
    EXPECT_EQ(text.find("pendingImpulse"), std::string::npos) << text;
    EXPECT_NE(text.find("capsule"), std::string::npos) << text;
    SpringBonesComponent decoded;
    reflect::DecodeContext context;
    context.component = desc.key;
    reflect::DecodeReport report;
    reflect::decode(desc, YAML::Load(YAML::Dump(encoded)), &decoded, context, report);
    EXPECT_TRUE(report.skipped.empty());
    EXPECT_EQ(decoded.chains, component.chains);
    EXPECT_EQ(decoded.colliders, component.colliders);
}

TEST(ModelWearEdit, RootBoneSourceIsWrittenOnlyWhenSet) {
    ModelComponent model;
    YAML::Node node = Stream::encodeModelComponent(model);
    EXPECT_FALSE(node["rootBoneSource"].IsDefined()) << "files with models save as before";
    model.rootBoneSource = 42;
    node = Stream::encodeModelComponent(model);
    ASSERT_TRUE(node["rootBoneSource"].IsDefined());
    EXPECT_EQ(Stream::decodeModelComponent(node).rootBoneSource, 42u);
    // a node without the key reads as none, even onto a model that wore one
    ModelComponent old;
    old.rootBoneSource = 7;
    EXPECT_EQ(Stream::decodeModelComponent(Stream::encodeModelComponent(ModelComponent()), &old).rootBoneSource, NULL_ENTITY);
}

class SpringBonesWearProject : public ::testing::Test {
protected:
    UndoStatics statics;
    jasperengine::test::TestTempDir dir{"springwear"};
    std::unique_ptr<Project> project;
    SceneProject* scene = nullptr;
    uint32_t sceneId = 0;

    void SetUp() override {
        fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        ASSERT_TRUE(project->loadProject(dir.path(), false));
        for (SceneProject& candidate : project->getScenes()) {
            if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
        }
        for (SceneProject& candidate : project->getScenes()) {
            if (candidate.scene && candidate.name == "Main Scene") scene = &candidate;
        }
        ASSERT_NE(scene, nullptr);
        sceneId = scene->id;
        project->setSelectedSceneId(sceneId);
    }

    void TearDown() override {
        if (project) closeProject(*project);
        project.reset();
    }

    Entity model(const std::string& name) {
        const Entity entity = scene->scene->createUserEntity();
        scene->scene->setEntityName(entity, name);
        scene->scene->addComponent<Transform>(entity, {});
        ModelComponent component;
        component.needUpdateModel = false;
        scene->scene->addComponent<ModelComponent>(entity, component);
        return entity;
    }

    CommandHistory* history() { return CommandHandle::get(sceneId); }
};

TEST_F(SpringBonesWearProject, ChainsAndCollidersEditsAreOneUndoStep) {
    const Entity rig = model("Rig");
    scene->scene->addComponent<SpringBonesComponent>(rig, {});
    std::vector<SpringBoneChain> chains(1);
    chains[0].name = "Hair";
    chains[0].rootBone = "Hair1";
    ASSERT_TRUE(history()->addCommand(new PropertyCmd<std::vector<SpringBoneChain>>(project.get(), sceneId, rig, ComponentType::SpringBonesComponent,
                                                                                    "chains", chains)));
    EXPECT_EQ(scene->scene->getComponent<SpringBonesComponent>(rig).chains, chains);
    std::vector<SpringBoneCollider> colliders(2);
    colliders[1].radius = 0.2f;
    ASSERT_TRUE(history()->addCommand(new PropertyCmd<std::vector<SpringBoneCollider>>(project.get(), sceneId, rig,
                                                                                       ComponentType::SpringBonesComponent, "colliders", colliders)));
    EXPECT_EQ(scene->scene->getComponent<SpringBonesComponent>(rig).colliders.size(), 2u);
    ASSERT_TRUE(history()->undo());
    EXPECT_TRUE(scene->scene->getComponent<SpringBonesComponent>(rig).colliders.empty()) << "a handle drag's edit undone in one step";
    ASSERT_TRUE(history()->undo());
    EXPECT_TRUE(scene->scene->getComponent<SpringBonesComponent>(rig).chains.empty());
}

TEST_F(SpringBonesWearProject, WearOnSelectedCharacterIsOneUndoStep) {
    const Entity hero = model("Hero");
    const Entity coat = model("Coat");
    const Entity helmet = model("Helmet");
    Entity character = NULL_ENTITY;
    std::vector<Entity> wearers;
    std::string reason;
    EXPECT_FALSE(modelwear::planWear(scene->scene, {coat}, character, wearers, reason));
    EXPECT_NE(reason.find("two or more"), std::string::npos) << reason;

    // without an Animator the last selected is the character
    ASSERT_TRUE(modelwear::planWear(scene->scene, {coat, helmet, hero}, character, wearers, reason)) << reason;
    EXPECT_EQ(character, hero);
    EXPECT_EQ(wearers, (std::vector<Entity>{coat, helmet}));
    // the one with an Animator wins whatever the order
    scene->scene->addComponent<AnimatorComponent>(hero, {});
    ASSERT_TRUE(modelwear::planWear(scene->scene, {hero, coat, helmet}, character, wearers, reason)) << reason;
    EXPECT_EQ(character, hero);

    Command* wear = modelwear::wearCommand(project.get(), sceneId, scene->scene, character, wearers);
    ASSERT_NE(wear, nullptr);
    EXPECT_EQ(wear->describe(), "Wear on Hero");
    ASSERT_TRUE(history()->addCommand(wear));
    EXPECT_EQ(scene->scene->getComponent<ModelComponent>(coat).rootBoneSource, hero);
    EXPECT_EQ(scene->scene->getComponent<ModelComponent>(helmet).rootBoneSource, hero);
    EXPECT_EQ(modelwear::wearCommand(project.get(), sceneId, scene->scene, hero, wearers), nullptr) << "already worn: nothing to do";
    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(scene->scene->getComponent<ModelComponent>(coat).rootBoneSource, NULL_ENTITY);
    EXPECT_EQ(scene->scene->getComponent<ModelComponent>(helmet).rootBoneSource, NULL_ENTITY);
    EXPECT_FALSE(history()->canUndo()) << "one step";

    // a model that wears the character cannot be its character
    scene->scene->getComponent<ModelComponent>(hero).rootBoneSource = coat;
    EXPECT_FALSE(modelwear::planWear(scene->scene, {coat, hero}, character, wearers, reason));
    EXPECT_NE(reason.find("cycle"), std::string::npos) << reason;
}

// review F1 (S63): wearing a skeleton changes nothing saved. A scene saved before the wear applies
// and one saved after it are the same bytes; the outfit's own bones stay active; clearing the field
// gives the skins their own joints back
TEST_F(SpringBonesWearProject, WearingChangesNothingSaved) {
    Scene* sc = scene->scene;
    auto bone = [&](Entity parent, const std::string& name) {
        const Entity entity = sc->createUserEntity();
        sc->setEntityName(entity, name);
        sc->addComponent<Transform>(entity, {});
        sc->addEntityChild(parent, entity, false);
        scene->entities.push_back(entity);
        return entity;
    };
    auto skinned = [&](const std::string& name, const std::vector<std::string>& bones, std::vector<Entity>& made) {
        const Entity root = model(name);
        // GameObjects of the scene, so a save writes them
        scene->entities.push_back(root);
        Entity parent = root;
        for (const std::string& b : bones) made.push_back(parent = bone(parent, b));
        const Entity meshEntity = bone(root, name + "Mesh");
        MeshComponent mesh;
        mesh.bonesMatrix.resize(bones.size());
        sc->addComponent<MeshComponent>(meshEntity, mesh);
        ModelComponent& component = sc->getComponent<ModelComponent>(root);
        component.loadGeneration = 1;
        ModelSkinBinding binding;
        binding.mesh = meshEntity;
        for (size_t i = 0; i < made.size(); i++) {
            component.nodesIdMapping[(int)i] = made[i];
            binding.joints.push_back(made[i]);
            binding.inverseBindMatrices.push_back(Matrix4());
        }
        component.skinBindings.push_back(binding);
        return root;
    };
    std::vector<Entity> heroBones, coatBones;
    const Entity hero = skinned("Hero", {"Hips", "Spine"}, heroBones);
    const Entity coat = skinned("Coat", {"Hips", "Spine", "Tail"}, coatBones);
    sc->getComponent<ModelComponent>(coat).rootBoneSource = hero;
    const std::string before = YAML::Dump(Stream::encodeSceneProject(project.get(), scene));
    ASSERT_NE(before.find("Tail"), std::string::npos) << "the save holds the outfit's bones";
    sc->getSystem<MeshSystem>()->updateWear();
    const ModelComponent& worn = sc->getComponent<ModelComponent>(coat);
    ASSERT_EQ(worn.wornSource, hero) << "the wear applied";
    EXPECT_EQ(worn.skinBindings[0].joints[0], heroBones[0]);
    for (Entity own : coatBones) EXPECT_TRUE(sc->isEntityActive(own)) << "nothing authored changes";
    const std::string after = YAML::Dump(Stream::encodeSceneProject(project.get(), scene));
    EXPECT_EQ(after, before) << "a scene saved while wearing is the same bytes as one saved before the wear applied";
    ASSERT_EQ(worn.wornFollow.size(), 1u) << "the coat's Spine carries its own Tail: it follows the hero's in Play";
    EXPECT_EQ(worn.wornFollow[0].first, coatBones[1]);

    sc->getComponent<ModelComponent>(coat).rootBoneSource = NULL_ENTITY;
    sc->getSystem<MeshSystem>()->updateWear();
    EXPECT_EQ(sc->getComponent<ModelComponent>(coat).skinBindings[0].joints, coatBones) << "cleared: its own joints";
}

} // namespace SpringBonesWearEditTest_cpp
