// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The scripting catch-up's editor side, on a headless project whose Lua directory is "lua":
// - script properties: a saved script without a `properties` table has none (Doriax 3d7a91e4e),
//   code being edited keeps them until saved, errors keep the last ones; the code editor's live
//   refresh finds Lua entries under that Lua directory; a scene opened after its scripts changed
//   shows their current fields; one refresh pass runs each file once; a value that follows its
//   property's changed default says so in the Console, and none follows under Changed Property
//   Defaults: Keep (#580);
// - ScriptAttach, the one attach path of the Inspector, the Hierarchy and MCP attach_script;
// - ModelLoadCmd carrying the mesh settings of a model's parts across a rebuild;
// - S106 R43 to R46 (AC11): every attribute key, the enum type (inline options and ---@enum modules),
//   gizmo hints, the R45 errors of stored values (kept, flagged), clamped edits, and scenes whose
//   bytes no attribute changes.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/ScriptPropertyRuns.h"
#include "support/TwoPartGltf.h"

#include "AppSettings.h"
#include "EditorHost.h"
#include "Engine.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/ModelLoadCmd.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "dataasset/DataAssets.h"
#include "mcp/McpValues.h"
#include "script/ScriptPropertyAttributes.h"
#include "util/ProjectUtils.h"
#include "util/ScriptAttach.h"
#include "util/ScriptFieldInfo.h"
#include "util/ScriptPropertyCache.h"
#include "window/CodeEditor.h"
#include "log/Logger.h"

#include "LogCapture.h"

#include "support/PosixCompat.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace ScriptingEditorTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct ScriptingHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    ScriptingHeadless& scriptingHeadless() {
        static ScriptingHeadless h = []() {
            ScriptingHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-scripting-editor-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            fs::create_directories(out.dir / "lua");
            fs::create_directories(out.dir / "scripts");
            std::ofstream(out.dir / "project.yaml") << "name: scripting\nassetsDir: assets\nluaDir: lua\nscriptDirs:\n  - scripts\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::useProjectPaths(out.project.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            return out;
        }();
        if (h.project) editor::test::useProjectPaths(h.project.get());
        return h;
    }

    bool scriptingHeadlessStarted = false;
    Project* scriptingProject() {
        scriptingHeadlessStarted = true;
        return scriptingHeadless().project.get();
    }

    struct ScriptingCleanup : public ::testing::Environment {
        void TearDown() override {
            if (!scriptingHeadlessStarted) return;
            std::error_code ec;
            fs::remove_all(scriptingHeadless().dir.parent_path(), ec);
        }
    };
    [[maybe_unused]] ::testing::Environment* const scriptingCleanup = ::testing::AddGlobalTestEnvironment(new ScriptingCleanup);

    void scriptingWriteFile(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    }

    const char* kSpeedScript = "return { properties = { { name = 'speed', type = 'float', default = 1 } } }\n";
    const char* kSpeedJumpScript =
        "return { properties = { { name = 'speed', type = 'float', default = 1 }, { name = 'jump', type = 'float', default = 2 } } }\n";

    std::vector<std::string> scriptingNames(const std::vector<ScriptProperty>& properties) {
        std::vector<std::string> out;
        for (const ScriptProperty& property : properties) out.push_back(property.name);
        return out;
    }

    ScriptEntry luaEntry(const std::string& file) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.enabled = true;
        entry.path = file;
        entry.className = fs::path(file).stem().string();
        return entry;
    }

    // a new scene with one GameObject (Transform) per name
    SceneProject* scriptingNewScene(const std::string& name, std::vector<Entity>& entities, size_t count) {
        Project* p = scriptingProject();
        if (SceneProject* current = p->getSelectedScene()) current->isModified = false;
        p->createNewScene(name, SceneType::SCENE_3D);
        SceneProject* sceneProject = p->getScene(p->getSelectedSceneId());
        for (size_t i = 0; i < count; i++) {
            const Entity entity = sceneProject->scene->createUserEntity();
            sceneProject->scene->setEntityName(entity, name + std::to_string(i));
            sceneProject->scene->addComponent<Transform>(entity, Transform());
            sceneProject->entities.push_back(entity);
            entities.push_back(entity);
        }
        return sceneProject;
    }

    class ScriptingEditor : public ::testing::Test {
    protected:
        EditorHost host;
        void SetUp() override {
            ASSERT_TRUE(scriptingHeadless().ready);
            setEditorHost(&host);
        }
        void TearDown() override {
            setEditorHost(nullptr);
        }
        fs::path lua(const std::string& name) { return scriptingProject()->getProjectPath() / "lua" / name; }
    };

}

TEST_F(ScriptingEditor, SavedFileWithoutTableClears) {
    scriptingWriteFile(lua("clears.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Clears", entities, 1);
    std::vector<ScriptEntry> scripts = {luaEntry("clears.lua")};
    scriptingProject()->updateScriptProperties(scene, entities[0], scripts);
    ASSERT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"});

    scriptingWriteFile(lua("clears.lua"), "return { update = function() end }\n");
    EXPECT_TRUE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts));
    EXPECT_TRUE(scripts[0].properties.empty());
}

TEST_F(ScriptingEditor, MissingCppHeaderKeepsFields) {
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("MissingHeader", entities, 1);
    ScriptEntry entry;
    entry.type = ScriptType::CPP;
    entry.enabled = true;
    entry.headerPath = "scripts/Gone.h";
    entry.path = "scripts/Gone.cpp";
    entry.className = "Gone";
    ScriptProperty speed;
    speed.name = "speed";
    speed.type = ScriptPropertyType::Float;
    entry.properties.push_back(speed);
    std::vector<ScriptEntry> scripts = {entry};

    // a header that is not there says nothing about the fields: a refresh keeps them, cached or not
    EXPECT_FALSE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts));
    EXPECT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"});
    ScriptPropertyCache cache;
    EXPECT_FALSE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts, "", "", &cache));
    EXPECT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"});
}

TEST_F(ScriptingEditor, NonTablePropertiesKeepFieldsCachedOrNot) {
    scriptingWriteFile(lua("odd.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Odd", entities, 1);
    std::vector<ScriptEntry> scripts = {luaEntry("odd.lua")};
    scriptingProject()->updateScriptProperties(scene, entities[0], scripts);
    scriptingWriteFile(lua("odd.lua"), "return { properties = 5 }\n");
    EXPECT_FALSE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts));
    EXPECT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"});
    ScriptPropertyCache cache;
    EXPECT_FALSE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts, "", "", &cache));
    EXPECT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"});
}

TEST_F(ScriptingEditor, LiveBufferWithoutTableKeeps) {
    scriptingWriteFile(lua("live.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Live", entities, 1);
    std::vector<ScriptEntry> scripts = {luaEntry("live.lua")};
    scriptingProject()->updateScriptProperties(scene, entities[0], scripts);

    // the table cut from the buffer (to paste it back): kept until the file is saved
    EXPECT_FALSE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts, "return {}\n", lua("live.lua").string()));
    EXPECT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"});
    // an empty table is a script without properties, edited or saved
    EXPECT_TRUE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts, "return { properties = {} }\n", lua("live.lua").string()));
    EXPECT_TRUE(scripts[0].properties.empty());
}

TEST_F(ScriptingEditor, ErrorsKeepLastProperties) {
    scriptingWriteFile(lua("errors.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Errors", entities, 1);
    std::vector<ScriptEntry> scripts = {luaEntry("errors.lua")};
    scriptingProject()->updateScriptProperties(scene, entities[0], scripts);
    for (const char* broken : {"return {\n", "error('at load')\n", "return 5\n"}) {
        scriptingWriteFile(lua("errors.lua"), broken);
        EXPECT_FALSE(scriptingProject()->updateScriptProperties(scene, entities[0], scripts)) << broken;
        EXPECT_EQ(scriptingNames(scripts[0].properties), std::vector<std::string>{"speed"}) << broken;
    }
}

TEST_F(ScriptingEditor, CustomLuaRootMatchesLiveEdit) {
    scriptingWriteFile(lua("enemy.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Enemy", entities, 1);
    ScriptComponent component;
    component.scripts = {luaEntry("enemy.lua")};
    scene->scene->addComponent<ScriptComponent>(entities[0], component);
    scriptingProject()->updateScriptProperties(scene, entities[0], scene->scene->getComponent<ScriptComponent>(entities[0]).scripts);

    const ScriptEntry& entry = scene->scene->getComponent<ScriptComponent>(entities[0]).scripts[0];
    EXPECT_TRUE(scriptingProject()->scriptEntryUsesFile(entry, lua("enemy.lua")));
    EXPECT_EQ(scriptingProject()->scriptPropertyFile(entry), lua("enemy.lua").lexically_normal());

    // the code editor's live refresh: its path is project-relative, the entry's Lua-root-relative
    CodeEditor codeEditor(scriptingProject());
    codeEditor.updateScriptPropertiesForPath("lua/enemy.lua", kSpeedJumpScript);
    EXPECT_EQ(scriptingNames(scene->scene->getComponent<ScriptComponent>(entities[0]).scripts[0].properties),
              (std::vector<std::string>{"speed", "jump"}));
}

TEST_F(ScriptingEditor, SceneOpenRefreshes) {
    scriptingWriteFile(lua("opened.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Opened", entities, 1);
    ScriptComponent component;
    component.scripts = {luaEntry("opened.lua")};
    scene->scene->addComponent<ScriptComponent>(entities[0], component);
    scriptingProject()->updateScriptProperties(scene, entities[0], scene->scene->getComponent<ScriptComponent>(entities[0]).scripts);
    const fs::path path = scriptingProject()->getProjectPath() / "Opened.scene";
    const uint32_t openedId = scene->id;
    ASSERT_TRUE(scriptingProject()->saveSceneToPath(openedId, path));
    std::vector<Entity> none;
    scriptingNewScene("AfterOpened", none, 0);  // the last open scene can't close
    std::string error;
    ASSERT_TRUE(scriptingProject()->closeSceneNow(openedId, UnsavedChoice::Discard, &error)) << error;

    // changed while the scene was closed
    scriptingWriteFile(lua("opened.lua"), kSpeedJumpScript);
    const uint32_t id = scriptingProject()->openSceneNow(path, false, UnsavedChoice::Discard, &error);
    ASSERT_NE(id, NULL_PROJECT_SCENE) << error;
    SceneProject* opened = scriptingProject()->getScene(id);
    bool found = false;
    for (Entity entity : opened->entities) {
        if (const ScriptComponent* scripts = opened->scene->findComponent<ScriptComponent>(entity)) {
            ASSERT_EQ(scripts->scripts.size(), 1u);
            EXPECT_EQ(scriptingNames(scripts->scripts[0].properties), (std::vector<std::string>{"speed", "jump"}));
            found = true;
        }
    }
    EXPECT_TRUE(found);
    EXPECT_FALSE(opened->isModified);
}

TEST_F(ScriptingEditor, CacheRunsEachFileOnce) {
    scriptingWriteFile(lua("shared.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Shared", entities, 50);
    for (Entity entity : entities) {
        ScriptComponent component;
        component.scripts = {luaEntry("shared.lua")};
        scene->scene->addComponent<ScriptComponent>(entity, component);
    }
    const int before = editor::test::cachedLuaRuns.load();
    scriptingProject()->updateAllScriptsProperties(scene->id);
    EXPECT_EQ(editor::test::cachedLuaRuns.load() - before, 1);
    for (Entity entity : entities) {
        EXPECT_EQ(scriptingNames(scene->scene->getComponent<ScriptComponent>(entity).scripts[0].properties), std::vector<std::string>{"speed"});
    }
}

TEST_F(ScriptingEditor, FollowedDefaultsAreLogged) {
    const auto tuned = [](const char* accel) {
        return std::string("return { properties = { { name = 'accel', type = 'float', default = ") + accel + " } } }\n";
    };
    scriptingWriteFile(lua("tuned.lua"), tuned("5"));
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Tuned", entities, 3);
    for (Entity entity : entities) {
        ScriptComponent component;
        component.scripts = {luaEntry("tuned.lua")};
        scene->scene->addComponent<ScriptComponent>(entity, component);
    }
    // this project's project.yaml has no changedPropertyDefaults: an older project, which follows
    ASSERT_TRUE(scriptingProject()->followsPropertyDefaults());
    scriptingProject()->updateAllScriptsProperties(scene->id);
    auto accel = [&](size_t i) -> ScriptProperty& { return scene->scene->getComponent<ScriptComponent>(entities[i]).scripts[0].properties[0]; };
    accel(2).value = 7.0f;

    // one pass (a scene opened, Play): one line for the values that held the old default
    scriptingWriteFile(lua("tuned.lua"), tuned("8"));
    jasperengine::test::LogCapture log;
    scriptingProject()->updateAllScriptsProperties(scene->id);
    Logger::flush();
    EXPECT_EQ(std::get<float>(accel(0).value), 8.0f);
    EXPECT_EQ(std::get<float>(accel(1).value), 8.0f);
    EXPECT_EQ(std::get<float>(accel(2).value), 7.0f) << "a value of its own stays";
    const std::string pass = "Scene \"Tuned\": property 'accel' of tuned.lua changed its default from 5.0 to 8.0; 2 GameObjects";
    EXPECT_TRUE(log.contains(pass)) << "no line: " << pass;

    // a refresh outside a pass (the Inspector, the code editor) logs at once
    scriptingWriteFile(lua("tuned.lua"), tuned("9"));
    jasperengine::test::LogCapture single;
    scriptingProject()->updateScriptProperties(scene, entities[0], scene->scene->getComponent<ScriptComponent>(entities[0]).scripts);
    Logger::flush();
    EXPECT_TRUE(single.contains("from 8.0 to 9.0; 1 GameObject holding the old default now holds the new one"));
}

TEST_F(ScriptingEditor, KeptStoredValuesIgnoreChangedDefaults) {
    struct Restore {
        ~Restore() { scriptingProject()->setChangedPropertyDefaults(ChangedPropertyDefaults::Follow); }
    } restore;
    scriptingProject()->setChangedPropertyDefaults(ChangedPropertyDefaults::Keep);
    const auto kept = [](const char* accel) {
        return std::string("return { properties = { { name = 'accel', type = 'float', default = ") + accel + " } } }\n";
    };
    scriptingWriteFile(lua("kept.lua"), kept("5"));
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Kept", entities, 2);
    for (Entity entity : entities) {
        ScriptComponent component;
        component.scripts = {luaEntry("kept.lua")};
        scene->scene->addComponent<ScriptComponent>(entity, component);
    }
    scriptingProject()->updateAllScriptsProperties(scene->id);
    auto accel = [&](size_t i) -> ScriptProperty& { return scene->scene->getComponent<ScriptComponent>(entities[i]).scripts[0].properties[0]; };
    ASSERT_EQ(std::get<float>(accel(0).value), 5.0f);

    // Unity: a stored value never follows a default changed in code; nothing to log
    scriptingWriteFile(lua("kept.lua"), kept("8"));
    jasperengine::test::LogCapture log;
    scriptingProject()->updateAllScriptsProperties(scene->id);
    scriptingProject()->updateScriptProperties(scene, entities[1], scene->scene->getComponent<ScriptComponent>(entities[1]).scripts);
    Logger::flush();
    for (size_t i = 0; i < entities.size(); i++) {
        EXPECT_EQ(std::get<float>(accel(i).value), 5.0f) << "the stored value stays";
        EXPECT_EQ(std::get<float>(accel(i).defaultValue), 8.0f) << "the declared default is known";
    }
    EXPECT_FALSE(log.contains("changed its default"));
}

TEST_F(ScriptingEditor, ScriptAttachMakesEntries) {
    scriptingWriteFile(lua("ai/patrol.lua"), kSpeedScript);
    scriptingWriteFile(scriptingProject()->getProjectPath() / "outside.lua", kSpeedScript);
    scriptingWriteFile(scriptingProject()->getProjectPath() / "scripts" / "Mover.h",
              "#pragma once\n#include \"ScriptBase.h\"\nclass Mover : public jasperengine::ScriptBase {\npublic:\n    void update();\n};\n");
    scriptingWriteFile(scriptingProject()->getProjectPath() / "scripts" / "Mover.cpp", "#include \"Mover.h\"\nvoid Mover::update() {}\n");
    scriptingWriteFile(scriptingProject()->getProjectPath() / "scripts" / "Spinner.h",
              "#pragma once\n#include \"Mesh.h\"\nclass Spinner : public jasperengine::Mesh {\npublic:\n    void update();\n};\n");
    scriptingWriteFile(scriptingProject()->getProjectPath() / "scripts" / "Spinner.cpp", "#include \"Spinner.h\"\nvoid Spinner::update() {}\n");

    ScriptEntry entry;
    std::vector<std::string> warnings;
    std::string error;
    ASSERT_TRUE(ScriptAttach::makeEntry(scriptingProject(), lua("ai/patrol.lua"), "", entry, warnings, error)) << error;
    EXPECT_EQ(entry.type, ScriptType::LUA);
    EXPECT_EQ(entry.path.str(), "ai/patrol.lua");
    EXPECT_EQ(entry.className, "patrol");

    EXPECT_FALSE(ScriptAttach::makeEntry(scriptingProject(), scriptingProject()->getProjectPath() / "outside.lua", "", entry, warnings, error));
    EXPECT_NE(error.find("Lua directory"), std::string::npos) << error;

    ASSERT_TRUE(ScriptAttach::makeEntry(scriptingProject(), scriptingProject()->getProjectPath() / "scripts" / "Mover.cpp", "", entry, warnings, error)) << error;
    EXPECT_EQ(entry.type, ScriptType::CPP);
    EXPECT_EQ(entry.className, "Mover");
    EXPECT_EQ(entry.headerPath.str(), "scripts/Mover.h");

    const std::vector<ScriptCandidate> scripts = ScriptAttach::findProjectScripts(scriptingProject());
    auto find = [&](const std::string& name) {
        return std::find_if(scripts.begin(), scripts.end(), [&](const ScriptCandidate& c) { return c.name == name; });
    };
    ASSERT_NE(find("patrol"), scripts.end());
    EXPECT_EQ(find("patrol")->type, ScriptType::LUA);
    EXPECT_EQ(find("outside"), scripts.end());  // not in the Lua directory
    ASSERT_NE(find("Mover"), scripts.end());
    EXPECT_FALSE(find("Mover")->subclass);
    ASSERT_NE(find("Spinner"), scripts.end());
    EXPECT_TRUE(find("Spinner")->subclass);
    EXPECT_EQ(find("Spinner")->baseClass, "Mesh");
}

TEST_F(ScriptingEditor, ScriptAttachIsOneUndoStepAndSkipsDuplicates) {
    scriptingWriteFile(lua("guard.lua"), kSpeedScript);
    std::vector<Entity> entities;
    SceneProject* scene = scriptingNewScene("Guards", entities, 2);
    ScriptEntry entry;
    std::vector<std::string> warnings;
    std::string error;
    ASSERT_TRUE(ScriptAttach::makeEntry(scriptingProject(), lua("guard.lua"), "", entry, warnings, error)) << error;

    std::vector<Entity> skipped;
    ASSERT_TRUE(ScriptAttach::attach(scriptingProject(), scene, entities, entry, -1, skipped, error)) << error;
    EXPECT_TRUE(skipped.empty());
    for (Entity entity : entities) {
        const ScriptComponent* component = scene->scene->findComponent<ScriptComponent>(entity);
        ASSERT_NE(component, nullptr);
        ASSERT_EQ(component->scripts.size(), 1u);
        EXPECT_EQ(scriptingNames(component->scripts[0].properties), std::vector<std::string>{"speed"});
    }

    // attached again: both skipped, nothing done
    EXPECT_FALSE(ScriptAttach::attach(scriptingProject(), scene, entities, entry, -1, skipped, error));
    EXPECT_EQ(skipped.size(), 2u);

    // one undo step takes it off both
    ASSERT_TRUE(CommandHandle::get(scene->id)->undo());
    for (Entity entity : entities) {
        EXPECT_EQ(scene->scene->findComponent<ScriptComponent>(entity), nullptr);
    }
}

TEST_F(ScriptingEditor, PartMeshSettingsSurviveRebuild) {
    const fs::path assets = scriptingProject()->getAssetsPath();
    editor::test::writeTwoPartGltf(assets / "models", "parts");
    const std::string file = "models/parts.gltf";

    Project* p = scriptingProject();
    if (SceneProject* current = p->getSelectedScene()) current->isModified = false;
    p->createNewScene("Parts", SceneType::SCENE_3D);
    const uint32_t id = p->getSelectedSceneId();
    SceneProject* sceneProject = p->getScene(id);
    Scene* scene = sceneProject->scene;
    const Entity model = scene->createUserEntity();
    scene->setEntityName(model, "Parts");
    scene->addComponent<Transform>(model, Transform());
    scene->addComponent<MeshComponent>(model, {});
    scene->addComponent<ModelComponent>(model, {});
    sceneProject->entities.push_back(model);
    Engine::setAsyncLoading(false);
    ASSERT_TRUE(CommandHandle::get(id)->addCommand(new ModelLoadCmd(p, id, model, file)));

    auto eyes = [&]() {
        const ModelComponent& component = scene->getComponent<ModelComponent>(model);
        auto node = component.meshNodesMapping.find(1);
        return node == component.meshNodesMapping.end() ? NULL_ENTITY : node->second;
    };
    const Entity oldEyes = eyes();
    ASSERT_NE(oldEyes, NULL_ENTITY);
    scene->getComponent<MeshComponent>(oldEyes).castShadows = false;
    scene->getComponent<MeshComponent>(oldEyes).receiveLights = false;
    // the winding the loader gives a node follows its transform (a re-export may mirror it): not carried
    const WindingOrder loaderWinding = scene->getComponent<MeshComponent>(oldEyes).windingOrder;
    scene->getComponent<MeshComponent>(oldEyes).windingOrder =
        loaderWinding == WindingOrder::CW ? WindingOrder::CCW : WindingOrder::CW;

    // the same file again: the parts are made anew
    ASSERT_TRUE(CommandHandle::get(id)->addCommand(new ModelLoadCmd(p, id, model, file)));
    const Entity newEyes = eyes();
    ASSERT_NE(newEyes, NULL_ENTITY);
    EXPECT_NE(newEyes, oldEyes) << "a rebuild";
    EXPECT_FALSE(scene->getComponent<MeshComponent>(newEyes).castShadows);
    EXPECT_FALSE(scene->getComponent<MeshComponent>(newEyes).receiveLights);
    EXPECT_EQ(scene->getComponent<MeshComponent>(newEyes).windingOrder, loaderWinding);
    EXPECT_TRUE(scene->getComponent<MeshComponent>(scene->getComponent<ModelComponent>(model).meshNodesMapping.at(0)).castShadows);

    ASSERT_TRUE(CommandHandle::get(id)->undo());
    ASSERT_NE(eyes(), NULL_ENTITY);
    EXPECT_FALSE(scene->getComponent<MeshComponent>(eyes()).castShadows);
}


// ---- S106 R43 to R46 (AC11) ----

namespace {

    const char* kFieldsScript = R"(return { properties = {
    { name = 'speed', type = 'float', default = 2, min = 0, max = 10, step = 0.5, tooltip = 'Cells per second', header = 'Motion' },
    { name = 'lives', type = 'int', min = 1, max = 9 },
    { name = 'note', type = 'string', multiline = true },
    { name = 'door', type = 'entity', required = true, gizmo = 'link' },
    { name = 'sight', type = 'float', default = 4, gizmo = 'radius', unit = 'cells' },
    { name = 'zone', type = 'vec2', gizmo = 'area' },
    { name = 'patrol', type = 'list', of = 'vec2', gizmo = 'path' },
    { name = 'tint', type = 'color4', gizmo = 'tint' },
    { name = 'kind', type = 'enum', options = { 'Grunt', { name = 'Archer', color = '#FF8000' } }, default = 'Archer', gizmo = 'label' },
    { name = 'family', type = 'enum', enum = 'EnemyKind' },
    { name = 'byPath', type = 'enum', enum = 'enums/EnemyKind.lua' },
    { name = 'drops', type = 'list', of = 'enum', options = { 'Key', 'Coin' }, default = { 'Coin' } },
} }
)";
    const char* kEnemyKindModule = "---@enum\nreturn { 'Slime', { 'Bat', '#202020' }, { name = 'Ghost', color = { 1, 1, 1, 0.5 } } }\n";

    const ScriptProperty& fieldNamed(const std::vector<ScriptProperty>& properties, const std::string& name) {
        static const ScriptProperty none;
        for (const ScriptProperty& property : properties) {
            if (property.name == name) return property;
        }
        ADD_FAILURE() << "no property " << name;
        return none;
    }

    std::vector<std::string> enumNames(const ScriptPropertyAttributes& attributes) {
        std::vector<std::string> names;
        for (const ScriptEnumOption& option : attributes.enumOptions) names.push_back(option.name);
        return names;
    }

    std::vector<ScriptPropertyIssueKind> issueKinds(const std::vector<ScriptPropertyIssue>& issues) {
        std::vector<ScriptPropertyIssueKind> kinds;
        for (const ScriptPropertyIssue& issue : issues) kinds.push_back(issue.kind);
        return kinds;
    }

    std::string fieldsFileText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    // a GameObject of a new scene holding the script, its properties read
    struct FieldsObject {
        SceneProject* scene = nullptr;
        Entity entity = NULL_ENTITY;
        ScriptEntry& entry() { return scene->scene->getComponent<ScriptComponent>(entity).scripts[0]; }
    };

    FieldsObject fieldsObject(const std::string& sceneName, const std::string& file) {
        FieldsObject object;
        std::vector<Entity> entities;
        object.scene = scriptingNewScene(sceneName, entities, 1);
        object.entity = entities[0];
        ScriptComponent component;
        component.scripts = {luaEntry(file)};
        object.scene->scene->addComponent<ScriptComponent>(object.entity, component);
        scriptingProject()->updateScriptProperties(object.scene, object.entity, object.scene->scene->getComponent<ScriptComponent>(object.entity).scripts);
        return object;
    }

}

TEST_F(ScriptingEditor, LuaScriptDeclaresEveryAttributeKey) {
    scriptingWriteFile(lua("enums/EnemyKind.lua"), kEnemyKindModule);
    scriptingWriteFile(lua("fields.lua"), kFieldsScript);
    FieldsObject object = fieldsObject("Fields", "fields.lua");
    const std::vector<ScriptProperty>& properties = object.entry().properties;
    ASSERT_EQ(properties.size(), 12u);

    const ScriptPropertyAttributes speed = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "speed");
    EXPECT_TRUE(speed.hasMin && speed.hasMax);
    EXPECT_EQ(speed.min, 0.0);
    EXPECT_EQ(speed.max, 10.0);
    EXPECT_EQ(speed.step, 0.5);
    EXPECT_EQ(speed.tooltip, "Cells per second");
    EXPECT_EQ(speed.header, "Motion");
    // the merge keeps the record's own copy too
    EXPECT_EQ(fieldNamed(properties, "speed").attributes, speed);

    const ScriptProperty& lives = fieldNamed(properties, "lives");
    EXPECT_EQ(std::get<int>(lives.defaultValue), 1) << "no default: the nearest value of the range";
    EXPECT_TRUE(ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "note").multiline);
    const ScriptPropertyAttributes door = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "door");
    EXPECT_TRUE(door.required);
    EXPECT_EQ(door.gizmo, ScriptPropertyGizmo::Link);
    const ScriptPropertyAttributes sight = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "sight");
    EXPECT_EQ(sight.gizmo, ScriptPropertyGizmo::Radius);
    EXPECT_EQ(sight.unit, ScriptPropertyUnit::Cells);
    EXPECT_EQ(ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "zone").gizmo, ScriptPropertyGizmo::Area);
    EXPECT_EQ(ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "patrol").gizmo, ScriptPropertyGizmo::Path);
    EXPECT_EQ(ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "tint").gizmo, ScriptPropertyGizmo::Tint);

    // the enum by inline options: stored by name, with its colours
    const ScriptProperty& kind = fieldNamed(properties, "kind");
    EXPECT_EQ(kind.type, ScriptPropertyType::Enum);
    EXPECT_EQ(std::get<std::string>(kind.value), "Archer");
    const ScriptPropertyAttributes kindAttributes = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "kind");
    EXPECT_EQ(enumNames(kindAttributes), (std::vector<std::string>{"Grunt", "Archer"}));
    EXPECT_FALSE(kindAttributes.enumOptions[0].hasColor);
    ASSERT_TRUE(kindAttributes.enumOptions[1].hasColor);
    EXPECT_NEAR(kindAttributes.enumOptions[1].color.y, 128.0f / 255.0f, 1e-6f);
    EXPECT_EQ(kindAttributes.gizmo, ScriptPropertyGizmo::Label);

    // by module, named and by path; no default: the first name
    for (const char* name : {"family", "byPath"}) {
        const ScriptPropertyAttributes family = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), name);
        EXPECT_EQ(family.enumError, "") << name;
        EXPECT_EQ(enumNames(family), (std::vector<std::string>{"Slime", "Bat", "Ghost"})) << name;
        EXPECT_TRUE(family.enumOptions[2].hasColor);
        EXPECT_EQ(family.enumOptions[2].color.w, 0.5f);
        EXPECT_EQ(std::get<std::string>(fieldNamed(properties, name).value), "Slime") << name;
    }

    // a list of enum
    const ScriptProperty& drops = fieldNamed(properties, "drops");
    EXPECT_EQ(drops.elementType, ScriptPropertyType::Enum);
    ASSERT_EQ(std::get<ScriptPropertyList>(drops.value).items.size(), 1u);
    EXPECT_EQ(std::get<std::string>(std::get<ScriptPropertyList>(drops.value).items[0]), "Coin");

    // the defaults are clean: only the unset required reference is an error
    std::vector<ScriptPropertyIssue> issues;
    for (const ScriptProperty& property : properties) {
        for (const ScriptPropertyIssue& issue : ScriptFieldInfo::issues(scriptingProject(), object.entry(), property)) issues.push_back(issue);
    }
    ASSERT_EQ(issues.size(), 1u);
    EXPECT_EQ(issues[0].kind, ScriptPropertyIssueKind::RequiredUnset);
    EXPECT_EQ(issues[0].property, "door");
    EXPECT_EQ(issues[0].fix, "assign a GameObject to door");
}

TEST_F(ScriptingEditor, AttributeMistakesAreScriptErrors) {
    const char* mistakes[][2] = {
        {"{ name = 'a', type = 'string', min = 1 }", "`min`, `max` and `step` go with int and float"},
        {"{ name = 'a', type = 'float', min = 5, max = 1 }", "is above `max`"},
        {"{ name = 'a', type = 'float', step = 0 }", "`step` must be above 0"},
        {"{ name = 'a', type = 'float', default = 20, max = 10 }", "its default"},
        {"{ name = 'a', type = 'vec2', gizmo = 'radius' }", "needs an int or float property"},
        {"{ name = 'a', type = 'float', gizmo = 'circle' }", "is none of radius"},
        {"{ name = 'a', type = 'vec2', unit = 'cells' }", "`unit` goes with"},
        {"{ name = 'a', type = 'float', multiline = true }", "`multiline` goes with string"},
        {"{ name = 'a', type = 'float', required = true }", "`required` goes with"},
        {"{ name = 'a', type = 'enum' }", "an enum needs its names"},
        {"{ name = 'a', type = 'enum', options = { 'A' }, enum = 'X' }", "not both"},
        {"{ name = 'a', type = 'enum', options = { 'A', 'A' } }", "listed twice"},
        {"{ name = 'a', type = 'enum', options = { 'A' }, default = 'B' }", "its default"},
        {"{ name = 'a', type = 'float', options = { 'A' } }", "go with type = \"enum\""},
        {"{ name = 'a', type = 'string', tooltip = 5 }", "`tooltip` must be a string"},
        {"{ name = 'a', type = 'int', default = 'x' }", "default must be an integer, got string"},
        {"{ name = 'a', type = 'vec2', default = { 1, 'x' } }", "default component 2 must be a number, got string"},
        {"{ name = 'a', type = 'list', of = 'int', default = { 1, 2.5 } }", "default element 2 must be an integer, got 2.5"},
        {"{ name = 'a', type = 'list' }", "`of` names the type of its elements"},
    };
    for (const auto& mistake : mistakes) {
        ScriptEntry entry = luaEntry("mistake.lua");
        const std::string code = std::string("return { properties = { ") + mistake[0] + " } }\n";
        const ProjectUtils::LuaPropertiesResult result = ProjectUtils::readLuaScriptProperties(entry, code, "mistake.lua");
        EXPECT_EQ(result.status, ProjectUtils::LuaPropertiesResult::PropertyError) << mistake[0];
        EXPECT_NE(result.message.find(mistake[1]), std::string::npos) << mistake[0] << ": " << result.message;
    }

    // an enum module that is not there is no mistake of the entry: its values are flagged instead
    ScriptEntry entry = luaEntry("missing.lua");
    const ProjectUtils::LuaPropertiesResult result = ProjectUtils::readLuaScriptProperties(
        entry, "return { properties = { { name = 'a', type = 'enum', enum = 'NoSuchEnum', default = 'X' } } }\n", "missing.lua");
    ASSERT_EQ(result.status, ProjectUtils::LuaPropertiesResult::Ok) << result.message;
    ASSERT_EQ(entry.properties.size(), 1u);
    EXPECT_NE(entry.properties[0].attributes.enumError.find("no enum module 'NoSuchEnum'"), std::string::npos);
    EXPECT_EQ(issueKinds(scriptPropertyIssues(entry.properties[0])), std::vector<ScriptPropertyIssueKind>{ScriptPropertyIssueKind::InvalidEnum});
}

TEST_F(ScriptingEditor, DataClassDeclaresEveryAttributeKey) {
    scriptingWriteFile(lua("enums/EnemyKind.lua"), kEnemyKindModule);
    scriptingWriteFile(lua("data/Loot.lua"), R"(---@dataasset
return { properties = {
    { name = 'weight', type = 'float', default = 1, min = 0, max = 5, step = 0.25, tooltip = 'Kilograms', header = 'Body' },
    { name = 'story', type = 'string', multiline = true },
    { name = 'icon', type = 'asset', assetType = 'texture', required = true },
    { name = 'rarity', type = 'enum', options = { 'Common', 'Rare' }, gizmo = 'label' },
    { name = 'family', type = 'enum', enum = 'EnemyKind' },
    { name = 'tags', type = 'list', of = 'enum', enum = 'EnemyKind' },
} }
)");
    DataAssets::Class dataClass;
    ASSERT_TRUE(DataAssets::findClass(scriptingProject()->getLuaPath(), "Loot", dataClass));
    std::vector<ScriptProperty> schema;
    std::string error;
    ASSERT_TRUE(DataAssets::readSchema(dataClass, schema, error)) << error;
    ASSERT_EQ(schema.size(), 6u);
    const ScriptPropertyAttributes& weight = fieldNamed(schema, "weight").attributes;
    EXPECT_TRUE(weight.hasMin && weight.hasMax);
    EXPECT_EQ(weight.max, 5.0);
    EXPECT_EQ(weight.step, 0.25);
    EXPECT_EQ(weight.tooltip, "Kilograms");
    EXPECT_EQ(weight.header, "Body");
    EXPECT_TRUE(fieldNamed(schema, "story").attributes.multiline);
    EXPECT_TRUE(fieldNamed(schema, "icon").attributes.required);
    EXPECT_EQ(fieldNamed(schema, "rarity").attributes.gizmo, ScriptPropertyGizmo::Label);
    EXPECT_EQ(enumNames(fieldNamed(schema, "rarity").attributes), (std::vector<std::string>{"Common", "Rare"}));
    EXPECT_EQ(enumNames(fieldNamed(schema, "family").attributes), (std::vector<std::string>{"Slime", "Bat", "Ghost"}));
    EXPECT_EQ(fieldNamed(schema, "tags").elementType, ScriptPropertyType::Enum);
    EXPECT_EQ(enumNames(fieldNamed(schema, "tags").attributes), (std::vector<std::string>{"Slime", "Bat", "Ghost"}));

    // the export's index names the enum modules for the game's reader
    const DataAsset::Index index = DataAssets::buildIndex(scriptingProject());
    ASSERT_EQ(index.enums.count("EnemyKind"), 1u);
    EXPECT_EQ(index.enums.at("EnemyKind"), "enums/EnemyKind.lua");
    DataAsset::Index decoded;
    ASSERT_TRUE(DataAsset::decodeIndex(DataAsset::encodeIndex(index), decoded, &error)) << error;
    EXPECT_EQ(decoded.enums, index.enums);

    // a Data Asset's stored values: a name the list lacks reads as stored, an edit (strict) refuses it
    ScriptPropertyValue value;
    EXPECT_TRUE(DataAssets::fromJson(scriptingProject(), fieldNamed(schema, "rarity"), nlohmann::json("Legendary"), false, value, error));
    EXPECT_EQ(std::get<std::string>(value), "Legendary");
    EXPECT_FALSE(DataAssets::fromJson(scriptingProject(), fieldNamed(schema, "rarity"), nlohmann::json("Legendary"), true, value, error));
    EXPECT_NE(error.find("Common, Rare"), std::string::npos) << error;
}

TEST_F(ScriptingEditor, StoredValuesOutsideTheDeclarationAreKeptAndFlagged) {
    scriptingWriteFile(lua("enums/EnemyKind.lua"), kEnemyKindModule);
    scriptingWriteFile(lua("kept.lua"), kFieldsScript);
    FieldsObject object = fieldsObject("Kept", "kept.lua");
    auto value = [&](const std::string& name) -> ScriptPropertyValue& {
        for (ScriptProperty& property : object.entry().properties) {
            if (property.name == name) return property.value;
        }
        static ScriptPropertyValue none;
        ADD_FAILURE() << name;
        return none;
    };
    // values stored by an older script, by hand or before the range existed
    value("speed") = 12.0f;
    value("kind") = std::string("Wizard");
    value("family") = std::string("Bat");
    value("drops") = ScriptPropertyList{{std::string("Key"), std::string("Gem")}};

    // the module loses Bat: a refresh keeps every stored value
    scriptingWriteFile(lua("enums/EnemyKind.lua"), "---@enum\nreturn { 'Slime', 'Ghost' }\n");
    scriptingProject()->updateScriptProperties(object.scene, object.entity, object.scene->scene->getComponent<ScriptComponent>(object.entity).scripts);
    EXPECT_EQ(std::get<float>(value("speed")), 12.0f);
    EXPECT_EQ(std::get<std::string>(value("kind")), "Wizard");
    EXPECT_EQ(std::get<std::string>(value("family")), "Bat");
    EXPECT_EQ(enumNames(ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "family")), (std::vector<std::string>{"Slime", "Ghost"}));

    std::vector<ScriptPropertyIssue> issues;
    for (const ScriptProperty& property : object.entry().properties) {
        for (const ScriptPropertyIssue& issue : ScriptFieldInfo::issues(scriptingProject(), object.entry(), property)) issues.push_back(issue);
    }
    ASSERT_EQ(issues.size(), 5u);
    EXPECT_EQ(issues[0].kind, ScriptPropertyIssueKind::OutOfRange);
    EXPECT_EQ(issues[0].message, "speed is 12, outside its range (between 0 and 10)");
    EXPECT_EQ(issues[0].fix, "set speed between 0 and 10");
    EXPECT_EQ(issues[1].kind, ScriptPropertyIssueKind::RequiredUnset);
    EXPECT_EQ(issues[2].kind, ScriptPropertyIssueKind::InvalidEnum);
    EXPECT_EQ(issues[2].fix, "set kind to one of: Grunt, Archer");
    EXPECT_EQ(issues[3].kind, ScriptPropertyIssueKind::InvalidEnum);
    EXPECT_EQ(issues[3].property, "family");
    EXPECT_EQ(issues[4].kind, ScriptPropertyIssueKind::InvalidEnum);
    EXPECT_EQ(issues[4].property, "drops");
    EXPECT_EQ(issues[4].element, 1);
}

TEST_F(ScriptingEditor, EditsAreClampedToTheRange) {
    scriptingWriteFile(lua("enums/EnemyKind.lua"), kEnemyKindModule);
    scriptingWriteFile(lua("clamped.lua"), kFieldsScript);
    FieldsObject object = fieldsObject("Clamped", "clamped.lua");
    const ScriptPropertyAttributes speed = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "speed");
    const ScriptPropertyAttributes lives = ScriptFieldInfo::attributes(scriptingProject(), object.entry(), "lives");

    // the Inspector's edit
    EXPECT_EQ(std::get<float>(scriptPropertyClamped(speed, ScriptPropertyValue(12.5f))), 10.0f);
    EXPECT_EQ(std::get<float>(scriptPropertyClamped(speed, ScriptPropertyValue(-1.0f))), 0.0f);
    EXPECT_EQ(std::get<float>(scriptPropertyClamped(speed, ScriptPropertyValue(3.0f))), 3.0f);
    EXPECT_EQ(std::get<int>(scriptPropertyClamped(lives, ScriptPropertyValue(0))), 1);
    EXPECT_EQ(std::get<int>(scriptPropertyClamped(lives, ScriptPropertyValue(40))), 9);

    // an agent's (MCP set_script_properties / set_properties)
    nlohmann::json out;
    std::string error, fix;
    Scene* scene = object.scene->scene;
    ASSERT_TRUE(mcp::McpValues::scriptFieldValue(scriptingProject(), scene, object.entity, "scripts[0].speed", nlohmann::json(99), out, error));
    EXPECT_EQ(out.get<float>(), 10.0f);
    ASSERT_TRUE(mcp::McpValues::scriptFieldValue(scriptingProject(), scene, object.entity, "scripts[0].lives", nlohmann::json(-3), out, error));
    EXPECT_EQ(out.get<int>(), 1);
    ASSERT_TRUE(mcp::McpValues::scriptFieldValue(scriptingProject(), scene, object.entity, "scripts[0].kind", nlohmann::json("Grunt"), out, error));
    EXPECT_FALSE(mcp::McpValues::scriptFieldValue(scriptingProject(), scene, object.entity, "scripts[0].kind", nlohmann::json("Wizard"), out, error, &fix));
    EXPECT_EQ(fix, "set scripts[0].kind to one of: Grunt, Archer");
    EXPECT_FALSE(mcp::McpValues::scriptFieldValue(scriptingProject(), scene, object.entity, "scripts[0].drops",
                                                  nlohmann::json::array({"Coin", "Gem"}), out, error));
    EXPECT_NE(error.find("scripts[0].drops[1]"), std::string::npos) << error;
}

TEST_F(ScriptingEditor, AttributesLeaveTheSceneFileUnchanged) {
    // the same names, types and defaults, without and with every attribute key
    const char* plain = R"(return { properties = {
    { name = 'speed', type = 'float', default = 2 },
    { name = 'door', type = 'entity' },
    { name = 'patrol', type = 'list', of = 'vec2' },
    { name = 'kind', type = 'enum', options = { 'Grunt', 'Archer' }, default = 'Archer' },
} }
)";
    const char* attributed = R"(return { properties = {
    { name = 'speed', type = 'float', default = 2, min = 0, max = 10, step = 0.5, tooltip = 'Cells per second', header = 'Motion' },
    { name = 'door', type = 'entity', required = true, gizmo = 'link' },
    { name = 'patrol', type = 'list', of = 'vec2', gizmo = 'loop' },
    { name = 'kind', type = 'enum', options = { 'Grunt', 'Archer', 'Mage' }, default = 'Archer', gizmo = 'label' },
} }
)";
    scriptingWriteFile(lua("resave.lua"), plain);
    FieldsObject object = fieldsObject("Resave", "resave.lua");
    for (ScriptProperty& property : object.entry().properties) {
        if (property.name == "kind") property.value = std::string("Grunt");
    }
    const fs::path path = scriptingProject()->getProjectPath() / "Resave.scene";
    const uint32_t id = object.scene->id;
    ASSERT_TRUE(scriptingProject()->saveSceneToPath(id, path));
    const std::string before = fieldsFileText(path);
    // an enum is stored as type Enum with its name as a string (R137)
    EXPECT_NE(before.find("type: Enum"), std::string::npos);
    EXPECT_NE(before.find("value: Grunt"), std::string::npos);

    std::vector<Entity> none;
    scriptingNewScene("AfterResave", none, 0);
    std::string error;
    ASSERT_TRUE(scriptingProject()->closeSceneNow(id, UnsavedChoice::Discard, &error)) << error;
    scriptingWriteFile(lua("resave.lua"), attributed);
    const uint32_t opened = scriptingProject()->openSceneNow(path, false, UnsavedChoice::Discard, &error);
    ASSERT_NE(opened, NULL_PROJECT_SCENE) << error;
    EXPECT_FALSE(scriptingProject()->getScene(opened)->isModified) << "attributes are no edit of the scene";
    ASSERT_TRUE(scriptingProject()->saveSceneToPath(opened, path));
    EXPECT_EQ(fieldsFileText(path), before);
}

}  // namespace ScriptingEditorTest_cpp
