// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A prefab file of an older version is written again in the current format the next time a
// scene using it is saved (Prefab::needsUpgrade), so a project upgraded from origin/main (prefab
// version 3) migrates once and stays migrated: tools/ci/upgrade_from_main/check.sh. A scene of an
// older format migrated, saved and read again by the next session is the scene the migration gave
// (#89: a migrated and re-saved scene was reported to render wrong).

#include "support/EditorTestSupport.h"

#include "Project.h"
#include "Scene.h"
#include "Stream.h"
#include "StreamMigrations.h"
#include "TempDir.h"
#include "command/CommandHandle.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "util/Prefab.h"

#include "yaml-cpp/yaml.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>

namespace prefab_upgrade_save_test {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;


    int fileVersion(const fs::path& path, DocumentKind kind = DocumentKind::Prefab) {
        std::ifstream in(path);
        std::stringstream text;
        text << in.rdbuf();
        return StreamMigrations::readVersion(kind, YAML::Load(text.str()));
    }

    std::string upgradeNumbers(std::initializer_list<float> values) {
        std::string text;
        char buffer[32];
        for (float value : values) {
            std::snprintf(buffer, sizeof(buffer), " %.4f", static_cast<double>(value));
            text += buffer;
        }
        return text;
    }

    // What a scene holds whatever its file spells: each GameObject by its path of names, with its
    // local transform and its camera, sorted (ids aside)
    std::vector<std::string> upgradeSceneObjects(SceneProject& sceneProject) {
        std::vector<std::string> objects;
        Scene* scene = sceneProject.scene;
        for (Entity entity : sceneProject.entities) {
            std::string path = scene->getEntityName(entity);
            const Transform* transform = scene->findComponent<Transform>(entity);
            for (Entity parent = transform ? transform->parent : NULL_ENTITY; parent != NULL_ENTITY;) {
                path = scene->getEntityName(parent) + "/" + path;
                const Transform* above = scene->findComponent<Transform>(parent);
                parent = above ? above->parent : NULL_ENTITY;
            }
            if (transform) {
                path += " t" + upgradeNumbers({transform->position.x, transform->position.y, transform->position.z,
                                               transform->rotation.w, transform->rotation.x, transform->rotation.y, transform->rotation.z,
                                               transform->scale.x, transform->scale.y, transform->scale.z});
            }
            if (const CameraComponent* camera = scene->findComponent<CameraComponent>(entity)) {
                path += " c" + std::to_string(static_cast<int>(camera->type)) +
                        upgradeNumbers({camera->yfov, camera->nearClip, camera->farClip, camera->leftClip, camera->rightClip,
                                        camera->bottomClip, camera->topClip});
            }
            objects.push_back(path);
        }
        std::sort(objects.begin(), objects.end());
        return objects;
    }

    uint32_t upgradeLoadScene(Project& project, const fs::path& relative) {
        uint32_t sceneId = project.findSceneByPath(relative);
        if (sceneId == NULL_PROJECT_SCENE || !project.getScene(sceneId)->scene) {
            project.loadScene(relative, true, sceneId == NULL_PROJECT_SCENE, true);
            sceneId = project.findSceneByPath(relative);
        }
        return sceneId;
    }

}

namespace prefab_upgrade_save_test {

using namespace prefab_upgrade_save_test;

TEST(PrefabUpgradeSave, MigratedPrefabIsWrittenInTheCurrentVersionWithItsScene) {
    ensureEngine();
    jasperengine::test::TempDir dir;
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
             fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    const fs::path enemy = dir.path() / "prefabs" / "Enemy.prefab";
    // what origin/main writes (Prefab::FILE_VERSION 3 there): migrated 3 -> current on load
    ASSERT_EQ(fileVersion(enemy), 3);
    ASSERT_GT(StreamMigrations::currentVersion(DocumentKind::Prefab), 3);

    auto project = std::make_unique<Project>();
    project->setSkipProjectLock(true);
    ASSERT_TRUE(project->loadProject(dir.path(), false));
    uint32_t sceneId = 0;
    for (SceneProject& candidate : project->getScenes()) {
        if (candidate.filepath.filename() == "Main Scene.scene") sceneId = candidate.id;
    }
    ASSERT_NE(sceneId, 0u);
    if (!project->getScene(sceneId)->scene) project->loadScene(project->getScene(sceneId)->filepath, true, false, true);
    ASSERT_NE(project->getScene(sceneId)->scene, nullptr);

    const Prefab* loaded = project->getPrefab(fs::path("prefabs/Enemy.prefab"));
    ASSERT_NE(loaded, nullptr);
    EXPECT_TRUE(loaded->needsUpgrade) << "a prefab read from an older version is due to be written again";

    std::string error;
    ASSERT_TRUE(project->saveSceneNow(sceneId, {}, &error)) << error;
    EXPECT_EQ(fileVersion(enemy), StreamMigrations::currentVersion(DocumentKind::Prefab))
        << "saving a scene that uses the prefab writes it in the current version";

    for (SceneProject& open : project->getScenes()) CommandHandle::remove(open.id);
    project->releaseScenes();
}

// #89: open an old scene (migrated in memory), save it, open the project again: the scene read back
// is the one the migration gave, GameObject for GameObject (transforms, cameras, prefab instances),
// and its file encodes the same again
TEST(PrefabUpgradeSave, MigratedSceneReadsBackAsMigrated) {
    ensureEngine();
    struct UpgradeCase {
        const char* project;
        const char* scene;
        const char* copyFrom;   // a scene of another fixture copied into the project first
    };
    const UpgradeCase cases[] = {
        {"prefab-runtime", "Main Scene.scene", nullptr},   // prefab instances (nested), prefabs at version 3
        {"shadows", "Legacy.scene", nullptr},              // shadow settings of format 0
        {"shadows", "Particles.scene", "particles/legacy/Legacy.scene"},   // a camera, old particle systems
    };
    for (const UpgradeCase& upgrade : cases) {
        SCOPED_TRACE(std::string(upgrade.project) + "/" + upgrade.scene);
        jasperengine::test::TempDir dir;
        const fs::path repo = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures";
        fs::copy(repo / upgrade.project, dir.path(), fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        const fs::path relative = upgrade.scene;
        if (upgrade.copyFrom) fs::copy_file(repo / upgrade.copyFrom, dir.path() / relative, fs::copy_options::overwrite_existing);
        ASSERT_LT(fileVersion(dir.path() / relative, DocumentKind::Scene), StreamMigrations::currentVersion(DocumentKind::Scene));

        std::vector<std::string> migrated;
        std::string written;
        {
            auto project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            const uint32_t sceneId = upgradeLoadScene(*project, relative);
            ASSERT_NE(project->getScene(sceneId), nullptr);
            ASSERT_NE(project->getScene(sceneId)->scene, nullptr);
            migrated = upgradeSceneObjects(*project->getScene(sceneId));
            ASSERT_FALSE(migrated.empty());
            std::string error;
            ASSERT_TRUE(project->saveSceneNow(sceneId, {}, &error)) << error;
            written = YAML::Dump(Stream::encodeSceneProject(project.get(), project->getScene(sceneId)));
            closeProject(*project);
        }
        EXPECT_EQ(fileVersion(dir.path() / relative, DocumentKind::Scene), StreamMigrations::currentVersion(DocumentKind::Scene));

        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        ASSERT_TRUE(project->loadProject(dir.path(), false));
        const uint32_t sceneId = upgradeLoadScene(*project, relative);
        ASSERT_NE(project->getScene(sceneId), nullptr);
        ASSERT_NE(project->getScene(sceneId)->scene, nullptr);
        EXPECT_EQ(upgradeSceneObjects(*project->getScene(sceneId)), migrated) << "the saved scene reads back as the migrated one";
        EXPECT_EQ(YAML::Dump(Stream::encodeSceneProject(project.get(), project->getScene(sceneId))), written)
            << "and encodes as it was written";
        closeProject(*project);
    }
}

}  // namespace prefab_upgrade_save_test
