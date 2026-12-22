// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScriptRuntime.h"
#include "dialogue/DialogueSwitch.h"
#if JASPERENGINE_DIALOGUE_ENABLED
#include "object/DialogueRunner.h"
#endif
#include "ScriptMessages.h"
#include "LuaBinding.h"
#include "ScriptScheduler.h"
#include "LuaReload.h"
#include "Engine.h"
#include "util/SubscriptionOwnerIndex.h"
#include "Scene.h"
#include "Log.h"
#include "object/EntityHandle.h"
#include "manager/ObjectManager.h"
#include "manager/SceneManager.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "subsystem/PhysicsSystem.h"

#include "lua.hpp"

#include <algorithm>
#include <cstring>
#include <set>
#include <string>

using namespace jasperengine;

namespace {

    // Never destroyed (as the live-scene registry): a game's global Scene, made before this
    // file's statics, is destroyed by the exit handlers after they would have been, and its
    // destructor forgets it here (forgetScene)

    // every instance the runtime knows, by its instance (Lua ref or C++ object)
    std::unordered_map<const void*, ScriptState>& runtimeStates() {
        static auto* value = new std::unordered_map<const void*, ScriptState>();
        return *value;
    }

    // scripts waiting for their start, in the order they were enabled: found again by instance
    // (scripts can be reordered, GameObjects destroyed meanwhile)
    std::vector<const void*>& runtimeStartQueue() {
        static auto* value = new std::vector<const void*>();
        return *value;
    }

    // awakened and not unloaded, in start order
    std::vector<Scene*>& runtimeStartedScenes() {
        static auto* value = new std::vector<Scene*>();
        return *value;
    }

    // scenes awakening now (a script's init can start another scene)
    int awakeningScenes = 0;

    // Lua instances whose start ran, to check once their start coroutine ended, from the next
    // frame's flushStarts on (a registration later in that frame is not a missing one): a method
    // named like an engine event but never registered is never called by the engine (owner
    // decision 2026-12-08)
    struct EventCheck {
        const void* instance = nullptr;
        uint64_t generation = 0;
        TaskId start = 0;
    };
    std::vector<EventCheck> eventChecks;
    // "<script path>#<method>" told this Play (quitAll ends a Play)
    std::set<std::string> unregisteredWarned;

    bool isStarted(Scene* scene) {
        return scene && std::find(runtimeStartedScenes().begin(), runtimeStartedScenes().end(), scene) != runtimeStartedScenes().end();
    }

    ScriptComponent* scriptsOf(Scene* scene, Entity entity) {
        return scene->isEntityCreated(entity) ? scene->findComponent<ScriptComponent>(entity) : nullptr;
    }

    ScriptEntry* entryAt(Scene* scene, Entity entity, size_t index) {
        ScriptComponent* scripts = scriptsOf(scene, entity);
        return scripts && index < scripts->scripts.size() ? &scripts->scripts[index] : nullptr;
    }

    // the state of the entry's instance (made when first needed), null without an instance
    ScriptState* stateOf(Scene* scene, Entity entity, const ScriptEntry& entry) {
        if (!entry.instance) {
            return nullptr;
        }
        ScriptState& state = runtimeStates()[entry.instance];
        state.scene = scene;
        state.entity = entity;
        state.lua = entry.type == ScriptType::LUA;
        return &state;
    }

    // The GameObjects of the scene that have scripts, in hierarchy pre-order
    std::vector<Entity> scriptedOrder(Scene* scene) {
        std::vector<Entity> order;
        if (scene->getComponentArray<ScriptComponent>()->size() == 0) {
            return order;
        }
        for (Entity entity : scene->getHierarchyOrder()) {
            if (scene->findComponent<ScriptComponent>(entity)) {
                order.push_back(entity);
            }
        }
        return order;
    }

    // Every index of the GameObject's scripts, the component read again after each call
    template<typename Fn>
    void forEachScript(Scene* scene, Entity entity, Fn&& fn) {
        for (size_t i = 0;; i++) {
            ScriptEntry* entry = entryAt(scene, entity, i);
            if (!entry) {
                return;
            }
            fn(*entry, i);
        }
    }

    // What the script's event subscriptions belong to (LuaBinding::luaRegisterEventImpl: the
    // Lua table; a C++ script's macros: the instance)
    uint64_t eventOwnerOf(const ScriptEntry& entry) {
        if (entry.type != ScriptType::LUA) {
            return ownerKeyOf(entry.cppScript);
        }
        lua_State* L = LuaBinding::getLuaState();
        if (!L || !entry.instance) {
            return 0;
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, static_cast<int>(reinterpret_cast<intptr_t>(entry.instance)));
        const uint64_t owner = ownerKeyOf(lua_topointer(L, -1));
        lua_pop(L, 1);
        return owner;
    }

    // Lua `start` runs as an engine coroutine (it may Coroutine.wait); false when the script
    // has no Lua start (C++ scripts go through call)
    bool startLuaCoroutine(Scene* scene, Entity entity, size_t index, TaskId* started = nullptr) {
        // A private UI preview runs a bounded, non-yielding start on the guarded Lua state.
        if (LuaBinding::isPreviewContext()) return false;
        ScriptComponent* scripts = scene->findComponent<ScriptComponent>(entity);
        if (!scripts || index >= scripts->scripts.size()) {
            return false;
        }
        const ScriptEntry& entry = scripts->scripts[index];
        lua_State* L = LuaBinding::getLuaState();
        if (entry.type != ScriptType::LUA || !entry.instance || !L) {
            return false;
        }
        const int top = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, static_cast<int>(reinterpret_cast<intptr_t>(entry.instance)));
        LuaBinding::protectedGetField(L, -1, "start");
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, top + 1);   // self
            // errors are logged as coroutine errors (with the coroutine's traceback)
            const TaskId id = ScriptScheduler::startCoroutine(L, top + 1, top + 2, 1, "start");
            if (started) *started = id;
        }
        lua_settop(L, top);
        return true;
    }

    // The coroutines and timers of the scripts of these GameObjects end (destroy, unload),
    // after onDisable and before onDestroy, as Unity stops them
    void cancelScheduled(Scene* scene, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            ScriptComponent* scripts = scene->isEntityCreated(entity) ? scene->findComponent<ScriptComponent>(entity) : nullptr;
            for (size_t i = 0; scripts && i < scripts->scripts.size(); i++) {
                const ScriptEntry& entry = scripts->scripts[i];
                const void* owner = entry.type == ScriptType::LUA ? entry.instance : static_cast<const void*>(entry.cppScript);
                if (owner) {
                    ScriptScheduler::cancelOwner(owner);
                }
                // a __close may have changed the component
                scripts = scene->isEntityCreated(entity) ? scene->findComponent<ScriptComponent>(entity) : nullptr;
            }
        }
    }

    bool call(Scene* scene, Entity entity, size_t index, ScriptMessage m) {
        return ScriptMessages::invoke(scene, entity, index, m, nullptr, [m](ScriptBase& script) {
            switch (m) {
                case ScriptMessage::Init: script.init(); break;
                case ScriptMessage::Start: script.start(); break;
                case ScriptMessage::Enable: script.onEnable(); break;
                case ScriptMessage::Disable: script.onDisable(); break;
                case ScriptMessage::Destroy: script.onDestroy(); break;
                case ScriptMessage::ApplicationQuit: script.onApplicationQuit(); break;
                default: break;
            }
        });
    }

    void queueStart(const void* instance, ScriptState& state) {
        if (state.started || state.startQueued) {
            return;
        }
        state.startQueued = true;
        runtimeStartQueue().push_back(instance);
    }

    bool wantsEnabled(Scene* scene, Entity entity, const ScriptEntry& entry, const ScriptState& state) {
        return state.initialized && !state.destroyed && !state.destroying && entry.enabled &&
               isStarted(scene) && scene->isEntityActiveInHierarchy(entity);
    }

    // The latch, the only place onEnable / onDisable are called. The flag changes before the
    // call, so what the callback changes (disabling itself in onEnable, deactivating its parent
    // in onDisable) gives the matching call afterwards and never a second one.
    void refreshAt(Scene* scene, Entity entity, size_t index) {
        ScriptEntry* entry = entryAt(scene, entity, index);
        ScriptState* state = entry ? stateOf(scene, entity, *entry) : nullptr;
        if (!state) {
            return;
        }
        const bool want = wantsEnabled(scene, entity, *entry, *state);
        ScriptMessage message = ScriptMessage::Count;
        if (want && !state->enabledLatch) {
            state->enabledLatch = true;
            queueStart(entry->instance, *state);
            message = ScriptMessage::Enable;
        } else if (!want && state->enabledLatch) {
            state->enabledLatch = false;
            message = ScriptMessage::Disable;
        }
        // self.enabled / self.isActiveAndEnabled as the callback should see them
        LuaBinding::syncScriptMembers(scene, entity, *entry, entry->enabled && !state->destroyed &&
                                      scene->isEntityActiveInHierarchy(entity));
        if (message != ScriptMessage::Count) {
            call(scene, entity, index, message);
        }
    }

    void refreshAll(Scene* scene, Entity entity) {
        forEachScript(scene, entity, [&](ScriptEntry&, size_t index) {
            refreshAt(scene, entity, index);
        });
    }

    // init of the entries not initialized yet, while the GameObject is active in hierarchy (a
    // script's init may deactivate it: the scripts after it wait for its activation, as Unity)
    void initAll(Scene* scene, Entity entity) {
        forEachScript(scene, entity, [&](ScriptEntry& entry, size_t index) {
            ScriptState* state = stateOf(scene, entity, entry);
            if (!state || state->initialized || state->destroyed || state->destroying) {
                return;
            }
            if (!scene->isEntityActiveInHierarchy(entity)) {
                return;
            }
            // first: a nested activation (the script activates something that activates this)
            // does not init it twice
            state->initialized = true;
            state->viewChangesAtInit = Engine::getViewChangeCount();
            call(scene, entity, index, ScriptMessage::Init);
        });
    }

    void awake(Scene* scene, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            initAll(scene, entity);
        }
        for (Entity entity : entities) {
            refreshAll(scene, entity);
        }
    }

    void markDestroying(Scene* scene, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            if (ScriptComponent* scripts = scriptsOf(scene, entity)) {
                for (ScriptEntry& entry : scripts->scripts) {
                    if (ScriptState* state = stateOf(scene, entity, entry)) {
                        state->destroying = true;
                    }
                }
            }
        }
    }

    // Unity: onDisable first (all of them), then onDestroy, only for what was initialized
    void disableAll(Scene* scene, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            refreshAll(scene, entity);
        }
    }

    void destroyAll(Scene* scene, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            forEachScript(scene, entity, [&](ScriptEntry& entry, size_t index) {
                ScriptState* state = stateOf(scene, entity, entry);
                if (!state || state->destroyed) {
                    return;
                }
                state->destroying = true;
                state->destroyed = true;
                state->startQueued = false;
                LuaBinding::syncScriptMembers(scene, entity, entry, false);
                if (state->initialized) {
                    call(scene, entity, index, ScriptMessage::Destroy);
                }
            });
            if (scene->isEntityCreated(entity)) {
                ScriptMessages::notifyReceiversChanged(scene, entity);
            }
        }
    }

    // The functions of a Lua instance named like an engine event (Engine.<name>, what
    // RegisterEngineEvent takes) that it did not register: the instance's table and its classes
    // (__index tables), each name once. The scan's one place: a rule that skips a function goes here
    std::vector<std::string> unregisteredEngineEvents(lua_State* L, int self) {
        self = lua_absindex(L, self);
        std::vector<std::string> names;
        lua_pushvalue(L, self);
        for (int depth = 0; depth < 8 && lua_istable(L, -1); depth++) {
            const int table = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, table) != 0) {
                if (lua_type(L, -2) == LUA_TSTRING && lua_isfunction(L, -1)) {
                    const char* key = lua_tostring(L, -2);
                    // onBack is skipped (#1140): one subscriber takes Back, so a script's onBack is
                    // routinely a method that subscriber calls, and registering it in every
                    // script is not the design (html-ui.md "Back and menus")
                    if (key[0] == 'o' && key[1] == 'n' && std::strcmp(key, "onBack") != 0 && std::find(names.begin(), names.end(), key) == names.end()) {
                        names.push_back(key);
                    }
                }
                lua_pop(L, 1);
            }
            // the class: the metatable's __index when it is a table; an instance whose class
            // inherits (LuaBinding::luaInstanceIndex, its metatable has __members) has a closure
            // there whose first upvalue is the class
            if (!lua_getmetatable(L, table)) {
                break;
            }
            lua_pushstring(L, "__index");
            lua_rawget(L, -2);
            if (lua_iscfunction(L, -1)) {
                lua_pushstring(L, "__members");
                lua_rawget(L, -3);
                const bool instanceIndex = lua_istable(L, -1);
                lua_pop(L, 1);
                if (!instanceIndex || !lua_getupvalue(L, -1, 1)) {
                    lua_pushnil(L);
                }
                lua_remove(L, -2);
            }
            lua_remove(L, -2);
            lua_remove(L, table);
        }
        lua_pop(L, 1);
        if (names.empty()) {
            return names;
        }
        std::vector<std::string> unregistered;
        const std::vector<lua_reload::Registration> registered = lua_reload::registrations(L, self);
        lua_getglobal(L, "Engine");
        const int engine = lua_gettop(L);
        for (const std::string& name : names) {
            bool isEvent = false;
            if (lua_istable(L, engine)) {
                // an engine event is a userdata (a function is not one)
                isEvent = LuaBinding::protectedGetField(L, engine, name.c_str()) && lua_isuserdata(L, -1);
                lua_pop(L, 1);
            }
            const bool done = std::any_of(registered.begin(), registered.end(),
                                          [&](const lua_reload::Registration& r) { return r.method == name; });
            if (isEvent && !done) {
                unregistered.push_back(name);
            }
        }
        lua_pop(L, 1);
        return unregistered;
    }

    // The checks whose start has ended; a script class says it once per Play and method. A
    // registration by a base class's init counts: registrations are recorded on the instance
    // (self), whoever's code made them
    void runEventChecks() {
        lua_State* L = LuaBinding::getLuaState();
        if (eventChecks.empty() || !L) {
            return;
        }
        std::vector<EventCheck> due;
        due.swap(eventChecks);
        for (const EventCheck& check : due) {
            auto found = runtimeStates().find(check.instance);
            if (found == runtimeStates().end() || found->second.destroyed) {
                continue;
            }
            if (check.start != 0 && !ScriptCoroutine(check.start).isDone()) {
                // start still waits (Coroutine.wait): it may register when it resumes
                eventChecks.push_back(check);
                continue;
            }
            const ScriptState& state = found->second;
            ScriptEntry* entry = ScriptRuntime::findEntry(state.scene, state.entity, check.instance);
            if (!entry || entry->type != ScriptType::LUA || entry->instanceGeneration != check.generation) {
                continue;
            }
            const std::string script = entry->path.path.empty() ? entry->className : entry->path.path;
            const int top = lua_gettop(L);
            lua_rawgeti(L, LUA_REGISTRYINDEX, static_cast<int>(reinterpret_cast<intptr_t>(check.instance)));
            if (lua_istable(L, -1)) {
                for (const std::string& name : unregisteredEngineEvents(L, -1)) {
                    if (!unregisteredWarned.insert(script + "#" + name).second) {
                        continue;
                    }
                    // Info, not a warning: a handler a manager calls by hand is legitimate, and a
                    // console counting warnings (--strict, CI) must stay clean
                    Log::print("Script '%s' defines %s, the name of the Engine event Engine.%s, but never registers it: "
                               "the engine never calls it. Register it in init with RegisterEngineEvent(self, \"%s\"), "
                               "or rename it if it is a method of its own",
                               script.c_str(), name.c_str(), name.c_str(), name.c_str());
                }
            }
            lua_settop(L, top);
        }
    }

    void dropQueuedStarts(Scene* scene) {
        runtimeStartQueue().erase(std::remove_if(runtimeStartQueue().begin(), runtimeStartQueue().end(), [scene](const void* instance) {
            auto state = runtimeStates().find(instance);
            if (state == runtimeStates().end() || state->second.scene != scene) {
                return false;
            }
            state->second.startQueued = false;
            return true;
        }), runtimeStartQueue().end());
    }

}

const ScriptState* ScriptRuntime::getState(const void* instance) {
    auto state = instance ? runtimeStates().find(instance) : runtimeStates().end();
    return state != runtimeStates().end() ? &state->second : nullptr;
}

void ScriptRuntime::forgetInstance(const void* instance) {
    if (!instance) {
        return;
    }
    runtimeStates().erase(instance);
    runtimeStartQueue().erase(std::remove(runtimeStartQueue().begin(), runtimeStartQueue().end(), instance), runtimeStartQueue().end());
    eventChecks.erase(std::remove_if(eventChecks.begin(), eventChecks.end(),
                                     [instance](const EventCheck& check) { return check.instance == instance; }), eventChecks.end());
}

ScriptEntry* ScriptRuntime::findEntry(Scene* scene, Entity entity, const void* instance, size_t* index) {
    if (!scene || !instance) {
        return nullptr;
    }
    ScriptComponent* scripts = scriptsOf(scene, entity);
    if (!scripts) {
        return nullptr;
    }
    for (size_t i = 0; i < scripts->scripts.size(); i++) {
        ScriptEntry& entry = scripts->scripts[i];
        if (entry.instance == instance || (entry.cppScript && static_cast<const void*>(entry.cppScript) == instance)) {
            if (index) *index = i;
            return &entry;
        }
    }
    return nullptr;
}

void ScriptRuntime::awakeScene(Scene* scene) {
    if (!scene || isStarted(scene)) {
        return;
    }
    runtimeStartedScenes().push_back(scene);
    // its colliders in the physics world before its scripts' init can query them (#437): a game
    // shows the scene after this, and the editor plays a scene whose models may still be loading
    scene->getSystem<PhysicsSystem>()->loadForScripts();
    // the fixed step the scene's init reads (and may change) is its own (S95 D-7)
    SceneManager::mainSceneStarting(scene);
    // what the scripts instantiate goes to their scene, not yet the Engine's
    ObjectManager::pushActiveScene(scene);
    awakeningScenes++;
    awake(scene, scriptedOrder(scene));
    awakeningScenes--;
    ObjectManager::popActiveScene();
#if JASPERENGINE_DIALOGUE_ENABLED
    // dialogue-graphs.md R13: Auto Start runners start after every init of this frame
    dialogue::scheduleAutoStart(scene, nullptr);
#endif
    // the end of a scene's start in a scene load is a safe point for what its scripts asked to
    // persist (DontDestroyOnLoad in init): it moves before the scene's documents start
    if (awakeningScenes == 0 && scene != SceneManager::getPersistentScene() && SceneManager::isStartingScenes()) {
        SceneManager::flushPersistentMoves();
    }
}

void ScriptRuntime::awakeEntities(Scene* scene, const std::vector<Entity>& entities) {
    // a scene that has not started awakens them with the others
    if (!isStarted(scene)) {
        return;
    }
    awake(scene, entities);
}

void ScriptRuntime::onActiveInHierarchyChanged(Scene* scene, const std::vector<Entity>& changed, bool nowActive) {
    if (!isStarted(scene)) {
        return;
    }
    if (nowActive) {
        awake(scene, changed);
    } else {
        disableAll(scene, changed);
        // their coroutines stop (not their timers): Unity's SetActive(false)
        ScriptScheduler::stopCoroutinesOfInactive(scene, changed.data(), changed.size());
    }
}

void ScriptRuntime::setScriptEnabled(Scene* scene, Entity entity, size_t index, bool enabled) {
    ScriptEntry* entry = scene ? entryAt(scene, entity, index) : nullptr;
    if (!entry || entry->enabled == enabled) {
        return;
    }
    entry->enabled = enabled;
    ScriptMessages::notifyReceiversChanged(scene, entity);
    refreshAt(scene, entity, index);
}

void ScriptRuntime::refreshEntity(Scene* scene, Entity entity) {
    if (!isStarted(scene) || !scene->isEntityCreated(entity)) {
        return;
    }
    ScriptMessages::notifyReceiversChanged(scene, entity);
    refreshAll(scene, entity);
}

void ScriptRuntime::flushStarts() {
    flushStarts(nullptr);
}

void ScriptRuntime::flushStarts(Scene* onlyScene) {
    if (!onlyScene) {
        runEventChecks();
    }
    if (runtimeStartQueue().empty()) {
        return;
    }
    // what is queued meanwhile waits for the next frame
    std::vector<const void*> due;
    if (!onlyScene) {
        due.swap(runtimeStartQueue());
    } else {
        std::vector<const void*> pending;
        pending.reserve(runtimeStartQueue().size());
        for (const void* instance : runtimeStartQueue()) {
            auto found = runtimeStates().find(instance);
            if (found == runtimeStates().end() || found->second.scene == onlyScene) due.push_back(instance);
            else pending.push_back(instance);
        }
        runtimeStartQueue().swap(pending);
    }
    for (const void* instance : due) {
        auto found = runtimeStates().find(instance);
        if (found == runtimeStates().end() || !found->second.startQueued) {
            continue;
        }
        ScriptState& state = found->second;
        state.startQueued = false;
        if (state.started || state.destroyed || !isStarted(state.scene)) {
            continue;
        }
        Scene* scene = state.scene;
        const Entity entity = state.entity;
        size_t index = 0;
        ScriptEntry* entry = findEntry(scene, entity, instance, &index);
        // not active and enabled now: the next onEnable queues it again
        if (!entry || !state.enabledLatch || !wantsEnabled(scene, entity, *entry, state)) {
            continue;
        }
        // destroyed before its first frame (Unity: Destroy(gameObject) in Awake, a singleton's
        // duplicate): it goes at the end of this frame without its start
        if (ObjectManager::isDestroyPending(scene, entity)) {
            continue;
        }
        state.started = true;
        const uint64_t owner = eventOwnerOf(*entry);
        const bool canvasChanged = state.viewChangesAtInit != Engine::getViewChangeCount();
        // a Lua start runs as a coroutine, so it can wait; C++ start is a plain call
        TaskId startId = 0;
        if (startLuaCoroutine(scene, entity, index, &startId)) {
            if (const ScriptEntry* started = entryAt(scene, entity, index)) {
                eventChecks.push_back({instance, started->instanceGeneration, startId});
            }
        } else {
            call(scene, entity, index, ScriptMessage::Start);
        }
        // its engine events were held from its init to here (Unity: start before the first
        // update): a canvas change in between reaches its onCanvasChanged now (#404)
        if (canvasChanged) {
            Engine::onViewChanged.callOwner(owner);
        }
    }
}

void ScriptRuntime::destroyEntities(Scene* scene, const std::vector<Entity>& entities) {
    if (!scene || entities.empty()) {
        return;
    }
    markDestroying(scene, entities);
    disableAll(scene, entities);
    cancelScheduled(scene, entities);
    destroyAll(scene, entities);
}

void ScriptRuntime::unloadScenes(const std::vector<Scene*>& scenes) {
    std::vector<std::pair<Scene*, std::vector<Entity>>> unloading;
    for (Scene* scene : scenes) {
        if (!scene || std::any_of(unloading.begin(), unloading.end(), [scene](const auto& item) { return item.first == scene; })) {
            continue;
        }
        // not started from here on: what the callbacks activate or instantiate in it stays asleep
        runtimeStartedScenes().erase(std::remove(runtimeStartedScenes().begin(), runtimeStartedScenes().end(), scene), runtimeStartedScenes().end());
        dropQueuedStarts(scene);
        unloading.push_back({scene, scriptedOrder(scene)});
    }
    for (auto& [scene, entities] : unloading) {
        markDestroying(scene, entities);
    }
    for (auto& [scene, entities] : unloading) {
        disableAll(scene, entities);
    }
    for (auto& [scene, entities] : unloading) {
        cancelScheduled(scene, entities);
    }
    for (auto& [scene, entities] : unloading) {
        destroyAll(scene, entities);
    }
    // Unity: to the scripts an object of an unloaded scene is gone once every onDestroy ran, even
    // where its Scene stays alive (the editor keeps a replaced Play scene until Stop) or plays again
    for (auto& [scene, entities] : unloading) {
        scene->markUnloaded();
    }
    // the move records leading into an unloaded scene go (its GameObjects are gone to the scripts)
    if (!unloading.empty() && EntityHandle::hasMoveRecords()) {
        EntityHandle::sweepMoves();
    }
}

void ScriptRuntime::quitAll() {
    const std::vector<Scene*> scenes = getStartedScenes();
    for (Scene* scene : scenes) {
        if (!isStarted(scene)) {
            continue;
        }
        for (Entity entity : scriptedOrder(scene)) {
            forEachScript(scene, entity, [&](ScriptEntry& entry, size_t index) {
                const ScriptState* state = getState(entry.instance);
                if (state && state->initialized && !state->destroyed) {
                    call(scene, entity, index, ScriptMessage::ApplicationQuit);
                }
            });
        }
    }
    unloadScenes(scenes);
    // the end of a Play: the next one warns again
    eventChecks.clear();
    unregisteredWarned.clear();
}

void ScriptRuntime::broadcast(ScriptMessage m, const std::function<int(lua_State*)>& pushArgs,
                              const std::function<void(ScriptBase&)>& callCpp) {
    for (Scene* scene : getStartedScenes()) {
        if (!Engine::isSceneRunning(scene)) {
            continue;
        }
        for (Entity entity : scriptedOrder(scene)) {
            if (!isStarted(scene)) {
                break;
            }
            ScriptMessages::send(scene, entity, m, pushArgs, callCpp, DeliverRequireActive);
        }
    }
}

Entity ScriptRuntime::findHandler(Scene* scene, Entity entity, ScriptMessage m) {
    if (!scene) {
        return NULL_ENTITY;
    }
    for (Entity current = entity; current != NULL_ENTITY && scene->isEntityCreated(current);) {
        if (scene->isEntityActiveInHierarchy(current) && ScriptMessages::defines(scene, current, m)) {
            return current;
        }
        Transform* transform = scene->findComponent<Transform>(current);
        current = transform ? transform->parent : NULL_ENTITY;
    }
    return NULL_ENTITY;
}

int ScriptRuntime::sendMessage(Scene* scene, Entity entity, ScriptMessage m,
                               const std::function<int(lua_State*)>& pushArgs,
                               const std::function<void(ScriptBase&)>& callCpp,
                               uint32_t deliver) {
    return ScriptMessages::send(scene, entity, m, pushArgs, callCpp, deliver);
}

bool ScriptRuntime::hasStarted(Scene* scene) {
    return isStarted(scene);
}

std::vector<Scene*> ScriptRuntime::getStartedScenes() {
    std::vector<Scene*> scenes;
    for (Scene* scene : Engine::getSceneLayers()) {
        if (isStarted(scene) && std::find(scenes.begin(), scenes.end(), scene) == scenes.end()) {
            scenes.push_back(scene);
        }
    }
    for (Scene* scene : runtimeStartedScenes()) {
        if (std::find(scenes.begin(), scenes.end(), scene) == scenes.end()) {
            scenes.push_back(scene);
        }
    }
    return scenes;
}

void ScriptRuntime::forgetScene(Scene* scene) {
    runtimeStartedScenes().erase(std::remove(runtimeStartedScenes().begin(), runtimeStartedScenes().end(), scene), runtimeStartedScenes().end());
    dropQueuedStarts(scene);
    for (auto it = runtimeStates().begin(); it != runtimeStates().end();) {
        it = it->second.scene == scene ? runtimeStates().erase(it) : std::next(it);
    }
    ScriptMessages::forgetScene(scene);
}

void ScriptRuntime::forgetLuaInstances() {
    for (auto it = runtimeStates().begin(); it != runtimeStates().end();) {
        it = it->second.lua ? runtimeStates().erase(it) : std::next(it);
    }
    auto& queue = runtimeStartQueue();
    queue.erase(std::remove_if(queue.begin(), queue.end(), [](const void* instance) { return !runtimeStates().count(instance); }),
                queue.end());
    // the start coroutines they ran, in the closed state
    eventChecks.clear();
    unregisteredWarned.clear();
}

void ScriptRuntime::remap(Scene* from, Scene* to, const std::unordered_map<Entity, Entity>& entities) {
    for (auto& [instance, state] : runtimeStates()) {
        if (state.scene != from) {
            continue;
        }
        auto moved = entities.find(state.entity);
        if (moved != entities.end()) {
            state.scene = to;
            state.entity = moved->second;
        }
    }
    // their members (self.gameObject, isActiveAndEnabled) name the new place
    for (const auto& [oldEntity, newEntity] : entities) {
        (void)oldEntity;
        ScriptComponent* scripts = scriptsOf(to, newEntity);
        if (!scripts) {
            continue;
        }
        for (const ScriptEntry& entry : scripts->scripts) {
            const ScriptState* state = getState(entry.instance);
            LuaBinding::syncScriptMembers(to, newEntity, entry, entry.enabled && state && !state->destroyed &&
                                          to->isEntityActiveInHierarchy(newEntity));
        }
    }
}

void ScriptRuntime::removeSubscriptionsByTag(Scene* scene, const std::string& tag) {
    if (tag.empty()) {
        return;
    }
    Engine::removeSubscriptionsByTag(tag);
    if (scene) {
        scene->removeSubscriptionsByTag(tag);
    }
    Scene* persistent = SceneManager::getPersistentScene();
    if (persistent && persistent != scene) {
        persistent->removeSubscriptionsByTag(tag);
    }
}
