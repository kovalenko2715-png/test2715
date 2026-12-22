// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Post-processing Profile commands (docs/specs/scene-rendering-controls.md R9, R10, R12) on a
// headless project: an edit of a .postprofile is one step that undo puts back byte for byte, a
// drag merges, a creation keeps its GUID on redo and its undo deletes the file; Link copies a
// preset on first use in the same step (undo removes the copy) and reuses the copy afterwards;
// New links a new file; Unlink clears the reference.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "Platform.h"
#include "PostProcessingPresets.h"
#include "Project.h"
#include "Scene.h"
#include "ScriptDataTestSupport.h"
#include "asset/AssetTypes.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/LinkPostProcessingProfileCmd.h"
#include "command/type/PostProcessingProfileAssetCmd.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/Transform.h"
#include "render/PostProcessingProfile.h"
#include "util/AssetDatabase.h"

#include "support/PosixCompat.h"

#include <filesystem>
#include <fstream>
#include <memory>

namespace PostProcessingProfileCmdTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    struct PostHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
        std::unique_ptr<editor::Platform> platform;
    };

    PostHeadless& postHeadless() {
        static PostHeadless h = []() {
            PostHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-post-profile-cmd-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            std::ofstream(out.dir / "project.yaml") << "name: postprofiles\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            out.platform.reset(new editor::Platform(out.project.get()));
            headlesssystem::use(out.platform.get());
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            Engine::setAsyncLoading(false);
            return out;
        }();
        headlesssystem::use(h.platform.get());
        if (h.project) jasperengine::editor::test::finishAssetWorkAtTestEnd(h.project.get());
        return h;
    }

    std::string postReadAll(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    fs::path postAssetFile(const std::string& assetPath) {
        return postHeadless().project->getAssetsPath() / assetPath;
    }

    size_t postFieldIndex(const char* name) {
        size_t index = 0;
        EXPECT_TRUE(PostFields::find(name, index)) << name;
        return index;
    }

    void postWriteProfile(const std::string& assetPath, const PostProcessingProfileData& data) {
        Project* project = postHeadless().project.get();
        std::unique_ptr<PostProcessingProfileAssetCmd> create(PostProcessingProfileAssetCmd::create(project, assetPath, data));
        ASSERT_TRUE(create->execute());
    }

    PostProcessingProfileData caveProfile() {
        PostProcessingProfileData data;
        data.name = "Cave";
        PostProcessingSettings values;
        values.exposure = -1.5f;
        values.vignetteIntensity = 0.6f;
        data.setFrom(values, postFieldIndex("exposure"));
        data.setFrom(values, postFieldIndex("vignetteIntensity"));
        return data;
    }

}

// a scene with a Global Post-processing Volume, per test, in the suite's headless project
class PostProcessingProfileCmdFixture : public ::testing::Test {
protected:
    Project* project = nullptr;
    SceneProject* sceneProject = nullptr;
    Entity volume = NULL_ENTITY;
    bool wasPaused = false;

    void SetUp() override {
        wasPaused = Engine::areGameEventsPaused();
        Engine::pauseGameEvents(true);
        ASSERT_TRUE(postHeadless().ready);
        project = postHeadless().project.get();
        project->createNewScene("PostProfiles", SceneType::SCENE_3D);
        sceneProject = project->getScene(project->getSelectedSceneId());
        ASSERT_TRUE(sceneProject && sceneProject->scene);
        volume = sceneProject->scene->createEntity();
        sceneProject->scene->setEntityName(volume, "Volume");
        sceneProject->scene->addComponent<Transform>(volume, {});
        sceneProject->scene->addComponent<PostProcessingVolumeComponent>(volume, {});
        sceneProject->entities.push_back(volume);
    }
    void TearDown() override {
        // The test's scene is discarded with its steps: left modified, the next test's createNewScene
        // would wait on the unsaved-changes question (never answered here) and hand that test this
        // scene, its entities and its undo history. Unmodified, it is replaced, and its history goes
        // with it (Project::closeScene)
        if (sceneProject) sceneProject->isModified = false;
        Engine::pauseGameEvents(wasPaused);
    }

    PostProcessingVolumeComponent& volumeComponent() { return sceneProject->scene->getComponent<PostProcessingVolumeComponent>(volume); }
    CommandHistory* history() { return CommandHandle::get(sceneProject->id); }
};

class PostProcessingProfileAssetCmdTest : public PostProcessingProfileCmdFixture {};
class LinkPostProcessingProfileCmdTest : public PostProcessingProfileCmdFixture {};

TEST_F(PostProcessingProfileAssetCmdTest, EditUndoRestoresFile) {
    const std::string path = "PostProcessingProfiles/edit.postprofile";
    postWriteProfile(path, caveProfile());
    const std::string original = postReadAll(postAssetFile(path));
    ASSERT_FALSE(original.empty());

    PostProcessingProfileData after = caveProfile();
    PostProcessingSettings values;
    values.exposure = -3.0f;
    after.setFrom(values, postFieldIndex("exposure"));
    after.description = "darker";
    std::unique_ptr<PostProcessingProfileAssetCmd> edit(PostProcessingProfileAssetCmd::edit(project, path, caveProfile(), after));
    ASSERT_TRUE(edit);
    ASSERT_TRUE(edit->execute());
    EXPECT_EQ(postReadAll(postAssetFile(path)), PostProcessingProfileIO::write(after));
    std::shared_ptr<const PostProcessingProfileData> live = PostProcessingProfileLibrary::get(path);
    ASSERT_TRUE(live);
    EXPECT_FLOAT_EQ(live->values.exposure, -3.0f) << "every volume reads the edit on the next frame";

    edit->undo();
    EXPECT_EQ(postReadAll(postAssetFile(path)), original) << "undo puts the file back byte for byte";
    live = PostProcessingProfileLibrary::get(path);
    ASSERT_TRUE(live);
    EXPECT_FLOAT_EQ(live->values.exposure, -1.5f) << "and the library with it";
    EXPECT_EQ(*live, caveProfile());

    EXPECT_FALSE(PostProcessingProfileAssetCmd::edit(project, path, caveProfile(), caveProfile())) << "the same profile is no edit";
}

TEST_F(PostProcessingProfileAssetCmdTest, DragMergesIntoOneStep) {
    const std::string path = "PostProcessingProfiles/drag.postprofile";
    postWriteProfile(path, caveProfile());
    const std::string original = postReadAll(postAssetFile(path));
    const size_t steps = history()->position();

    PostProcessingProfileData current = caveProfile();
    for (float exposure : {-1.0f, -0.5f, 0.25f}) {
        PostProcessingProfileData next = current;
        PostProcessingSettings values;
        values.exposure = exposure;
        next.setFrom(values, postFieldIndex("exposure"));
        history()->addCommand(PostProcessingProfileAssetCmd::edit(project, path, current, next));
        current = next;
    }
    EXPECT_EQ(history()->position(), steps + 1) << "a drag is one step";
    EXPECT_FLOAT_EQ(PostProcessingProfileLibrary::get(path)->values.exposure, 0.25f);
    history()->undo();
    EXPECT_EQ(postReadAll(postAssetFile(path)), original);
    history()->redo();
    EXPECT_EQ(postReadAll(postAssetFile(path)), PostProcessingProfileIO::write(current));
}

TEST_F(PostProcessingProfileAssetCmdTest, CreateKeepsItsGuidAndUndoDeletesTheFile) {
    const std::string path = PostProcessingProfileAssetCmd::freePath(*project, "PostProcessingProfiles", "Created");
    EXPECT_EQ(path, "PostProcessingProfiles/Created.postprofile");
    std::unique_ptr<PostProcessingProfileAssetCmd> create(PostProcessingProfileAssetCmd::create(project, path, caveProfile()));
    const Guid guid = create->getGuid();
    ASSERT_FALSE(guid.isNull());
    ASSERT_TRUE(create->execute());
    const fs::path file = postAssetFile(path);
    ASSERT_TRUE(fs::exists(file));
    const std::string relative = project->getAssetDatabase().toRelative(file).generic_string();
    EXPECT_EQ(project->getAssetDatabase().lookupPath(relative).guid, guid);
    EXPECT_EQ(PostProcessingProfileAssetCmd::freePath(*project, "PostProcessingProfiles", "Created"),
              "PostProcessingProfiles/Created 1.postprofile") << "a taken name gets a number";

    create->undo();
    EXPECT_FALSE(fs::exists(file)) << "undoing a creation deletes the file";
    EXPECT_FALSE(fs::exists(project->getProjectPath() / AssetTypes::metaPathFor(relative))) << "and its .meta";
    EXPECT_FALSE(PostProcessingProfileLibrary::get(path)) << "its volumes read it as missing";

    ASSERT_TRUE(create->execute());
    EXPECT_EQ(project->getAssetDatabase().lookupPath(relative).guid, guid) << "redo makes it with the same GUID";
    create->undo();
}

TEST_F(PostProcessingProfileAssetCmdTest, TickUntickRoundTrip) {
    // the profile Inspector's override box: ticking sets the field, unticking removes it
    const std::string path = "PostProcessingProfiles/tick.postprofile";
    postWriteProfile(path, caveProfile());
    const std::string original = postReadAll(postAssetFile(path));
    const size_t bloom = postFieldIndex("bloomIntensity");
    const size_t vignette = postFieldIndex("vignetteIntensity");

    PostProcessingProfileData ticked = caveProfile();
    PostProcessingSettings values;
    values.bloomIntensity = 2.5f;
    ticked.setFrom(values, bloom);
    history()->addCommandNoMerge(PostProcessingProfileAssetCmd::edit(project, path, caveProfile(), ticked));
    ASSERT_TRUE(PostProcessingProfileLibrary::get(path)->isSet(bloom));
    EXPECT_FLOAT_EQ(PostProcessingProfileLibrary::get(path)->values.bloomIntensity, 2.5f);

    PostProcessingProfileData unticked = ticked;
    unticked.clear(vignette);
    history()->addCommandNoMerge(PostProcessingProfileAssetCmd::edit(project, path, ticked, unticked));
    EXPECT_FALSE(PostProcessingProfileLibrary::get(path)->isSet(vignette)) << "unticking removes the override";
    PostProcessingProfileData parsed;
    ASSERT_TRUE(PostProcessingProfileIO::parse(postReadAll(postAssetFile(path)), parsed));
    EXPECT_FALSE(parsed.isSet(vignette)) << "from the file too";

    history()->undo();
    EXPECT_TRUE(PostProcessingProfileLibrary::get(path)->isSet(vignette));
    history()->undo();
    EXPECT_EQ(postReadAll(postAssetFile(path)), original) << "each change is one step and undoes the file";
    EXPECT_FALSE(PostProcessingProfileLibrary::get(path)->isSet(bloom));
}

TEST_F(LinkPostProcessingProfileCmdTest, PresetCopiedOnFirstLinkAndUndoRemovesTheCopy) {
    Scene* scene = sceneProject->scene;
    CommandHistory* timeline = history();
    const PostProcessingPreset* preset = findPostProcessingPreset("film");
    ASSERT_NE(preset, nullptr);

    const std::string copyPath = PostProcessingProfileLibrary::normalizeKey(PostProcessingProfileIO::presetCopyPath("film"));
    EXPECT_EQ(copyPath, "PostProcessingProfiles/film.postprofile");
    const fs::path copy = postAssetFile(copyPath);
    ASSERT_FALSE(fs::exists(copy));
    std::string error;
    const size_t steps = timeline->position();
    // the copy is this test's: its steps are undone at its end, the first link's undo taking the copy
    // with it, so a second run in the process finds the project as the first did
    struct UndoTheTestsSteps {
        CommandHistory* timeline;
        size_t steps;
        fs::path copy;
        ~UndoTheTestsSteps() {
            while (timeline->position() > steps && timeline->undo()) {
            }
            EXPECT_FALSE(fs::exists(copy)) << "the test leaves its copy behind";
        }
    } undoAtEnd{timeline, steps, copy};
    timeline->addCommand(LinkPostProcessingProfileCmd::link(project, sceneProject->id, {volume}, "film", error));
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(timeline->position(), steps + 1) << "the copy and the link are one step";
    ASSERT_TRUE(fs::exists(copy)) << "the first use copies the preset into the project (R12)";
    const PostProcessingProfileData expected = PostProcessingProfileData::fromSettings(preset->settings, preset->name);
    EXPECT_EQ(postReadAll(copy), PostProcessingProfileIO::write(expected));
    EXPECT_TRUE(expected.isSet(postFieldIndex("temperature"))) << "the preset's non-default blendable fields are ticked";
    EXPECT_FALSE(expected.isSet(postFieldIndex("tonemap"))) << "a base-only field is not";
    const AssetRef linked = volumeComponent().profile;
    EXPECT_EQ(linked.path, copyPath) << "the volume stores the project copy";
    EXPECT_FALSE(linked.guid.isNull()) << "by GUID";

    timeline->undo();
    EXPECT_FALSE(fs::exists(copy)) << "undo removes the copy";
    EXPECT_FALSE(scene->getComponent<PostProcessingVolumeComponent>(volume).profile.isSet()) << "and the link";
    timeline->redo();
    ASSERT_TRUE(fs::exists(copy));
    EXPECT_EQ(volumeComponent().profile.guid, linked.guid) << "redo keeps the copy's GUID";

    // the copy is reused afterwards: an edit of it survives another link
    PostProcessingProfileData edited = *PostProcessingProfileLibrary::get(copyPath);
    edited.description = "our film";
    timeline->addCommandNoMerge(PostProcessingProfileAssetCmd::edit(project, copyPath, *PostProcessingProfileLibrary::get(copyPath), edited));
    timeline->addCommand(LinkPostProcessingProfileCmd::unlink(project, sceneProject->id, {volume}, error));
    EXPECT_FALSE(volumeComponent().profile.isSet()) << "Unlink clears the reference";
    timeline->addCommand(LinkPostProcessingProfileCmd::link(project, sceneProject->id, {volume}, "film", error));
    ASSERT_TRUE(error.empty()) << error;
    PostProcessingProfileData reread;
    ASSERT_TRUE(PostProcessingProfileIO::parse(postReadAll(copy), reread));
    EXPECT_EQ(reread.description, "our film") << "the second link reuses the project's copy";
    EXPECT_EQ(volumeComponent().profile.path, copyPath);

    // nothing to change: no command, no error; an unknown name names the fix
    EXPECT_EQ(LinkPostProcessingProfileCmd::link(project, sceneProject->id, {volume}, "film", error), nullptr);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_EQ(LinkPostProcessingProfileCmd::link(project, sceneProject->id, {volume}, "no_such_look", error), nullptr);
    EXPECT_NE(error.find("list_post_processing_presets"), std::string::npos) << error;
}

TEST_F(LinkPostProcessingProfileCmdTest, NewLinksANewFileInOneStepAndUnlinkUndoes) {
    CommandHistory* timeline = history();
    const std::string path = PostProcessingProfileAssetCmd::freePath(*project, "PostProcessingProfiles", "Volume");
    std::string error;
    const size_t steps = timeline->position();
    timeline->addCommand(LinkPostProcessingProfileCmd::linkNew(project, sceneProject->id, {volume}, path, caveProfile(), error));
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(timeline->position(), steps + 1) << "the file and the link are one step";
    ASSERT_TRUE(fs::exists(postAssetFile(path)));
    EXPECT_EQ(volumeComponent().profile.path, path);

    LinkPostProcessingProfileCmd* unlink = LinkPostProcessingProfileCmd::unlink(project, sceneProject->id, {volume}, error);
    ASSERT_TRUE(unlink) << error;
    EXPECT_STREQ(unlink->typeName(), "LinkPostProcessingProfileCmd");
    timeline->addCommand(unlink);
    EXPECT_FALSE(volumeComponent().profile.isSet());
    EXPECT_EQ(LinkPostProcessingProfileCmd::unlink(project, sceneProject->id, {volume}, error), nullptr) << "nothing left to unlink";
    timeline->undo();
    EXPECT_EQ(volumeComponent().profile.path, path) << "undo links it again";
    timeline->undo();
    EXPECT_FALSE(fs::exists(postAssetFile(path))) << "undoing New removes its file";
    EXPECT_FALSE(volumeComponent().profile.isSet());

    // a GameObject without a volume is refused, naming the component
    const Entity plain = sceneProject->scene->createEntity();
    sceneProject->entities.push_back(plain);
    EXPECT_EQ(LinkPostProcessingProfileCmd::link(project, sceneProject->id, {plain}, "film", error), nullptr);
    EXPECT_NE(error.find("Post-processing Volume"), std::string::npos) << error;
}

}  // namespace PostProcessingProfileCmdTest_cpp
