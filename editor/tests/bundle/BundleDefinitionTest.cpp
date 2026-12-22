// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Content bundles (docs/specs/content-bundles.md R1, R2, R38, R45, R54): the .bundle codec, what the
// registry answers (base's scenes, the bundle of a scene, the findings that name their fix), and
// every edit as one project undo step, a scene's rename keeping its bundle.

#include <gtest/gtest.h>

#include "Project.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleEdits.h"
#include "command/CommandHistory.h"
#include "command/type/EditBundleCmd.h"
#include "command/type/RenameFileCmd.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "util/AssetDatabase.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace BundleDefinitionTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    const char* const kMenuGuid = "6c1f00000000000000000000000000aa";
    const char* const kLevelGuid = "0a9e00000000000000000000000000bb";

    BundleDefinition everyField() {
        BundleDefinition bundle;
        bundle.name = "aqua-motor";
        bundle.scenes = {{kMenuGuid, "scenes/A.scene"}, {kLevelGuid, "scenes/B.scene"}};
        bundle.extraPaths = {"assets/Models/Motoagua/extra/**", "assets/audio/aqua.ogg"};
        bundle.includeInBuild = true;
        bundle.data = {{"title", "AQUA MOTOR"}, {"order", "2"}, {"blurb", "Race: on water"}};
        bundle.key = BundleKey::Own;
        return bundle;
    }

    std::optional<std::string> fileText(const fs::path& file) {
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) return std::nullopt;
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // A project with Menu (start), Loading (the loading scene), Arcade and Racing in Scenes In
    // Build, and Bonus outside it
    struct BundleProject {
        jasperengine::test::TestTempDir dir{"bundle-project"};
        Project project;
        uint32_t menu = 0, loading = 0, arcade = 0, racing = 0, bonus = 0;

        void open() {
            editor::test::ensureEngine();
            std::ofstream(dir.path() / "project.yaml") << "name: Box\n";
            project.setSkipProjectLock(true);
            ASSERT_TRUE(project.loadProject(dir.path(), false));
            auto scene = [&](const char* name, bool inBuild) {
                std::string error;
                const uint32_t id = project.createSceneNow(name, SceneType::SCENE_2D, fs::path("scenes") / (std::string(name) + ".scene"), false,
                                                           UnsavedChoice::Discard, &error, inBuild);
                EXPECT_NE(id, NULL_PROJECT_SCENE) << error;
                return id;
            };
            menu = scene("Menu", true);
            loading = scene("Loading", true);
            arcade = scene("Arcade", true);
            racing = scene("Racing", true);
            bonus = scene("Bonus", false);
            project.setStartSceneId(menu);
            project.getLoadingSettings().sceneId = loading;
            for (uint32_t id : {menu, loading, arcade, racing, bonus}) ASSERT_FALSE(guid(id).empty()) << id;
        }

        std::string guid(uint32_t sceneId) const {
            const SceneProject* scene = project.getScene(sceneId);
            if (!scene || scene->filepath.empty()) return std::string();
            const Guid found = project.getAssetDatabase().getAssetGuid(scene->filepath);
            return found.isNull() ? std::string() : found.str();
        }

        CommandHistory* history() { return project.getProjectCommandHistory(); }

        // the step run in the project history: ok, and the history one step further
        void run(std::unique_ptr<EditBundleCmd> step, const std::string& error) {
            ASSERT_TRUE(step) << error;
            const size_t before = history()->position();
            std::string why;
            ASSERT_TRUE(bundleedits::commit(project, std::move(step), why)) << why;
            EXPECT_EQ(history()->position(), before + 1);
        }

        fs::path file(const std::string& name) const { return BundleFile::pathOf(dir.path(), name); }

        ~BundleProject() { editor::test::closeProject(project); }
    };

    BundleEntry entryOf(const BundleDefinition& definition) {
        BundleEntry entry;
        entry.name = definition.name;
        entry.file = fs::path("EditorSettings/Bundles") / (definition.name + ".bundle");
        entry.readable = true;
        entry.definition = definition;
        return entry;
    }

    BundleDefinition bundleWith(const std::string& name, const std::vector<std::string>& sceneGuids) {
        BundleDefinition bundle;
        bundle.name = name;
        for (const std::string& guid : sceneGuids) bundle.scenes.push_back({guid, ""});
        return bundle;
    }

    bool hasFinding(const std::vector<BundleFinding>& findings, BundleFinding::Kind kind, const std::string& part) {
        for (const BundleFinding& finding : findings)
            if (finding.kind == kind && finding.message.find(part) != std::string::npos) return true;
        return false;
    }

    std::string allMessages(const std::vector<BundleFinding>& findings) {
        std::string text;
        for (const BundleFinding& finding : findings) text += finding.message + "\n";
        return text;
    }

}

// ---------------------------------------------------------------- the file

TEST(BundleFile, RoundTripsEveryField) {
    const BundleDefinition bundle = everyField();
    const std::string text = BundleFile::encode(bundle);
    BundleDefinition read;
    read.name = bundle.name;
    std::string error;
    ASSERT_TRUE(BundleFile::parse(text, read, error)) << error << "\n" << text;
    EXPECT_EQ(read.scenes, bundle.scenes);
    EXPECT_EQ(read.extraPaths, bundle.extraPaths);
    EXPECT_TRUE(read.includeInBuild);
    EXPECT_EQ(read.data, bundle.data) << "the Data rows keep their order";
    EXPECT_EQ(read.key, BundleKey::Own);
    EXPECT_EQ(BundleFile::encode(read), text);
}

TEST(BundleFile, LeavesOutWhatIsAtItsDefault) {
    BundleDefinition bundle;
    bundle.name = "empty";
    EXPECT_EQ(BundleFile::encode(bundle), "formatVersion: 1\n");
    BundleDefinition read;
    std::string error;
    ASSERT_TRUE(BundleFile::parse("formatVersion: 1\n", read, error)) << error;
    EXPECT_TRUE(read.scenes.empty());
    EXPECT_FALSE(read.includeInBuild);
    EXPECT_EQ(read.key, BundleKey::Project);
}

TEST(BundleFile, KeepsUnknownKeys) {
    const std::string text = BundleFile::encode(everyField()) + "compression: zstd\nfuture:\n  pieces: [1, 2]\n";
    BundleDefinition read;
    std::string error;
    ASSERT_TRUE(BundleFile::parse(text, read, error)) << error;
    const std::string saved = BundleFile::encode(read);
    EXPECT_NE(saved.find("compression: zstd"), std::string::npos) << saved;
    EXPECT_NE(saved.find("pieces"), std::string::npos) << saved;
    BundleDefinition again;
    ASSERT_TRUE(BundleFile::parse(saved, again, error)) << error;
    EXPECT_EQ(BundleFile::encode(again), saved);
}

TEST(BundleFile, RefusesANewerFormatAsReadOnly) {
    BundleDefinition read;
    std::string error;
    bool newer = false;
    EXPECT_FALSE(BundleFile::parse("formatVersion: 2\nscenes: []\n", read, error, &newer));
    EXPECT_TRUE(newer);
    EXPECT_NE(error.find("newer editor"), std::string::npos) << error;
    EXPECT_FALSE(BundleFile::parse("formatVersion: 1\nkey: server\n", read, error, &newer));
    EXPECT_FALSE(newer);
    EXPECT_NE(error.find("project or own"), std::string::npos) << error;
}

TEST(BundleFile, NameRules) {
    for (const char* name : {"minigame-n", "aqua_motor", "a", "level2"}) EXPECT_TRUE(BundleFile::isValidName(name)) << name;
    std::string why;
    EXPECT_FALSE(BundleFile::isValidName("Aqua Motor", &why));
    EXPECT_NE(why.find("\"aqua_motor\""), std::string::npos) << why;
    EXPECT_FALSE(BundleFile::isValidName("", &why));
    EXPECT_FALSE(BundleFile::isValidName(std::string(65, 'a'), &why));
    EXPECT_FALSE(BundleFile::isValidName("base", &why));
    EXPECT_NE(why.find("implicit"), std::string::npos) << why;
}

// ---------------------------------------------------------------- the registry

TEST(BundleRegistry, BaseHoldsTheStartTheLoadingAndTheScenesNoBundleNames) {
    BundleProject p;
    p.open();
    const BundleRegistry registry(p.project, {entryOf(bundleWith("arcade", {p.guid(p.arcade)}))});
    EXPECT_EQ(registry.names(), (std::vector<std::string>{"base", "arcade"}));
    EXPECT_EQ(registry.bundleOfScene(p.guid(p.arcade)), "arcade");
    EXPECT_EQ(registry.bundleOfScene(p.guid(p.racing)), "base");
    EXPECT_EQ(registry.bundleOfScene(p.guid(p.menu)), "base");
    EXPECT_EQ(registry.baseScenes(), (std::vector<std::string>{p.guid(p.menu), p.guid(p.loading), p.guid(p.racing)}));
    EXPECT_EQ(registry.scenesOf("arcade"), (std::vector<std::string>{p.guid(p.arcade)}));
    EXPECT_EQ(registry.scenesOf("base"), registry.baseScenes());
    EXPECT_TRUE(registry.scenesOf("nothing").empty());
    EXPECT_TRUE(registry.validate().empty()) << allMessages(registry.validate());

    // without bundles every scene of the build is base's
    const BundleRegistry none(p.project, {});
    EXPECT_EQ(none.names(), (std::vector<std::string>{"base"}));
    EXPECT_EQ(none.baseScenes(), (std::vector<std::string>{p.guid(p.menu), p.guid(p.loading), p.guid(p.arcade), p.guid(p.racing)}));
}

TEST(BundleRegistry, FindingsNameTheFix) {
    BundleProject p;
    p.open();
    auto findingsOf = [&](std::vector<BundleDefinition> definitions, const std::string& bundle) {
        std::vector<BundleEntry> entries;
        for (const BundleDefinition& definition : definitions) entries.push_back(entryOf(definition));
        return BundleRegistry(p.project, entries).validate(bundle);
    };
    using Kind = BundleFinding::Kind;

    auto upper = findingsOf({bundleWith("Aqua", {p.guid(p.arcade)})}, "Aqua");
    EXPECT_TRUE(hasFinding(upper, Kind::Name, "\"aqua\"")) << allMessages(upper);

    BundleDefinition base = bundleWith("base", {p.guid(p.arcade)});
    base.key = BundleKey::Own;
    auto reserved = findingsOf({base}, "base");
    EXPECT_TRUE(hasFinding(reserved, Kind::Reserved, "rename it")) << allMessages(reserved);
    EXPECT_TRUE(hasFinding(reserved, Kind::KeyBase, "Key Own cannot apply to base")) << allMessages(reserved);

    auto twice = findingsOf({bundleWith("a", {p.guid(p.arcade)}), bundleWith("b", {p.guid(p.arcade)})}, "a");
    EXPECT_TRUE(hasFinding(twice, Kind::SceneTwice, "also in bundle b")) << allMessages(twice);
    auto listedTwice = findingsOf({bundleWith("a", {p.guid(p.arcade), p.guid(p.arcade)})}, "a");
    EXPECT_TRUE(hasFinding(listedTwice, Kind::SceneTwice, "listed twice")) << allMessages(listedTwice);

    auto outside = findingsOf({bundleWith("a", {p.guid(p.bonus)})}, "a");
    EXPECT_TRUE(hasFinding(outside, Kind::SceneNotInBuild, "edit_build_scenes")) << allMessages(outside);

    auto start = findingsOf({bundleWith("a", {p.guid(p.menu)})}, "a");
    EXPECT_TRUE(hasFinding(start, Kind::StartScene, "pick another start scene")) << allMessages(start);
    auto loadingScene = findingsOf({bundleWith("a", {p.guid(p.loading)})}, "a");
    EXPECT_TRUE(hasFinding(loadingScene, Kind::LoadingScene, "pick another loading scene")) << allMessages(loadingScene);

    auto empty = findingsOf({bundleWith("a", {})}, "a");
    EXPECT_TRUE(hasFinding(empty, Kind::NoScenes, "add one")) << allMessages(empty);

    BundleDefinition gone = bundleWith("a", {"ffff00000000000000000000000000ff"});
    gone.scenes.front().path = "scenes/Deleted.scene";
    auto missing = findingsOf({gone}, "a");
    EXPECT_TRUE(hasFinding(missing, Kind::SceneMissing, "scenes/Deleted.scene is no longer in the project")) << allMessages(missing);

    BundleDefinition paths = bundleWith("a", {p.guid(p.arcade)});
    paths.extraPaths = {"../outside/**"};
    paths.data = {{"title", "A"}, {"title", "B"}, {"", "C"}};
    auto content = findingsOf({paths}, "a");
    EXPECT_TRUE(hasFinding(content, Kind::ExtraPath, "../outside/**")) << allMessages(content);
    EXPECT_TRUE(hasFinding(content, Kind::Data, "title is listed twice")) << allMessages(content);
    EXPECT_TRUE(hasFinding(content, Kind::Data, "has no key")) << allMessages(content);

    BundleEntry broken;
    broken.name = "broken";
    broken.file = "EditorSettings/Bundles/broken.bundle";
    broken.error = "not YAML: bad";
    auto unreadable = BundleRegistry(p.project, {broken}).validate("broken");
    EXPECT_TRUE(hasFinding(unreadable, Kind::Unreadable, "fix or delete EditorSettings/Bundles/broken.bundle")) << allMessages(unreadable);
}

// ---------------------------------------------------------------- the edits

// R38: Add, Duplicate, Rename, Delete and each field, one undo step each, undone and redone
TEST(BundleEdits, EveryEditIsOneUndoStep) {
    BundleProject p;
    p.open();
    std::string error;
    auto undoRedo = [&](const fs::path& file, const std::optional<std::string>& before) {
        const std::optional<std::string> after = fileText(file);
        ASSERT_TRUE(p.history()->undo());
        EXPECT_EQ(fileText(file), before) << file;
        ASSERT_TRUE(p.history()->redo());
        EXPECT_EQ(fileText(file), after) << file;
    };

    p.run(bundleedits::add(p.project, "arcade", error), error);
    ASSERT_EQ(fileText(p.file("arcade")), std::optional<std::string>("formatVersion: 1\n"));
    undoRedo(p.file("arcade"), std::nullopt);
    EXPECT_EQ(BundleRegistry(p.project).names(), (std::vector<std::string>{"base", "arcade"})) << "the registry reads the new file";

    std::optional<std::string> before = fileText(p.file("arcade"));
    p.run(bundleedits::setScenes(p.project, "arcade", {p.guid(p.arcade)}, error), error);
    EXPECT_NE(fileText(p.file("arcade"))->find("scenes/Arcade.scene"), std::string::npos);
    EXPECT_EQ(BundleRegistry(p.project).bundleOfScene(p.guid(p.arcade)), "arcade");
    undoRedo(p.file("arcade"), before);

    before = fileText(p.file("arcade"));
    p.run(bundleedits::setExtraPaths(p.project, "arcade", {"assets/arcade/**"}, error), error);
    undoRedo(p.file("arcade"), before);

    before = fileText(p.file("arcade"));
    p.run(bundleedits::setIncludeInBuild(p.project, "arcade", true, error), error);
    undoRedo(p.file("arcade"), before);

    before = fileText(p.file("arcade"));
    p.run(bundleedits::setData(p.project, "arcade", {{"title", "ARCADE"}, {"order", "2"}}, error), error);
    undoRedo(p.file("arcade"), before);

    before = fileText(p.file("arcade"));
    p.run(bundleedits::setKey(p.project, "arcade", BundleKey::Own, error), error);
    undoRedo(p.file("arcade"), before);

    BundleDefinition saved;
    ASSERT_TRUE(bundles::load(p.dir.path(), "arcade", saved, error)) << error;
    EXPECT_EQ(saved.scenes.size(), 1u);
    EXPECT_EQ(saved.extraPaths, (std::vector<std::string>{"assets/arcade/**"}));
    EXPECT_TRUE(saved.includeInBuild);
    EXPECT_EQ(saved.data, (std::vector<std::pair<std::string, std::string>>{{"title", "ARCADE"}, {"order", "2"}}));
    EXPECT_EQ(saved.key, BundleKey::Own);

    p.run(bundleedits::duplicate(p.project, "arcade", "arcade-copy", error), error);
    BundleDefinition copy;
    ASSERT_TRUE(bundles::load(p.dir.path(), "arcade-copy", copy, error)) << error;
    EXPECT_TRUE(copy.scenes.empty()) << "a scene belongs to one bundle";
    EXPECT_EQ(copy.data, saved.data);
    EXPECT_EQ(copy.key, BundleKey::Own);
    undoRedo(p.file("arcade-copy"), std::nullopt);

    const std::optional<std::string> arcadeText = fileText(p.file("arcade"));
    p.run(bundleedits::rename(p.project, "arcade", "arcade-2", error), error);
    EXPECT_FALSE(fileText(p.file("arcade")));
    EXPECT_EQ(fileText(p.file("arcade-2")), arcadeText);
    ASSERT_TRUE(p.history()->undo());
    EXPECT_EQ(fileText(p.file("arcade")), arcadeText);
    EXPECT_FALSE(fileText(p.file("arcade-2")));
    ASSERT_TRUE(p.history()->redo());
    EXPECT_EQ(BundleRegistry(p.project).bundleOfScene(p.guid(p.arcade)), "arcade-2");

    p.run(bundleedits::remove(p.project, "arcade-2", error), error);
    EXPECT_FALSE(fileText(p.file("arcade-2")));
    EXPECT_EQ(BundleRegistry(p.project).bundleOfScene(p.guid(p.arcade)), "base") << "a deleted bundle's scenes go back to base";
    undoRedo(p.file("arcade-2"), arcadeText);
}

// An edit that would stop its bundle exporting is refused with the fix, and leaves no step
TEST(BundleEdits, RefusesWhatWouldStopABundleExporting) {
    BundleProject p;
    p.open();
    std::string error;
    p.run(bundleedits::add(p.project, "arcade", error), error);
    p.run(bundleedits::setScenes(p.project, "arcade", {p.guid(p.arcade)}, error), error);
    p.run(bundleedits::add(p.project, "racing", error), error);
    const size_t position = p.history()->position();

    auto refused = [&](std::unique_ptr<EditBundleCmd> step, const std::string& part) {
        EXPECT_FALSE(step) << part;
        EXPECT_NE(error.find(part), std::string::npos) << error;
        error.clear();
    };
    refused(bundleedits::setScenes(p.project, "racing", {p.guid(p.arcade)}, error), "also in bundle arcade");
    refused(bundleedits::setScenes(p.project, "racing", {p.guid(p.menu)}, error), "is the start scene");
    refused(bundleedits::setScenes(p.project, "racing", {p.guid(p.loading)}, error), "is the loading scene");
    refused(bundleedits::setScenes(p.project, "racing", {p.guid(p.bonus)}, error), "not in Scenes In Build");
    refused(bundleedits::setScenes(p.project, "racing", {"0123"}, error), "is not a scene of the project");
    refused(bundleedits::setExtraPaths(p.project, "racing", {"/etc/**"}, error), "Extra Path");
    refused(bundleedits::setData(p.project, "racing", {{"k", "1"}, {"k", "2"}}, error), "k is listed twice");
    refused(bundleedits::setKey(p.project, "base", BundleKey::Own, error), "Key Own cannot apply to base");
    refused(bundleedits::setScenes(p.project, "base", {p.guid(p.racing)}, error), "base is the implicit bundle");
    refused(bundleedits::add(p.project, "base", error), "implicit");
    refused(bundleedits::add(p.project, "arcade", error), "exists already");
    refused(bundleedits::add(p.project, "Arcade 2", error), "\"arcade_2\"");
    refused(bundleedits::rename(p.project, "racing", "arcade", error), "exists already");
    refused(bundleedits::duplicate(p.project, "nothing", "copy", error), "no bundle 'nothing'");
    EXPECT_EQ(p.history()->position(), position);
}

// The GUID is the identity: a renamed scene stays in its bundle, and the next save writes its new path
TEST(BundleEdits, ARenamedSceneStaysInItsBundle) {
    BundleProject p;
    p.open();
    std::string error;
    p.run(bundleedits::add(p.project, "arcade", error), error);
    p.run(bundleedits::setScenes(p.project, "arcade", {p.guid(p.arcade)}, error), error);
    const std::string guid = p.guid(p.arcade);

    ASSERT_TRUE(p.history()->addCommand(new RenameFileCmd(&p.project, "Arcade.scene", "Arena.scene", (p.dir.path() / "scenes").string())));
    ASSERT_EQ(p.guid(p.arcade), guid);
    const BundleRegistry registry(p.project);
    EXPECT_EQ(registry.bundleOfScene(guid), "arcade");
    const BundleEntry* entry = bundles::find(registry.entries(), "arcade");
    ASSERT_TRUE(entry && entry->readable && !entry->definition.scenes.empty());
    EXPECT_EQ(registry.scenePath(entry->definition.scenes.front()), "scenes/Arena.scene");
    EXPECT_TRUE(registry.validate("arcade").empty()) << allMessages(registry.validate("arcade"));

    p.run(bundleedits::setIncludeInBuild(p.project, "arcade", true, error), error);
    const std::string text = *fileText(p.file("arcade"));
    EXPECT_NE(text.find("scenes/Arena.scene"), std::string::npos) << text;
    EXPECT_EQ(text.find("scenes/Arcade.scene"), std::string::npos) << text;
}

}  // namespace BundleDefinitionTest_cpp
