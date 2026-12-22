// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef ENTITYHANDLE_H
#define ENTITYHANDLE_H

#include "Scene.h"
#include "Entity.h"
#include <cstddef>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <utility>

struct lua_State;

namespace jasperengine{
    // A subclass that declares a destructor or copy operations has no implicit move: it must
    // declare its moves too (= default when it adds no state), else a "move" of it is a copy,
    // which never owns the entity, and the moved-from wrapper takes the entity along.
    class JASPERENGINE_API EntityHandle{

    private:
        static size_t moveRecordCount;

    protected:
        Entity entity;
        Scene* scene;

        bool entityOwned;
        // The scene's lifetime (Scene::getLifetime), owning handle or not: a Lua script can keep a
        // handle (a module table holding a GameObject) after its scene was deleted, and `scene` is
        // then dangling. Copies and moves keep it, as they keep `scene`
        std::weak_ptr<char> sceneLifetime;
        // The scene's unload count when the handle was bound or copied (Scene::getUnloadCount): to
        // a script the handle is stale once the scene was unloaded, though the Scene may still be
        // alive (hasLoadedScene)
        uint32_t sceneUnloads = 0;

        // Owns an entity that is still there: its scene was not deleted (a Lua handle can
        // outlive it) and did not destroy it (GameObject.destroy). Only then may the
        // handle's destructor touch the scene.
        bool ownsLiveEntity() const;

        // what a copy or a move records in sceneUnloads (see the .cpp)
        uint32_t unloadsForCopy() const;

    public:
        EntityHandle(Scene* scene);
        EntityHandle(Scene* scene, Entity entity);
        virtual ~EntityHandle();

        EntityHandle(const EntityHandle& rhs);
        EntityHandle& operator=(const EntityHandle& rhs);

        EntityHandle(EntityHandle&& rhs) noexcept;
        EntityHandle& operator=(EntityHandle&& rhs) noexcept;

        // Null once the scene was deleted
        Scene* getScene() const;
        Entity getEntity() const;

        // False once the handle's scene was deleted: nothing may touch `scene` then
        bool hasLiveScene() const;

        // What a script sees (Lua's `exists` and `scene`, the refusal of luabridgeRefuseSelf): also
        // false / null once the scene was unloaded (a handle kept across a scene load) while its
        // Scene lives on, as the editor's Play keeps a replaced scene until Stop and plays its own
        // scene again after it. The editor's own handles into that scene (its camera, gizmos)
        // keep using hasLiveScene, getScene and exists
        bool hasLoadedScene() const;
        Scene* getLoadedScene() const;
        bool existsInLoadedScene() const;

        // False for an empty handle, a destroyed GameObject (Unity's null) or one of a deleted
        // scene: what GameObject::instantiate returns when the copy's init destroyed it at once
        bool exists() const;
        explicit operator bool() const;

        void setName(const std::string& name);
        std::string getName() const;

        // Unity GameObject.SetActive / activeSelf / activeInHierarchy
        void setActive(bool active);
        bool isActive() const;
        bool isActiveInHierarchy() const;

        // Unity GameObject.tag / CompareTag: a tag missing from the project's Tags and
        // Layers logs "Tag: X is not defined." (setTag leaves the tag unchanged)
        void setTag(const std::string& tag);
        std::string getTag() const;
        bool compareTag(const std::string& tag) const;

        // 0..31; out of range logs an error and leaves the layer unchanged
        void setLayer(int layer);
        int getLayer() const;

        bool isEntityOwned() const;
        void setEntityOwned(bool entityOwned);

        // Engine-internal: the GameObject moved to another scene (persistence, ObjectManager::
        // moveToScene), this handle follows it (an owning handle watches the new scene)
        void rebind(Scene* scene, Entity entity);

        // ---- move records (#1082): a handle made before ObjectManager::moveToScene (a Lua wrapper
        // kept in a table, a closure, another script) finds where its GameObject went. It looks only
        // when it is read and its GameObject may have left (luabridgeRefuseSelf, luabridgeFollowObject):
        // with no record nothing is looked up.

        // ObjectManager::moveToScene: each moved GameObject of `from` (old id -> new id in `to`);
        // records that led into one of them lead on to `to` (a chain collapses)
        static void recordMove(Scene* from, Scene* to, const std::unordered_map<Entity, Entity>& moved);
        // Drops the records whose destination GameObject was destroyed or whose destination scene
        // was unloaded or deleted (a destroy pass, every move)
        static void sweepMoves();
        // The scene goes away (ObjectManager::forgetScene): records leading into it go. Records out
        // of it stay while their destination lives: the handles a script kept of the GameObjects
        // DontDestroyOnLoad took from a level still find them after the level's unload
        static void forgetMovesInto(Scene* scene);
        static void clearMoves();
        // GameObjects with a record (tests, diagnostics)
        static size_t getMoveRecordCount();
        static bool hasMoveRecords() { return moveRecordCount != 0; }
        // This handle's GameObject moved: the handle now names it in its new scene. False when it
        // has no live record
        bool followMove();

        template <typename T>
        void addComponent() {
            scene->addComponent<T>(entity);
        }

        template <typename T>
        void addComponent(const T& component) {
            scene->addComponent<T>(entity, component);
        }

        template <typename T>
        void addComponent(T&& component) {
            using Component = std::remove_cv_t<std::remove_reference_t<T>>;
            scene->addComponent<Component>(entity, std::forward<T>(component));
        }
    
        template <typename T>
        void removeComponent() {
            scene->removeComponent<T>(entity);
        }
    
        template<typename T>
    	T& getComponent() const {
    		return scene->getComponent<T>(entity);
    	}

        // A change made through the wrapper: the setters that set a needUpdate flag stamp
        // the component changed (Changed<T>, EntityRegistry::markChanged)
        template <typename T>
        void markChanged() const {
            scene->markChanged<T>(entity);
        }

    };

    // The object of a Lua member call (engine/libs/luabridge3/PATCHES.md, change 9): a handle whose
    // scene was deleted or whose GameObject was destroyed is refused with a Lua error naming why,
    // before the call touches the scene. Declared beside the class so every source binding a
    // handle class sees it. Pushes the message and returns true to refuse
    JASPERENGINE_API bool luabridgeRefuseSelf(lua_State* L, const EntityHandle* handle);

    // A handle as an argument of a bound call or a property's value (PATCHES.md, change 11): one a
    // script kept past its scene's unload or deletion is refused (its message, else null), so it
    // never enters C++ to be copied (a copy is stamped live: unloadsForCopy). A destroyed
    // GameObject of a loaded scene still passes (GameObject.destroy of it does nothing)
    JASPERENGINE_API const char* luabridgeRefuseArgument(const EntityHandle* handle);

    // A handle read as an argument or by an engine read (PATCHES.md, change 13), before it is copied:
    // one of a GameObject that moved to another scene follows it. One branch while nothing moved
    inline void luabridgeFollowObject(EntityHandle* handle){
        if (EntityHandle::hasMoveRecords())
            handle->followMove();
    }
}

#endif //ENTITYHANDLE_H
