// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A Rigidbody's Constraints (#1022, Unity's Freeze Position / Freeze Rotation): the "constraints"
// property is the frozen axes by name, the inverse of the allowedDOFs bits the body stores; the scene
// file keeps its allowedDOFs map; a Rigidbody keeps one free axis; an Inspector or MCP edit is one
// undo step over several GameObjects and writes the one byte only; an edit in Play freezes the live
// body (the side-scrolling runners of the Dou port: Z and every rotation frozen).

#include <gtest/gtest.h>

#include "Physics3DTestWorld.h"

#include "Catalog.h"
#include "Project.h"
#include "Stream.h"
#include "command/CommandHandle.h"
#include "command/UndoFakeCommand.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/PropertyCmd.h"
#include "mcp/McpValues.h"
#include "reflect/Reflect.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "yaml-cpp/yaml.h"

#include <cmath>
#include <filesystem>
#include <memory>
#include <string>

namespace Physics3DConstraintsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::physics3dtest;
using namespace jasperengine::editor::test;

namespace fs = std::filesystem;

constexpr ComponentType BODY = ComponentType::RigidbodyComponent;
// what the Dou port's runners ask setAllowedDOFs for: X and Y move, nothing turns
constexpr uint8_t RUNNER = RigidbodyAllowedDOF_TranslationX | RigidbodyAllowedDOF_TranslationY;

const reflect::FieldDesc* constraintsField() {
    const reflect::ComponentDesc* desc = reflect::find(BODY);
    return desc ? reflect::findField(*desc, "constraints") : nullptr;
}

mcp::Json runnerNames() {
    return mcp::Json::array({"freeze_position_z", "freeze_rotation_x", "freeze_rotation_y", "freeze_rotation_z"});
}

TEST(Physics3DConstraints, ThePropertyIsTheFrozenAxesTheBodyDoesNotAllow) {
    const reflect::FieldDesc* field = constraintsField();
    ASSERT_NE(field, nullptr) << "a Rigidbody property named as Unity's";
    EXPECT_STREQ(field->cppPath, "allowedDOFs");
    EXPECT_TRUE(field->flags & reflect::Proxy) << "a view onto allowedDOFs, which the codec writes";
    EXPECT_FALSE(reflect::isSaved(*field));
    EXPECT_EQ(field->updateFlags, (uint64_t)UpdateFlags_Rigidbody_Params) << "applied to the live body";
    EXPECT_EQ(reflect::label(*field), "Constraints");

    // a Catalog property of the field's one byte
    Scene scene;
    const Entity entity = scene.createUserEntity();
    scene.addComponent<Transform>(entity, {});
    RigidbodyComponent body;
    body.type = BodyType::DYNAMIC;
    body.allowedDOFs = RUNNER;
    scene.addComponent<RigidbodyComponent>(entity, body);
    const PropertyData property = Catalog::findProperty(&scene, entity, BODY, "constraints");
    ASSERT_NE(property.ref, nullptr);
    EXPECT_EQ(property.type, PropertyType::UInt);
    EXPECT_EQ(property.size, 1u);

    // MCP reads the frozen axes by name, the default none
    mcp::McpValues::ReadContext ctx;
    ctx.component = BODY;
    EXPECT_EQ(mcp::McpValues::readProperty(ctx, "constraints", property), runnerNames());
    EXPECT_EQ(mcp::McpValues::readProperty(ctx, "constraints", property, true), mcp::Json::array());

    // and the field reads them back as the allowed bits
    uint8_t allowed = 0;
    std::string why;
    ASSERT_TRUE(field->ops->fromYaml(*field, mcp::McpValues::jsonToYaml(runnerNames()), &allowed, reflect::DecodeContext{}, why)) << why;
    EXPECT_EQ(allowed, RUNNER);
    ASSERT_TRUE(field->ops->fromYaml(*field, YAML::Load("[]"), &allowed, reflect::DecodeContext{}, why)) << why;
    EXPECT_EQ(allowed, (uint8_t)RigidbodyAllowedDOF_All);
    EXPECT_FALSE(field->ops->fromYaml(*field, YAML::Load("[freeze_position_w]"), &allowed, reflect::DecodeContext{}, why));
    EXPECT_NE(why.find("freeze_position_x"), std::string::npos) << why;
}

// Jolt makes no body without a degree of freedom: all six frozen is refused, naming the way to freeze it all
TEST(Physics3DConstraints, ABodyKeepsOneFreeAxis) {
    const reflect::FieldDesc* field = constraintsField();
    ASSERT_NE(field, nullptr);
    uint8_t allowed = RUNNER;
    std::string why;
    const YAML::Node all = YAML::Load("[freeze_position_x, freeze_position_y, freeze_position_z, freeze_rotation_x, freeze_rotation_y, freeze_rotation_z]");
    EXPECT_FALSE(field->ops->fromYaml(*field, all, &allowed, reflect::DecodeContext{}, why));
    EXPECT_NE(why.find("static or kinematic"), std::string::npos) << why;
    EXPECT_EQ(allowed, RUNNER) << "the value is left as it was";
}

// the stored key and its meaning are what they were: no migration
TEST(Physics3DConstraints, TheSceneFileKeepsItsAllowedDOFs) {
    RigidbodyComponent body;
    body.allowedDOFs = RUNNER;
    const YAML::Node node = Stream::encodeRigidbodyComponent(body);
    EXPECT_FALSE(node["constraints"].IsDefined()) << YAML::Dump(node);
    EXPECT_TRUE(node["allowedDOFs"]["translationX"].as<bool>());
    EXPECT_FALSE(node["allowedDOFs"]["translationZ"].as<bool>());
    EXPECT_FALSE(node["allowedDOFs"]["rotationY"].as<bool>());
    EXPECT_EQ(Stream::decodeRigidbodyComponent(YAML::Load(YAML::Dump(node))).allowedDOFs, RUNNER);
}

class Physics3DConstraintsProject : public ::testing::Test {
protected:
    UndoStatics statics;
    jasperengine::test::TestTempDir dir{"rb-constraints"};
    std::unique_ptr<Project> project;
    SceneProject* scene = nullptr;
    Entity a = NULL_ENTITY, b = NULL_ENTITY;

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
        project->setSelectedSceneId(scene->id);
        for (Entity* entity : {&a, &b}) {
            *entity = scene->scene->createUserEntity();
            scene->scene->addComponent<Transform>(*entity, {});
            RigidbodyComponent body;
            body.type = BodyType::DYNAMIC;
            body.sensor = true;
            scene->scene->addComponent<RigidbodyComponent>(*entity, body);
        }
    }

    void TearDown() override {
        if (project) closeProject(*project);
        project.reset();
    }

    CommandHistory* history() { return CommandHandle::get(scene->id); }
    RigidbodyComponent& body(Entity entity) { return scene->scene->getComponent<RigidbodyComponent>(entity); }
};

// the Inspector's command: both GameObjects in one undo step, the byte after allowedDOFs untouched
TEST_F(Physics3DConstraintsProject, AnEditOfTwoBodiesIsOneUndoStep) {
    auto* multi = new MultiPropertyCmd();
    multi->addPropertyCmd<unsigned int>(project.get(), scene->id, a, BODY, "constraints", RUNNER);
    multi->addPropertyCmd<unsigned int>(project.get(), scene->id, b, BODY, "constraints", RUNNER);
    multi->setNoMerge();
    ASSERT_TRUE(history()->addCommand(multi));
    EXPECT_EQ(body(a).allowedDOFs, RUNNER);
    EXPECT_EQ(body(b).allowedDOFs, RUNNER);
    EXPECT_TRUE(body(a).sensor) << "the edit wrote past its byte";
    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(body(a).allowedDOFs, (uint8_t)RigidbodyAllowedDOF_All);
    EXPECT_EQ(body(b).allowedDOFs, (uint8_t)RigidbodyAllowedDOF_All);
    EXPECT_TRUE(body(b).sensor);
    EXPECT_FALSE(history()->canUndo());
}

// set_properties' command: the names in, the bits stored; all six refused before any command
TEST_F(Physics3DConstraintsProject, McpSetsTheFrozenAxesByName) {
    const PropertyData property = Catalog::findProperty(scene->scene, a, BODY, "constraints");
    ASSERT_NE(property.ref, nullptr);
    std::string error;
    Command* command = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, a, BODY, "constraints", property, runnerNames(), error);
    ASSERT_NE(command, nullptr) << error;
    ASSERT_TRUE(history()->addCommand(command));
    EXPECT_EQ(body(a).allowedDOFs, RUNNER);
    EXPECT_TRUE(body(a).sensor);

    mcp::Json all = runnerNames();
    for (const char* name : {"freeze_position_x", "freeze_position_y"}) all.push_back(name);
    error.clear();
    EXPECT_EQ(mcp::McpValues::buildPropertyCommand(project.get(), scene->id, a, BODY, "constraints", property, all, error), nullptr);
    EXPECT_NE(error.find("static or kinematic"), std::string::npos) << error;
    EXPECT_EQ(body(a).allowedDOFs, RUNNER);
}

// The edit an Inspector or MCP makes while playing: the component's bits change and the field's
// update flags reach the live body, which keeps its id (it was keeping its old DOFs)
TEST(Physics3DConstraints, AnEditInPlayFreezesTheLiveBody) {
    World3D world(Vector3(0, 0, 0));
    const Entity e = world.box(Vector3(0, 0, 0), Vector3(1, 1, 1), BodyType::DYNAMIC);
    world.load();
    world.component(e).allowedDOFs = RUNNER;
    Catalog::updateEntity(&world.scene, e, UpdateFlags_Rigidbody_Params);
    world.step();
    world.rb(e).setLinearVelocity(Vector3(1, 0, 2));
    world.rb(e).setAngularVelocity(Vector3(1, 2, 3));
    const Vector3 start = world.rb(e).getPosition();
    world.step(30);
    const Vector3 end = world.rb(e).getPosition();
    EXPECT_GT(end.x - start.x, 0.4f) << "X moves";
    EXPECT_NEAR(end.z, start.z, 1e-4f) << "Z is frozen";
    const Vector3 angular = world.rb(e).getAngularVelocity();
    EXPECT_NEAR(angular.length(), 0.0f, 1e-4f) << "no rotation";
    EXPECT_GT(std::fabs(world.rb(e).getRotation().w), 0.99999f) << "it never turned";
}

}
