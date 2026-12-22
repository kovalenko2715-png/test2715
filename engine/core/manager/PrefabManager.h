// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef PREFABMANAGER_H
#define PREFABMANAGER_H

#include "Export.h"
#include "Entity.h"
#include <string>
#include <functional>
#include <unordered_map>
#include <vector>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace jasperengine {

    class Scene;

    // The prefabs of the game: each one registered by its asset GUID with its name (the project
    // relative path without extension, "enemies/EnemyShip") and a factory. A game registers the
    // prefabs its game.json lists, in that order (by path), the editor's Play the same list.
    //
    // A prefab's id is a handle of the running game, not its identity: registration hands out
    // 1, 2, 3, ... in registration order, a later registration (content mounted while the game
    // runs) gets the next one, and registering a GUID again replaces the prefab's name and factory
    // and keeps its handle. Handles live until clearAll, which ends the game.
    //
    // A factory receives (Scene*, Entity root) and builds the prefab on that bare root: the
    // root becomes the prefab's root GameObject (name, state, components, children). It
    // returns true on success; on failure what it created is rolled back.
    //
    // Scripts do not call the factories: they instantiate with GameObject::instantiate
    // (Lua GameObject.instantiate), which uses PrefabManager::instantiate and runs the
    // scripts of the new GameObjects.
    class JASPERENGINE_API PrefabManager {
    private:
        struct PrefabEntry {
            uint32_t id;
            std::string name;
            std::string guid;
            std::function<bool(Scene*, Entity)> factory;
        };

        static std::vector<PrefabEntry> entries;
        static std::unordered_map<uint32_t, size_t> byId;
        static std::unordered_map<std::string, size_t> byName;
        static std::unordered_map<std::string, size_t> byGuid;
        static uint32_t revision;
        static uint32_t nextHandle;

        static const PrefabEntry* findEntry(uint32_t id);
        static void rebuildIndex();

    public:
        // Registers the prefab of `guid` and returns its handle: a new one for a GUID not
        // registered, the one it has for a GUID registered before (its name and factory replaced).
        // A prefab without a GUID (one made in code) is known by its name. The factory must return
        // true on success; void-returning callables are accepted and treated as always-successful.
        static uint32_t registerPrefab(const std::string& guid, const std::string& name, std::function<bool(Scene*, Entity)> factory);
        static uint32_t registerPrefab(const std::string& name, std::function<bool(Scene*, Entity)> factory);

        template<typename Factory>
        static auto registerPrefab(const std::string& guid, const std::string& name, Factory&& factory)
            -> std::enable_if_t<std::is_invocable_v<Factory&, Scene*, Entity> &&
                                !std::is_same_v<std::decay_t<Factory>, std::function<bool(Scene*, Entity)>>, uint32_t>
        {
            using Result = std::invoke_result_t<Factory&, Scene*, Entity>;
            if constexpr (std::is_void_v<Result>) {
                return registerPrefab(guid, name, std::function<bool(Scene*, Entity)>(
                    [factory = std::forward<Factory>(factory)](Scene* scene, Entity root) mutable -> bool {
                        factory(scene, root);
                        return true;
                    }));
            } else {
                return registerPrefab(guid, name, std::function<bool(Scene*, Entity)>(
                    [factory = std::forward<Factory>(factory)](Scene* scene, Entity root) mutable -> bool {
                        return static_cast<bool>(factory(scene, root));
                    }));
            }
        }

        template<typename Factory>
        static auto registerPrefab(const std::string& name, Factory&& factory)
            -> std::enable_if_t<std::is_invocable_v<Factory&, Scene*, Entity> &&
                                !std::is_same_v<std::decay_t<Factory>, std::function<bool(Scene*, Entity)>>, uint32_t>
        {
            return registerPrefab(std::string(), name, std::forward<Factory>(factory));
        }

        // The id of a prefab by GUID, by name ("enemies/EnemyShip"), by path with extension
        // ("enemies/EnemyShip.prefab"), assets-relative or project-relative ("assets/enemies/...":
        // either finds it) or by file name ("EnemyShip") when only one prefab has it; 0 when there
        // is none
        static uint32_t findPrefab(const std::string& nameOrGuid);
        static uint32_t findPrefabByGuid(const std::string& guid);

        // Builds the prefab on a new root GameObject of `scene`, at the prefab root's own
        // placement, at the top of the hierarchy. Scripts are not started: see
        // GameObject::instantiate. NULL_ENTITY on failure (logged).
        static Entity instantiate(uint32_t id, Scene* scene);

        static bool hasPrefab(uint32_t id);
        static uint32_t getPrefabId(const std::string& name);
        static std::string getPrefabName(uint32_t id);
        static std::string getPrefabGuid(uint32_t id);
        static std::vector<std::string> getPrefabNames();
        static int getPrefabCount();

        // Changes on every register/clear, so cached lookups (PrefabAsset) know to look again
        static uint32_t getRevision();

        // Forgets every prefab and starts the handles from 1 again (the game ended)
        static void clearAll();
    };

} // namespace jasperengine

#endif // PREFABMANAGER_H
