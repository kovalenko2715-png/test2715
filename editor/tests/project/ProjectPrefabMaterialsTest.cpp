// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A prefab's submesh linked to a .material file (Material::name, S04 deviation 1) takes the file's
// current values everywhere the prefab is read, as a scene's do when it opens (S98 REQ-29, AC29):
// Prefab Mode, an instance in a scene, the cooked prefab, Play's template. The prefab file keeps
// its embedded copy until the prefab itself is saved. A prefab file from before (version 9) keeps
// using the copies it embeds, as it did (StreamMigrations prefab 9 -> 10). A copy replaced by its
// file's values is said once per scene or prefab (#568). An instance's overridden Mesh leaves out
// the attribute flags its load scans (#608). A Sprite or Tilemap linked to a .material keeps its own
// texture wherever the file's values are applied (#978).

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "Engine.h"
#include "Out.h"
#include "PrefabStage.h"
#include "Project.h"
#include "Stream.h"
#include "StreamMigrations.h"
#include "TempDir.h"
#include "command/CommandHandle.h"
#include "command/type/CreatePrefabCmd.h"
#include "command/type/LinkMaterialCmd.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "component/TilemapComponent.h"
#include "component/Transform.h"
#include "cook/SceneCooker.h"
#include "serialization/CookedScene.h"

#include "yaml-cpp/yaml.h"

#include <fstream>
#include <initializer_list>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace ProjectPrefabMaterialsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

}  // namespace ProjectPrefabMaterialsTest_cpp

namespace jasperengine::editor {

    // Play's prefab templates (a prefab a script instantiates is copied from one)
    struct PrefabMaterialsTestAccess {
        static Vector4 templateColor(Project& project, const fs::path& prefabPath) {
            const Project::PlayPrefabTemplate* found = project.getPlayPrefabTemplate(prefabPath);
            Vector4 color(-1.0f, -1.0f, -1.0f, -1.0f);
            if (found && project.playTemplateProject && project.playTemplateProject->scene) {
                for (Entity entity : found->entities) {
                    if (const MeshComponent* mesh = project.playTemplateProject->scene->findComponent<MeshComponent>(entity)) {
                        color = mesh->submeshes[0].material.baseColorFactor;
                    }
                }
            }
            project.clearPlayPrefabTemplates();
            return color;
        }
    };

}

namespace ProjectPrefabMaterialsTest_cpp {

namespace prefab_materials_test {

    const Vector4 RED(1.0f, 0.0f, 0.0f, 1.0f);
    const Vector4 BLUE(0.0f, 0.0f, 1.0f, 1.0f);
    const char* MATERIAL = "materials/Box.material";
    const char* PREFAB = "prefabs/Box.prefab";

    void writeMaterial(const fs::path& root, const Vector4& color) {
        Material material;
        material.name = MATERIAL;
        material.baseColorFactor = color;
        fs::create_directories(root / "materials");
        std::ofstream(root / MATERIAL, std::ios::binary) << YAML::Dump(Stream::encodeMaterial(material)) << "\n";
    }

    std::string readBytes(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    std::unique_ptr<Project> openProject(const fs::path& root) {
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        EXPECT_TRUE(project->loadProject(root, false));
        return project;
    }

    // the warnings logged since `cursor` that contain `text`
    std::vector<std::string> warningsSince(uint64_t cursor, const std::string& text) {
        std::vector<std::string> found;
        for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(cursor, 0, true)) {
            if (entry.type == jasperengine::editor::LogType::Warning && entry.message.find(text) != std::string::npos) found.push_back(entry.message);
        }
        return found;
    }

    // the first submesh colour of a GameObject with a mesh among `entities`
    Vector4 meshColor(EntityRegistry* registry, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            if (const MeshComponent* mesh = registry->findComponent<MeshComponent>(entity)) {
                return mesh->submeshes[0].material.baseColorFactor;
            }
        }
        return Vector4(-1.0f, -1.0f, -1.0f, -1.0f);
    }

}

using namespace prefab_materials_test;

TEST(ProjectPrefabMaterials, LinkedMaterialWinsOverEmbeddedCopy) {
    jasperengine::editor::test::ensureEngine();
    Engine::pauseGameEvents(true);
    Engine::setAsyncLoading(false);
    jasperengine::test::TempDir dir;
    const fs::path root = dir.path() / "project";
    fs::create_directories(root / ".jasperengine");
    std::ofstream(root / "project.yaml") << "name: prefabmaterials\n";
    writeMaterial(root, RED);

    // a prefab made from a GameObject whose submesh links the red .material: its file embeds red
    {
        std::unique_ptr<Project> project = openProject(root);
        std::string error;
        const uint32_t sceneId = project->createSceneNow("Boxes", SceneType::SCENE_3D, {}, false, UnsavedChoice::Discard, &error);
        SceneProject* sceneProject = project->getScene(sceneId);
        ASSERT_NE(sceneProject, nullptr) << error;
        Scene* scene = sceneProject->scene;
        const Entity box = scene->createEntity();
        scene->addComponent<Transform>(box);
        sceneProject->entities.push_back(box);
        MeshComponent mesh;
        mesh.numSubmeshes = 1;
        mesh.submeshes[0].material.name = MATERIAL;
        mesh.submeshes[0].material.baseColorFactor = RED;
        scene->addComponent<MeshComponent>(box, mesh);
        CommandHandle::get(sceneId)->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, PREFAB,
            Stream::encodeEntity(box, scene, project.get(), sceneProject)));
        ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, box));
        // and a GameObject of the scene's own linking it
        const Entity loose = scene->createEntity();
        scene->setEntityName(loose, "Loose");
        scene->addComponent<Transform>(loose);
        sceneProject->entities.push_back(loose);
        scene->addComponent<MeshComponent>(loose, mesh);
        ASSERT_TRUE(project->saveSceneNow(sceneId, "scenes/Boxes.scene", &error)) << error;
        jasperengine::editor::test::closeProject(*project);
    }
    ASSERT_NE(readBytes(root / PREFAB).find("materials/Box.material"), std::string::npos);

    // the .material turns blue while the prefab is closed
    writeMaterial(root, BLUE);
    const std::string prefabBefore = readBytes(root / PREFAB);

    if (!Out::memorySinkId()) Out::startLogging();
    const uint64_t cursor = Out::lastLogId();
    std::unique_ptr<Project> project = openProject(root);
    uint32_t sceneId = project->findSceneByPath(root / "scenes/Boxes.scene");
    ASSERT_NE(sceneId, NULL_PROJECT_SCENE);
    if (!project->getScene(sceneId)->scene) {
        project->loadScene(project->getScene(sceneId)->filepath, true, false, true);
    }
    SceneProject* sceneProject = project->getScene(sceneId);
    ASSERT_NE(sceneProject->scene, nullptr);

    // the red copies the files held were replaced, and that is said once per document (#568)
    const std::vector<std::string> prefabWarnings = warningsSince(cursor, "Prefab prefabs/Box.prefab: 1 submesh material(s)");
    EXPECT_EQ(prefabWarnings.size(), 1u) << "the prefab asset's copy";
    const std::vector<std::string> sceneWarnings = warningsSince(cursor, "Scene 'Boxes': 1 submesh material(s)");
    ASSERT_EQ(sceneWarnings.size(), 1u) << "the scene's own GameObject";
    EXPECT_NE(sceneWarnings[0].find("\"Loose\" submeshes[0] (materials/Box.material)"), std::string::npos) << sceneWarnings[0];
    EXPECT_NE(sceneWarnings[0].find("Property Override"), std::string::npos) << sceneWarnings[0];

    // the instance in the scene
    EXPECT_EQ(meshColor(sceneProject->scene, sceneProject->entities), BLUE) << "the scene's instance";
    // the asset every instance, Play and the build read
    const Prefab* asset = project->getPrefab(fs::path(PREFAB));
    ASSERT_NE(asset, nullptr);
    EXPECT_EQ(meshColor(asset->registry.get(), asset->registryEntities), BLUE) << "the prefab asset";

    // Prefab Mode
    ASSERT_TRUE(project->openPrefabStage(PREFAB));
    PrefabStage* stage = project->getActivePrefabStage();
    ASSERT_NE(stage, nullptr);
    EXPECT_EQ(meshColor(stage->sceneProject.scene, stage->sceneProject.entities), BLUE) << "Prefab Mode";
    project->closePrefabStages(0, nullptr, 2);

    // Play's template
    EXPECT_EQ(PrefabMaterialsTestAccess::templateColor(*project, PREFAB), BLUE) << "Play's template";

    // the cooked prefab a prebuilt player reads
    const auto baked = project->bakePrefabsForExport();
    const auto found = baked.find(fs::path(PREFAB));
    ASSERT_NE(found, baked.end());
    const std::vector<uint8_t> cooked = jasperengine::editor::cook::SceneCooker::cookPrefab(PREFAB, *found->second, project->getPrefabGuid(PREFAB));
    Scene player;
    const Entity playerRoot = player.createEntity();
    std::vector<Entity> members;
    std::string error;
    ASSERT_TRUE(CookedSceneLoader::instantiatePrefab(&player, playerRoot, std::span<const uint8_t>(cooked.data(), cooked.size()), &members, &error))
        << error;
    members.push_back(playerRoot);
    EXPECT_EQ(meshColor(&player, members), BLUE) << "the cooked prefab";

    // nothing wrote the prefab: its embedded copy changes only when it is saved
    ASSERT_TRUE(project->saveSceneNow(sceneId, {}, &error)) << error;
    EXPECT_EQ(readBytes(root / PREFAB), prefabBefore) << "the .prefab file is unchanged";

    jasperengine::editor::test::closeProject(*project);
}

// A prefab saved before REQ-29 (version 9) whose submesh links a .material: the migration stamps
// followMaterialFiles: false, and the asset, Prefab Mode and the cooked prefab keep the red copy
// the file embeds while the .material is blue, before and after a save. A version 9 prefab without
// a link gets no key.
TEST(ProjectPrefabMaterials, AnOlderPrefabKeepsItsEmbeddedCopies) {
    const fs::path fixturePath = jasperengine::editor::test::fixture("migrations/prefab-v9-linked-material.prefab");
    YAML::Node migrated = YAML::Load(readBytes(fixturePath));
    ASSERT_EQ(migrated["version"].as<int>(), 9);
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, migrated);
    EXPECT_EQ(migrated["version"].as<int>(), Prefab::FILE_VERSION);
    ASSERT_TRUE(migrated["followMaterialFiles"]);
    EXPECT_FALSE(migrated["followMaterialFiles"].as<bool>());
    ASSERT_EQ(result.log.lines.size(), 1u);
    EXPECT_NE(result.log.lines[0].find("keeps the material copies"), std::string::npos) << result.log.lines[0];
    YAML::Node unlinked = YAML::Load(readBytes(fixturePath));
    unlinked["members"][0]["components"]["mesh"]["submeshes"][0]["material"].remove("name");
    StreamMigrations::migrate(DocumentKind::Prefab, unlinked);
    EXPECT_FALSE(unlinked["followMaterialFiles"]) << "no link, nothing to keep";

    jasperengine::editor::test::ensureEngine();
    Engine::pauseGameEvents(true);
    Engine::setAsyncLoading(false);
    jasperengine::test::TempDir dir;
    const fs::path root = dir.path() / "project";
    fs::create_directories(root / ".jasperengine");
    fs::create_directories(root / "prefabs");
    std::ofstream(root / "project.yaml") << "name: prefabmaterials\n";
    fs::copy_file(fixturePath, root / PREFAB);
    writeMaterial(root, BLUE);

    auto check = [&](Project& project, const char* when) {
        const Prefab* asset = project.loadPrefabAsset(PREFAB);
        ASSERT_NE(asset, nullptr) << when;
        EXPECT_FALSE(asset->followMaterialFiles) << when;
        EXPECT_EQ(meshColor(asset->registry.get(), asset->registryEntities), RED) << when << ": the prefab asset";
        ASSERT_TRUE(project.openPrefabStage(PREFAB)) << when;
        PrefabStage* stage = project.getActivePrefabStage();
        ASSERT_NE(stage, nullptr) << when;
        EXPECT_EQ(meshColor(stage->sceneProject.scene, stage->sceneProject.entities), RED) << when << ": Prefab Mode";
        project.closePrefabStages(0, nullptr, 2);
        // (closing the stage dropped the asset no scene uses: read again)
        asset = project.loadPrefabAsset(PREFAB);
        ASSERT_NE(asset, nullptr) << when;
        // a change of the .material reaches no copy of it
        project.reapplyLinkedMaterialFiles();
        EXPECT_EQ(meshColor(asset->registry.get(), asset->registryEntities), RED) << when << ": after the files are read again";
        const auto baked = project.bakePrefabsForExport();
        const auto found = baked.find(fs::path(PREFAB));
        ASSERT_NE(found, baked.end()) << when;
        const std::vector<uint8_t> cooked = jasperengine::editor::cook::SceneCooker::cookPrefab(PREFAB, *found->second, project.getPrefabGuid(PREFAB));
        Scene player;
        const Entity playerRoot = player.createEntity();
        std::vector<Entity> members;
        std::string error;
        ASSERT_TRUE(CookedSceneLoader::instantiatePrefab(&player, playerRoot, std::span<const uint8_t>(cooked.data(), cooked.size()), &members, &error))
            << error;
        members.push_back(playerRoot);
        EXPECT_EQ(meshColor(&player, members), RED) << when << ": the cooked prefab";
    };

    {
        std::unique_ptr<Project> project = openProject(root);
        check(*project, "migrated");
        // a save writes the current version and keeps the key
        ASSERT_EQ(project->savePrefabToDisk(PREFAB, DegradedSavePolicy::Refuse), SaveResult::Saved);
        jasperengine::editor::test::closeProject(*project);
    }
    const YAML::Node saved = YAML::Load(readBytes(root / PREFAB));
    EXPECT_EQ(saved["version"].as<int>(), Prefab::FILE_VERSION);
    ASSERT_TRUE(saved["followMaterialFiles"]) << readBytes(root / PREFAB);
    EXPECT_FALSE(saved["followMaterialFiles"].as<bool>());

    std::unique_ptr<Project> project = openProject(root);
    check(*project, "saved");
    jasperengine::editor::test::closeProject(*project);
}

// #608: an instance member whose Mesh is overridden (its material here) writes that Mesh into the
// scene's instance block, but not the attribute flags the mesh's load scans from its geometry: a
// change of the prefab's mesh would rewrite them in every instance block of every scene saved next.
// The override still reads back.
TEST(ProjectPrefabMaterials, InstanceMeshOverrideLeavesOutScannedFlags) {
    jasperengine::editor::test::ensureEngine();
    Engine::pauseGameEvents(true);
    Engine::setAsyncLoading(false);
    jasperengine::test::TempDir dir;
    const fs::path root = dir.path() / "project";
    fs::create_directories(root / ".jasperengine");
    std::ofstream(root / "project.yaml") << "name: prefabflags\n";
    const Vector4 GREEN(0.0f, 1.0f, 0.0f, 1.0f);
    {
        std::unique_ptr<Project> project = openProject(root);
        std::string error;
        const uint32_t sceneId = project->createSceneNow("Rooms", SceneType::SCENE_3D, {}, false, UnsavedChoice::Discard, &error);
        SceneProject* sceneProject = project->getScene(sceneId);
        ASSERT_NE(sceneProject, nullptr) << error;
        Scene* scene = sceneProject->scene;
        const Entity room = scene->createEntity();
        scene->setEntityName(room, "Room");
        scene->addComponent<Transform>(room);
        sceneProject->entities.push_back(room);
        const Entity wall = scene->createEntity();
        scene->setEntityName(wall, "Wall");
        scene->addComponent<Transform>(wall);
        sceneProject->entities.push_back(wall);
        MeshComponent mesh;
        mesh.numSubmeshes = 1;
        mesh.submeshes[0].material.baseColorFactor = RED;
        scene->addComponent<MeshComponent>(wall, mesh);
        scene->addEntityChild(room, wall, false);
        CommandHandle::get(sceneId)->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, "prefabs/Room.prefab",
            Stream::encodeEntity(room, scene, project.get(), sceneProject)));
        ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, room));

        // the instance's Wall turns green (an override), with flags a load of its mesh scanned
        MeshComponent& instanceMesh = scene->getComponent<MeshComponent>(wall);
        instanceMesh.submeshes[0].material.baseColorFactor = GREEN;
        instanceMesh.submeshes[0].hasTexCoord1 = true;
        instanceMesh.submeshes[0].hasNormalMap = true;
        instanceMesh.submeshes[0].hasVertexColor4 = true;
        ASSERT_TRUE(project->recordPrefabEdit(sceneId, wall, ComponentType::MeshComponent, {"submeshes[0].material.baseColorFactor"}));
        ASSERT_TRUE(project->saveSceneNow(sceneId, "scenes/Rooms.scene", &error)) << error;
        jasperengine::editor::test::closeProject(*project);
    }

    const std::string text = readBytes(root / "scenes/Rooms.scene");
    const YAML::Node sceneFile = YAML::Load(text);
    YAML::Node overriddenMesh;
    for (const YAML::Node& entity : sceneFile["entities"]) {
        if (!entity["prefabInstance"] || !entity["prefabInstance"]["overrides"]) continue;
        for (const YAML::Node& entry : entity["prefabInstance"]["overrides"]) {
            if (entry["components"] && entry["components"]["mesh"]) overriddenMesh = entry["components"]["mesh"];
        }
    }
    ASSERT_TRUE(overriddenMesh && overriddenMesh["submeshes"] && overriddenMesh["submeshes"].size() == 1u) << text;
    const YAML::Node submesh = overriddenMesh["submeshes"][0];
    EXPECT_TRUE(submesh["material"]) << "the overridden value is written";
    for (const char* flag : {"hasTexCoord1", "hasTexCoord2", "hasNormalMap", "hasTangent", "hasVertexColor3", "hasVertexColor4",
                             "hasSkinning", "hasMorphTarget", "hasMorphNormal", "hasMorphTangent"}) {
        EXPECT_FALSE(submesh[flag]) << flag << " is scanned at load, not an override:\n" << YAML::Dump(submesh);
    }

    std::unique_ptr<Project> project = openProject(root);
    const uint32_t sceneId = project->findSceneByPath(root / "scenes/Rooms.scene");
    ASSERT_NE(sceneId, NULL_PROJECT_SCENE);
    if (!project->getScene(sceneId)->scene) {
        project->loadScene(project->getScene(sceneId)->filepath, true, false, true);
    }
    SceneProject* sceneProject = project->getScene(sceneId);
    ASSERT_NE(sceneProject->scene, nullptr);
    EXPECT_EQ(meshColor(sceneProject->scene, sceneProject->entities), GREEN) << "the override reads back";
    jasperengine::editor::test::closeProject(*project);
}

// A scene an older editor saved whose submeshes link .material files holding the same values (the
// upgrade-from-main project, tools/ci/upgrade_from_main): its copies' textures have the GUIDs the
// load resolved, the files name them by path alone. The same textures: nothing was replaced, so
// nothing is said (#568's warning is for a copy that differs), on the first open and after a save.
TEST(ProjectPrefabMaterials, AMatchingCopyIsNoReplacement) {
    jasperengine::editor::test::ensureEngine();
    Engine::pauseGameEvents(true);
    Engine::setAsyncLoading(false);
    jasperengine::test::TempDir dir;
    const fs::path root = dir.path() / "project";
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/test-projects/upgrade-from-main/project", root, fs::copy_options::recursive);
    if (!Out::memorySinkId()) Out::startLogging();
    for (const char* when : {"first open", "after its save"}) {
        const uint64_t cursor = Out::lastLogId();
        std::unique_ptr<Project> project = openProject(root);
        const uint32_t sceneId = project->findSceneByPath(root / "scenes/Level1.scene");
        ASSERT_NE(sceneId, NULL_PROJECT_SCENE) << when;
        if (!project->getScene(sceneId)->scene) {
            project->loadScene(project->getScene(sceneId)->filepath, true, false, true);
        }
        ASSERT_NE(project->getScene(sceneId)->scene, nullptr) << when;
        const std::vector<std::string> warnings = warningsSince(cursor, "held other values");
        EXPECT_TRUE(warnings.empty()) << when << ": " << (warnings.empty() ? std::string() : warnings[0]);
        std::string error;
        ASSERT_TRUE(project->saveSceneNow(sceneId, {}, &error)) << when << ": " << error;
        jasperengine::editor::test::closeProject(*project);
    }
}

// Play's Stop reads every linked .material again (reapplyLinkedMaterialFiles), for the open scenes
// that did not play too. A file that names its textures by path alone holds what the copy loaded
// with the GUIDs resolved: the same material, so nothing is replaced and no scene is marked modified
// (a game's zones were after every Stop, and each next Play saved them again: #477, item 22)
TEST(ProjectPrefabMaterials, ReadingTheFilesAgainChangesNoMatchingCopy) {
    jasperengine::editor::test::ensureEngine();
    Engine::pauseGameEvents(true);
    Engine::setAsyncLoading(false);
    jasperengine::test::TempDir dir;
    const fs::path root = dir.path() / "project";
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/test-projects/upgrade-from-main/project", root, fs::copy_options::recursive);
    std::unique_ptr<Project> project = openProject(root);
    const uint32_t sceneId = project->findSceneByPath(root / "scenes/Level1.scene");
    ASSERT_NE(sceneId, NULL_PROJECT_SCENE);
    if (!project->getScene(sceneId)->scene) {
        project->loadScene(project->getScene(sceneId)->filepath, true, false, true);
    }
    SceneProject* scene = project->getScene(sceneId);
    ASSERT_NE(scene->scene, nullptr);
    ASSERT_FALSE(project->getLinkedMaterialFiles().empty()) << "the fixture links .material files";
    scene->isModified = false;
    std::vector<Material> before;
    for (Entity entity : scene->entities) {
        if (const MeshComponent* mesh = scene->scene->findComponent<MeshComponent>(entity)) {
            for (unsigned int i = 0; i < mesh->numSubmeshes; i++) before.push_back(mesh->submeshes[i].material);
        }
    }
    project->reapplyLinkedMaterialFiles();
    EXPECT_FALSE(scene->isModified) << "files holding what the copies hold change nothing";
    std::vector<Material> after;
    for (Entity entity : scene->entities) {
        if (const MeshComponent* mesh = scene->scene->findComponent<MeshComponent>(entity)) {
            for (unsigned int i = 0; i < mesh->numSubmeshes; i++) after.push_back(mesh->submeshes[i].material);
        }
    }
    EXPECT_TRUE(before == after) << "no copy replaced";
    jasperengine::editor::test::closeProject(*project);
}

namespace prefab_materials_test {

    const char* SHARED = "materials/Shared.material";

    void writeSharedMaterial(const fs::path& root, const Vector4& color) {
        Material material;
        material.name = SHARED;
        material.baseColorFactor = color;
        material.baseColorTexture.setPath("textures/file.png");
        fs::create_directories(root / "materials");
        std::ofstream(root / SHARED, std::ios::binary) << YAML::Dump(Stream::encodeMaterial(material)) << "\n";
    }

    // a 1 x 1 PNG at each project-relative path, so the references are to files
    void writeTextures(const fs::path& root, std::initializer_list<const char*> paths) {
        static const unsigned char PNG[] = {
            0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41,
            0x54, 0x78, 0xda, 0x63, 0xfc, 0xff, 0x9f, 0xa1, 0x1e, 0x00, 0x07, 0x82, 0x02, 0x7f, 0x3d, 0xc8, 0x48, 0xef, 0x00, 0x00,
            0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
        for (const char* path : paths) {
            fs::create_directories((root / path).parent_path());
            std::ofstream(root / path, std::ios::binary).write(reinterpret_cast<const char*>(PNG), sizeof(PNG));
        }
    }

    Material readSharedMaterial(const fs::path& root) {
        Material material = Stream::decodeMaterial(YAML::Load(readBytes(root / SHARED)));
        material.name = SHARED;
        return material;
    }

    // the GameObject named `name` among `entities`, NULL_ENTITY when none
    Entity named(EntityRegistry* registry, const std::vector<Entity>& entities, const std::string& name) {
        for (Entity entity : entities) {
            if (registry->getEntityName(entity) == name) return entity;
        }
        return NULL_ENTITY;
    }

    const Material& materialOf(EntityRegistry* registry, Entity entity) {
        return registry->getComponent<MeshComponent>(entity).submeshes[0].material;
    }

}

// #978: one .material linked to sprites of different textures (and a tilemap) leaves each its own
// texture and brings the rest, at the link, its undo and redo, a change of the file read again, a
// save and reopen (no #568 warning for the textures) and in the prefab asset an instance reads; a
// sprite without a texture takes the file's, and a plain mesh takes all of the file as before.
TEST(ProjectPrefabMaterials, ASharedMaterialKeepsEachSpritesTexture) {
    jasperengine::editor::test::ensureEngine();
    Engine::pauseGameEvents(true);
    Engine::setAsyncLoading(false);
    jasperengine::test::TempDir dir;
    const fs::path root = dir.path() / "project";
    fs::create_directories(root / ".jasperengine");
    std::ofstream(root / "project.yaml") << "name: sharedsprites\n";
    writeSharedMaterial(root, RED);
    writeTextures(root, {"textures/file.png", "textures/body.png", "textures/arm.png", "textures/tiles.png", "textures/cube.png", "sheets/hero.png"});
    const char* SPRITE_PREFAB = "prefabs/Body.prefab";

    {
        std::unique_ptr<Project> project = openProject(root);
        std::string error;
        const uint32_t sceneId = project->createSceneNow("Hero", SceneType::SCENE_2D, {}, false, UnsavedChoice::Discard, &error);
        SceneProject* sceneProject = project->getScene(sceneId);
        ASSERT_NE(sceneProject, nullptr) << error;
        Scene* scene = sceneProject->scene;
        auto make = [&](const std::string& name, const std::string& texture, bool sprite, bool tilemap, const std::string& sheet = {}) {
            const Entity entity = scene->createEntity();
            scene->setEntityName(entity, name);
            scene->addComponent<Transform>(entity);
            sceneProject->entities.push_back(entity);
            MeshComponent mesh;
            mesh.numSubmeshes = 1;
            Texture& own = mesh.submeshes[0].material.baseColorTexture;
            if (!texture.empty()) own.setPath(texture);
            if (!sheet.empty()) {
                own.setMinFilter(TextureFilter::NEAREST);
                own.setMagFilter(TextureFilter::NEAREST);
            }
            scene->addComponent<MeshComponent>(entity, mesh);
            if (sprite) {
                SpriteComponent component;
                component.sheet = AssetRef(sheet);
                scene->addComponent<SpriteComponent>(entity, std::move(component));
            }
            if (tilemap) scene->addComponent<TilemapComponent>(entity, TilemapComponent());
            return entity;
        };
        const Entity body = make("Body", "textures/body.png", true, false);
        const Entity arm = make("Arm", "textures/arm.png", true, false);
        const Entity bare = make("Bare", "", true, false);
        const Entity ground = make("Ground", "textures/tiles.png", false, true);
        const Entity cube = make("Cube", "textures/cube.png", false, false);
        // a sheet sprite before its first build: its page comes from the sheet, its sampler is its own
        const Entity sheet = make("Sheet", "", true, false, "sheets/hero.png");
        const Material file = readSharedMaterial(root);
        for (Entity entity : {body, arm, bare, ground, cube, sheet}) {
            ASSERT_TRUE(CommandHandle::get(sceneId)->addCommandNoMerge(new LinkMaterialCmd(project.get(), sceneId, entity,
                ComponentType::MeshComponent, "submeshes[0].material", 0, file)));
        }
        auto expectLinked = [&](const char* when) {
            EXPECT_EQ(materialOf(scene, body).baseColorTexture.getPath(), "textures/body.png") << when;
            EXPECT_EQ(materialOf(scene, arm).baseColorTexture.getPath(), "textures/arm.png") << when;
            EXPECT_EQ(materialOf(scene, ground).baseColorTexture.getPath(), "textures/tiles.png") << when << ": a tilemap";
            EXPECT_EQ(materialOf(scene, bare).baseColorTexture.getPath(), "textures/file.png") << when << ": no texture of its own";
            EXPECT_EQ(materialOf(scene, cube).baseColorTexture.getPath(), "textures/file.png") << when << ": a mesh takes the file's";
            EXPECT_EQ(materialOf(scene, sheet).baseColorTexture.getPath(), "") << when << ": a sheet sprite's page is its sheet's";
            EXPECT_EQ(materialOf(scene, sheet).baseColorTexture.getMinFilter(), TextureFilter::NEAREST) << when;
            EXPECT_EQ(materialOf(scene, body).baseColorFactor, RED) << when << ": the rest is the file's";
            EXPECT_EQ(materialOf(scene, body).name.path, SHARED) << when;
            EXPECT_TRUE(project->isMaterialFileLinked(sceneId, body, 0)) << when;
        };
        expectLinked("linked");

        // undo of every link back to the Body's: its own material again; redo links it again
        for (int i = 0; i < 6; i++) ASSERT_TRUE(CommandHandle::get(sceneId)->undo());
        EXPECT_EQ(materialOf(scene, body).baseColorTexture.getPath(), "textures/body.png") << "undone";
        EXPECT_TRUE(materialOf(scene, body).name.empty()) << "undone";
        EXPECT_FALSE(project->isMaterialFileLinked(sceneId, body, 0)) << "undone";
        for (int i = 0; i < 6; i++) ASSERT_TRUE(CommandHandle::get(sceneId)->redo());
        expectLinked("redone");

        // the file turns blue and is read again (its hot reload, Stop): the colour follows, the textures stay
        writeSharedMaterial(root, BLUE);
        project->reapplyLinkedMaterialFiles();
        EXPECT_EQ(materialOf(scene, body).baseColorFactor, BLUE) << "read again";
        EXPECT_EQ(materialOf(scene, cube).baseColorFactor, BLUE) << "read again";
        EXPECT_EQ(materialOf(scene, body).baseColorTexture.getPath(), "textures/body.png") << "read again";
        EXPECT_EQ(materialOf(scene, arm).baseColorTexture.getPath(), "textures/arm.png") << "read again";
        EXPECT_EQ(materialOf(scene, ground).baseColorTexture.getPath(), "textures/tiles.png") << "read again";

        // a prefab of the Body: its asset (what instances, Play and the build read) keeps the Body's texture
        CommandHandle::get(sceneId)->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, SPRITE_PREFAB,
            Stream::encodeEntity(body, scene, project.get(), sceneProject)));
        ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, body));
        ASSERT_TRUE(project->saveSceneNow(sceneId, "scenes/Hero.scene", &error)) << error;
        jasperengine::editor::test::closeProject(*project);
    }

    // reopened with the file unchanged: the sprites' own textures are no replaced value (#568)
    if (!Out::memorySinkId()) Out::startLogging();
    for (const char* when : {"reopened", "reopened after the file turned green"}) {
        const bool green = std::string(when).find("green") != std::string::npos;
        const Vector4 GREEN(0.0f, 1.0f, 0.0f, 1.0f);
        if (green) writeSharedMaterial(root, GREEN);
        const uint64_t cursor = Out::lastLogId();
        std::unique_ptr<Project> project = openProject(root);
        const uint32_t sceneId = project->findSceneByPath(root / "scenes/Hero.scene");
        ASSERT_NE(sceneId, NULL_PROJECT_SCENE) << when;
        if (!project->getScene(sceneId)->scene) {
            project->loadScene(project->getScene(sceneId)->filepath, true, false, true);
        }
        SceneProject* sceneProject = project->getScene(sceneId);
        ASSERT_NE(sceneProject->scene, nullptr) << when;
        Scene* scene = sceneProject->scene;
        if (!green) {
            const std::vector<std::string> warnings = warningsSince(cursor, "held other values");
            EXPECT_TRUE(warnings.empty()) << when << ": " << (warnings.empty() ? std::string() : warnings[0]);
        }
        const Vector4 color = green ? GREEN : BLUE;
        const Entity body = named(scene, sceneProject->entities, "Body");
        const Entity arm = named(scene, sceneProject->entities, "Arm");
        const Entity bare = named(scene, sceneProject->entities, "Bare");
        const Entity ground = named(scene, sceneProject->entities, "Ground");
        const Entity cube = named(scene, sceneProject->entities, "Cube");
        const Entity sheet = named(scene, sceneProject->entities, "Sheet");
        ASSERT_TRUE(body != NULL_ENTITY && arm != NULL_ENTITY && bare != NULL_ENTITY && ground != NULL_ENTITY && cube != NULL_ENTITY &&
                    sheet != NULL_ENTITY) << when;
        EXPECT_NE(materialOf(scene, sheet).baseColorTexture.getPath(), "textures/file.png") << when << ": a sheet sprite";
        EXPECT_EQ(materialOf(scene, sheet).baseColorTexture.getMinFilter(), TextureFilter::NEAREST) << when << ": its sampler stays";
        EXPECT_EQ(materialOf(scene, body).baseColorTexture.getPath(), "textures/body.png") << when << ": the prefab instance";
        EXPECT_EQ(materialOf(scene, arm).baseColorTexture.getPath(), "textures/arm.png") << when;
        EXPECT_EQ(materialOf(scene, ground).baseColorTexture.getPath(), "textures/tiles.png") << when;
        EXPECT_EQ(materialOf(scene, bare).baseColorTexture.getPath(), "textures/file.png") << when << ": its saved copy is the file's";
        EXPECT_EQ(materialOf(scene, cube).baseColorTexture.getPath(), "textures/file.png") << when;
        EXPECT_EQ(materialOf(scene, body).baseColorFactor, color) << when;
        EXPECT_EQ(materialOf(scene, arm).baseColorFactor, color) << when;
        EXPECT_EQ(materialOf(scene, cube).baseColorFactor, color) << when;
        const Prefab* asset = project->getPrefab(fs::path(SPRITE_PREFAB));
        ASSERT_NE(asset, nullptr) << when;
        const Entity assetBody = named(asset->registry.get(), asset->registryEntities, "Body");
        ASSERT_NE(assetBody, NULL_ENTITY) << when;
        EXPECT_EQ(materialOf(asset->registry.get(), assetBody).baseColorTexture.getPath(), "textures/body.png") << when << ": the prefab asset";
        EXPECT_EQ(materialOf(asset->registry.get(), assetBody).baseColorFactor, color) << when << ": the prefab asset";
        jasperengine::editor::test::closeProject(*project);
    }
}

}  // namespace ProjectPrefabMaterialsTest_cpp
