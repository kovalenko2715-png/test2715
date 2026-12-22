// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The editor's side of a bake (docs/specs/S105-baked-dynamic-lighting.md AC10, AC11, AC17, R86): modes
// and safety on a copy of a fixture project, driven through LightBakeEditor without a window;
// staleness by R11's and R30's rules; the findings of R52 on small scenes built by hand; and a build
// that ships a stale light without its baked data, from the editor's own staleness.

#include "Out.h"
#include "Project.h"
#include "Scene.h"
#include "Engine.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/DuplicateEntityCmd.h"
#include "command/type/ModelLoadCmd.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "texture/TextureImportSettings.h"
#include "component/Transform.h"
#include "cook/LightBakeCook.h"
#include "lighting/BakedLightingData.h"
#include "lighting/BakedLightingRuntime.h"
#include "lighting/LightBakeCollector.h"
#include "lighting/LightBakeEditor.h"
#include "lighting/LightBakeFindings.h"
#include "lighting/LightBakeStaleness.h"
#include "render/SceneRender3D.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/TransformPropagation.h"
#include "support/TestTempDir.h"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace LightBakeEditorTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // A quad: corner + a * edgeU + b * edgeV, facing cross(edgeU, edgeV); with lightmapUv its
    // second UV set is the unit square, with overlapping its two triangles share one half of it
    Entity addQuadMesh(Scene& scene, const char* name, const Vector3& position, const Vector3& corner, const Vector3& edgeU,
                       const Vector3& edgeV, bool lightmapUv, bool receives, bool overlapping = false){
        const Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        Transform transform;
        transform.position = position;
        scene.addComponent<Transform>(entity, transform);
        scene.addComponent<MeshComponent>(entity, MeshComponent());
        MeshComponent& mesh = scene.getComponent<MeshComponent>(entity);
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
        mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        if (lightmapUv) mesh.buffer.addAttribute(AttributeType::TEXCOORD2, 2);
        const Vector3 normal = edgeU.crossProduct(edgeV).normalized();
        const Vector3 corners[4] = {corner, corner + edgeV, corner + edgeU + edgeV, corner + edgeU};
        const Vector2 uvs[4] = {Vector2(0, 0), Vector2(0, 1), Vector2(1, 1), Vector2(1, 0)};
        AABB box;
        for (int i = 0; i < 4; i++){
            mesh.buffer.addVector3(mesh.buffer.getAttribute(AttributeType::POSITION), corners[i]);
            mesh.buffer.addVector2(mesh.buffer.getAttribute(AttributeType::TEXCOORD1), uvs[i]);
            mesh.buffer.addVector3(mesh.buffer.getAttribute(AttributeType::NORMAL), normal);
            if (lightmapUv) mesh.buffer.addVector2(mesh.buffer.getAttribute(AttributeType::TEXCOORD2), overlapping && i == 3 ? uvs[1] : uvs[i]);
            box.merge(corners[i]);
        }
        static const uint16_t indices[] = {0, 2, 1, 0, 3, 2};
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), 6, (char*)&indices[0], sizeof(uint16_t));
        mesh.aabb = box;
        mesh.contributeBakedLighting = true;
        // as MeshSystem's update leaves it: the lightmap set matched to the switch (R16, R18)
        mesh.primitiveLightmapMatched = true;
        mesh.castShadows = true;
        mesh.receiveShadows = receives;
        return entity;
    }

    // a floor of width x depth at y 0, facing up, receiving
    Entity addFloor(Scene& scene, float width, float depth){
        return addQuadMesh(scene, "Floor", Vector3(0, 0, 0), Vector3(-width / 2, 0, depth / 2), Vector3(width, 0, 0), Vector3(0, 0, -depth), true, true);
    }

    // a wall 2 m wide and 2 m high at x, facing +x, occluding only
    Entity addWall(Scene& scene, float x, const char* name = "Wall"){
        return addQuadMesh(scene, name, Vector3(x, 0, 0), Vector3(0, 0, 1), Vector3(0, 0, -2), Vector3(0, 2, 0), false, false);
    }

    Entity addLight(Scene& scene, const char* name, const Vector3& position, float range, LightType type = LightType::POINT){
        const Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        Transform transform;
        transform.position = position;
        scene.addComponent<Transform>(entity, transform);
        LightComponent light;
        light.type = type;
        light.bakeMode = LightBakeMode::MIXED;
        light.range = range;
        light.direction = Vector3(0, -1, 0);
        scene.addComponent<LightComponent>(entity, light);
        return entity;
    }

    void moveTo(Scene& scene, Entity entity, const Vector3& position){
        Transform& transform = scene.getComponent<Transform>(entity);
        transform.position = position;
        transform.needUpdate = true;
    }

    // the coverage a light's channel holds, every texel of every page
    std::vector<uint8_t> channelBytes(const BakedLightingData& data, Entity light){
        std::vector<uint8_t> out;
        for (const BakedLight& baked : data.lights){
            if (baked.entity != light || baked.maskChannel < 0) continue;
            const size_t texels = (size_t)data.pageSize * (size_t)data.pageSize;
            for (int page = 0; page < data.pageCount; page++){
                const size_t layer = (size_t)data.maskLayer(page, baked.maskChannel);
                for (size_t t = 0; t < texels; t++) out.push_back(data.layers[(layer * texels + t) * 4 + (size_t)(baked.maskChannel % 4)]);
            }
        }
        return out;
    }

    std::vector<uint8_t> fileBytes(const fs::path& file){
        std::ifstream in(file, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    bool hasCode(const std::vector<LightBakeFinding>& findings, const std::string& code){
        return std::any_of(findings.begin(), findings.end(), [&](const LightBakeFinding& f){ return f.code == code; });
    }

    class LightBakeEditorTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"light-bake-editor"};
        std::unique_ptr<Project> project;
        SceneProject* sceneProject = nullptr;
        Scene* scene = nullptr;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            for (SceneProject& candidate : project->getScenes()){
                if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
            }
            for (SceneProject& candidate : project->getScenes()){
                if (candidate.scene && candidate.name == "Main Scene") sceneProject = &candidate;
            }
            ASSERT_NE(sceneProject, nullptr);
            scene = sceneProject->scene;
            // small and quick: a 16 x 4 m floor is a 32-texel square
            scene->setBakeTexelsPerMeter(4.0f);
        }

        void TearDown() override {
            if (project){
                for (SceneProject& candidate : project->getScenes()) CommandHandle::remove(candidate.id);
                project->releaseScenes();
                // the editor lets go of the closed scenes before the project goes
                LightBakeEditor::get().update(project.get());
            }
            project.reset();
        }

        LightBakeEditor& editor(){ return LightBakeEditor::get(); }

        LightBakeOutcome bake(LightBakeRunMode mode, LightBakeQuality quality = LightBakeQuality::PREVIEW){
            LightBakeOutcome landed;
            bool done = false;
            LightBakeEditor::StartOptions options;
            options.mode = mode;
            options.quality = quality;
            options.onDone = [&](const LightBakeOutcome& outcome){
                landed = outcome;
                done = true;
            };
            LightBakeOutcome refused;
            if (!editor().start(project.get(), sceneProject->id, options, &refused)) return refused;
            if (!done) editor().wait(project.get(), sceneProject->id);
            EXPECT_TRUE(done) << "the bake landed";
            return landed;
        }

        std::shared_ptr<const BakedLightingData> data(){ return editor().bakedData(project.get(), sceneProject->id); }

        fs::path bakeFile(){ return project->getAssetsPath() / scene->getBakedLighting().path; }

        const LightBakeLightStatus* status(Entity light){
            const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
            return stale ? stale->find(light) : nullptr;
        }
    };

}

// AC10, R25: after moving one light, a dirty bake re-traces it alone; every other light's texels
// are the same bytes
TEST_F(LightBakeEditorTest, DirtyRetracesOnlyTheMovedLight){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity a = addLight(*scene, "Lamp A", Vector3(-1, 1.5f, 0), 4.0f);
    const Entity b = addLight(*scene, "Lamp B", Vector3(1, 1.5f, 0), 4.0f);
    const LightBakeOutcome first = bake(LightBakeRunMode::FULL);
    ASSERT_TRUE(first.ok) << first.error;
    EXPECT_EQ(first.ran, "full");
    const std::shared_ptr<const BakedLightingData> before = data();
    ASSERT_TRUE(before);
    ASSERT_EQ(before->lights.size(), 2u);
    const std::vector<uint8_t> bBefore = channelBytes(*before, b);
    const std::vector<uint8_t> aBefore = channelBytes(*before, a);
    ASSERT_FALSE(bBefore.empty());
    ASSERT_NE(before->lights[0].maskChannel, before->lights[1].maskChannel) << "the lights overlap";

    moveTo(*scene, a, Vector3(-1.5f, 1.5f, 0));
    const LightBakeOutcome dirty = bake(LightBakeRunMode::DIRTY);
    ASSERT_TRUE(dirty.ok) << dirty.error;
    EXPECT_EQ(dirty.ran, "dirty") << dirty.reason;
    EXPECT_EQ(dirty.report.lightsRetraced, 1u);
    const std::shared_ptr<const BakedLightingData> after = data();
    ASSERT_TRUE(after);
    EXPECT_EQ(channelBytes(*after, b), bBefore) << "the light that did not move keeps its texels";
    EXPECT_NE(channelBytes(*after, a), aBefore) << "the moved light was traced again";
    ASSERT_NE(status(a), nullptr);
    EXPECT_EQ(status(a)->state, LightBakeState::BAKED);    EXPECT_NO_ENGINE_ERRORS();
}

// AC10, R25: a contributor change makes a dirty bake run in full, and it says why
TEST_F(LightBakeEditorTest, ContributorChangeRunsFull){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity wall = addWall(*scene, -3.0f);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);

    moveTo(*scene, wall, Vector3(-2.5f, 0, 0));
    const LightBakeOutcome outcome = bake(LightBakeRunMode::DIRTY);
    ASSERT_TRUE(outcome.ok) << outcome.error;
    EXPECT_EQ(outcome.ran, "full");
    EXPECT_NE(outcome.reason.find("contributor"), std::string::npos) << outcome.reason;
    EXPECT_NE(outcome.reason.find("Wall"), std::string::npos) << outcome.reason;

    // the settings too
    scene->setBakeTexelsPerMeter(8.0f);
    const LightBakeOutcome settings = bake(LightBakeRunMode::DIRTY);
    ASSERT_TRUE(settings.ok) << settings.error;
    EXPECT_EQ(settings.ran, "full");
    EXPECT_EQ(settings.reason, "the bake settings changed");
}

// AC10, R27: a cancelled bake changes nothing on disk or in the scene, with or without a bake before
TEST_F(LightBakeEditorTest, CancelLeavesFileAndSceneUntouched){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);

    auto cancelled = [&](){
        LightBakeOutcome landed;
        LightBakeEditor::StartOptions options;
        options.mode = LightBakeRunMode::FULL;
        options.onDone = [&](const LightBakeOutcome& outcome){ landed = outcome; };
        EXPECT_TRUE(editor().start(project.get(), sceneProject->id, options));
        EXPECT_TRUE(editor().cancel(sceneProject->id));
        editor().wait(project.get(), sceneProject->id);
        return landed;
    };

    const LightBakeOutcome none = cancelled();
    EXPECT_TRUE(none.cancelled);
    EXPECT_EQ(none.errorCode, "cancelled");
    EXPECT_FALSE(scene->getBakedLighting().isSet()) << "no reference";
    EXPECT_FALSE(fs::exists(LightBakeEditor::bakeFileOf(project.get(), *sceneProject))) << "no file";
    EXPECT_FALSE(data());

    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    const AssetRef ref = scene->getBakedLighting();
    const std::vector<uint8_t> bytes = fileBytes(bakeFile());
    const std::shared_ptr<const BakedLightingData> held = data();
    ASSERT_FALSE(bytes.empty());
    sceneProject->isModified = false;

    moveTo(*scene, lamp, Vector3(1, 1.5f, 0));
    const LightBakeOutcome stopped = cancelled();
    EXPECT_TRUE(stopped.cancelled);
    EXPECT_EQ(scene->getBakedLighting(), ref);
    EXPECT_EQ(fileBytes(bakeFile()), bytes);
    EXPECT_EQ(data(), held) << "the scene keeps its bake";
    EXPECT_FALSE(sceneProject->isModified);
    ASSERT_NE(editor().lastResult(sceneProject->id), nullptr);
    EXPECT_TRUE(editor().lastResult(sceneProject->id)->cancelled);
}

// AC10, R27, R29, R72: a failed bake keeps the old file and reference, logs one Console error and
// keeps its result; a successful one logs one line
TEST_F(LightBakeEditorTest, FailureKeepsOldData){
    if (!Out::memorySinkId()) Out::startLogging();
    addFloor(*scene, 16.0f, 4.0f);
    // nine more receivers: at the densest they need more than 8 pages
    for (int i = 0; i < 9; i++)
        addQuadMesh(*scene, "Tile", Vector3((float)i * 5.0f, 0, 10), Vector3(-2, 0, 2), Vector3(4, 0, 0), Vector3(0, 0, -4), true, true);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    auto bakeLines = [](uint64_t since){
        std::vector<std::string> lines;
        for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(since)){
            if (entry.message.find("Baked lighting of") != std::string::npos) lines.push_back(entry.message);
        }
        return lines;
    };
    uint64_t cursor = Out::lastLogId();
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    std::vector<std::string> lines = bakeLines(cursor);
    ASSERT_EQ(lines.size(), 1u) << "one line on success";
    EXPECT_NE(lines[0].find("texels"), std::string::npos) << lines[0];
    EXPECT_NE(lines[0].find("MB in memory"), std::string::npos) << lines[0];
    const AssetRef ref = scene->getBakedLighting();
    const std::vector<uint8_t> bytes = fileBytes(bakeFile());

    // atlas_full: refused before any work, with the density that would fit
    scene->setBakeMaxAtlasSize(512);
    scene->setBakeTexelsPerMeter(256.0f);
    cursor = Out::lastLogId();
    const LightBakeOutcome full = bake(LightBakeRunMode::FULL);
    EXPECT_FALSE(full.ok);
    EXPECT_EQ(full.errorCode, "atlas_full");
    EXPECT_GT(full.findings.suggestedTexelsPerMeter, 0.0f);
    EXPECT_NE(full.error.find("texels_per_meter"), std::string::npos) << "the error names the fix: " << full.error;
    lines = bakeLines(cursor);
    EXPECT_EQ(lines.size(), 1u) << "one Console error";
    EXPECT_EQ(scene->getBakedLighting(), ref);
    EXPECT_EQ(fileBytes(bakeFile()), bytes);
    ASSERT_NE(editor().lastResult(sceneProject->id), nullptr);
    EXPECT_EQ(editor().lastResult(sceneProject->id)->errorCode, "atlas_full") << "kept for the session";
    ASSERT_NE(editor().findings(project.get(), sceneProject->id, true), nullptr);
    EXPECT_TRUE(hasCode(*editor().findings(project.get(), sceneProject->id), "atlas_full"));

    // no contributor
    for (Entity entity : LightBakeCollector::contributors(*scene)) scene->getComponent<MeshComponent>(entity).contributeBakedLighting = false;
    const LightBakeOutcome nothing = bake(LightBakeRunMode::DIRTY);
    EXPECT_EQ(nothing.errorCode, "no_contributors");
    EXPECT_NE(nothing.error.find("contributeBakedLighting"), std::string::npos) << nothing.error;
    EXPECT_EQ(scene->getBakedLighting(), ref);
    EXPECT_EQ(fileBytes(bakeFile()), bytes);

    // Play
    sceneProject->playState = ScenePlayState::PLAYING;
    const LightBakeOutcome playing = bake(LightBakeRunMode::FULL);
    sceneProject->playState = ScenePlayState::STOPPED;
    EXPECT_EQ(playing.errorCode, "playing");
    EXPECT_EQ(fileBytes(bakeFile()), bytes);
}

// AC10, R25: clear removes the file and the reference
TEST_F(LightBakeEditorTest, ClearRemovesFileAndReference){
    addFloor(*scene, 16.0f, 4.0f);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    const LightBakeOutcome baked = bake(LightBakeRunMode::FULL);
    ASSERT_TRUE(baked.ok) << baked.error;
    const fs::path file = bakeFile();
    EXPECT_EQ(file.lexically_normal(), LightBakeEditor::bakeFileOf(project.get(), *sceneProject).lexically_normal());
    EXPECT_EQ(file.filename().string(), "LightBake-" + file.parent_path().filename().string() + ".lightbake");
    EXPECT_TRUE(fs::exists(file));
    EXPECT_FALSE(scene->getBakedLighting().guid.isNull()) << "imported for its GUID";
    EXPECT_GT(baked.diskBytes, 0u);
    EXPECT_GT(baked.memory.mobile, 0u);

    sceneProject->isModified = false;
    const LightBakeOutcome cleared = bake(LightBakeRunMode::CLEAR);
    EXPECT_TRUE(cleared.ok) << cleared.error;
    EXPECT_EQ(cleared.ran, "clear");
    EXPECT_FALSE(fs::exists(file));
    fs::path meta = file;
    meta += ".meta";
    EXPECT_FALSE(fs::exists(meta));
    EXPECT_FALSE(scene->getBakedLighting().isSet());
    EXPECT_TRUE(sceneProject->isModified);
    EXPECT_FALSE(data());
    EXPECT_EQ(editor().lastResult(sceneProject->id), nullptr);
}

// AC10, R26: a preview bake is marked as one until a final bake replaces it
TEST_F(LightBakeEditorTest, PreviewIsMarked){
    addFloor(*scene, 16.0f, 4.0f);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    ASSERT_TRUE(bake(LightBakeRunMode::DIRTY, LightBakeQuality::PREVIEW).ok);
    ASSERT_TRUE(data());
    EXPECT_EQ(data()->quality, LightBakeQuality::PREVIEW);
    BakedLightingData read;
    std::string error;
    ASSERT_TRUE(bakedlighting::loadFile(bakeFile().generic_string(), read, error)) << error;
    EXPECT_EQ(read.quality, LightBakeQuality::PREVIEW) << "the file says so";
    EXPECT_TRUE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "bake_is_preview"));

    const LightBakeOutcome finalBake = bake(LightBakeRunMode::DIRTY, LightBakeQuality::FINAL);
    ASSERT_TRUE(finalBake.ok) << finalBake.error;
    EXPECT_EQ(data()->quality, LightBakeQuality::FINAL);
    EXPECT_FALSE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "bake_is_preview"));
}

// AC11, R30: every bake input of a light, and every contributor and setting change in its range,
// makes it STALE with that reason; put back, it is BAKED again
TEST_F(LightBakeEditorTest, EveryBakeInputMakesItsLightStaleWithItsReason){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity wall = addWall(*scene, -3.0f);
    const Entity lamp = addLight(*scene, "Spot", Vector3(-1, 1.5f, 0), 4.0f, LightType::SPOT);
    scene->getComponent<LightComponent>(lamp).bakeBounce = true;
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    ASSERT_NE(status(lamp), nullptr);
    ASSERT_EQ(status(lamp)->state, LightBakeState::BAKED);

    LightComponent& light = scene->getComponent<LightComponent>(lamp);
    Entity added = NULL_ENTITY;
    struct Row {
        uint32_t reason;
        std::function<void()> change;
        std::function<void()> undo;     // null: no way back (last rows)
    };
    const std::vector<Row> rows = {
        {LIGHT_STALE_LIGHT_MOVED, [&]{ moveTo(*scene, lamp, Vector3(-1.5f, 1.5f, 0)); }, [&]{ moveTo(*scene, lamp, Vector3(-1, 1.5f, 0)); }},
        {LIGHT_STALE_LIGHT_RANGE, [&]{ light.range = 5.0f; }, [&]{ light.range = 4.0f; }},
        {LIGHT_STALE_LIGHT_SOURCE_RADIUS, [&]{ light.shadowSourceRadius = 0.3f; }, [&]{ light.shadowSourceRadius = 0.05f; }},
        {LIGHT_STALE_LIGHT_BOUNCE, [&]{ light.bakeBounce = false; }, [&]{ light.bakeBounce = true; }},
        {LIGHT_STALE_LIGHT_ROTATED, [&]{ light.direction = Vector3(0.5f, -1, 0).normalized(); }, [&]{ light.direction = Vector3(0, -1, 0); }},
        {LIGHT_STALE_LIGHT_ROTATED, [&]{ light.outerConeCos = 0.5f; }, [&]{ light.outerConeCos = LightComponent().outerConeCos; }},
        {LIGHT_STALE_MESH_MOVED, [&]{ moveTo(*scene, wall, Vector3(-3.2f, 0, 0)); }, [&]{ moveTo(*scene, wall, Vector3(-3.0f, 0, 0)); }},
        {LIGHT_STALE_MESH_CHANGED, [&]{ scene->getComponent<MeshComponent>(wall).castShadows = false; },
         [&]{ scene->getComponent<MeshComponent>(wall).castShadows = true; }},
        {LIGHT_STALE_MESH_ADDED, [&]{ added = addWall(*scene, -2.0f, "New Wall"); }, [&]{ scene->destroyEntity(added); }},
        {LIGHT_STALE_SETTINGS_CHANGED, [&]{ scene->setBakeTexelsPerMeter(8.0f); }, [&]{ scene->setBakeTexelsPerMeter(4.0f); }},
        {LIGHT_STALE_MESH_REMOVED, [&]{ scene->destroyEntity(wall); }, nullptr},
    };
    for (const Row& row : rows){
        SCOPED_TRACE(lightStaleReasonName(row.reason));
        row.change();
        const LightBakeLightStatus* now = status(lamp);
        ASSERT_NE(now, nullptr);
        EXPECT_EQ(now->state, LightBakeState::STALE);
        EXPECT_EQ(now->reasons, row.reason) << "only its own reason";
        if (row.undo){
            row.undo();
            EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED) << "put back";
        }
    }
    // the reasons' names are R30's
    std::vector<std::string> names;
    for (const char* name : lightStaleReasonNames(0x3FFu)) names.push_back(name);
    EXPECT_EQ(names, (std::vector<std::string>{"light_moved", "light_range", "light_source_radius", "light_bounce", "light_rotated", "mesh_moved",
                                               "mesh_changed", "mesh_added", "mesh_removed", "settings_changed"}));
}

// AC11, R11: what is free at run time never makes a light stale
TEST_F(LightBakeEditorTest, FreeFieldsNeverMakeStale){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Spot", Vector3(-1, 1.5f, 0), 4.0f, LightType::SPOT);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    LightComponent& light = scene->getComponent<LightComponent>(lamp);
    const std::vector<std::pair<const char*, std::function<void()>>> rows = {
        {"color", [&]{ light.color = Vector3(0.2f, 0.4f, 1.0f); }},
        {"colorTemperature", [&]{ light.colorTemperature = 3000.0f; }},
        {"intensity", [&]{ light.intensity = 7.0f; }},
        {"intensityUnit", [&]{ light.intensityUnit = LightUnit::LUMEN; }},
        {"spotMask", [&]{ light.spotMask.setPath("textures/mask.png"); }},
        {"iesProfile", [&]{ light.iesProfile = AssetRef("lights/profile.ies"); }},
        {"enabled", [&]{ light.enabled = false; }},
        {"shadowStrength", [&]{ light.shadowStrength = 0.3f; }},
        {"cullingMask", [&]{ light.cullingMask = 0x3u; }},
        {"effect", [&]{ light.effect = LightEffect::CANDLE; light.effectSpeed = 2.0f; light.effectMinimum = 0.1f; }},
        {"pattern", [&]{ light.pattern = LightPattern::ROTOR; light.patternSpeed = 3.0f; }},
        {"indirectMultiplier", [&]{ light.indirectMultiplier = 2.0f; }},
        {"bounceTint", [&]{ light.bounceTint = Vector3(1.0f, 0.5f, 0.5f); }},
        {"cone angles without bounce", [&]{ light.innerConeCos = 0.9f; light.outerConeCos = 0.8f; }},
        {"rotation without bounce", [&]{ light.direction = Vector3(1, -1, 0).normalized(); }},
        {"shadows", [&]{ light.shadows = true; }},
    };
    for (const auto& [name, change] : rows){
        SCOPED_TRACE(name);
        change();
        const LightBakeLightStatus* now = status(lamp);
        ASSERT_NE(now, nullptr);
        EXPECT_EQ(now->state, LightBakeState::BAKED);
        EXPECT_EQ(now->reasons, 0u);
    }
}

// AC11, R11: within 1 cm and at or under the baked range a light stays BAKED
TEST_F(LightBakeEditorTest, OneCentimetreAndSmallerRangeStayBaked){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    moveTo(*scene, lamp, Vector3(-1.009f, 1.5f, 0));
    EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED);
    scene->getComponent<LightComponent>(lamp).range = 3.0f;
    EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED) << "a smaller range keeps the bake";
    moveTo(*scene, lamp, Vector3(-1.012f, 1.5f, 0));
    EXPECT_EQ(status(lamp)->state, LightBakeState::STALE);
    EXPECT_EQ(status(lamp)->reasons, (uint32_t)LIGHT_STALE_LIGHT_MOVED);
    EXPECT_NEAR(status(lamp)->movedBy, 0.012f, 1e-4f);
}

// AC11, R30: a changed contributor stales the lights whose range reaches it, and only those
TEST_F(LightBakeEditorTest, ChangedContributorStalesLightsInRange){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity wall = addWall(*scene, -4.0f);
    const Entity nearLight = addLight(*scene, "Near", Vector3(-5, 1.5f, 0), 3.0f);
    const Entity farLight = addLight(*scene, "Far", Vector3(5, 1.5f, 0), 3.0f);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    moveTo(*scene, wall, Vector3(-4.2f, 0, 0));
    EXPECT_EQ(status(nearLight)->state, LightBakeState::STALE);
    EXPECT_EQ(status(nearLight)->reasons, (uint32_t)LIGHT_STALE_MESH_MOVED);
    EXPECT_EQ(status(farLight)->state, LightBakeState::BAKED);

    // moved into the farLight light's range: both (where it was and where it is)
    moveTo(*scene, wall, Vector3(4.0f, 0, 0));
    EXPECT_EQ(status(nearLight)->state, LightBakeState::STALE);
    EXPECT_EQ(status(farLight)->state, LightBakeState::STALE);
    EXPECT_EQ(status(farLight)->reasons, (uint32_t)LIGHT_STALE_MESH_MOVED);
}

// R13, R31: a landed bake reaches the scene's runtime; a moved light draws as a Realtime light after
// one staleness check and is BAKED again after a dirty bake; clear empties the runtime
TEST_F(LightBakeEditorTest, LandedBakeReachesTheRuntime){
    const Entity floor = addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    const BakedLightingRuntime* runtime = scene->findBakedLightingRuntime();
    ASSERT_NE(runtime, nullptr);
    EXPECT_EQ(runtime->getData(), data().get()) << "the editor's data, not a copy";
    EXPECT_EQ(runtime->getLightState(lamp), LightBakeState::BAKED);
    EXPECT_TRUE(runtime->isReceiver(floor, 0));
    const uint64_t revision = runtime->getDataRevision();
    editor().bakedData(project.get(), sceneProject->id);
    editor().staleness(project.get(), sceneProject->id, true);
    EXPECT_EQ(runtime->getDataRevision(), revision) << "handing the same data over again does nothing";

    moveTo(*scene, lamp, Vector3(-1.5f, 1.5f, 0));
    editor().staleness(project.get(), sceneProject->id, true);
    EXPECT_EQ(runtime->getLightState(lamp), LightBakeState::STALE);
    ASSERT_TRUE(bake(LightBakeRunMode::DIRTY).ok);
    EXPECT_EQ(runtime->getLightState(lamp), LightBakeState::BAKED);
    EXPECT_EQ(runtime->getData(), data().get());

    ASSERT_TRUE(bake(LightBakeRunMode::CLEAR).ok);
    EXPECT_FALSE(runtime->hasData());
    EXPECT_EQ(runtime->getLightState(lamp), LightBakeState::NOT_BAKED);
    EXPECT_NO_ENGINE_ERRORS();
}

// R14, R52 (a model asset, both layouts): a Model with Contribute Baked Lighting on and no second UV
// set gets mesh_missing_lightmap_uv on the Model, with Generate Lightmap UVs as its fix; its mesh
// still occludes in a bake. With Preserve Hierarchy the mesh is a child entity and the switch the
// Model's own (empty) mesh
TEST_F(LightBakeEditorTest, ModelWithoutLightmapUvsIsFoundAndOccludes){
    struct SyncLoads {
        const bool async = Engine::isAsyncLoading();
        SyncLoads(){ Engine::setAsyncLoading(false); }
        ~SyncLoads(){ Engine::setAsyncLoading(async); }
    } syncLoads;
    const fs::path model = project->getAssetsPath() / "models" / "box.gltf";
    fs::create_directories(model.parent_path());
    fs::copy_file(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/shader-library-export/assets/models/box.gltf", model,
                  fs::copy_options::overwrite_existing);
    const std::string projectRelative = project->normalizeToProjectRelative(model).generic_string();
    addLight(*scene, "Lamp", Vector3(0, 1.5f, 0), 6.0f);
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    for (bool hierarchy : {false, true}){
        SCOPED_TRACE(hierarchy ? "preserve hierarchy" : "mesh on the Model");
        CreateEntityCmd* create = new CreateEntityCmd(project.get(), sceneProject->id, "Crate", EntityCreationType::MODEL);
        create->setQuiet(true);
        history->addCommandNoMerge(create);
        const Entity crate = create->getEntity();
        scene->getComponent<ModelComponent>(crate).preserveHierarchy = hierarchy;
        history->addCommandNoMerge(new ModelLoadCmd(project.get(), sceneProject->id, crate, model.generic_string()));
        ASSERT_FALSE(scene->getComponent<ModelComponent>(crate).loadedFilename.empty());
        scene->getComponent<MeshComponent>(crate).contributeBakedLighting = true;
        // (MeshSystem's next update would match it; none runs here)
        scene->getComponent<MeshComponent>(crate).primitiveLightmapMatched = true;

        Entity geometry = crate;
        for (const auto& [node, child] : scene->getComponent<ModelComponent>(crate).meshNodesMapping){
            (void)node;
            geometry = child;
        }
        EXPECT_EQ(geometry != crate, hierarchy) << "the layout under test";
        const std::vector<Entity> contributors = LightBakeCollector::contributors(*scene);
        EXPECT_TRUE(std::count(contributors.begin(), contributors.end(), geometry)) << "the mesh with the geometry contributes";
        EXPECT_EQ(LightBakeCollector::contributionOwner(*scene, geometry), crate);

        const std::vector<LightBakeFinding>* findings = editor().findings(project.get(), sceneProject->id, true);
        ASSERT_NE(findings, nullptr);
        const auto found = std::find_if(findings->begin(), findings->end(), [&](const LightBakeFinding& f){
            return f.code == "mesh_missing_lightmap_uv" && f.entity == crate;
        });
        ASSERT_NE(found, findings->end()) << "on the Model, where the Inspector shows it";
        EXPECT_EQ(found->fix.tool, "set_model_import_settings");
        EXPECT_EQ(found->fix.arguments["paths"], mcp::Json::array({projectRelative}));
        EXPECT_EQ(found->fix.arguments["settings"]["generate_lightmap_uvs"], true);

        // R14: it occludes, and receives nothing (it is lit as a moving object)
        const std::shared_ptr<LightBakeInput> input = LightBakeCollector::collect(*scene, LightBakeCollector::Options());
        const auto contributor = std::find_if(input->contributors.begin(), input->contributors.end(),
                                              [&](const LightBakeContributor& c){ return c.entity == geometry; });
        ASSERT_NE(contributor, input->contributors.end());
        EXPECT_TRUE(contributor->lightmapUVs.empty());
        ASSERT_FALSE(contributor->submeshes.empty());
        EXPECT_TRUE(contributor->submeshes[0].occludes);
        EXPECT_FALSE(contributor->submeshes[0].indices.empty());
    }
}

// R18: a bake started right after a load waits until its contributors are ready (a built-in
// primitive's lightmap set not built yet, a model still loading), then snapshots them all; past its
// timeout it fails naming what never became ready
TEST_F(LightBakeEditorTest, BakeWaitsForContributorsToLoad){
    struct SyncLoads {
        const bool async = Engine::isAsyncLoading();
        SyncLoads(){ Engine::setAsyncLoading(false); }
        ~SyncLoads(){ Engine::setAsyncLoading(async); }
    } syncLoads;
    MeshSystem& meshes = *scene->getSystem<MeshSystem>();
    // a Plane saved before its lightmap set was built (as a scene saved in the same frame as the switch)
    const Entity floor = scene->createEntity();
    scene->setEntityName(floor, "Floor");
    scene->addComponent<Transform>(floor, Transform());
    scene->addComponent<MeshComponent>(floor, MeshComponent());
    meshes.createPlane(scene->getComponent<MeshComponent>(floor), 16.0f, 4.0f);
    scene->getComponent<MeshComponent>(floor).contributeBakedLighting = true;
    // a Model whose load is still to run
    const fs::path model = project->getAssetsPath() / "models" / "box.gltf";
    fs::create_directories(model.parent_path());
    fs::copy_file(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/shader-library-export/assets/models/box.gltf", model,
                  fs::copy_options::overwrite_existing);
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    CreateEntityCmd* create = new CreateEntityCmd(project.get(), sceneProject->id, "Crate", EntityCreationType::MODEL);
    create->setQuiet(true);
    history->addCommandNoMerge(create);
    const Entity crate = create->getEntity();
    history->addCommandNoMerge(new ModelLoadCmd(project.get(), sceneProject->id, crate, model.generic_string()));
    scene->getComponent<MeshComponent>(crate).contributeBakedLighting = true;
    scene->getComponent<ModelComponent>(crate).needUpdateModel = true;
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);

    const std::vector<std::pair<Entity, std::string>> loading = LightBakeCollector::loadingContributors(*scene, project.get());
    EXPECT_EQ(loading.size(), 2u);
    LightBakeOutcome landed;
    bool done = false;
    LightBakeEditor::StartOptions options;
    options.mode = LightBakeRunMode::FULL;
    options.quality = LightBakeQuality::PREVIEW;
    options.onDone = [&](const LightBakeOutcome& outcome){ landed = outcome; done = true; };
    ASSERT_TRUE(editor().start(project.get(), sceneProject->id, options));
    editor().update(project.get());
    EXPECT_TRUE(editor().isRunning(sceneProject->id)) << "waiting, nothing snapshot";
    LightBakeProgress progress;
    ASSERT_TRUE(editor().progress(sceneProject->id, progress));
    EXPECT_EQ(progress.phase, LightBakePhase::COLLECT);

    meshes.update(0.0);     // the editor's next frame: the lightmap set built, the model loaded
    EXPECT_TRUE(LightBakeCollector::loadingContributors(*scene, project.get()).empty());
    editor().update(project.get());
    editor().wait(project.get(), sceneProject->id);
    ASSERT_TRUE(done);
    ASSERT_TRUE(landed.ok) << landed.error;
    ASSERT_TRUE(data());
    ASSERT_EQ(data()->receivers.size(), 1u) << "the Floor receives";
    EXPECT_EQ(data()->receivers[0].entity, floor);
    const bool crateBaked = std::any_of(data()->contributors.begin(), data()->contributors.end(),
                                        [&](const BakedContributorHash& c){ return LightBakeCollector::contributionOwner(*scene, c.entity) == crate; });
    EXPECT_TRUE(crateBaked) << "the Crate occludes";

    // a model that never finishes loading: the bake fails at its timeout, naming it
    scene->getComponent<ModelComponent>(crate).needUpdateModel = true;
    EXPECT_FALSE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "bake_stale"))
        << "a contributor still loading is not changed or removed";
    done = false;
    options.readyTimeoutSeconds = 0.0;
    options.onDone = [&](const LightBakeOutcome& outcome){ landed = outcome; done = true; };
    ASSERT_TRUE(editor().start(project.get(), sceneProject->id, options));
    editor().update(project.get());
    ASSERT_TRUE(done);
    EXPECT_EQ(landed.errorCode, "not_ready");
    EXPECT_NE(landed.error.find("'Crate' (its model is loading)"), std::string::npos) << landed.error;
}

// R86, the end to end path of ExportTest.StaleLightShipsWithoutBakedData: the build asks the
// editor's staleness, and a light moved since the bake ships without its data
TEST_F(LightBakeEditorTest, BuildShipsStaleLightWithoutBakedData){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity moved = addLight(*scene, "Moved", Vector3(-1, 1.5f, 0), 4.0f);
    const Entity kept = addLight(*scene, "Kept", Vector3(1, 1.5f, 0), 4.0f);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    moveTo(*scene, moved, Vector3(-2, 1.5f, 0));
    LightBakeEditor::installBuildHook();
    const std::map<std::string, jasperengine::editor::cook::LightBakeShipment> plan =
        jasperengine::editor::cook::planLightBakes({{sceneProject->name, scene, scene->getBakedLighting().path}});
    jasperengine::editor::cook::setUnbakedLightsProvider(nullptr);
    ASSERT_EQ(plan.size(), 1u);
    EXPECT_EQ(plan.begin()->second.baked, (std::set<Entity>{kept}));
    EXPECT_EQ(plan.begin()->second.names.count(moved), 1u) << "the build report lists it";    EXPECT_NO_ENGINE_ERRORS();
}

// AC17, R50-R52: each code fires on a scene made for it, with its severity, a message and a fix
// naming a control and a tool call
// ---- docs/specs/baked-probes-and-indirect.md AC12-AC14: the editor's side of Baked Indirect, light
// probes and Baked Reflection Probes

namespace {

    Entity addBakedProbe(Scene& scene, const char* name, const Vector3& position){
        const Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        Transform transform;
        transform.position = position;
        scene.addComponent<Transform>(entity, transform);
        ReflectionProbeComponent probe;
        probe.mode = ReflectionProbeMode::BAKED;
        probe.resolution = 16;
        probe.boxSize = Vector3(4, 4, 4);
        scene.addComponent<ReflectionProbeComponent>(entity, probe);
        return entity;
    }

    // the indirect layer of every page, as bytes
    std::vector<uint8_t> indirectBytes(const BakedLightingData& data){
        std::vector<uint8_t> out;
        if (!data.hasIndirect()) return out;
        const size_t layerBytes = (size_t)data.pageSize * (size_t)data.pageSize * 4;
        for (int page = 0; page < data.pageCount; page++){
            const auto begin = data.layers.begin() + (std::ptrdiff_t)((size_t)data.indirectLayer(page) * layerBytes);
            out.insert(out.end(), begin, begin + (std::ptrdiff_t)layerBytes);
        }
        return out;
    }

}

// R14, R63, through the collector: a scene's lamp lights the floor, and the probes above the floor hold the
// floor's bounce of it (from below), not only the sky
TEST_F(LightBakeEditorTest, ProbesHoldTheLampsBounce){
    const Entity floor = addFloor(*scene, 8.0f, 8.0f);
    // (a dielectric: a metal reflects no diffuse light, in the bake as in Lit)
    scene->getComponent<MeshComponent>(floor).submeshes[0].material.metallicFactor = 0.0f;
    addLight(*scene, "Lamp", Vector3(0.0f, 1.5f, 0.0f), 6.0f);
    scene->setGlobalIllumination(0.0f);
    scene->setBakeLightProbes((int)LightProbeBakeMode::AUTO);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    ASSERT_TRUE(data());
    ASSERT_FALSE(data()->probes.empty());
    float below = 0.0f;
    for (const BakedLightProbe& probe : data()->probes) below = std::max(below, bakedlighting::evaluateSh(probe.sh, Vector3(0, -1, 0)).x);
    EXPECT_GT(below, 0.01f) << "the lit floor's light, from below";
}

// AC12, R26: a Baked probe's capture is written as a cube texture with its import settings (Cube,
// Specular, its size, half of it off desktop), named in the .lightbake and set as the probe's texture
TEST_F(LightBakeEditorTest, BakedProbeWritesCubeAndMeta){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity probe = addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    const LightBakeOutcome outcome = bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL);
    ASSERT_TRUE(outcome.ok) << outcome.error;
    ASSERT_EQ(outcome.reflectionFiles.size(), 1u);
    const fs::path file = LightBakeEditor::reflectionFileOf(project.get(), *sceneProject, probe);
    ASSERT_TRUE(fs::exists(file));
    TextureImportSettings settings;
    fs::path meta = file;
    meta += ".meta";
    const std::vector<uint8_t> metaBytes = fileBytes(meta);
    ASSERT_TRUE(TextureImportSettings::load(file.string(), settings)) << std::string(metaBytes.begin(), metaBytes.end());
    EXPECT_EQ(settings.shape, TextureShape::Cube);
    EXPECT_EQ(settings.convolution, TextureConvolution::Specular);
    EXPECT_EQ(settings.maxSize, 32) << "the probe's 16, at least the importer's 32";
    EXPECT_TRUE(settings.platforms[(size_t)TextureFamily::Web].override);
    EXPECT_EQ(settings.platforms[(size_t)TextureFamily::Web].maxSize, 32) << "half of it, at least 32";
    const std::string assetPath = file.lexically_normal().lexically_relative(project->getAssetsPath().lexically_normal()).generic_string();
    ASSERT_TRUE(data());
    ASSERT_EQ(data()->reflectionProbes.size(), 1u);
    EXPECT_EQ(data()->reflectionProbes[0].texture, assetPath);
    EXPECT_EQ(scene->getComponent<ReflectionProbeComponent>(probe).bakedTexture.getPath(0), assetPath);
    const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
    ASSERT_NE(stale, nullptr);
    ASSERT_NE(stale->findReflectionProbe(probe), nullptr);
    EXPECT_EQ(stale->findReflectionProbe(probe)->reasons, 0u) << "baked";
}

// AC12, R27: a cancelled bake leaves a probe's texture and its reference as they were
TEST_F(LightBakeEditorTest, CancelKeepsProbeTextures){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity probe = addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    const fs::path file = LightBakeEditor::reflectionFileOf(project.get(), *sceneProject, probe);
    const std::vector<uint8_t> bytes = fileBytes(file);
    ASSERT_FALSE(bytes.empty());
    moveTo(*scene, probe, Vector3(1, 1, 0));
    LightBakeEditor::StartOptions options;
    options.mode = LightBakeRunMode::FULL;
    ASSERT_TRUE(editor().start(project.get(), sceneProject->id, options));
    EXPECT_TRUE(editor().cancel(sceneProject->id));
    editor().wait(project.get(), sceneProject->id);
    EXPECT_EQ(fileBytes(file), bytes);
    EXPECT_FALSE(scene->getComponent<ReflectionProbeComponent>(probe).bakedTexture.empty());
}

namespace {

    // The same bake as a version 1 file wrote it: this build's editor form without what version 2
    // added (the layout in BakedLightingData.h), the payload raw. Cut from the encoded bytes, so the
    // editor reads the file an old editor left, not data this decoder filled in
    std::vector<uint8_t> versionOneBytes(BakedLightingData data){
        data.probes.clear();
        data.reflectionProbes.clear();
        data.materials.clear();
        // version 1 has no bounce colour layer (its bounce is grey): the layers that come last
        data.bounceColourLayersPerPage = 0;
        data.layers.resize((size_t)data.layerCount() * (size_t)data.pageSize * (size_t)data.pageSize * 4);
        std::vector<uint8_t> v2;
        std::string error;
        EXPECT_TRUE(bakedlighting::encode(data, bakedlighting::FileForm::Editor, nullptr, v2, error)) << error;
        // magic, version, flags; the settings, quality and bake time; the atlas
        constexpr size_t ATLAS_END = 4 * 3 + 4 + 4 * 5 + 1 + 8 + 4 * 6;
        // the new settings and the indirect layers' count, scale and bounce colour layers
        constexpr size_t V2_SETTINGS = 1 + 4 + 4 + 4 + 1 + 4 + 4 + 4 + 4 + 4 + 4;
        // no probe, the spacing, no reflection probe, the capture hash
        constexpr size_t V2_PROBES = 4 + 4 + 4 + 8;
        // no material hash, the ambient hash, the seconds, the probes dropped and pruned
        constexpr size_t V2_EDITOR = 4 + 8 + 8 + 4 + 4;
        const size_t payload = 8 + 8 + data.layers.size() + data.depth.size() * 2;
        const size_t editorV1 = 8 + 4 + data.contributors.size() * 12 + data.lights.size() * 12;
        const size_t editorTail = v2.size() - payload - V2_EDITOR;
        const size_t probesAt = editorTail - editorV1 - V2_PROBES;
        std::vector<uint8_t> v1(v2.begin(), v2.begin() + ATLAS_END);
        v1.insert(v1.end(), v2.begin() + (std::ptrdiff_t)(ATLAS_END + V2_SETTINGS), v2.begin() + (std::ptrdiff_t)probesAt);
        v1.insert(v1.end(), v2.begin() + (std::ptrdiff_t)(probesAt + V2_PROBES), v2.begin() + (std::ptrdiff_t)editorTail);
        v1.insert(v1.end(), v2.end() - (std::ptrdiff_t)payload, v2.end());
        v1[4] = 1;
        v1[5] = v1[6] = v1[7] = 0;
        return v1;
    }

}

// AC13, R35: a version 1 file of Mixed lights alone, read back into the editor, is not reported
// stale by the indirect light's or the probes' checks and its lights stay BAKED; turning Baked
// Indirect on stales the indirect light as not_baked (R36: the bake has none), never the lights
TEST_F(LightBakeEditorTest, OldBakeStaysFresh){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    // final: a preview bake is not_baked for the indirect light whatever its version
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    const std::shared_ptr<const BakedLightingData> baked = data();
    ASSERT_TRUE(baked);
    ASSERT_EQ(baked->indirectLayersPerPage, 0) << "version 1 has no indirect layer";
    ASSERT_TRUE(baked->probes.empty());

    const std::vector<uint8_t> v1 = versionOneBytes(*baked);
    BakedLightingData check;
    std::string error;
    ASSERT_TRUE(bakedlighting::decode(v1, check, error)) << error;
    ASSERT_EQ(check.lights.size(), baked->lights.size());
    ASSERT_EQ(check.contributors.size(), baked->contributors.size());
    ASSERT_EQ(check.settingsHash, baked->settingsHash);
    ASSERT_TRUE(check.materials.empty());
    ASSERT_EQ(check.ambientHash, 0u) << "read as version 1";

    // a reference to another file: the editor reads the data again from it
    const fs::path reference = fs::path(scene->getBakedLighting().path).parent_path() / "LightBake-v1.lightbake";
    {
        std::ofstream out(project->getAssetsPath() / reference, std::ios::binary);
        out.write(reinterpret_cast<const char*>(v1.data()), (std::streamsize)v1.size());
        ASSERT_TRUE(out.good());
    }
    scene->setBakedLighting(AssetRef(reference.generic_string()));
    ASSERT_TRUE(data());
    ASSERT_NE(data().get(), baked.get()) << "read from the version 1 file";
    EXPECT_TRUE(data()->materials.empty());

    const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
    ASSERT_NE(stale, nullptr);
    EXPECT_FALSE(stale->indirectWanted);
    EXPECT_EQ(stale->indirectReasons, 0u);
    ASSERT_NE(status(lamp), nullptr);
    EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED) << "the version 1 hashes still match";
    EXPECT_FALSE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "indirect_stale"));

    scene->setBakeIndirect(true);
    stale = editor().staleness(project.get(), sceneProject->id, true);
    EXPECT_TRUE(stale->indirectWanted);
    EXPECT_EQ(stale->indirectReasons, (uint32_t)INDIRECT_STALE_NOT_BAKED) <<"the file has no indirect light to be stale";
    EXPECT_TRUE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "indirect_stale"));
    ASSERT_NE(status(lamp), nullptr);
    EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED) << "the new settings never stale a light";
}

// AC13, R35, R36: a material's colour or the ambient changing stales the indirect light, not the lights
TEST_F(LightBakeEditorTest, MaterialChangeStalesIndirect){
    const Entity floor = addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    scene->setBakeIndirect(true);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    EXPECT_EQ(editor().staleness(project.get(), sceneProject->id, true)->indirectReasons, 0u);
    scene->getComponent<MeshComponent>(floor).submeshes[0].material.baseColorFactor = Vector4(1, 0, 0, 1);
    const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
    EXPECT_NE(stale->indirectReasons & INDIRECT_STALE_MATERIAL_CHANGED, 0u);
    EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED);
    EXPECT_TRUE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "indirect_stale"));
}

TEST_F(LightBakeEditorTest, AmbientChangeStalesIndirect){
    addFloor(*scene, 16.0f, 4.0f);
    scene->setBakeIndirect(true);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    EXPECT_EQ(editor().staleness(project.get(), sceneProject->id, true)->indirectReasons, 0u);
    scene->setGlobalIllumination(scene->getGlobalIlluminationIntensity() * 2.0f + 0.5f);
    EXPECT_NE(editor().staleness(project.get(), sceneProject->id, true)->indirectReasons & INDIRECT_STALE_AMBIENT_CHANGED, 0u);
}

// AC13, R29: a Baked probe moved since its capture, and one whose lights changed, are stale
TEST_F(LightBakeEditorTest, ProbeMovedIsStale){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity probe = addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    moveTo(*scene, probe, Vector3(0.5f, 1, 0));
    const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
    ASSERT_NE(stale->findReflectionProbe(probe), nullptr);
    EXPECT_NE(stale->findReflectionProbe(probe)->reasons & REFLECTION_STALE_PROBE_MOVED, 0u);
    EXPECT_TRUE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "reflection_probe_stale"));
}

TEST_F(LightBakeEditorTest, LightChangeStalesReflectionProbes){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    const Entity probe = addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    scene->getComponent<LightComponent>(lamp).resolvedColor = Vector3(1, 0, 0);
    const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
    EXPECT_NE(stale->findReflectionProbe(probe)->reasons & REFLECTION_STALE_LIGHTING_CHANGED, 0u);
    EXPECT_EQ(status(lamp)->state, LightBakeState::BAKED) << "a colour is free for the light's own bake";
}

// AC14, R32: a dirty bake after moving a light keeps the indirect layers byte for byte; a material
// change makes it a full bake
TEST_F(LightBakeEditorTest, DirtyKeepsIndirectWhenOnlyLightsChanged){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    scene->setBakeIndirect(true);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    const std::vector<uint8_t> before = indirectBytes(*data());
    ASSERT_FALSE(before.empty());
    moveTo(*scene, lamp, Vector3(-1.5f, 1.5f, 0));
    const LightBakeOutcome dirty = bake(LightBakeRunMode::DIRTY, LightBakeQuality::FINAL);
    ASSERT_TRUE(dirty.ok) << dirty.error;
    EXPECT_EQ(dirty.ran, "dirty") << dirty.reason;
    EXPECT_TRUE(dirty.report.indirectKept);
    EXPECT_EQ(indirectBytes(*data()), before);
}

TEST_F(LightBakeEditorTest, MaterialChangeRunsFull){
    const Entity floor = addFloor(*scene, 16.0f, 4.0f);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    scene->setBakeIndirect(true);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    scene->getComponent<MeshComponent>(floor).submeshes[0].material.baseColorFactor = Vector4(0.2f, 0.9f, 0.2f, 1);
    const LightBakeOutcome outcome = bake(LightBakeRunMode::DIRTY, LightBakeQuality::FINAL);
    ASSERT_TRUE(outcome.ok) << outcome.error;
    EXPECT_EQ(outcome.ran, "full");
    EXPECT_NE(outcome.reason.find("indirect"), std::string::npos) << outcome.reason;
    EXPECT_TRUE(outcome.report.indirectBaked);
}

// AC14, R32: with one reflection pass, a dirty bake captures the stale probe alone
TEST_F(LightBakeEditorTest, StaleReflectionProbeRecapturedAlone){
    addFloor(*scene, 16.0f, 4.0f);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    const Entity a = addBakedProbe(*scene, "Probe A", Vector3(-4, 1, 0));
    addBakedProbe(*scene, "Probe B", Vector3(4, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    moveTo(*scene, a, Vector3(-3, 1, 0));
    const LightBakeOutcome outcome = bake(LightBakeRunMode::DIRTY);
    ASSERT_TRUE(outcome.ok) << outcome.error;
    EXPECT_EQ(outcome.report.reflectionProbesCaptured, 1u);
    EXPECT_EQ(outcome.report.reflectionProbesKept, 1u);
    ASSERT_EQ(data()->reflectionProbes.size(), 2u);
    for (const BakedReflectionProbe& baked : data()->reflectionProbes) EXPECT_FALSE(baked.texture.empty()) << baked.entity;
}

// AC14, R31: a bake of the reflection probes alone keeps the masks, indirect layers and probes as they
// were, and with them the hashes they were baked from: a material changed since stays indirect_stale
TEST_F(LightBakeEditorTest, ReflectionProbesOnlyKeepsIndirectStale){
    const Entity floor = addFloor(*scene, 16.0f, 4.0f);
    addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    scene->setBakeIndirect(true);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    scene->getComponent<MeshComponent>(floor).submeshes[0].material.baseColorFactor = Vector4(1, 0, 0, 1);
    ASSERT_NE(editor().staleness(project.get(), sceneProject->id, true)->indirectReasons & INDIRECT_STALE_MATERIAL_CHANGED, 0u);

    LightBakeOutcome landed;
    bool done = false;
    LightBakeEditor::StartOptions options;
    options.reflectionProbesOnly = true;
    options.onDone = [&](const LightBakeOutcome& outcome){
        landed = outcome;
        done = true;
    };
    ASSERT_TRUE(editor().start(project.get(), sceneProject->id, options));
    if (!done) editor().wait(project.get(), sceneProject->id);
    ASSERT_TRUE(done);
    ASSERT_TRUE(landed.ok) << landed.error;
    EXPECT_EQ(landed.ran, "reflection_probes");
    EXPECT_NE(editor().staleness(project.get(), sceneProject->id, true)->indirectReasons & INDIRECT_STALE_MATERIAL_CHANGED, 0u)
        << "the indirect layers were not baked again";
    EXPECT_TRUE(hasCode(*editor().findings(project.get(), sceneProject->id, true), "indirect_stale"));
}

// AC12, R26: a bake whose .lightbake cannot be written leaves every probe texture as it was, and no
// temporary file behind
TEST_F(LightBakeEditorTest, FailedSaveKeepsProbeTextures){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity probe = addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    const fs::path file = LightBakeEditor::reflectionFileOf(project.get(), *sceneProject, probe);
    const std::vector<uint8_t> bytes = fileBytes(file);
    ASSERT_FALSE(bytes.empty());
    fs::path meta = file;
    meta += ".meta";
    const std::vector<uint8_t> metaBytes = fileBytes(meta);
    // a folder where the .lightbake was: its write fails
    const fs::path lightbake = bakeFile();
    ASSERT_TRUE(fs::remove(lightbake));
    ASSERT_TRUE(fs::create_directories(lightbake / "blocker"));

    moveTo(*scene, probe, Vector3(5, 2, 0));
    const LightBakeOutcome failed = bake(LightBakeRunMode::FULL);
    EXPECT_FALSE(failed.ok);
    EXPECT_EQ(failed.errorCode, "save_failed") << failed.error;
    EXPECT_EQ(fileBytes(file), bytes) << "the previous capture stays";
    EXPECT_EQ(fileBytes(meta), metaBytes);
    for (const fs::directory_entry& entry : fs::directory_iterator(file.parent_path())){
        const std::string name = entry.path().filename().string();
        EXPECT_NE(name.front(), '.') << "a temporary was left: " << name;
        EXPECT_EQ(name.find("je-tmp"), std::string::npos) << name;
    }
}

// R9: a preview over a final bake keeps its indirect layers and probes when only a light changed
TEST_F(LightBakeEditorTest, PreviewKeepsIndirectAndProbes){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity lamp = addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    scene->setBakeIndirect(true);
    scene->setBakeSkySamples(16);   // quick: the bytes are compared, not their values
    scene->setBakeLightProbes((int)LightProbeBakeMode::AUTO);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    const std::shared_ptr<const BakedLightingData> before = data();
    ASSERT_TRUE(before);
    const std::vector<uint8_t> indirect = indirectBytes(*before);
    ASSERT_FALSE(indirect.empty());
    ASSERT_FALSE(before->probes.empty());

    moveTo(*scene, lamp, Vector3(-1.5f, 1.5f, 0));
    const LightBakeOutcome preview = bake(LightBakeRunMode::DIRTY, LightBakeQuality::PREVIEW);
    ASSERT_TRUE(preview.ok) << preview.error;
    const std::shared_ptr<const BakedLightingData> after = data();
    ASSERT_TRUE(after);
    EXPECT_EQ(after->quality, LightBakeQuality::PREVIEW);
    EXPECT_TRUE(preview.report.indirectKept);
    EXPECT_EQ(indirectBytes(*after), indirect);
    EXPECT_EQ(after->indirectScale, before->indirectScale);
    ASSERT_EQ(after->probes.size(), before->probes.size());
    for (size_t p = 0; p < after->probes.size(); p++){
        EXPECT_EQ(after->probes[p].position, before->probes[p].position);
        for (int c = 0; c < 3; c++) EXPECT_EQ(after->probes[p].sh[c], before->probes[p].sh[c]);
    }
}

// R32: Reflection Bounces and the probes' settings leave the layout and the indirect layers as they
// are: a dirty bake keeps them (the probes are placed again)
TEST_F(LightBakeEditorTest, ProbeSettingsKeepTheLayout){
    addFloor(*scene, 16.0f, 4.0f);
    addLight(*scene, "Lamp", Vector3(-1, 1.5f, 0), 4.0f);
    addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    scene->setBakeIndirect(true);
    scene->setBakeSkySamples(16);   // quick: the bytes are compared, not their values
    scene->setBakeLightProbes((int)LightProbeBakeMode::AUTO);
    ASSERT_TRUE(bake(LightBakeRunMode::FULL, LightBakeQuality::FINAL).ok);
    const std::vector<uint8_t> indirect = indirectBytes(*data());
    ASSERT_FALSE(indirect.empty());

    scene->setBakeReflectionBounces(2);
    const LightBakeOutcome bounces = bake(LightBakeRunMode::DIRTY, LightBakeQuality::FINAL);
    ASSERT_TRUE(bounces.ok) << bounces.error;
    EXPECT_EQ(bounces.ran, "dirty") << bounces.reason;
    EXPECT_EQ(bounces.report.lightsRetraced, 0u);
    EXPECT_TRUE(bounces.report.indirectKept);
    EXPECT_EQ(bounces.report.reflectionProbesCaptured, 1u);
    EXPECT_EQ(indirectBytes(*data()), indirect);

    scene->setBakeProbeSpacing(4.0f);
    const LightBakeOutcome spacing = bake(LightBakeRunMode::DIRTY, LightBakeQuality::FINAL);
    ASSERT_TRUE(spacing.ok) << spacing.error;
    EXPECT_EQ(spacing.ran, "dirty") << spacing.reason;
    EXPECT_TRUE(spacing.report.indirectKept);
    EXPECT_EQ(indirectBytes(*data()), indirect);
    EXPECT_EQ(data()->probeSpacing, 4.0f) << "the probes were placed again";
}

// R26: a full bake removes the capture of a Baked probe that is gone, and keeps one a probe still shows
TEST_F(LightBakeEditorTest, FullBakeRemovesOrphanedProbeCaptures){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity kept = addBakedProbe(*scene, "Kept", Vector3(-4, 1, 0));
    const Entity deleted = addBakedProbe(*scene, "Deleted", Vector3(0, 1, 0));
    const Entity unbaked = addBakedProbe(*scene, "Unbaked", Vector3(4, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    const fs::path keptFile = LightBakeEditor::reflectionFileOf(project.get(), *sceneProject, kept);
    const fs::path deletedFile = LightBakeEditor::reflectionFileOf(project.get(), *sceneProject, deleted);
    const fs::path unbakedFile = LightBakeEditor::reflectionFileOf(project.get(), *sceneProject, unbaked);
    ASSERT_TRUE(fs::exists(deletedFile));
    ASSERT_FALSE(project->getAssetDatabase().getAssetGuid(deletedFile).isNull());

    scene->destroyEntity(deleted);
    // switched away from Baked, it still shows its capture
    scene->getComponent<ReflectionProbeComponent>(unbaked).mode = ReflectionProbeMode::STATIC;
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    EXPECT_FALSE(fs::exists(deletedFile));
    fs::path deletedMeta = deletedFile;
    deletedMeta += ".meta";
    EXPECT_FALSE(fs::exists(deletedMeta));
    EXPECT_TRUE(project->getAssetDatabase().getAssetGuid(deletedFile).isNull()) << "gone from the asset database";
    EXPECT_TRUE(fs::exists(keptFile));
    EXPECT_TRUE(fs::exists(unbakedFile));
}

// R26: a copy of a Baked probe does not borrow its source's capture
TEST_F(LightBakeEditorTest, DuplicatedBakedProbeStartsUnbaked){
    addFloor(*scene, 16.0f, 4.0f);
    const Entity probe = addBakedProbe(*scene, "Probe", Vector3(0, 1, 0));
    ASSERT_TRUE(bake(LightBakeRunMode::FULL).ok);
    ASSERT_FALSE(scene->getComponent<ReflectionProbeComponent>(probe).bakedTexture.empty());
    // (the scene's tracked entities are what the copy encodes, as an entity the Hierarchy shows)
    sceneProject->entities.push_back(probe);
    DuplicateEntityCmd duplicate(project.get(), sceneProject->id, {probe});
    ASSERT_TRUE(duplicate.execute());
    Entity copy = NULL_ENTITY;
    for (Entity entity : duplicate.getCreatedEntities()){
        if (entity != probe && scene->findComponent<ReflectionProbeComponent>(entity)) copy = entity;
    }
    ASSERT_NE(copy, NULL_ENTITY);
    EXPECT_EQ(scene->getComponent<ReflectionProbeComponent>(copy).mode, ReflectionProbeMode::BAKED);
    EXPECT_TRUE(scene->getComponent<ReflectionProbeComponent>(copy).bakedTexture.empty());
    EXPECT_FALSE(scene->getComponent<ReflectionProbeComponent>(probe).bakedTexture.empty()) << "the source keeps its capture";
    const LightBakeStaleness* stale = editor().staleness(project.get(), sceneProject->id, true);
    ASSERT_NE(stale->findReflectionProbe(copy), nullptr);
    EXPECT_NE(stale->findReflectionProbe(copy)->reasons & REFLECTION_STALE_NOT_BAKED, 0u);
}

TEST(LightBakeFindingsTest, EachCodeFiresAndCarriesAFix){
    struct Case {
        Scene scene;
        BakedLightingData data;
        bool hasData = false;
        LightBakeStaleness staleness;
        LightBakeFindingsData last;
        LightBakeFindingsInput input;
    };
    using Severity = LightBakeFindingSeverity;
    // a scene with one Mixed light over a valid receiver, and data that bakes both
    auto baked = [](Case& c){
        const Entity floor = addFloor(c.scene, 4.0f, 4.0f);
        const Entity lamp = addLight(c.scene, "Lamp", Vector3(0, 1.5f, 0), 4.0f);
        updateWorldTransforms(c.scene);
        BakedLight light;
        light.entity = lamp;
        light.position = Vector3(0, 1.5f, 0);
        light.range = 4.0f;
        light.maskChannel = 0;
        c.data.lights.push_back(light);
        BakedReceiver receiver;
        receiver.entity = floor;
        receiver.size = 64;
        receiver.lights.push_back({0, 200});
        std::memcpy(receiver.worldTransform, (const float*)c.scene.getComponent<Transform>(floor).modelMatrix, sizeof(receiver.worldTransform));
        c.data.receivers.push_back(receiver);
        c.hasData = true;
        return std::make_pair(lamp, floor);
    };
    const std::vector<std::tuple<const char*, Severity, std::function<void(Case&)>>> rows = {
        {"not_baked", Severity::Warning, [](Case& c){ addLight(c.scene, "Lamp", Vector3(0, 1, 0), 3.0f); }},
        {"bake_stale", Severity::Warning, [&](Case& c){
            const Entity lamp = baked(c).first;
            c.staleness.hasData = true;
            c.staleness.lights.push_back({lamp, LightBakeState::STALE, LIGHT_STALE_LIGHT_MOVED, 0.4f, 0});
        }},
        {"bake_is_preview", Severity::Info, [&](Case& c){ baked(c); c.data.quality = LightBakeQuality::PREVIEW; }},
        {"no_contributors", Severity::Error, [](Case& c){ addLight(c.scene, "Lamp", Vector3(0, 1, 0), 3.0f); }},
        {"mesh_missing_lightmap_uv", Severity::Warning, [](Case& c){
            addQuadMesh(c.scene, "Plain", Vector3(), Vector3(-1, 0, 1), Vector3(2, 0, 0), Vector3(0, 0, -2), false, true);
        }},
        {"mesh_uv_overlap", Severity::Warning, [](Case& c){
            // found before any bake (LightmapUvCheck)
            addQuadMesh(c.scene, "Folded", Vector3(), Vector3(-1, 0, 1), Vector3(2, 0, 0), Vector3(0, 0, -2), true, true, true);
        }},
        {"contributor_can_move", Severity::Warning, [](Case& c){
            const Entity floor = addFloor(c.scene, 4.0f, 4.0f);
            c.scene.addComponent<PositionTweenComponent>(floor, PositionTweenComponent());
        }},
        {"channel_overflow", Severity::Error, [&](Case& c){
            baked(c);
            c.data.lights[0].state = LightBakeState::OVERFLOWED;
            c.data.lights[0].maskChannel = -1;
            c.last.channelOverflows.push_back({c.data.lights[0].entity, {77}, Vector3(1, 0, 0)});
        }},
        {"bounce_channel_overflow", Severity::Warning, [&](Case& c){
            baked(c);
            c.data.lights[0].bounce = true;
            c.data.lights[0].bounceChannel = -1;
        }},
        {"depth_tile_overflow", Severity::Warning, [&](Case& c){
            baked(c);
            c.data.depthAtlasSize = 66;
            c.data.depthTileSize = 64;
            c.data.lights[0].depthTile = -1;
        }},
        {"atlas_full", Severity::Error, [](Case& c){
            c.last.atlasFull = true;
            c.last.suggestedTexelsPerMeter = 12.5f;
        }},
        {"memory_over_budget", Severity::Warning, [&](Case& c){
            baked(c);
            c.data.layers.assign((size_t)17 << 20, 0);
        }},
        {"texel_density_low", Severity::Info, [&](Case& c){
            baked(c);
            c.data.receivers[0].size = 4;   // a 4 m floor in 4 texels: 1 m texels, the light 1.5 m above
        }},
        {"light_demoted", Severity::Info, [&](Case& c){
            const Entity lamp = baked(c).first;
            moveTo(c.scene, lamp, Vector3(1, 1.5f, 0));
            updateWorldTransforms(c.scene);
            c.input.playing = true;
        }},
        {"variant_without_baked_lighting", Severity::Warning, [&](Case& c){
            const Entity floor = baked(c).second;
            c.input.fallbacks.push_back({floor, 0, "Heavy"});
        }},
        {"effect_flash_rate", Severity::Info, [](Case& c){
            const Entity lamp = addLight(c.scene, "Strobe", Vector3(0, 1, 0), 3.0f);
            LightComponent& light = c.scene.getComponent<LightComponent>(lamp);
            light.bakeMode = LightBakeMode::REALTIME;
            light.effect = LightEffect::STROBE;
        }},
        // docs/specs/baked-probes-and-indirect.md R36-R39 (AC13)
        {"indirect_stale", Severity::Warning, [&](Case& c){
            baked(c);
            c.staleness.indirectWanted = true;
            c.staleness.indirectReasons = INDIRECT_STALE_AMBIENT_CHANGED;
        }},
        {"reflection_probe_stale", Severity::Warning, [](Case& c){
            const Entity probe = c.scene.createEntity();
            c.scene.setEntityName(probe, "Probe");
            LightBakeReflectionStatus status;
            status.entity = probe;
            status.reasons = REFLECTION_STALE_PROBE_MOVED;
            status.movedBy = 0.5f;
            c.staleness.reflectionProbes.push_back(status);
        }},
        {"probe_coverage_gap", Severity::Warning, [&](Case& c){
            baked(c);
            BakedLightProbe far;
            far.position = Vector3(100, 0, 100);
            c.data.probes.push_back(far);
            c.data.probeSpacing = 1.0f;
        }},
        {"probes_over_max", Severity::Error, [](Case& c){ c.last.probeGroupsOverMax.push_back(5); }},
    };
    ASSERT_EQ(rows.size(), std::size(LIGHT_BAKE_FINDING_CODES)) << "a row for every code of R52";
    for (size_t i = 0; i < rows.size(); i++){
        const auto& [code, severity, setUp] = rows[i];
        SCOPED_TRACE(code);
        EXPECT_STREQ(code, LIGHT_BAKE_FINDING_CODES[i]);
        Case c;
        setUp(c);
        c.input.scene = &c.scene;
        c.input.data = c.hasData ? &c.data : nullptr;
        c.input.staleness = &c.staleness;
        c.input.lastBake = &c.last;
        const std::vector<LightBakeFinding> findings = LightBakeFindings::compute(c.input);
        const std::string wanted = code;
        const auto found = std::find_if(findings.begin(), findings.end(), [&](const LightBakeFinding& f){ return f.code == wanted; });
        ASSERT_NE(found, findings.end());
        EXPECT_EQ(found->severity, severity);
        EXPECT_FALSE(found->message.empty());
        EXPECT_FALSE(found->fix.control.empty());
        EXPECT_FALSE(found->fix.tool.empty());
        EXPECT_TRUE(found->fix.arguments.is_object());
        if (wanted == "mesh_uv_overlap"){
            EXPECT_EQ(found->details.value("problem", ""), "overlap");
        }
        if (wanted == "mesh_missing_lightmap_uv"){
            EXPECT_EQ(found->details.value("problem", ""), "missing");
        }
    }
}

// AC17: a scene baked and unchanged, with a valid receiver and no effect, has no finding
TEST(LightBakeFindingsTest, NoneWhenClean){
    Scene scene;
    const Entity floor = addFloor(scene, 4.0f, 4.0f);
    const Entity lamp = addLight(scene, "Lamp", Vector3(0, 1.5f, 0), 4.0f);
    updateWorldTransforms(scene);
    BakedLightingData data;
    data.settings = LightBakeCollector::settingsOf(scene);
    data.settingsHash = LightBakeCollector::settingsHash(data.settings);
    data.contributors.push_back({floor, LightBakeCollector::contributorHash(scene, floor, scene.getComponent<MeshComponent>(floor))});
    BakedLight light;
    light.entity = lamp;
    light.position = Vector3(0, 1.5f, 0);
    light.range = 4.0f;
    light.softShadows = true;
    light.sourceRadius = LightComponent().shadowSourceRadius;
    light.direction = Vector3(0, -1, 0);
    light.maskChannel = 0;
    data.lights.push_back(light);
    BakedReceiver receiver;
    receiver.entity = floor;
    receiver.size = 64;
    receiver.lights.push_back({0, 200});
    std::memcpy(receiver.worldTransform, (const float*)scene.getComponent<Transform>(floor).modelMatrix, sizeof(receiver.worldTransform));
    data.receivers.push_back(receiver);

    std::unordered_map<Entity, AABB> bounds;
    const LightBakeStaleness staleness = computeLightBakeStaleness(scene, &data, bounds);
    ASSERT_NE(staleness.find(lamp), nullptr);
    EXPECT_EQ(staleness.find(lamp)->state, LightBakeState::BAKED);
    EXPECT_TRUE(staleness.contributors.empty());
    EXPECT_FALSE(staleness.settingsChanged);
    EXPECT_EQ(bounds.count(floor), 1u) << "an unchanged contributor's bounds are the baked ones";

    LightBakeFindingsInput input;
    input.scene = &scene;
    input.data = &data;
    input.staleness = &staleness;
    const std::vector<LightBakeFinding> findings = LightBakeFindings::compute(input);
    for (const LightBakeFinding& finding : findings) ADD_FAILURE() << finding.code << ": " << finding.message;
}

// R52: each circle of a probe's marker is the light its SH gives toward the circle's axis, tone
// mapped and linear (the line shader encodes it to sRGB once); a red light from +y shows on the y
// circle brighter than on the others
TEST(LightProbeMarkerTest, ColorIsTheLinearLightTowardEachAxis){
    BakedLightProbe probe;
    probe.sh[0] = Vector4(0.0f, 1.0f, 0.0f, 1.0f);
    probe.sh[1] = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
    probe.sh[2] = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
    for (int axis = 0; axis < 3; axis++){
        const Vector3 n(axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f);
        const Vector3 c = bakedlighting::evaluateSh(probe.sh, n);
        const Vector4 color = lightProbeMarkerColor(probe, axis);
        EXPECT_FLOAT_EQ(color.x, c.x / (1.0f + c.x)) << axis;
        EXPECT_FLOAT_EQ(color.y, 0.0f) << axis;
        EXPECT_FLOAT_EQ(color.z, 0.0f) << axis;
        EXPECT_FLOAT_EQ(color.w, 1.0f) << axis;
    }
    // +y: 2 / 3 linear, not its square root (0.816)
    EXPECT_FLOAT_EQ(lightProbeMarkerColor(probe, 1).x, 2.0f / 3.0f);
    EXPECT_FLOAT_EQ(lightProbeMarkerColor(probe, 0).x, 0.5f);
    EXPECT_FLOAT_EQ(lightProbeMarkerColor(probe, 2).x, 0.5f);
}

}
