// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Per-property prefab overrides of script fields (S106 R47, AC12; editor/project/PREFABS.md,
// section 7 "Script properties"): changing one script property of an instance overrides that
// property alone, named by its script's class (scripts[mover].speed), so the instance keeps
// following the prefab for every other property of every script, also when the prefab
// reorders its scripts or adds one. Lists are one property. Revert and Apply go property by
// property, nested prefabs, variants and Prefab Mode record the same form, undo and redo give it
// back, a reference outside the instance overrides only its property, and overrides written
// before (a whole Script component, the scripts list, an index name) load, behave and save as
// they did. Each test runs a headless project of its own.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "Engine.h"
#include "Project.h"
#include "Stream.h"
#include "TempDir.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreatePrefabCmd.h"
#include "command/type/ImportPrefabCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/PrefabOverrideCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "mcp/McpValues.h"
#include "util/Prefab.h"
#include "window/InspectorWindow.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace PrefabScriptOverrideTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    const char* MOVER = "prefabs/Mover.prefab";
    const ComponentType SCRIPT = ComponentType::ScriptComponent;

    const char* kMover =
        "return { properties = {\n"
        "  { name = 'speed', type = 'float', default = 1 },\n"
        "  { name = 'jump', type = 'float', default = 2 },\n"
        "  { name = 'points', type = 'list', of = 'float' },\n"
        "  { name = 'target', type = 'entity' },\n"
        "} }\n";
    const char* kSpinner = "return { properties = { { name = 'rate', type = 'float', default = 3 } } }\n";
    const char* kIdle = "return { properties = { { name = 'pause', type = 'float', default = 0.5 } } }\n";
    // properties named like a script entry's own keys (path, type, enabled), lists among them
    const char* kWalker =
        "return { properties = {\n"
        "  { name = 'life', type = 'int', default = 3 },\n"
        "  { name = 'path', type = 'list', of = 'vec2' },\n"
        "  { name = 'type', type = 'string', default = 'grunt' },\n"
        "  { name = 'loot', type = 'list', of = 'int' },\n"
        "} }\n";

    std::string readBytes(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    ScriptEntry luaEntry(const std::string& file) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.enabled = true;
        entry.path = file;
        entry.className = fs::path(file).stem().string();
        return entry;
    }

    ScriptProperty* findProp(ScriptComponent& component, const std::string& className, const std::string& name, size_t occurrence = 0) {
        size_t seen = 0;
        for (ScriptEntry& entry : component.scripts) {
            if (entry.className != className || seen++ != occurrence) continue;
            for (ScriptProperty& prop : entry.properties) {
                if (prop.name == name) return &prop;
            }
        }
        return nullptr;
    }

    std::vector<std::string> classes(const ScriptComponent& component) {
        std::vector<std::string> out;
        for (const ScriptEntry& entry : component.scripts) out.push_back(entry.className);
        return out;
    }

    std::vector<float> floats(const ScriptPropertyList& list) {
        std::vector<float> out;
        for (const ScriptPropertyElement& item : list.items) {
            if (const float* value = std::get_if<float>(&item)) out.push_back(*value);
        }
        return out;
    }

    ScriptPropertyList listOf(const std::vector<float>& values) {
        ScriptPropertyList list;
        for (float value : values) list.items.push_back(ScriptPropertyElement(value));
        return list;
    }

    std::unique_ptr<Project> openProject(const fs::path& root) {
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        EXPECT_TRUE(project->loadProject(root, false));
        return project;
    }

    class PrefabScriptOverride : public ::testing::Test {
    protected:
        jasperengine::test::TempDir dir;
        fs::path root;
        std::unique_ptr<Project> project;
        uint32_t sceneId = NULL_PROJECT_SCENE;

        void SetUp() override {
            jasperengine::editor::test::ensureEngine();
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            root = dir.path() / "project";
            fs::create_directories(root / ".jasperengine");
            fs::create_directories(root / "lua");
            std::ofstream(root / "project.yaml") << "name: prefabscripts\nluaDir: lua\n";
            std::ofstream(root / "lua" / "mover.lua", std::ios::binary) << kMover;
            std::ofstream(root / "lua" / "spinner.lua", std::ios::binary) << kSpinner;
            std::ofstream(root / "lua" / "idle.lua", std::ios::binary) << kIdle;
            std::ofstream(root / "lua" / "walker.lua", std::ios::binary) << kWalker;
            project = openProject(root);
            std::string error;
            sceneId = project->createSceneNow("Level", SceneType::SCENE_3D, {}, false, UnsavedChoice::Discard, &error);
            ASSERT_NE(project->getScene(sceneId), nullptr) << error;
        }

        void TearDown() override {
            if (project) jasperengine::editor::test::closeProject(*project);
        }

        SceneProject* sceneProject() { return project->getScene(sceneId); }
        Scene* scene() { return sceneProject()->scene; }
        CommandHistory* history() { return CommandHandle::get(sceneId); }

        Entity addScripted(const std::string& name, const std::vector<std::string>& files, Entity parent = NULL_ENTITY) {
            Scene* s = scene();
            const Entity entity = s->createEntity();
            s->setEntityName(entity, name);
            Transform transform;
            transform.parent = parent;
            s->addComponent<Transform>(entity, transform);
            sceneProject()->entities.push_back(entity);
            if (!files.empty()) {
                std::vector<ScriptEntry> scripts;
                for (const std::string& file : files) scripts.push_back(luaEntry(file));
                project->updateScriptProperties(sceneProject(), entity, scripts);
                ScriptComponent component;
                component.scripts = scripts;
                s->addComponent<ScriptComponent>(entity, component);
            }
            return entity;
        }

        void createPrefab(Entity entity, const fs::path& path) {
            history()->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, path,
                Stream::encodeEntity(entity, scene(), project.get(), sceneProject())));
        }

        Entity instantiate(const fs::path& path) {
            ImportPrefabCmd* cmd = new ImportPrefabCmd(project.get(), sceneId, path);
            if (!history()->addCommandNoMerge(cmd)) {
                ADD_FAILURE() << "instantiating " << path.generic_string();
                return NULL_ENTITY;
            }
            return cmd->getRootEntity();
        }

        // an Inspector / MCP edit of a script property (the index name both give)
        void setFloat(Entity entity, const std::string& property, float value) {
            ASSERT_TRUE(history()->addCommandNoMerge(new PropertyCmd<float>(project.get(), sceneId, entity, SCRIPT, property, value)));
        }

        float floatOf(Entity entity, const std::string& className, const std::string& name, size_t occurrence = 0) {
            ScriptComponent* component = scene()->findComponent<ScriptComponent>(entity);
            ScriptProperty* prop = component ? findProp(*component, className, name, occurrence) : nullptr;
            return prop ? prop->valueRef<float>() : -1000.0f;
        }

        std::set<std::string> overridden(Entity entity) {
            return project->getOverriddenProperties(sceneId, entity, SCRIPT);
        }

        // a prefab edit (what a Prefab Mode save does): the asset's root changed, its instances refreshed
        void editPrefab(const fs::path& path, const std::function<void(ScriptComponent&)>& edit) {
            Prefab* asset = project->getPrefab(path);
            ASSERT_NE(asset, nullptr);
            edit(asset->registry->getComponent<ScriptComponent>(asset->root));
            project->refreshPrefabInstances(path);
        }

        ScriptComponent& prefabScripts(const fs::path& path) {
            Prefab* asset = project->getPrefab(path);
            EXPECT_NE(asset, nullptr);
            return asset->registry->getComponent<ScriptComponent>(asset->root);
        }

        Entity findNamed(const std::string& name) {
            for (Entity entity : sceneProject()->entities) {
                if (scene()->getEntityName(entity) == name) return entity;
            }
            return NULL_ENTITY;
        }

        Entity scriptedChildOf(Entity parent) {
            for (Entity entity : sceneProject()->entities) {
                const Transform* transform = scene()->findComponent<Transform>(entity);
                if (transform && transform->parent == parent && scene()->findComponent<ScriptComponent>(entity)) return entity;
            }
            return NULL_ENTITY;
        }

        void reload(const std::string& file) {
            std::string error;
            ASSERT_TRUE(project->saveSceneNow(sceneId, file, &error)) << error;
            jasperengine::editor::test::closeProject(*project);
            project = openProject(root);
            sceneId = project->findSceneByPath(root / file);
            ASSERT_NE(sceneId, NULL_PROJECT_SCENE);
            if (!sceneProject()->scene) {
                project->loadScene(sceneProject()->filepath, true, false, true);
            }
            ASSERT_NE(sceneProject()->scene, nullptr);
        }
    };

}

// The AC: one property overridden, a later prefab edit of the others reaches the instance. The
// override names the script by class; the Inspector's row (by index) shows it; it survives a reload.
TEST_F(PrefabScriptOverride, OnePropertyOverrideLeavesTheOthersFollowingThePrefab) {
    Entity hero = addScripted("Hero", {"mover.lua"});
    createPrefab(hero, MOVER);
    ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, hero));

    setFloat(hero, "scripts[0].speed", 5.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].speed"}));
    {
        InspectorWindow inspector(project.get());
        EXPECT_EQ(inspector.prefabOverridesOf(sceneProject(), hero, SCRIPT, "scripts[0].speed"), (std::vector<std::string>{"scripts[mover].speed"}));
        EXPECT_TRUE(inspector.prefabOverridesOf(sceneProject(), hero, SCRIPT, "scripts[0].jump").empty());
    }

    editPrefab(MOVER, [](ScriptComponent& sc) {
        findProp(sc, "mover", "speed")->valueRef<float>() = 4.0f;
        findProp(sc, "mover", "jump")->valueRef<float>() = 9.0f;
    });
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "jump"), 9.0f) << "a property the instance does not override follows the prefab";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 5.0f) << "the overridden one stays the instance's";

    reload("scenes/Level.scene");
    hero = findNamed("Hero");
    ASSERT_NE(hero, NULL_ENTITY);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].speed"})) << "the new form is read back";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 5.0f);
    editPrefab(MOVER, [](ScriptComponent& sc) { findProp(sc, "mover", "jump")->valueRef<float>() = 11.0f; });
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "jump"), 11.0f) << "still following after the reload";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 5.0f);
}

// A list property is one override (the whole list), and copies only itself: the script's other
// properties keep following (the whole-component copy of a list override lost them)
TEST_F(PrefabScriptOverride, AListPropertyIsOneOverrideOfItsOwn) {
    const Entity hero = addScripted("Hero", {"mover.lua"});
    createPrefab(hero, MOVER);
    ASSERT_TRUE(history()->addCommandNoMerge(new PropertyCmd<ScriptPropertyList>(project.get(), sceneId, hero, SCRIPT, "scripts[0].points",
        listOf({1.0f, 2.0f, 3.0f}))));
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].points"}));

    editPrefab(MOVER, [](ScriptComponent& sc) {
        findProp(sc, "mover", "speed")->valueRef<float>() = 4.0f;
        findProp(sc, "mover", "points")->valueRef<ScriptPropertyList>() = listOf({7.0f});
    });
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 4.0f) << "the other properties follow the prefab";
    ScriptProperty* points = findProp(scene()->getComponent<ScriptComponent>(hero), "mover", "points");
    ASSERT_NE(points, nullptr);
    EXPECT_EQ(floats(points->valueRef<ScriptPropertyList>()), (std::vector<float>{1.0f, 2.0f, 3.0f})) << "the list stays the instance's";
}

// Two scripts on one GameObject, then the prefab reorders them and adds a third in front: each
// override stays on its script
TEST_F(PrefabScriptOverride, OverridesStayOnTheirScriptWhenThePrefabReordersOrAddsScripts) {
    const Entity hero = addScripted("Hero", {"mover.lua", "spinner.lua"});
    createPrefab(hero, MOVER);
    setFloat(hero, "scripts[0].speed", 5.0f);
    setFloat(hero, "scripts[1].rate", 4.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].speed", "scripts[spinner].rate"}));

    const std::string idleFile = "idle.lua";
    editPrefab(MOVER, [&](ScriptComponent& sc) {
        std::swap(sc.scripts[0], sc.scripts[1]);
        std::vector<ScriptEntry> idle = {luaEntry(idleFile)};
        project->updateScriptProperties(sceneProject(), NULL_ENTITY, idle);
        sc.scripts.insert(sc.scripts.begin(), idle.front());
        findProp(sc, "mover", "jump")->valueRef<float>() = 9.0f;
        findProp(sc, "spinner", "rate")->valueRef<float>() = 8.0f;
    });
    const ScriptComponent& now = scene()->getComponent<ScriptComponent>(hero);
    EXPECT_EQ(classes(now), (std::vector<std::string>{"idle", "spinner", "mover"})) << "the instance follows the prefab's scripts";
    EXPECT_FLOAT_EQ(floatOf(hero, "spinner", "rate"), 4.0f) << "the spinner's override stays on the spinner";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 5.0f) << "the mover's override stays on the mover";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "jump"), 9.0f) << "and its other property follows";
    InspectorWindow inspector(project.get());
    EXPECT_EQ(inspector.prefabOverridesOf(sceneProject(), hero, SCRIPT, "scripts[1].rate"), (std::vector<std::string>{"scripts[spinner].rate"}));
    EXPECT_EQ(inspector.prefabOverridesOf(sceneProject(), hero, SCRIPT, "scripts[2].speed"), (std::vector<std::string>{"scripts[mover].speed"}));
    EXPECT_TRUE(inspector.prefabOverridesOf(sceneProject(), hero, SCRIPT, "scripts[0].pause").empty());
}

// Two scripts of one class: the second is "spinner#1"
TEST_F(PrefabScriptOverride, TheSecondScriptOfAClassIsNamedByItsOccurrence) {
    const Entity hero = addScripted("Hero", {"spinner.lua", "spinner.lua"});
    createPrefab(hero, MOVER);
    setFloat(hero, "scripts[1].rate", 4.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[spinner#1].rate"}));
    editPrefab(MOVER, [](ScriptComponent& sc) {
        findProp(sc, "spinner", "rate", 0)->valueRef<float>() = 6.0f;
        findProp(sc, "spinner", "rate", 1)->valueRef<float>() = 7.0f;
    });
    EXPECT_FLOAT_EQ(floatOf(hero, "spinner", "rate", 0), 6.0f);
    EXPECT_FLOAT_EQ(floatOf(hero, "spinner", "rate", 1), 4.0f);
}

// Revert and Apply one property at a time, by either name
TEST_F(PrefabScriptOverride, RevertAndApplyOnePropertyAtATime) {
    const Entity hero = addScripted("Hero", {"mover.lua"});
    createPrefab(hero, MOVER);
    setFloat(hero, "scripts[0].speed", 5.0f);
    setFloat(hero, "scripts[0].jump", 7.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].jump", "scripts[mover].speed"}));

    // the index name (an older row, an agent's selector) reverts the class-named override
    ASSERT_TRUE(project->revertPropertyOverride(sceneId, hero, SCRIPT, {"scripts[0].speed"}));
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 1.0f) << "the prefab's value back";
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].jump"})) << "the other override stays";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "jump"), 7.0f);

    ASSERT_TRUE(project->applyPropertyOverride(sceneId, hero, SCRIPT, {"scripts[mover].jump"}));
    EXPECT_FLOAT_EQ(findProp(prefabScripts(MOVER), "mover", "jump")->valueRef<float>(), 7.0f) << "the value went into the prefab";
    EXPECT_FLOAT_EQ(findProp(prefabScripts(MOVER), "mover", "speed")->valueRef<float>(), 1.0f) << "and nothing else";
    EXPECT_TRUE(overridden(hero).empty());
    const Entity other = instantiate(MOVER);
    ASSERT_NE(other, NULL_ENTITY);
    EXPECT_FLOAT_EQ(floatOf(other, "mover", "jump"), 7.0f) << "another instance has it";
}

// Undo and redo of the edit, and of a Revert
TEST_F(PrefabScriptOverride, UndoAndRedoGiveTheOverrideBack) {
    const Entity hero = addScripted("Hero", {"mover.lua"});
    createPrefab(hero, MOVER);
    setFloat(hero, "scripts[0].speed", 5.0f);
    ASSERT_TRUE(history()->undo());
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 1.0f);
    EXPECT_TRUE(overridden(hero).empty());
    ASSERT_TRUE(history()->redo());
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 5.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].speed"}));

    ASSERT_TRUE(history()->addCommandNoMerge(new PrefabOverrideCmd(project.get(), sceneId, hero, PrefabOverrideCmd::Operation::RevertProperty,
        SCRIPT, {"scripts[mover].speed"})));
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 1.0f);
    EXPECT_TRUE(overridden(hero).empty());
    ASSERT_TRUE(history()->undo());
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 5.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].speed"}));
}

// A reference outside the instance (made a prefab with it) overrides that property only: the
// others follow the prefab, the asset holds None, and Apply checks only what it applies
TEST_F(PrefabScriptOverride, AReferenceOutsideTheInstanceOverridesThatPropertyOnly) {
    const Entity outside = addScripted("Outside", {});
    const Entity hero = addScripted("Hero", {"mover.lua"});
    findProp(scene()->getComponent<ScriptComponent>(hero), "mover", "target")->valueRef<EntityReference>() = EntityReference{outside, 0};
    createPrefab(hero, MOVER);
    ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, hero));
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].target"}));
    EXPECT_EQ(findProp(prefabScripts(MOVER), "mover", "target")->valueRef<EntityReference>().entity, NULL_ENTITY) << "the asset cannot hold it";

    editPrefab(MOVER, [](ScriptComponent& sc) { findProp(sc, "mover", "jump")->valueRef<float>() = 9.0f; });
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "jump"), 9.0f);
    ScriptProperty* target = findProp(scene()->getComponent<ScriptComponent>(hero), "mover", "target");
    ASSERT_NE(target, nullptr);
    EXPECT_EQ(target->valueRef<EntityReference>().entity, outside) << "the instance keeps its reference";

    setFloat(hero, "scripts[0].speed", 5.0f);
    std::string reason;
    EXPECT_TRUE(project->canApplyPrefabOverride(sceneId, hero, SCRIPT, {"scripts[mover].speed"}, {}, &reason)) << reason;
    EXPECT_FALSE(project->canApplyPrefabOverride(sceneId, hero, SCRIPT, {"scripts[mover].target"}, {}, &reason));
    ASSERT_TRUE(project->applyPropertyOverride(sceneId, hero, SCRIPT, {"scripts[mover].speed"}));
    EXPECT_FLOAT_EQ(findProp(prefabScripts(MOVER), "mover", "speed")->valueRef<float>(), 5.0f);
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[mover].target"}));
}

// A nested prefab: the override belongs to the outer instance; an inner prefab edit reaches the
// other properties; applied as the outer prefab's override, it holds against inner edits
TEST_F(PrefabScriptOverride, NestedInstanceOverridesOneProperty) {
    const char* INNER = "prefabs/Inner.prefab";
    const char* OUTER = "prefabs/Outer.prefab";
    const Entity holder = addScripted("Holder", {});
    const Entity inner = addScripted("Wheel", {"mover.lua"}, holder);
    createPrefab(inner, INNER);
    createPrefab(holder, OUTER);
    ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, holder));
    ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, inner));

    setFloat(inner, "scripts[0].speed", 5.0f);
    EXPECT_EQ(overridden(inner), (std::set<std::string>{"scripts[mover].speed"}));
    editPrefab(INNER, [](ScriptComponent& sc) { findProp(sc, "mover", "jump")->valueRef<float>() = 9.0f; });
    EXPECT_FLOAT_EQ(floatOf(inner, "mover", "jump"), 9.0f);
    EXPECT_FLOAT_EQ(floatOf(inner, "mover", "speed"), 5.0f);

    ASSERT_TRUE(project->applyPropertyOverride(sceneId, inner, SCRIPT, {"scripts[mover].speed"}, OUTER));
    EXPECT_TRUE(overridden(inner).empty());
    const Entity second = instantiate(OUTER);
    const Entity secondWheel = scriptedChildOf(second);
    ASSERT_NE(secondWheel, NULL_ENTITY);
    EXPECT_FLOAT_EQ(floatOf(secondWheel, "mover", "speed"), 5.0f) << "the outer prefab's override of its nested instance";
    editPrefab(INNER, [](ScriptComponent& sc) {
        findProp(sc, "mover", "speed")->valueRef<float>() = 2.0f;
        findProp(sc, "mover", "jump")->valueRef<float>() = 12.0f;
    });
    EXPECT_FLOAT_EQ(floatOf(secondWheel, "mover", "speed"), 5.0f) << "the outer override holds";
    EXPECT_FLOAT_EQ(floatOf(secondWheel, "mover", "jump"), 12.0f) << "the rest follows the inner prefab";
}

// A variant overrides one script property of its base (by Apply, and by an edit in its Prefab
// Mode): base edits reach its instances but there
TEST_F(PrefabScriptOverride, AVariantOverridesOneScriptPropertyOfItsBase) {
    const char* VARIANT = "prefabs/Mover Variant.prefab";
    const Entity hero = addScripted("Hero", {"mover.lua"});
    createPrefab(hero, MOVER);
    ASSERT_TRUE(project->createPrefabVariantAsset(MOVER, VARIANT));
    const Entity fast = instantiate(VARIANT);
    ASSERT_NE(fast, NULL_ENTITY);
    setFloat(fast, "scripts[0].speed", 7.0f);
    ASSERT_TRUE(project->applyPropertyOverride(sceneId, fast, SCRIPT, {"scripts[mover].speed"}, VARIANT));
    EXPECT_TRUE(overridden(fast).empty());

    editPrefab(MOVER, [](ScriptComponent& sc) {
        findProp(sc, "mover", "speed")->valueRef<float>() = 4.0f;
        findProp(sc, "mover", "jump")->valueRef<float>() = 9.0f;
    });
    EXPECT_FLOAT_EQ(floatOf(fast, "mover", "speed"), 7.0f) << "the variant's override";
    EXPECT_FLOAT_EQ(floatOf(fast, "mover", "jump"), 9.0f) << "the base's edit";
    EXPECT_FLOAT_EQ(floatOf(hero, "mover", "speed"), 4.0f);

    // Prefab Mode of the variant: its root is an instance of the base, an edit there is the
    // variant's override, saved in the class form
    ASSERT_TRUE(project->openPrefabStage(VARIANT));
    PrefabStage* stage = project->getActivePrefabStage();
    ASSERT_NE(stage, nullptr);
    const uint32_t stageId = stage->sceneProject.id;
    ASSERT_TRUE(CommandHandle::get(stageId)->addCommandNoMerge(new PropertyCmd<float>(project.get(), stageId, stage->root, SCRIPT,
        "scripts[0].jump", 3.0f)));
    EXPECT_EQ(project->getOverriddenProperties(stageId, stage->root, SCRIPT), (std::set<std::string>{"scripts[mover].jump", "scripts[mover].speed"}));
    ASSERT_TRUE(project->savePrefabStage(stageId));
    project->closePrefabStages(0, nullptr, 2);
    const std::string text = readBytes(root / VARIANT);
    EXPECT_NE(text.find("scripts[mover].jump"), std::string::npos) << text;
    EXPECT_FLOAT_EQ(floatOf(fast, "mover", "jump"), 3.0f) << "the variant's instance follows its saved stage";
    EXPECT_FLOAT_EQ(floatOf(fast, "mover", "speed"), 7.0f);
}

// Overrides written before this change (the whole Script component, the scripts list, an index
// name) load as they were, save byte for byte the same untouched, and behave as before; a new
// edit of an index-named property keeps its name
TEST_F(PrefabScriptOverride, OlderOverridesLoadBehaveAndSaveUnchanged) {
    const Entity whole = addScripted("Whole", {"mover.lua"});
    createPrefab(whole, MOVER);
    const Entity list = instantiate(MOVER);
    const Entity index = instantiate(MOVER);
    ASSERT_NE(list, NULL_ENTITY);
    ASSERT_NE(index, NULL_ENTITY);
    scene()->setEntityName(list, "List");
    scene()->setEntityName(index, "Index");
    // as an editor before S106 recorded them (recordPropertyOverride takes names as given)
    for (Entity entity : {whole, list, index}) {
        findProp(scene()->getComponent<ScriptComponent>(entity), "mover", "speed")->valueRef<float>() = 5.0f;
    }
    ASSERT_TRUE(project->recordPropertyOverride(sceneId, whole, SCRIPT, {PrefabObjectOverrides::WHOLE_COMPONENT}));
    ASSERT_TRUE(project->recordPropertyOverride(sceneId, list, SCRIPT, {"scripts"}));
    ASSERT_TRUE(project->recordPropertyOverride(sceneId, index, SCRIPT, {"scripts[0].speed"}));
    std::string error;
    ASSERT_TRUE(project->saveSceneNow(sceneId, "scenes/Old.scene", &error)) << error;
    const std::string written = readBytes(root / "scenes/Old.scene");
    ASSERT_NE(written.find("scripts[0].speed"), std::string::npos) << written;

    reload("scenes/Old.scene");
    const Entity w = findNamed("Whole");
    const Entity l = findNamed("List");
    const Entity i = findNamed("Index");
    ASSERT_NE(w, NULL_ENTITY);
    ASSERT_NE(l, NULL_ENTITY);
    ASSERT_NE(i, NULL_ENTITY);
    EXPECT_EQ(overridden(w), (std::set<std::string>{PrefabObjectOverrides::WHOLE_COMPONENT}));
    EXPECT_EQ(overridden(l), (std::set<std::string>{"scripts"}));
    EXPECT_EQ(overridden(i), (std::set<std::string>{"scripts[0].speed"}));
    for (Entity entity : {w, l, i}) EXPECT_FLOAT_EQ(floatOf(entity, "mover", "speed"), 5.0f);
    sceneProject()->isModified = true;
    ASSERT_TRUE(project->saveSceneNow(sceneId, {}, &error)) << error;
    EXPECT_EQ(readBytes(root / "scenes/Old.scene"), written) << "an untouched scene saves byte for byte the same";

    editPrefab(MOVER, [](ScriptComponent& sc) { findProp(sc, "mover", "jump")->valueRef<float>() = 9.0f; });
    EXPECT_FLOAT_EQ(floatOf(w, "mover", "jump"), 2.0f) << "a whole-component override keeps the whole component";
    EXPECT_FLOAT_EQ(floatOf(l, "mover", "jump"), 2.0f) << "an override of the scripts list keeps all of it";
    EXPECT_FLOAT_EQ(floatOf(i, "mover", "jump"), 9.0f) << "an index-named override is one property, as before";
    EXPECT_FLOAT_EQ(floatOf(i, "mover", "speed"), 5.0f);

    setFloat(i, "scripts[0].speed", 6.0f);
    EXPECT_EQ(overridden(i), (std::set<std::string>{"scripts[0].speed"})) << "a new edit of it keeps the name it has";
}

}  // namespace PrefabScriptOverrideTest_cpp

namespace PrefabScriptOverrideTest_cpp {

namespace {

    // the walker's four properties in one batch, as set_properties and the place op build them
    bool setWalkerBatch(Project* project, SceneProject* sceneProject, Entity entity, std::string& error) {
        using Json = nlohmann::json;
        std::vector<mcp::McpValues::Change> changes;
        const auto change = [&](const std::string& property, Json value) {
            mcp::McpValues::Change c;
            c.component = ComponentType::ScriptComponent;
            c.property = property;
            c.value = std::move(value);
            changes.push_back(std::move(c));
        };
        change("scripts[0].life", 7);
        change("scripts[0].path", Json::array({Json::array({1.0, 2.0}), Json::array({3.0, 4.0})}));
        change("scripts[0].type", "archer");
        change("scripts[0].loot", Json::array({5, 6}));
        auto* multi = new MultiPropertyCmd();
        if (!mcp::McpValues::appendChangeCommands(project, sceneProject, {entity}, changes, *multi, error)) {
            delete multi;
            return false;
        }
        multi->setNoMerge();
        return CommandHandle::get(sceneProject->id)->addCommandNoMerge(multi);
    }

    // every walker property there, with the batch's values (or the defaults)
    void expectWalker(Scene* scene, Entity entity, bool set, const std::string& when) {
        SCOPED_TRACE(when);
        ScriptComponent* component = scene->findComponent<ScriptComponent>(entity);
        ASSERT_NE(component, nullptr) << "the Script component";
        ASSERT_EQ(component->scripts.size(), 1u);
        EXPECT_EQ(component->scripts[0].className, "walker");
        EXPECT_EQ(component->scripts[0].path.path, "walker.lua") << "the script's own path";
        EXPECT_TRUE(component->scripts[0].enabled);
        ScriptProperty* life = findProp(*component, "walker", "life");
        ScriptProperty* path = findProp(*component, "walker", "path");
        ScriptProperty* type = findProp(*component, "walker", "type");
        ScriptProperty* loot = findProp(*component, "walker", "loot");
        ASSERT_TRUE(life && path && type && loot) << "every property is still declared";
        EXPECT_EQ(life->valueRef<int>(), set ? 7 : 3);
        EXPECT_EQ(type->valueRef<std::string>(), set ? "archer" : "grunt");
        EXPECT_EQ(path->valueRef<ScriptPropertyList>().items.size(), set ? 2u : 0u);
        EXPECT_EQ(loot->valueRef<ScriptPropertyList>().items.size(), set ? 2u : 0u);
        if (set && path->valueRef<ScriptPropertyList>().items.size() == 2u) {
            const Vector2* second = std::get_if<Vector2>(&path->valueRef<ScriptPropertyList>().items[1]);
            ASSERT_NE(second, nullptr);
            EXPECT_FLOAT_EQ(second->y, 4.0f);
        }
    }

}

// Several script properties set in one batch (McpValues::appendChangeCommands: set_properties,
// the place op): a list, and properties named like a script entry's own keys, reach the
// properties and leave the entry whole, on a prefab instance and a plain GameObject, through
// undo, redo, save and reload
TEST_F(PrefabScriptOverride, ABatchOfScriptPropertiesKeepsTheScriptWhole) {
    const Entity hero = addScripted("Hero", {"walker.lua"});
    createPrefab(hero, "prefabs/Walker.prefab");
    const Entity plain = addScripted("Plain", {"walker.lua"});
    for (const Entity entity : {hero, plain}) {
        std::string error;
        ASSERT_TRUE(setWalkerBatch(project.get(), sceneProject(), entity, error)) << error;
        expectWalker(scene(), entity, true, "after the batch");
    }
    EXPECT_EQ(overridden(hero), (std::set<std::string>{"scripts[walker].life", "scripts[walker].path", "scripts[walker].type", "scripts[walker].loot"}));
    ASSERT_TRUE(history()->undo());
    expectWalker(scene(), plain, false, "the plain one's batch undone");
    ASSERT_TRUE(history()->undo());
    expectWalker(scene(), hero, false, "the instance's batch undone");
    ASSERT_TRUE(history()->redo());
    ASSERT_TRUE(history()->redo());
    expectWalker(scene(), hero, true, "redone");
    expectWalker(scene(), plain, true, "redone");
    reload("scenes/Level.scene");
    expectWalker(scene(), findNamed("Hero"), true, "the instance reloaded");
    expectWalker(scene(), findNamed("Plain"), true, "the plain one reloaded");
}

}
