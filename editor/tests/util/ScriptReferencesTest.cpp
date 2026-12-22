// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S106 R53, R114, AC13 (Referenced By; delete and undo restore the references): the script
// properties that reference a GameObject (single references and list elements, from several
// referrers), which GameObjects a reference of a type takes, and a delete that sets every reference
// to the deleted GameObject to None, says how many in the Console, and gives them back with the
// GameObject in one undo (and takes them again on redo).

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Out.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/DeleteEntityCmd.h"
#include "component/ScriptComponent.h"
#include "util/ScriptReferences.h"

#include "support/PosixCompat.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace ScriptReferencesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    Project* referencesProject() {
        static std::unique_ptr<Project> project = []() {
            const fs::path root = fs::temp_directory_path() / ("jasper-script-references-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            const fs::path dir = root / "project";
            fs::create_directories(dir / ".jasperengine");
            std::ofstream(dir / "project.yaml") << "name: references\n";
            AppSettings::initialize();
            std::unique_ptr<Project> made(new Project());
            editor::test::useProjectPaths(made.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            if (!made->loadProject(dir, false)) throw std::runtime_error("the test project did not load");
            return made;
        }();
        editor::test::useProjectPaths(project.get());
        return project.get();
    }

    uint32_t referencesNewScene() {
        Project* p = referencesProject();
        if (SceneProject* current = p->getSelectedScene()) current->isModified = false;
        p->createNewScene("References", SceneType::SCENE_2D);
        return p->getSelectedSceneId();
    }

    Entity referencesCreate(uint32_t sceneId, const std::string& name, EntityCreationType type = EntityCreationType::GAMEOBJECT) {
        auto* cmd = new CreateEntityCmd(referencesProject(), sceneId, name, type);
        cmd->setQuiet(true);
        CommandHandle::get(sceneId)->addCommandNoMerge(cmd);
        return cmd->getEntity();
    }

    ScriptProperty referenceProperty(const std::string& name, Entity target) {
        ScriptProperty p;
        p.name = name;
        p.type = ScriptPropertyType::EntityReference;
        p.value = EntityReference{target, 0};
        p.defaultValue = EntityReference{NULL_ENTITY, 0};
        return p;
    }

    ScriptProperty referenceListProperty(const std::string& name, const std::vector<Entity>& targets) {
        ScriptProperty p;
        p.name = name;
        p.type = ScriptPropertyType::List;
        p.elementType = ScriptPropertyType::EntityReference;
        ScriptPropertyList list;
        for (Entity target : targets) list.items.push_back(EntityReference{target, 0});
        p.value = list;
        p.defaultValue = ScriptPropertyList();
        return p;
    }

    void referencesAttach(Scene* scene, Entity entity, const std::string& className, std::vector<ScriptProperty> properties) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.path = AssetRef("lua/" + className + ".lua");
        entry.className = className;
        entry.properties = std::move(properties);
        ScriptComponent component;
        component.scripts.push_back(std::move(entry));
        scene->addComponent<ScriptComponent>(entity, component);
    }

    const ScriptProperty& referencesProperty(Scene* scene, Entity entity, const std::string& name) {
        for (const ScriptProperty& p : scene->getComponent<ScriptComponent>(entity).scripts[0].properties) {
            if (p.name == name) return p;
        }
        throw std::runtime_error("no property " + name);
    }

    Entity referenceOf(Scene* scene, Entity entity, const std::string& name) {
        return std::get<EntityReference>(referencesProperty(scene, entity, name).value).entity;
    }

    std::vector<Entity> referenceListOf(Scene* scene, Entity entity, const std::string& name) {
        std::vector<Entity> out;
        for (const ScriptPropertyElement& item : std::get<ScriptPropertyList>(referencesProperty(scene, entity, name).value).items) {
            out.push_back(std::get<EntityReference>(item).entity);
        }
        return out;
    }

    Entity referencesFind(SceneProject* sceneProject, const std::string& name) {
        for (Entity entity : sceneProject->entities) {
            if (sceneProject->scene->getEntityName(entity) == name) return entity;
        }
        return NULL_ENTITY;
    }

    // a scene where Guard (Enemy) references Door once and twice in a list, and Sentry (Watch) once
    struct ReferencesScene {
        uint32_t sceneId = 0;
        SceneProject* sceneProject = nullptr;
        Scene* scene = nullptr;
        Entity door = NULL_ENTITY, gate = NULL_ENTITY, guard = NULL_ENTITY, sentry = NULL_ENTITY;

        ReferencesScene() {
            sceneId = referencesNewScene();
            sceneProject = referencesProject()->getScene(sceneId);
            scene = sceneProject->scene;
            door = referencesCreate(sceneId, "Door");
            gate = referencesCreate(sceneId, "Gate");
            guard = referencesCreate(sceneId, "Guard");
            sentry = referencesCreate(sceneId, "Sentry");
            referencesAttach(scene, guard, "Enemy", {referenceProperty("door", door), referenceListProperty("waypoints", {door, gate, door})});
            referencesAttach(scene, sentry, "Watch", {referenceProperty("target", door), referenceProperty("exit", gate)});
        }
    };

}

TEST(ScriptReferences, ReferencedByListsEveryPropertyAndElement) {
    ReferencesScene s;
    const std::vector<ScriptReferenceSite> sites = ScriptReferences::to(s.scene, s.door, s.sceneId);
    ASSERT_EQ(sites.size(), 4u);
    EXPECT_EQ(sites[0].referrer, s.guard);
    EXPECT_EQ(sites[0].property, "door");
    EXPECT_EQ(sites[0].element, -1);
    EXPECT_EQ(sites[1].property, "waypoints");
    EXPECT_EQ(sites[1].element, 0);
    EXPECT_EQ(sites[2].element, 2);
    EXPECT_EQ(sites[3].referrer, s.sentry);
    EXPECT_EQ(sites[3].script, "Watch");
    EXPECT_EQ(ScriptReferences::describe(s.scene, sites[2]), "Guard: Enemy.waypoints[2]");
    EXPECT_EQ(ScriptReferences::describe(s.scene, sites[3]), "Sentry: Watch.target");

    const std::vector<ScriptReferenceSite> gate = ScriptReferences::to(s.scene, s.gate, s.sceneId);
    ASSERT_EQ(gate.size(), 2u);
    EXPECT_EQ(gate[0].element, 1);
    EXPECT_EQ(gate[1].property, "exit");
    EXPECT_TRUE(ScriptReferences::to(s.scene, s.guard, s.sceneId).empty());
}

TEST(ScriptReferences, ValidTargetsFollowThePropertysType) {
    ReferencesScene s;
    const Entity sprite = referencesCreate(s.sceneId, "Coin", EntityCreationType::SPRITE);
    EXPECT_TRUE(ScriptReferences::isValidTarget(s.scene, s.door, "")) << "type = \"entity\": any GameObject";
    EXPECT_TRUE(ScriptReferences::isValidTarget(s.scene, s.door, "EntityHandle"));
    EXPECT_TRUE(ScriptReferences::isValidTarget(s.scene, s.guard, "Enemy")) << "a GameObject carrying the script class";
    EXPECT_FALSE(ScriptReferences::isValidTarget(s.scene, s.door, "Enemy"));
    EXPECT_TRUE(ScriptReferences::isValidTarget(s.scene, sprite, "Sprite")) << "an engine class";
    EXPECT_TRUE(ScriptReferences::isValidTarget(s.scene, sprite, "Mesh")) << "a Sprite is a Mesh";
    EXPECT_FALSE(ScriptReferences::isValidTarget(s.scene, s.door, "Sprite"));
    EXPECT_FALSE(ScriptReferences::isValidTarget(s.scene, NULL_ENTITY, ""));
}

TEST(ScriptReferences, DeleteUnsetsTheReferencesAndOneUndoRestoresThem) {
    ReferencesScene s;
    if (!Out::memorySinkId()) Out::startLogging();
    const uint64_t cursor = Out::lastLogId();

    auto* deleteCmd = new DeleteEntityCmd(referencesProject(), s.sceneId, s.door);
    ASSERT_TRUE(CommandHandle::get(s.sceneId)->addCommandNoMerge(deleteCmd));
    ASSERT_FALSE(s.scene->isEntityCreated(s.door));
    EXPECT_EQ(deleteCmd->getUnsetReferenceCount(), 4u) << "the count the delete reports is what it unset";
    EXPECT_EQ(referenceOf(s.scene, s.guard, "door"), NULL_ENTITY);
    EXPECT_EQ(referenceListOf(s.scene, s.guard, "waypoints"), (std::vector<Entity>{NULL_ENTITY, s.gate, NULL_ENTITY}))
        << "list elements become None and keep their places";
    EXPECT_EQ(referenceOf(s.scene, s.sentry, "target"), NULL_ENTITY);
    EXPECT_EQ(referenceOf(s.scene, s.sentry, "exit"), s.gate) << "references to other GameObjects stay";

    bool told = false;
    for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(cursor)) {
        if (entry.type == LogType::Warning && entry.message.find("4 script references") != std::string::npos &&
            entry.message.find("set to None") != std::string::npos && entry.message.find("Guard: Enemy.door") != std::string::npos) {
            told = true;
        }
    }
    EXPECT_TRUE(told) << "the Console says how many references became None";

    // one undo: the GameObject and every reference
    CommandHandle::get(s.sceneId)->undo();
    const Entity door = referencesFind(s.sceneProject, "Door");
    ASSERT_NE(door, NULL_ENTITY);
    EXPECT_EQ(referenceOf(s.scene, s.guard, "door"), door);
    EXPECT_EQ(referenceListOf(s.scene, s.guard, "waypoints"), (std::vector<Entity>{door, s.gate, door}));
    EXPECT_EQ(referenceOf(s.scene, s.sentry, "target"), door);
    EXPECT_EQ(ScriptReferences::to(s.scene, door, s.sceneId).size(), 4u) << "Referenced By lists them again";

    // redo takes them again
    CommandHandle::get(s.sceneId)->redo();
    EXPECT_FALSE(s.scene->isEntityCreated(door));
    EXPECT_EQ(referenceOf(s.scene, s.guard, "door"), NULL_ENTITY);
    EXPECT_EQ(referenceOf(s.scene, s.sentry, "target"), NULL_ENTITY);
    CommandHandle::get(s.sceneId)->undo();
    EXPECT_EQ(referenceOf(s.scene, s.sentry, "target"), referencesFind(s.sceneProject, "Door"));
}

TEST(ScriptReferences, DeletingAReferrerWithItsTargetUnsetsNothing) {
    ReferencesScene s;
    auto* deleteCmd = new DeleteEntityCmd(referencesProject(), s.sceneId, std::vector<Entity>{s.door, s.guard, s.sentry});
    ASSERT_TRUE(CommandHandle::get(s.sceneId)->addCommandNoMerge(deleteCmd));
    EXPECT_EQ(deleteCmd->getUnsetReferenceCount(), 0u) << "no surviving GameObject referenced the deleted ones";
    EXPECT_TRUE(s.scene->isEntityCreated(s.gate));
}

}
