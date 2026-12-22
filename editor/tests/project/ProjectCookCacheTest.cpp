// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The project's own CMake build reads what a game reads (S98 REQ-2, AC4): a scene save cooks the
// scene and the build's prefabs into <internal>/cooked, beside the game.json naming them, and no
// generated C++ per scene or prefab is written; the generated scene_*/prefab_* an older editor
// left in <internal>/generated go when the project opens. A cooked prefab is named after its GUID
// (content-bundles R12), whatever else the build holds.

#include "asset/FileOpsTestProject.h"

#include <gtest/gtest.h>

#include "cook/GameConfig.h"
#include "cook/SceneCooker.h"
#include "diag/HangWatchdog.h"
#include "jobs/JobSystem.h"
#include "log/LogSinks.h"
#include "log/Logger.h"
#include "player/PlayerConfig.h"
#include "serialization/CookedScene.h"
#include "util/ParticleMigrationReport.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ProjectCookCacheTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    class ProjectCookCacheTest : public FileOpsProjectTest {
    protected:
        void prepare() override {
            dir.write(".jasperengine/generated/scene_Main_Scene_1.cpp", "void create_scene_Main_Scene_1(Scene*) {}\n");
            dir.write(".jasperengine/generated/prefab_prefabs_Bullet.h", "#pragma once\n");
            dir.write(".jasperengine/generated/prefab_prefabs_Bullet.cpp", "bool create_prefab_prefabs_Bullet() { return true; }\n");
            dir.write(".jasperengine/generated/main.cpp", "// this editor's\n");
        }

        std::vector<std::string> generatedSceneSources() const {
            std::vector<std::string> names;
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(abs(".jasperengine/generated"), ec)) {
                const std::string name = entry.path().filename().string();
                if (name.rfind("scene_", 0) == 0 || name.rfind("prefab_", 0) == 0) names.push_back(name);
            }
            return names;
        }
    };

}

TEST_F(ProjectCookCacheTest, WritesCookedSceneOnSave) {
    EXPECT_EQ(generatedSceneSources(), std::vector<std::string>{}) << "an older editor's scene and prefab sources go when the project opens";
    EXPECT_TRUE(exists(".jasperengine/generated/main.cpp")) << "the rest of the cache stays";

    SceneProject* scene = nullptr;
    for (SceneProject& candidate : project->getScenes()) {
        if (candidate.filepath == "Main Scene.scene") scene = &candidate;
    }
    ASSERT_NE(scene, nullptr);
    if (!scene->scene) project->loadScene(scene->filepath, false, false, true);
    ASSERT_NE(scene->scene, nullptr);
    ASSERT_TRUE(project->saveSceneToPath(scene->id, scene->filepath));

    // the scene, cooked as a build cooks it, loads
    const fs::path cooked = abs(".jasperengine/cooked/scenes/" + std::to_string(scene->id) + ".jscn");
    ASSERT_TRUE(fs::exists(cooked)) << cooked;
    std::ifstream file(cooked, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Scene loaded;
    std::string error;
    ASSERT_TRUE(CookedSceneLoader::loadScene(&loaded, std::span<const uint8_t>(bytes.data(), bytes.size()), &error)) << error;
    ASSERT_FALSE(scene->entities.empty());
    for (Entity entity : scene->entities) {
        ASSERT_TRUE(loaded.isEntityCreated(entity)) << scene->scene->getEntityName(entity);
        EXPECT_EQ(loaded.getEntityName(entity), scene->scene->getEntityName(entity));
    }
    EXPECT_EQ(generatedSceneSources(), std::vector<std::string>{}) << "no generated C++ per scene or prefab";

    // the build's prefabs, and the game.json naming both
    player::PlayerConfig game;
    ASSERT_TRUE(player::PlayerConfig::parse(text(".jasperengine/cooked/game.json"), game, error)) << error;
    const player::GameScene* listed = game.findScene(scene->id);
    ASSERT_NE(listed, nullptr);
    EXPECT_TRUE(fs::exists(abs(".jasperengine/cooked/" + listed->file)));
    ASSERT_FALSE(game.prefabs.empty());
    for (const player::GamePrefab& prefab : game.prefabs) EXPECT_TRUE(fs::exists(abs(".jasperengine/cooked/" + prefab.file))) << prefab.name;
}

namespace {

    // the fixture with two more scenes (closed: only the first opens) and the build's CMakeLists
    class ProjectCookPassTest : public FileOpsProjectTest {
    protected:
        void prepare() override {
            const std::string main = dir.read("Main Scene.scene");
            const std::string head = "id: 1\nname: Main Scene\n";
            ASSERT_EQ(main.rfind(head, 0), 0u);
            for (int level : {2, 3}) {
                std::string copy = main;
                copy.replace(0, head.size(), "id: " + std::to_string(level) + "\nname: Level" + std::to_string(level) + "\n");
                dir.write("Level" + std::to_string(level) + ".scene", copy);
            }
            dir.write("project.yaml", dir.read("project.yaml") + "  - filepath: Level2.scene\n  - filepath: Level3.scene\n");
            dir.write("CMakeLists.txt", "# the project's build\n");
        }

        // the frames of a pass until it ends (a closed scene's frame waits for the job reading its
        // file): bounded, the pass still active if it never does
        void finishPass() {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
            while (project->getCookProgress().active && std::chrono::steady_clock::now() < deadline) {
                project->updateGeneratedSources();
                std::this_thread::yield();
            }
        }

        // <internal>/cooked, file -> bytes
        std::map<std::string, std::string> cooked() const {
            std::map<std::string, std::string> files;
            std::error_code ec;
            const fs::path root = abs(".jasperengine/cooked");
            for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->is_regular_file()) files[it->path().lexically_relative(root).generic_string()] = dir.read(".jasperengine/cooked/" + it->path().lexically_relative(root).generic_string());
            }
            return files;
        }
    };

}

// #515: one frame cooked every scene without its cooked file, and every prefab again after each.
// The pass cooks them a scene a frame (the selected one first, a job with done/total), the
// prefabs once after them: the same files as the script build's cook of them all at once
TEST_F(ProjectCookPassTest, AScenePerFrameWritesWhatOneFrameDid) {
    std::error_code ec;
    fs::remove_all(abs(".jasperengine/cooked"), ec);
    ASSERT_GE(project->getScenes().size(), 3u);
    const uint32_t selected = project->getSelectedSceneId();
    project->markGeneratedSourcesDirty();
    project->updateGeneratedSources();
    Project::CookProgress progress = project->getCookProgress();
    EXPECT_EQ(progress.total, project->getScenes().size()) << "every scene was without its cooked file";
    EXPECT_GE(progress.done, 1u);
    EXPECT_TRUE(exists(".jasperengine/cooked/scenes/" + std::to_string(selected) + ".jscn")) << "the selected scene first";
    finishPass();
    progress = project->getCookProgress();
    EXPECT_FALSE(progress.active);
    EXPECT_EQ(progress.done, progress.total);
    const std::map<std::string, std::string> passed = cooked();
    for (const SceneProject& scene : project->getScenes()) {
        EXPECT_TRUE(passed.count("scenes/" + std::to_string(scene.id) + ".jscn")) << scene.name;
    }
    EXPECT_TRUE(passed.count("game.json"));

    fs::remove_all(abs(".jasperengine/cooked"), ec);
    project->prepareScriptBuild();
    EXPECT_EQ(cooked(), passed) << "the same files as one cook of them all";

    // a pass stopped half-way (cancel_job) leaves the rest, which a script build cooks at once
    fs::remove_all(abs(".jasperengine/cooked"), ec);
    project->markGeneratedSourcesDirty();
    project->updateGeneratedSources();
    project->cancelCookPass();
    finishPass();
    EXPECT_FALSE(project->getCookProgress().active);
    project->prepareScriptBuild();
    EXPECT_EQ(cooked(), passed);
}

// #1361: after Play, the pass cooks every closed scene a frame each on the main thread (55 scenes,
// one frame of 21 s, in a large project). A closed scene was decoded from its file, then encoded
// and decoded again (withAuthoredScene, for a loaded scene's unsaved edits): it is decoded once
// now, a warning its decode logs (a collider far from its body) counting the decodes, and its
// cooked bytes are those of the loaded scene's cook. The cook's frames name their phase
TEST_F(ProjectCookPassTest, AClosedSceneIsDecodedOnceAndCooksAsItsLoadedCopy) {
    std::error_code ec;
    fs::remove_all(abs(".jasperengine/cooked"), ec);
    dir.write("Level2.scene", dir.read("Level2.scene") +
              "  - type: Entity\n    entity: 1900\n    name: FarCollider\n    components:\n      transform:\n"
              "        position: [0, 0, 0]\n        rotation: [1, 0, 0, 0]\n        scale: [1, 1, 1]\n"
              "      rigidbody:\n        enabled: false\n        colliders:\n          - position: [100, 0, 0]\n");
    SceneProject* level = nullptr;
    for (SceneProject& candidate : project->getScenes()) {
        if (candidate.name == "Level2") level = &candidate;
    }
    ASSERT_NE(level, nullptr);
    ASSERT_EQ(level->scene, nullptr) << "closed: the pass cooks it from its file";
    const uint32_t id = level->id;
    diag::WatchdogConfig config;
    config.pollMs = 0;
    config.product = "ProjectCookCacheTest";
    diag::watchdog::start(config);
    std::vector<std::string> phases;
    // an inline sink is called on the thread that logs, as it logs: inside the decode
    const Logger::SinkId sink = Logger::addSink(std::make_unique<CallbackSink>("decode-count", [&phases](const LogRecord& record) {
        if (std::string_view(record.text).find("Rigidbody shape position after transform scale is too large") != std::string_view::npos) {
            phases.push_back(diag::watchdog::health().phase);
        }
    }, LogSink::Delivery::Inline));
    project->markGeneratedSourcesDirty();
    project->updateGeneratedSources();
    finishPass();
    Logger::removeSink(sink);
    diag::watchdog::stop();
    EXPECT_EQ(phases.size(), 1u) << "the closed scene's cook decoded it " << phases.size() << " times";
    for (const std::string& phase : phases) {
        EXPECT_EQ(phase, "Cooking scenes for the project's build") << "a stall in the cook is named";
    }
    const std::string fromFile = text(".jasperengine/cooked/scenes/" + std::to_string(id) + ".jscn");
    ASSERT_FALSE(fromFile.empty());

    ASSERT_TRUE(project->loadScene(level->filepath, false, false, true));
    ASSERT_NE(project->getScene(id)->scene, nullptr);
    fs::remove_all(abs(".jasperengine/cooked"), ec);
    project->prepareScriptBuild();
    EXPECT_EQ(text(".jasperengine/cooked/scenes/" + std::to_string(id) + ".jscn"), fromFile)
        << "the loaded scene's cook (through text) writes the same bytes";
}

// #1371: after Play, the pass read, parsed and migrated each closed scene on the main thread, two
// thirds of a large scene's frame. A Background job reads it now (a legacy Particle System's
// migration logs where it ran), and the main thread decodes and cooks what it read. The files, the
// prefabs baked a frame at a time among them, are those of the script build's cook, which reads
// every closed scene on the calling thread
TEST_F(ProjectCookPassTest, AClosedSceneIsReadOffTheMainThreadAndCooksTheSameFiles) {
    ASSERT_GT(jobs::system().getWorkerCount(), 0) << "the read runs on a worker";
    std::error_code ec;
    fs::remove_all(abs(".jasperengine/cooked"), ec);
    dir.write("Level3.scene", dir.read("Level3.scene") +
              "  - type: Entity\n    entity: 1901\n    name: OldSparks\n    components:\n      particlesystem:\n        rate: 3\n");
    // the migration logs a document's line once a process
    ParticleMigrationReport::clear();
    const std::thread::id caller = std::this_thread::get_id();
    std::mutex mutex;
    std::vector<std::thread::id> readers;
    const Logger::SinkId sink = Logger::addSink(std::make_unique<CallbackSink>("read-thread", [&](const LogRecord& record) {
        if (std::string_view(record.text).find("Particle System of OldSparks") != std::string_view::npos) {
            std::lock_guard<std::mutex> lock(mutex);
            readers.push_back(std::this_thread::get_id());
        }
    }, LogSink::Delivery::Inline));
    project->markGeneratedSourcesDirty();
    project->updateGeneratedSources();
    finishPass();
    Logger::removeSink(sink);
    EXPECT_FALSE(project->getCookProgress().active);
    {
        std::lock_guard<std::mutex> lock(mutex);
        ASSERT_EQ(readers.size(), 1u) << "the closed scene's file is read once";
        EXPECT_NE(readers[0], caller) << "read on a job, not on the thread that runs the frames";
    }
    const std::map<std::string, std::string> passed = cooked();
    ASSERT_TRUE(passed.count("scenes/3.jscn"));
    ASSERT_TRUE(passed.count("game.json"));

    fs::remove_all(abs(".jasperengine/cooked"), ec);
    project->prepareScriptBuild();
    EXPECT_EQ(cooked(), passed) << "the same files as the script build's cook";
}

namespace {

    // the fixture (Bullet, Enemy and Wheel in its build) with one more prefab, Apple, in none of its
    // scenes: it sorts before the others
    class CookedPrefabNamesTest : public FileOpsProjectTest {
    protected:
        void prepare() override {
            std::string apple = dir.read("prefabs/Wheel.prefab");
            const std::string guid = "guid: f0f0f0f0f0f0f0f0f0f0f0f0f0f00002";
            ASSERT_NE(apple.find(guid), std::string::npos);
            apple.replace(apple.find(guid), guid.size(), "guid: a0a0a0a0a0a0a0a0a0a0a0a0a0a00004");
            dir.write("prefabs/Apple.prefab", apple);
        }

        // what a build cooks of the prefabs, file -> bytes
        std::map<std::string, std::vector<uint8_t>> cooked(std::vector<editor::cook::CookedPrefabInfo>& prefabs) {
            std::vector<editor::cook::CookedFileBytes> files;
            prefabs.clear();
            editor::cook::SceneCooker::cookPrefabs(project.get(), files, prefabs);
            std::map<std::string, std::vector<uint8_t>> out;
            for (editor::cook::CookedFileBytes& file : files)
                if (file.relativePath.rfind("prefabs/", 0) == 0) out[file.relativePath] = std::move(file.bytes);
            return out;
        }
    };

}

// Two builds of a project name a prefab alike, whatever else they hold: content exported apart (a
// bundle) names it as the base game does. Red before R12: prefabs/<position in the build's list>.jpfb,
// so a prefab sorting first renamed (and renumbered) every other
TEST_F(CookedPrefabNamesTest, ACookedPrefabIsNamedAfterItsGuidWhateverElseTheBuildHolds) {
    std::vector<editor::cook::CookedPrefabInfo> prefabs;
    const std::map<std::string, std::vector<uint8_t>> first = cooked(prefabs);
    std::vector<std::string> names, files;
    for (const editor::cook::CookedPrefabInfo& prefab : prefabs) {
        names.push_back(prefab.name);
        files.push_back(prefab.file);
        EXPECT_EQ(prefab.file, "prefabs/" + prefab.guid + ".jpfb") << prefab.name;
        EXPECT_TRUE(first.count(prefab.file)) << prefab.file;
    }
    // (in path order: the order a game registers them in, which gives Lua's handles)
    EXPECT_EQ(names, (std::vector<std::string>{"prefabs/Bullet", "prefabs/Enemy", "prefabs/Wheel"}));
    EXPECT_EQ(files, (std::vector<std::string>{"prefabs/b0b0b0b0b0b0b0b0b0b0b0b0b0b00003.jpfb", "prefabs/e0e0e0e0e0e0e0e0e0e0e0e0e0e00001.jpfb",
                                               "prefabs/f0f0f0f0f0f0f0f0f0f0f0f0f0f00002.jpfb"}));
    EXPECT_EQ(first.size(), 3u);

    // game.json names them by GUID, with no id: a game hands out the ids when it registers them
    editor::cook::GameConfigTarget target;
    target.fallbackName = "game";
    target.prefabs = prefabs;
    const nlohmann::json game = editor::cook::makeGameConfig(*project, target).toJson();
    ASSERT_EQ(game["prefabs"].size(), 3u);
    for (const nlohmann::json& entry : game["prefabs"]) {
        EXPECT_FALSE(entry.contains("id")) << entry.dump();
        EXPECT_EQ(entry["file"], "prefabs/" + entry["guid"].get<std::string>() + ".jpfb") << entry.dump();
    }
    player::PlayerConfig read;
    std::string error;
    ASSERT_TRUE(player::PlayerConfig::fromJson(game, read, error)) << error;
    ASSERT_EQ(read.prefabs.size(), 3u);
    EXPECT_EQ(read.prefabs[1].guid, "e0e0e0e0e0e0e0e0e0e0e0e0e0e00001");
    EXPECT_EQ(read.prefabs[1].name, "prefabs/Enemy");

    // a prefab that sorts first joins the build: the others keep their files, byte for byte
    project->setStandalonePrefabs({"prefabs/Apple.prefab"});
    std::vector<editor::cook::CookedPrefabInfo> added;
    const std::map<std::string, std::vector<uint8_t>> withApple = cooked(added);
    ASSERT_EQ(added.size(), 4u);
    EXPECT_EQ(added.front().name, "prefabs/Apple");
    EXPECT_EQ(added.front().file, "prefabs/a0a0a0a0a0a0a0a0a0a0a0a0a0a00004.jpfb");
    for (const auto& [file, bytes] : first) {
        ASSERT_TRUE(withApple.count(file)) << file << " was renamed";
        EXPECT_EQ(withApple.at(file), bytes) << file;
    }

    // ...and leaves it: the build is what it was
    project->setStandalonePrefabs({});
    std::vector<editor::cook::CookedPrefabInfo> removed;
    EXPECT_EQ(cooked(removed), first);
}

}  // namespace ProjectCookCacheTest_cpp
