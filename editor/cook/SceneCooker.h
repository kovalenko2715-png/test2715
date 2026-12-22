// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The cooked scenes (.jscn) and prefabs (.jpfb) every build loads (docs/specs/S30-shipping.md R3,
// D2; S98 D1): the GameObjects, components and settings of the scenes as the editor holds them,
// written through the runtime field tables (engine/core/serialization/RuntimeFields.h). Prefab instances in a scene are cooked as their
// GameObjects are in the editor (overrides applied, removed members gone): the player builds no
// instance at load, it reads the result.

#include "manager/SceneManager.h"
#include "ecs/Entity.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <set>
#include <vector>

namespace jasperengine {
    class Scene;
    class EntityRegistry;
    namespace cook {
        struct WriteContext;
    }
}

namespace jasperengine::editor {
    class Project;
    struct SceneProject;

    // A prefab as its instances are, for a build: one instance of it made by the editor's import
    // in a scratch scene (its nested prefabs at any depth, what it overrides of them, the
    // GameObjects it adds to them, references into them resolved), so the cooked prefab makes
    // exactly what the editor shows (editor/project/PREFABS.md 17)
    struct BakedPrefab {
        std::shared_ptr<Scene> scene;
        Entity root = NULL_ENTITY;
        // The GameObjects in member order: the prefab's own (registry order, its root left out),
        // then, for each of them that is a nested prefab root, that prefab's slots, recursively;
        // NULL_ENTITY where a layer removed the GameObject (the slot is kept so a scene's member
        // indices do not move)
        std::vector<Entity> slots;
    };
}

namespace jasperengine::editor::cook {

    struct CookedFileBytes {
        std::string relativePath;      // "scenes/3.jscn", "prefabs/<guid>.jpfb", "assets/je-default-sky/..."
        std::vector<uint8_t> bytes;
    };

    // A cooked prefab, known by its GUID (content-bundles R12): every build of the project names it
    // alike, whatever else the build holds
    struct CookedPrefabInfo {
        std::string guid;
        std::string name;              // its path without the extension (what Lua names it by)
        std::string file;              // "prefabs/<guid>.jpfb"
    };

    class SceneCooker {
    public:
        // One scene: its GameObjects in the scene's order, the
        // camera (a system entity when it is none of them), the scene settings and the files
        // preloadScene() loads
        static std::vector<uint8_t> cookScene(Scene* scene, uint32_t sceneId, const std::vector<Entity>& entities, Entity camera,
                                              const SceneResources& resources);
        // A baked prefab as the editor instantiates it (root, slots, components, hierarchy)
        static std::vector<uint8_t> cookPrefab(const std::filesystem::path& prefabPath, const BakedPrefab& baked,
                                               const std::string& guid);

        // Every scene of the project that is loaded (the export loads them all first) and every
        // prefab of the build; on the main thread, while the scenes are loaded
        // `scenes`: only these project scenes (a Build Profile's Scene List); null: every one.
        // `prefabGuids`: only these prefabs (the bundles a build ships, content-bundles R8); null: every one
        static bool cookProject(Project* project, std::vector<CookedFileBytes>& files, std::vector<CookedPrefabInfo>& prefabs,
                                std::string& error, const std::set<uint32_t>* scenes = nullptr,
                                const std::set<std::string>* prefabGuids = nullptr);
        // The build's prefabs alone (cookProject's second half), in path order (the order a game
        // registers them in); true when one draws the default sky. `baked`: the bakes made already
        // (the cook pass's), any other prefab of the build loaded and baked here
        static bool cookPrefabs(Project* project, std::vector<CookedFileBytes>& files, std::vector<CookedPrefabInfo>& prefabs,
                                const std::set<std::string>* prefabGuids = nullptr,
                                const std::map<std::filesystem::path, std::shared_ptr<BakedPrefab>>* baked = nullptr);

        // The default sky's six images (a new 3D scene's Skybox, held in memory by the editor) as
        // the files a prebuilt build ships under assets/ ("assets/je-default-sky/..."): a cooked
        // default-sky Skybox names them, as a player reads only files
        static std::vector<CookedFileBytes> defaultSkyFiles();

        // one component's write context (the flags the scene codec and the exported code look at)
        static void describe(const EntityRegistry* registry, Entity entity, ::jasperengine::cook::WriteContext& ctx);
    };

}
