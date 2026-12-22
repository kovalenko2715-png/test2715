// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The pixel-art check's input and fixes on a headless project (docs/specs/S42-pixel-art-mode.md R9,
// R13, R16, R19): a closed scene's file is decoded once while it is unchanged (the cache, R16); a
// layer scene without a camera drawn under a Pixel Perfect Camera is a pixel-art scene (R9); a later
// spec's drawables (S52's Sprite Batch) come in through registerDrawableCollector; the window's
// Project scope reads scene files the build list does not name, `scenes` takes one by its path, and
// a check without scenes lists the ones it did not read (a fresh clone); a fix planned before an edit is
// refused as stale rather than overwriting it (R13); a sprite whose quad no frame has built yet still
// counts as a reference of its texture and as a drawable of the check (#365); a Sprite's first image
// through set_properties makes it native and From Frame (#1006, the S42 R7 assignment). Runs a
// headless project, as SpriteNormalsApplyTest does. #1020: a first sheet too.

#include <gtest/gtest.h>

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Platform.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/SetAssetMetaCmd.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "Catalog.h"
#include "command/type/MultiPropertyCmd.h"
#include "mcp/McpValues.h"
#include "pixelart/PixelArtAssign.h"
#include "pixelart/PixelArtCheck.h"
#include "pixelart/PixelArtFix.h"
#include "pixelart/PixelArtInput.h"
#include "pixelart/PixelArtMode.h"
#include "ScriptDataTestSupport.h"

#include "support/PosixCompat.h"
#include "support/EditorTestSupport.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace PixelArtInputTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace px = jasperengine::editor::pixelart;
namespace fs = std::filesystem;

namespace {

    struct PixelArtInputHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
        std::unique_ptr<editor::Platform> platform;
    };

    PixelArtInputHeadless& pixelArtInputHeadless() {
        static PixelArtInputHeadless h = []() {
            PixelArtInputHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-pixelart-input-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            std::ofstream(out.dir / "project.yaml") << "name: pixelartinput\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::releaseAtExit(out.project.get());
            out.platform.reset(new editor::Platform(out.project.get()));
            headlesssystem::use(out.platform.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            Engine::setAsyncLoading(false);
            return out;
        }();
        headlesssystem::use(h.platform.get());
        return h;
    }

    Project* pixelArtInputProject() { return pixelArtInputHeadless().project.get(); }

    // the scenes pixelArtInputNewScene made since the test began
    std::vector<uint32_t>& pixelArtInputScenesOfTheTest() {
        static std::vector<uint32_t> ids;
        return ids;
    }

    // a new 2D scene, saved at once: the scene before stays open (File > New Scene asks about an
    // unsaved one, which a headless project never answers, and replaces an untouched new one)
    uint32_t pixelArtInputNewScene(const std::string& name) {
        Project* p = pixelArtInputProject();
        if (SceneProject* current = p->getSelectedScene(); current && !current->filepath.empty()) {
            EXPECT_TRUE(p->saveSceneToPath(current->id, current->filepath));
        }
        p->createNewScene(name, SceneType::SCENE_2D);
        const uint32_t id = p->getSelectedSceneId();
        pixelArtInputScenesOfTheTest().push_back(id);
        EXPECT_EQ(p->getScene(id)->name, name) << "the new scene is selected";
        EXPECT_TRUE(p->saveSceneToPath(id, pixelArtInputHeadless().dir / "scenes" / (name + ".scene")));
        return id;
    }

    // A test's scenes leave the shared project with it, and their files with them: saved, a scene
    // stays in the project and keeps its file, so a second run's scene of the same name was named
    // "<name> 2" and refused that file (#1354). An untouched new scene is left selected and open (the
    // last open scene cannot go), which the next test's first new scene replaces.
    class PixelArtInputScenes : public ::testing::Test {
    protected:
        void TearDown() override {
            std::vector<uint32_t>& ids = pixelArtInputScenesOfTheTest();
            if (ids.empty()) return;
            Project* p = pixelArtInputProject();
            if (SceneProject* current = p->getSelectedScene()) current->isModified = false;
            p->createNewScene("PixelArtInputIdle", SceneType::SCENE_2D);
            for (const uint32_t id : ids) {
                const SceneProject* scene = p->getScene(id);
                if (!scene) continue;
                const fs::path file = scene->filepath;
                CommandHandle::remove(id);
                p->removeScene(id);
                std::error_code ec;
                if (!file.empty()) fs::remove(file.is_absolute() ? file : pixelArtInputHeadless().dir / file, ec);
            }
            ids.clear();
            for (const SceneProject& scene : p->getScenes())
                EXPECT_TRUE(scene.filepath.empty()) << "the test leaves the scene '" << scene.name << "' (" << scene.filepath << ") behind";
        }
    };
    class PixelArtInput : public PixelArtInputScenes {};
    class PixelArtFix : public PixelArtInputScenes {};
    class PixelArtAssign : public PixelArtInputScenes {};

    // the Transform's position through the Catalog (no Transform header: tools/check_fanout.py)
    Vector3& positionOf(Scene* scene, Entity entity) {
        return *static_cast<Vector3*>(Catalog::getProperty(scene, entity, ComponentType::Transform, "position").ref);
    }

    Entity pixelArtInputSprite(uint32_t sceneId, const std::string& name, Vector3 position, TextureFilter filter = TextureFilter::NEAREST) {
        auto* cmd = new CreateEntityCmd(pixelArtInputProject(), sceneId, name, EntityCreationType::SPRITE);
        cmd->setQuiet(true);
        CommandHandle::get(sceneId)->addCommandNoMerge(cmd);
        const Entity e = cmd->getEntity();
        Scene* scene = pixelArtInputProject()->getScene(sceneId)->scene;
        MeshComponent& mesh = scene->getComponent<MeshComponent>(e);
        // the quad a frame would build (no frame runs here)
        mesh.numSubmeshes = std::max(mesh.numSubmeshes, 1u);
        Texture& base = mesh.submeshes[0].material.baseColorTexture;
        base = Texture("sprites/missing.png");
        base.setMinFilter(filter);
        base.setMagFilter(filter);
        positionOf(scene, e) = position;
        return e;
    }

    // saved under scenes/ and closed: the check reads it from its file
    fs::path saveAndClose(uint32_t sceneId, const std::string& file) {
        const fs::path path = pixelArtInputHeadless().dir / "scenes" / file;
        fs::create_directories(path.parent_path());
        EXPECT_TRUE(pixelArtInputProject()->saveSceneToPath(sceneId, path));
        // the last open scene does not close: another one stays open
        static int opened = 0;
        pixelArtInputNewScene("Open" + std::to_string(++opened));
        std::string error;
        EXPECT_TRUE(pixelArtInputProject()->closeSceneNow(sceneId, UnsavedChoice::Discard, &error)) << error;
        return path;
    }

    const px::PixelArtScene* sceneNamed(const px::PixelArtCheckInput& input, const std::string& path) {
        for (const px::PixelArtScene& scene : input.scenes)
            if (scene.path == path) return &scene;
        return nullptr;
    }

}

TEST_F(PixelArtInput, ClosedScenesAreDecodedOnceWhileUnchanged) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    const uint32_t id = pixelArtInputNewScene("Cached");
    pixelArtInputSprite(id, "Hero", Vector3(4, 4, 0));
    const fs::path file = saveAndClose(id, "Cached.scene");   // where newScene saved it

    px::Scope scope;
    scope.scenes = {"scenes/Cached.scene"};
    std::vector<px::PixelProblem> errors;
    const px::PixelArtCheckInput cold = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    ASSERT_TRUE(errors.empty()) << errors.front().message;
    ASSERT_TRUE(sceneNamed(cold, "scenes/Cached.scene"));
    EXPECT_GE(px::lastInputReads().scenesDecoded, 1);
    // warm: the same input, no file decoded again
    const px::PixelArtCheckInput warm = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    EXPECT_EQ(px::lastInputReads().scenesDecoded, 0);
    ASSERT_EQ(cold.scenes.size(), 1u);
    ASSERT_EQ(warm.scenes.size(), 1u);
    EXPECT_EQ(cold.scenes.front().drawables.size(), warm.scenes.front().drawables.size());
    // a newer file is decoded again
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
    px::inputFromProject(*pixelArtInputProject(), scope, errors);
    EXPECT_EQ(px::lastInputReads().scenesDecoded, 1);
    // and an asset batch that moves files forgets it all
    px::forgetInputCache();
    px::inputFromProject(*pixelArtInputProject(), scope, errors);
    EXPECT_GE(px::lastInputReads().scenesDecoded, 1);
}

TEST_F(PixelArtInput, ALayerSceneUnderAPixelPerfectCameraIsPixelArt) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    const uint32_t parent = pixelArtInputNewScene("Parent");
    px::PixelArtMode::setupNewScene(*pixelArtInputProject(), parent);   // a Main Camera with a Pixel Perfect Camera
    const uint32_t layer = pixelArtInputNewScene("Layer");
    pixelArtInputSprite(layer, "Ui", Vector3(2, 2, 0), TextureFilter::LINEAR);

    px::Scope scope;
    scope.scenes = {"Layer"};
    std::vector<px::PixelProblem> errors;
    // red control: not a layer of the camera's scene, not pixel art (Pixel Art Mode is off)
    const px::PixelArtCheckInput alone = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    ASSERT_EQ(alone.scenes.size(), 1u);
    EXPECT_FALSE(alone.scenes.front().pixelArt);

    ASSERT_TRUE(pixelArtInputProject()->addChildScene(parent, layer, true));
    // the scene it is a layer of draws through its Pixel Perfect Camera
    px::Scope parentScope;
    parentScope.scenes = {"Parent"};
    const px::PixelArtCheckInput parentInput = px::inputFromProject(*pixelArtInputProject(), parentScope, errors);
    ASSERT_EQ(parentInput.scenes.size(), 1u);
    ASSERT_TRUE(parentInput.scenes.front().camera.exists) << "a saved main camera";
    ASSERT_TRUE(parentInput.scenes.front().camera.hasComponent);
    ASSERT_FALSE(parentInput.scenes.front().camera.perspective);
    ASSERT_TRUE(parentInput.scenes.front().pixelArt);
    const px::PixelArtCheckInput layered = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    ASSERT_EQ(layered.scenes.size(), 1u);
    EXPECT_TRUE(layered.scenes.front().pixelArt);
    ASSERT_EQ(layered.scenes.front().drawables.size(), 1u);
    // so its bilinear sprite is a filtering finding
    const px::CheckResult result = px::run(layered, {"filtering"});
    EXPECT_EQ(result.findings.size(), 1u);
}

TEST_F(PixelArtInput, CollectorsAddALaterSpecsDrawables) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    const uint32_t id = pixelArtInputNewScene("Batch");
    px::PixelArtMode::setupNewScene(*pixelArtInputProject(), id);
    const Entity batch = pixelArtInputSprite(id, "Batch", Vector3(0, 0, 0));
    px::Scope scope;
    scope.scenes = {"Batch"};
    std::vector<px::PixelProblem> errors;
    const px::PixelArtCheckInput first = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    ASSERT_EQ(first.scenes.size(), 1u);
    const size_t before = first.scenes.front().drawables.size();

    // S52's Sprite Batch: one more sprite drawable per batch, with the GameObject's Transform
    px::registerDrawableCollector("sprite_batch", [batch](const SceneProject&, const px::DrawableBase& base,
                                                          std::vector<px::PixelArtDrawable>& out) {
        px::PixelArtDrawable d = base(batch, px::DrawableKind::Sprite);
        d.texture = "sprites/batch.png";
        out.push_back(d);
    });
    const px::PixelArtCheckInput input = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    px::unregisterDrawableCollector("sprite_batch");
    ASSERT_EQ(input.scenes.size(), 1u);
    ASSERT_EQ(input.scenes.front().drawables.size(), before + 1);
    const px::PixelArtDrawable& added = input.scenes.front().drawables.back();
    EXPECT_EQ(added.texture, "sprites/batch.png");
    EXPECT_EQ(added.entity, "/Batch");
    EXPECT_TRUE(added.hasTransform);
    EXPECT_TRUE(input.textures.count("sprites/batch.png")) << "its texture is a pixel-art texture of the scene";
    EXPECT_EQ(px::inputFromProject(*pixelArtInputProject(), scope, errors).scenes.front().drawables.size(), before);
}

TEST_F(PixelArtInput, ProjectScopeReadsUnlistedSceneFiles) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    const uint32_t id = pixelArtInputNewScene("Listed");
    // a pixel-art scene whose sprite is off whole pixels: an off_grid finding names its scene
    px::PixelArtMode::setupNewScene(*pixelArtInputProject(), id);
    pixelArtInputSprite(id, "Hero", Vector3(4.0037f, 4.0f, 0.0f));
    const fs::path listed = saveAndClose(id, "Listed.scene");
    // a scene file the project does not list (copied in by hand)
    const fs::path unlisted = pixelArtInputHeadless().dir / "scenes" / "Unlisted.scene";
    fs::copy_file(listed, unlisted, fs::copy_options::overwrite_existing);
    pixelArtInputProject()->getAssetDatabase().refresh();

    std::vector<px::PixelProblem> errors;
    const px::PixelArtCheckInput build = px::inputFromProject(*pixelArtInputProject(), px::Scope(), errors);
    EXPECT_FALSE(sceneNamed(build, "scenes/Unlisted.scene")) << "the build scenes do not name it";
    px::Scope all;
    all.allScenes = true;
    const px::PixelArtCheckInput everything = px::inputFromProject(*pixelArtInputProject(), all, errors);
    const px::PixelArtScene* found = sceneNamed(everything, "scenes/Unlisted.scene");
    ASSERT_TRUE(found) << "the Project scope reads every scene file";
    EXPECT_TRUE(sceneNamed(everything, "scenes/Listed.scene"));
    for (const px::PixelArtDrawable& d : found->drawables)
        EXPECT_EQ(d.scene, "scenes/Unlisted.scene");

    // a call without scenes names what it did not read (another checkout's out-of-build scene, in
    // a fresh clone); the listed and open ones are not in that list
    const std::vector<std::string>& skipped = build.unlistedScenes;
    EXPECT_NE(std::find(skipped.begin(), skipped.end(), "scenes/Unlisted.scene"), skipped.end());
    EXPECT_EQ(std::find(skipped.begin(), skipped.end(), "scenes/Listed.scene"), skipped.end());
    EXPECT_TRUE(everything.unlistedScenes.empty()) << "the Project scope reads them all";
    // ... and `scenes` takes one by its path: read from its file, its findings name it
    for (const std::string& ref : {std::string("scenes/Unlisted.scene"), std::string("scenes/Unlisted")}){
        errors.clear();
        px::Scope named;
        named.scenes = {ref};
        const px::PixelArtCheckInput one = px::inputFromProject(*pixelArtInputProject(), named, errors);
        EXPECT_TRUE(errors.empty()) << ref << ": " << (errors.empty() ? std::string() : errors.front().message);
        ASSERT_EQ(one.scenes.size(), 1u) << ref;
        const px::PixelArtScene* read = sceneNamed(one, "scenes/Unlisted.scene");
        ASSERT_TRUE(read) << ref;
        ASSERT_FALSE(read->drawables.empty());
        EXPECT_EQ(read->drawables.front().entity, "/Hero");
        EXPECT_TRUE(one.unlistedScenes.empty());
        bool named_finding = false;
        for (const px::Finding& finding : px::run(one, {"off_grid"}).findings)
            named_finding = named_finding || finding.target.value("scene", std::string()) == "scenes/Unlisted.scene";
        EXPECT_TRUE(named_finding) << ref << ": a finding of the unlisted scene carries its path";
    }
    // a path that is no scene file stays an error
    errors.clear();
    px::Scope missing;
    missing.scenes = {"scenes/Nope.scene"};
    px::inputFromProject(*pixelArtInputProject(), missing, errors);
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(errors.front().kind, "not_found");
}

TEST_F(PixelArtFix, AFixPlannedBeforeAnEditIsRefused) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    const uint32_t id = pixelArtInputNewScene("Stale");
    px::PixelArtMode::setupNewScene(*pixelArtInputProject(), id);
    // off whole pixels whatever the project's Pixels Per Unit
    const Entity hero = pixelArtInputSprite(id, "Hero", Vector3(4.0037f, 4.0f, 0.0f));
    px::Scope scope;
    scope.scenes = {"Stale"};
    std::vector<px::PixelProblem> errors;
    const px::PixelArtCheckInput input = px::inputFromProject(*pixelArtInputProject(), scope, errors);
    ASSERT_TRUE(errors.empty()) << errors.front().message;
    ASSERT_EQ(input.scenes.size(), 1u);
    ASSERT_TRUE(input.scenes.front().pixelArt);
    const px::CheckResult checked = px::run(input, {"off_grid"});
    const px::FixPlan plan = px::plan(checked, {"off_grid"});
    ASSERT_EQ(plan.fixes.size(), 1u);

    // the sprite moves after the check: the planned move would put it back where the check saw it
    Scene* scene = pixelArtInputProject()->getScene(id)->scene;
    positionOf(scene, hero) = Vector3(10.2537f, 4.0f, 0.0f);
    px::FixApplyReport report;
    std::string error;
    EXPECT_FALSE(px::applyFixPlan(*pixelArtInputProject(), plan, px::fixStepName(plan), report, error, &scope));
    EXPECT_EQ(error.rfind("stale: ", 0), 0u) << error;
    EXPECT_FLOAT_EQ(positionOf(scene, hero).x, 10.2537f) << "the newer edit stays";

    // a plan from the current state applies
    const px::FixPlan fresh = px::plan(px::run(px::inputFromProject(*pixelArtInputProject(), scope, errors), {"off_grid"}), {"off_grid"});
    ASSERT_EQ(fresh.fixes.size(), 1u);
    EXPECT_TRUE(px::applyFixPlan(*pixelArtInputProject(), fresh, px::fixStepName(fresh), report, error, &scope)) << error;
    const float x = positionOf(scene, hero).x;
    EXPECT_NE(x, 10.2537f);
    EXPECT_NEAR(x, 10.2537f, 0.5f) << "moved onto whole pixels from where it is now";
}

// A sprite just created has its texture in submeshes[0] before a frame builds its quad. The importer's Apply to N References and set_texture_import_settings's
// apply_to_references (and the next hint that names what drifted) must see it then too: under load an
// MCP call came before that frame, the reference was missed and the tool said nothing (#365)
TEST_F(PixelArtFix, ASpriteWhoseQuadIsNotBuiltYetFollowsTheFilterMode) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    Project* project = pixelArtInputProject();
    const fs::path image = project->getAssetsPath() / "sprites" / "late.png";
    fs::create_directories(image.parent_path());
    std::ofstream(image, std::ios::binary) << "png";
    std::ofstream(SetAssetMetaCmd::metaPathOf(image)) << "import:\n  textureImporter:\n    version: 1\n    filterMode: point\n";
    const uint32_t id = pixelArtInputNewScene("Unbuilt");
    auto* cmd = new CreateEntityCmd(project, id, "Late", EntityCreationType::SPRITE);
    cmd->setQuiet(true);
    CommandHandle::get(id)->addCommandNoMerge(cmd);
    Scene* scene = project->getScene(id)->scene;
    MeshComponent& mesh = scene->getComponent<MeshComponent>(cmd->getEntity());
    ASSERT_EQ(mesh.buffer.getCount(), 0u) << "no frame has built the quad";
    // the texture as an assignment before that frame stores it, still bilinear
    Texture& base = mesh.submeshes[0].material.baseColorTexture;
    base = Texture("sprites/late.png");
    base.setMinFilter(TextureFilter::LINEAR);
    base.setMagFilter(TextureFilter::LINEAR);

    const std::vector<px::FixChange> changes = px::referenceFilterChanges(*project, "sprites/late.png");
    ASSERT_EQ(changes.size(), 1u) << "the reference is found before its quad is built";
    px::FixApplyReport report;
    std::string error;
    ASSERT_TRUE(px::applyChanges(*project, changes, "Apply Filter Mode", report, error, nullptr)) << error;
    const Texture& after = scene->getComponent<MeshComponent>(cmd->getEntity()).submeshes[0].material.baseColorTexture;
    EXPECT_EQ(after.getPath(), "sprites/late.png") << "the reference keeps its image";
    EXPECT_EQ(after.getMinFilter(), TextureFilter::NEAREST);
    EXPECT_EQ(after.getMagFilter(), TextureFilter::NEAREST);
    EXPECT_TRUE(px::referenceFilterChanges(*project, "sprites/late.png").empty());
}

// The check's input too: a sprite just created (its quad not built by a frame yet) is a drawable
// with its texture, so a check right after create_entity judges it (#365's race, in the validator)
TEST_F(PixelArtInput, ASpriteWhoseQuadIsNotBuiltYetIsADrawable) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    Project* project = pixelArtInputProject();
    const uint32_t id = pixelArtInputNewScene("UnbuiltCheck");
    px::PixelArtMode::setupNewScene(*project, id);
    auto* cmd = new CreateEntityCmd(project, id, "Fresh", EntityCreationType::SPRITE);
    cmd->setQuiet(true);
    CommandHandle::get(id)->addCommandNoMerge(cmd);
    Scene* scene = project->getScene(id)->scene;
    MeshComponent& mesh = scene->getComponent<MeshComponent>(cmd->getEntity());
    ASSERT_EQ(mesh.buffer.getCount(), 0u) << "no frame has built the quad";
    Texture& base = mesh.submeshes[0].material.baseColorTexture;
    base = Texture("sprites/fresh.png");
    base.setMinFilter(TextureFilter::LINEAR);
    base.setMagFilter(TextureFilter::LINEAR);

    px::Scope scope;
    scope.scenes = {"UnbuiltCheck"};
    std::vector<px::PixelProblem> errors;
    const px::PixelArtCheckInput input = px::inputFromProject(*project, scope, errors);
    ASSERT_EQ(input.scenes.size(), 1u);
    const px::PixelArtDrawable* fresh = nullptr;
    for (const px::PixelArtDrawable& d : input.scenes.front().drawables)
        if (d.entityId == (uint32_t)cmd->getEntity()) fresh = &d;
    ASSERT_NE(fresh, nullptr) << "the sprite is a drawable before its first frame";
    EXPECT_EQ(fresh->texture, "sprites/fresh.png");
    EXPECT_EQ(fresh->minFilter, TextureFilter::LINEAR);
}

// #1006, Unity's "assigning a Sprite to a renderer that has none also sets its size": set_properties'
// first image on a Sprite as Create > Sprite makes it (100 x 100, Bottom Left, no image) makes it
// native (width and height 0, the image's size) with the From Frame pivot in the same undo step.
// Values that set its width, height, size or pivot themselves stand; a sprite sized or pivoted
// before keeps that; a later image changes neither
TEST_F(PixelArtAssign, ASpritesFirstImageMakesItNative) {
    ASSERT_TRUE(pixelArtInputHeadless().ready);
    Project* project = pixelArtInputProject();
    for (const char* name : {"first.png", "second.png"}) {
        const fs::path image = project->getAssetsPath() / "sprites" / name;
        fs::create_directories(image.parent_path());
        std::ofstream(image, std::ios::binary) << "png";
    }
    const uint32_t id = pixelArtInputNewScene("FirstImage");
    Scene* scene = project->getScene(id)->scene;
    auto made = [&](const std::string& name) {
        auto* cmd = new CreateEntityCmd(project, id, name, EntityCreationType::SPRITE);
        cmd->setQuiet(true);
        CommandHandle::get(id)->addCommandNoMerge(cmd);
        return cmd->getEntity();
    };
    // one set_properties call
    auto setProperties = [&](Entity entity, const mcp::Json& values) {
        std::vector<mcp::McpValues::Change> changes;
        std::vector<std::string> warnings;
        std::string error;
        auto multi = std::make_unique<MultiPropertyCmd>();
        const bool ok = mcp::McpValues::parseChanges(values, changes, error) && mcp::McpValues::checkReflectedChanges(changes, warnings, error) &&
                        mcp::McpValues::appendChangeCommands(project, project->getScene(id), {entity}, changes, *multi, error);
        EXPECT_TRUE(ok) << error;
        if (ok) CommandHandle::get(id)->addCommandNoMerge(multi.release());
    };
    const mcp::Json first = {{"mesh", {{"submeshes[0].material.baseColorTexture", "sprites/first.png"}}}};
    auto sprite = [&](Entity e) -> const SpriteComponent& { return scene->getComponent<SpriteComponent>(e); };

    const Entity hero = made("Hero");
    ASSERT_EQ(sprite(hero).width, 100u);
    setProperties(hero, first);
    EXPECT_EQ(sprite(hero).width, 0u);
    EXPECT_EQ(sprite(hero).height, 0u);
    EXPECT_EQ(sprite(hero).pivotPreset, PivotPreset::FRAME);
    // one undo step takes the image, the size and the pivot back
    ASSERT_TRUE(CommandHandle::get(id)->undo());
    EXPECT_EQ(sprite(hero).width, 100u);
    EXPECT_EQ(sprite(hero).pivotPreset, PivotPreset::BOTTOM_LEFT);
    EXPECT_TRUE(scene->getComponent<MeshComponent>(hero).submeshes[0].material.baseColorTexture.getPath().empty());
    ASSERT_TRUE(CommandHandle::get(id)->redo());
    // a later image: still native, the pivot as it is
    setProperties(hero, {{"mesh", {{"submeshes[0].material.baseColorTexture", "sprites/second.png"}}}, {"sprite", {{"pivotPreset", "center"}}}});
    setProperties(hero, first);
    EXPECT_EQ(sprite(hero).width, 0u);
    EXPECT_EQ(sprite(hero).pivotPreset, PivotPreset::CENTER);

    // the caller's size, or pivot, in the same values: theirs stand, nothing else changes
    const Entity sized = made("Sized");
    setProperties(sized, {{"mesh", {{"submeshes[0].material.baseColorTexture", "sprites/first.png"}}}, {"sprite", {{"width", 64}, {"height", 32}}}});
    EXPECT_EQ(sprite(sized).width, 64u);
    EXPECT_EQ(sprite(sized).height, 32u);
    EXPECT_EQ(sprite(sized).pivotPreset, PivotPreset::BOTTOM_LEFT);
    const Entity pivoted = made("Pivoted");
    setProperties(pivoted, {{"mesh", {{"submeshes[0].material.baseColorTexture", "sprites/first.png"}}}, {"sprite", {{"pivotPreset", "top_left"}}}});
    EXPECT_EQ(sprite(pivoted).width, 100u);
    EXPECT_EQ(sprite(pivoted).pivotPreset, PivotPreset::TOP_LEFT);

    // #1020: a first image given as the sprite's sheet (a plain texture here) does the same
    const Entity sheeted = made("Sheeted");
    setProperties(sheeted, {{"sprite", {{"sheet", "sprites/first.png"}, {"pixelsPerUnit", 100}}}});
    EXPECT_EQ(sprite(sheeted).sheet.path, "sprites/first.png");
    EXPECT_EQ(sprite(sheeted).width, 0u);
    EXPECT_EQ(sprite(sheeted).height, 0u);
    EXPECT_EQ(sprite(sheeted).pivotPreset, PivotPreset::FRAME);

    // sized before (a typed 100 x 100 cannot be told from the placeholder: it goes native too)
    const Entity resized = made("Resized");
    setProperties(resized, {{"sprite", {{"width", 50}}}});
    setProperties(resized, first);
    EXPECT_EQ(sprite(resized).width, 50u);
    EXPECT_EQ(sprite(resized).height, 100u);
    EXPECT_EQ(sprite(resized).pivotPreset, PivotPreset::BOTTOM_LEFT);
}

}  // namespace PixelArtInputTest_cpp
