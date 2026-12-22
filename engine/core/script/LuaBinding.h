// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef luabinding_h
#define luabinding_h

#include "log/LogCategory.h"
#include "log/LogFormatCheck.h"
#include <cstdint>
#include <string_view>
#include "Export.h"
#include "ecs/Entity.h"
#include "animation/AnimationEvent.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

typedef struct lua_State lua_State;
typedef int (*lua_CFunction) (lua_State *L);

namespace jasperengine {

    class Scene;
    class Vector3;
    class Vector4;
    struct ScriptEntry;
    struct ControllerColliderHit;
    struct ScriptProperty;
    enum class ScriptPropertyType;
    namespace lua_reload { struct Report; }

    class JASPERENGINE_API LuaBinding {
        
        friend class Engine;
        
    private:
        static lua_State *luastate;
        static uint64_t luastateGeneration;
        
        static void createLuaState();
        static void configureProjectLuaLoader();

        static int luaRegisterEvent(lua_State* L);
        static int luaRegisterEngineEvent(lua_State* L);
        static int luaRegisterEventImpl(lua_State* L, int eventIndex, int selfIndex, const char* methodName, const char* tag, bool guardActive,
                                        int32_t priority = 0);
        static int luaUnregisterEvent(lua_State* L);
        static int luaUnregisterEngineEvent(lua_State* L);
        // Pushes the tag RegisterEvent / RegisterEngineEvent give a subscription
        static void pushSubscriptionTag(lua_State* L, int selfIndex, const char* methodName, const char* tag);
        // Pushes Engine.<methodName> (an Engine event object), or raises the registration's error
        static int pushEngineEvent(lua_State* L, const char* caller, const char* methodName);
        static std::string getScriptSubscriptionTag(int luaRef);

        // script instances (script-lifecycle 6.7, 7.1): the metatable of every instance, the
        // members every instance has (enabled, isActiveAndEnabled, gameObject, getScript...)
        static int luaInstanceIndex(lua_State* L);
        static int luaInstanceNewIndex(lua_State* L);
        // The class (module) at moduleIndex becomes the class of the instance at instanceIndex
        // (its metatable, made when it has none). Pushes the table of the instance's engine
        // members, which the caller fills, and returns its index.
        static int installScriptClass(lua_State* L, int instanceIndex, int moduleIndex);

        // GameObject / EntityHandle script lookups (binding/ScriptClassesLua.cpp)
        static int luaGetScript(lua_State* L);
        static int luaGetScripts(lua_State* L);
        static int luaGetScriptInChildren(lua_State* L);
        static int luaGetScriptsInChildren(lua_State* L);
        static int luaGetScriptInParent(lua_State* L);
        // Unity's GetComponent<T>() by a component wrapper's name: has it, the wrapper or nil
        static int luaHasComponent(lua_State* L);
        static int luaGetComponent(lua_State* L);
        static int luaSceneHasComponent(lua_State* L);
        static int luaFind(lua_State* L);
        static int luaFindWithTag(lua_State* L);
        static int luaFindGameObjectsWithTag(lua_State* L);
        static int luaFindObjectOfType(lua_State* L);
        static int luaFindObjectsOfType(lua_State* L);
        // persistent objects (DontDestroyOnLoad, binding/ScriptClassesLua.cpp)
        static int luaDontDestroyOnLoad(lua_State* L);
        static int luaIsPersistent(lua_State* L);
        static int luaPersistSingleton(lua_State* L);
        static int luaMoveGameObjectToScene(lua_State* L);

        static int moduleLoader(lua_State *L);
        static int handleLuaError(lua_State* L);
        static void registerClasses(lua_State *L);
        static void registerHelpersFunctions(lua_State *L);

        // in binding directory
        static void registerActionClasses(lua_State *L);
        static void registerParticleClasses(lua_State *L);
        static void registerFoliageClasses(lua_State *L);
        static void registerCoreClasses(lua_State *L);
        static void registerECSClasses(lua_State *L);
        static void registerAudioClasses(lua_State *L);
        static void registerIOClasses(lua_State *L);
        static void registerMathClasses(lua_State *L);
        static void registerNetClasses(lua_State *L);
        static void registerNativeClasses(lua_State *L);
        static void registerGameObjectClasses(lua_State *L);
        // its parts (GameObjectClassesLua2Meshes.cpp ...): one unit each, for the compiler's memory
        static void registerGameObjectMeshClasses(lua_State *L);
        static void registerGameObjectUiClasses(lua_State *L);
        static void registerGameObjectAnimationClasses(lua_State *L);
        static void registerGameObjectPhysicsClasses(lua_State *L);
        static void registerUtilClasses(lua_State *L);
        static void registerThreadClasses(lua_State *L);
        static void registerProfilerClasses(lua_State *L);
        // What the Profiler table holds for the state (Profiler.gpuTiming's GPU timing), let go
        static void releaseProfilerState();
        static void registerGameplayClasses(lua_State *L);
        // S96: Physics / Physics2D shape queries, RaycastHit fields (PhysicsQueriesLua.cpp)
        static void registerPhysicsQueryClasses(lua_State *L);
        // Launch Pads, effectors and the controllers' effector fields (PhysicsVolumesLua.cpp)
        static void registerPhysicsVolumeClasses(lua_State *L);
        // spatial queries beside S96's: the NonAlloc overlaps, Physics.debugDrawQueries, MeshRaycast
        // overlaps (PhysicsQueryLua.cpp)
        static void registerSpatialQueryClasses(lua_State *L);
        static void registerNavigationClasses(lua_State *L);
        // S76: NavMeshObstacle, NavMeshLink, NavMeshModifier, NavAreaOverride (NavigationComponentsLua.cpp)
        static void registerNavigationComponentClasses(lua_State *L);
        static void registerTitleArtClasses(lua_State *L);
        static void registerSplineClasses(lua_State *L);
        static void registerNoiseClasses(lua_State *L);
        static void registerTerrainClasses(lua_State *L);
        // V1: VertexColors (VertexColorClassesLua.cpp)
        static void registerVertexColorClasses(lua_State *L);
#if JASPERENGINE_VOXEL
        static void registerVoxelClasses(lua_State *L);
#endif
#if JASPERENGINE_TERRAIN_WORLD
        static void registerTerrainWorldClasses(lua_State *L);
#endif
        static void registerPixelArtClasses(lua_State *L);
        // S52: SortingLayer, the renderers' sorting fields, SortingGroup, SpriteBatch (SortingClassesLua.cpp)
        static void registerSortingClasses(lua_State *L);
        // S94 F22: OutlineMode, OutlineWidthUnits, Outline (OutlineLua.cpp)
        static void registerOutlineClasses(lua_State *L);
        // skeleton-sharing-spring-bones-variations.md R39: SpringBones (SpringBonesLua.cpp)
        static void registerSpringBonesClasses(lua_State *L);
        // DecalProjector (DecalProjectorLua.cpp, docs/specs/decal-projector.md)
        static void registerDecalProjectorClasses(lua_State *L);
        // WorldMarker, object:getWorldMarker() (WorldMarkerLua.cpp, indicators-camera-avoidance-stick-response R8)
        static void registerWorldMarkerClasses(lua_State *L);
        // VFX R100: VisualEffect, VisualEffectHandle, VisualEffectLoop, GameObject:getVisualEffect (VisualEffectLua.cpp)
        static void registerVisualEffectClasses(lua_State *L);
        // S94 F49: SpriteSkin (SpriteSkinLua.cpp)
        static void registerSpriteSkinClasses(lua_State *L);
        // S94: MaterialPropertyBlock and the Mesh calls taking it, Mesh:setShaderTexture (MaterialPropertyBlockLua.cpp)
        static void registerMaterialPropertyBlockClasses(lua_State *L);
        // S48: HitStop and HitStopExempt (HitStopClassesLua.cpp)
        static void registerHitStopClasses(lua_State *L);
        static void registerCullingClasses(lua_State *L);
        // Fog Profiles, Fog's profile and blend, Fog Zones (after the GameObject classes: reopens Fog)
        static void registerFogClasses(lua_State *L);
        // S48: Transition, TransitionHandle, TransitionKind, PixelFX.glitch (TransitionClassesLua.cpp)
        static void registerTransitionClasses(lua_State *L);
        // S48: PixelFX.play, PixelFX.set and PixelFXHandle (PixelFxClassesLua.cpp)
        static void registerPixelFxClasses(lua_State *L);
        // S50: Grid, TilemapLayer, Tileset, TileFlip (TilemapClassesLua.cpp)
        static void registerTilemapClasses(lua_State *L);
        // S106: LevelWorld, WorldLevel, LevelNeighbour, LevelLayout, LevelStreaming (LevelClassesLua.cpp)
        static void registerLevelClasses(lua_State *L);
        static void registerCrashClasses(lua_State *L);
        static void registerBundleClasses(lua_State *L);
        static void registerDebugClasses(lua_State *L);
        static void registerDataAssetClasses(lua_State *L);
        // InputRecording and InputReplay (InputRecordingClassesLua.cpp)
        static void registerInputRecordingClasses(lua_State *L);
        static void registerLocalizationClasses(lua_State *L);
        static void registerSaveGameClasses(lua_State *L);
        // dialogue-graphs.md R27: Dialogue and DialogueRunner (DialogueClassesLua.cpp); without the
        // module, the stubs below
        static void registerDialogueClasses(lua_State *L);
#ifdef JASPERENGINE_PHYSICS_3D
        // S96: WheelCollider, VehicleDrivetrain and their value types (VehicleClassesLua.cpp)
        static void registerVehicleClasses(lua_State *L);
#endif
#if JASPERENGINE_HTMLUI
        static void registerHtmlUIClasses(lua_State *L);
        static void registerHtmlUIAnimeClasses(lua_State *L);
        static void registerHtmlUIVectorClasses(lua_State *L);
#if JASPERENGINE_VIDEO
        static void registerHtmlUIMediaClasses(lua_State *L);
#endif
        static void registerHtmlUIWidgetClasses(lua_State *L);
#endif
        static void registerCoroutineClasses(lua_State *L);
        static void registerScriptClasses(lua_State *L);

        // Shader library values from Lua (binding directory). A Material is a copy
        // (Mesh:getMaterial): the shader its submesh draws with when the material names none
        // (the mesh's customShader, else the scene default) is kept beside the copy's userdata
        // at `index`, in a weak-keyed registry table, so its manifest defaults, default-on
        // features and keyword groups resolve as the owner's.
        static void setMaterialDrawnShader(lua_State* L, int index, const std::string& shader);
        static std::string getMaterialDrawnShader(lua_State* L, int index);
        // a Vector3 given for a @property of `shader`: a colour kind keeps an opaque alpha
        static Vector4 getShaderParamValue(const std::string& shader, const std::string& name, const Vector3& value);

        // For editor scripts use
        static std::string normalizePtrTypeName(std::string value);

        static bool createLuaScriptInstance(lua_State* L, Scene* scene, Entity entity, ScriptEntry& scriptEntry);
        static void resolveLuaScriptReferences(lua_State* L, Scene* scene, ScriptEntry& scriptEntry);
        static void releaseLuaScriptInstance(Scene* scene, ScriptEntry& scriptEntry);

    public:
        // runs the project's main.lua (Engine starts the project with it; tests run it too)
        static void init();

        // the names without the module: any use logs once that it is not compiled (R15)
        static void registerDialogueStubs(lua_State *L);
        LuaBinding();
        virtual ~LuaBinding();
        
        // The engine's one Lua state. It belongs to the thread that made it (Engine::systemInit,
        // the main thread): Lua states are not thread-safe, so only that thread may use it.
        static lua_State* getLuaState();
        // Which Lua state this is: a new state (a restarted engine, an Android activity relaunched
        // in the same process) has a new generation, even at the address of the one it replaces
        static uint64_t getLuaStateGeneration();

        // A private editor preview owns this registry reference until releaseLuaRef(). Its
        // require() cache starts with engine modules only and persists across preview slices.
        static int createPreviewModuleCache();
        class JASPERENGINE_API ScopedModuleCache {
        public:
            explicit ScopedModuleCache(int moduleCacheRef);
            ~ScopedModuleCache();
            ScopedModuleCache(const ScopedModuleCache&) = delete;
            ScopedModuleCache& operator=(const ScopedModuleCache&) = delete;
        private:
            lua_State* state = nullptr;
            uint64_t stateGeneration = 0;
            int previousRegistryRef = 0;
            int previousPackageRef = 0;
            int previousPackageLoadedRef = 0;
            int previousPreviewContextKey = 0;
        };
        static bool isPreviewContext(); // main thread, while a ScopedModuleCache is active
        static int getPreviewContextKey(); // its module-cache registry reference; negative outside previews
        // Push the private globals shared by project chunks in this preview; false outside one.
        static bool pushPreviewEnvironment(lua_State* L);

#ifdef JASPERENGINE_PHYSICS_3D
        // Calls `function(self, hit)` on each enabled Lua script of the entity that defines it
        // (onControllerColliderHit after a CharacterController's move)
        static void callScriptHook(Scene* scene, Entity entity, const char* function, const ControllerColliderHit& hit);
#endif

        // The main thread of L's state (LUA_RIDX_MAINTHREAD). Audit rule for bindings: never
        // store a lua_State* received from a binding, it may be a coroutine's thread, which ends
        // (and is collected) long before a stored callback runs; store LuaBinding::mainThread(L).
        static lua_State* mainThread(lua_State* L);

        // The check of that rule: every allocation of the state (any Lua work that allocates,
        // and every collection step) compares the thread with the owner's. A use from another
        // thread is counted and reported on stderr (the first one); with Abort, or
        // JASPER_LUA_THREAD_CHECK=abort in the environment when the state is made (the tests
        // set it), the process aborts there, with a backtrace where available.
        enum class ThreadCheck { Report, Abort };
        static void setThreadCheck(ThreadCheck mode);
        static ThreadCheck getThreadCheck();
        static bool isLuaThread();
        static size_t getOffThreadUseCount();

        // The global names of the state as the engine made it (classes, helpers, standard
        // libraries), not what scripts added since. Readable from any thread.
        static std::vector<std::string> getEngineGlobalNames();
        
        // old lua function call
        static void luaCallback(int nargs, int nresults, int msgh);

        // lua_pcall with stack traceback on error
        static int pcallWithTraceback(lua_State* L, int nargs, int nresults);

        static void stackDump (lua_State *L);

        static void cleanup();
        // A new state in place of the current one (closed first), as an engine restarted in the
        // same process gets: what systemShutdown and systemInit do to Lua, without the rest
        static void recreateLuaState();

        // Removes the event subscriptions and timers of a script instance (its table)
        static void removeScriptSubscriptions(int luaRef);
        static void releaseLuaRef(int luaRef);

        // A scene's Lua scripts without C++ ones (the editor without a script library):
        // createLuaScripts, ScriptRuntime::awakeScene (init, onEnable), then the scene's HTML
        // documents' scripts. The generated initScripts does the same with the C++ scripts
        // made and bound between the first two.
        static void initializeLuaScripts(Scene* scene);
        // ScriptRuntime::unloadScenes (onDisable, onDestroy of every script still alive, Lua and
        // C++), then the Lua instances are released
        static void cleanupLuaScripts(Scene* scene);

        // The Lua instances of every script entry (enabled or not) of the scene, and their
        // entity references; nothing is called yet
        static void createLuaScripts(Scene* scene);
        // ...of some GameObjects only (instantiated ones)
        static void createLuaScripts(Scene* scene, const std::vector<Entity>& entities);

        // The scripts of some GameObjects only: createLuaScripts then ScriptRuntime::awakeEntities;
        // ScriptRuntime::destroyEntities (onDisable, onDestroy) then the instances are released
        static void initializeLuaScripts(Scene* scene, const std::vector<Entity>& entities);
        static void cleanupLuaScripts(Scene* scene, const std::vector<Entity>& entities);

        // GameObjects moved to another scene (persistence; old -> new entity, their Script
        // components in `to` now): their Lua instances get `self.scene` and `self.entity` of the
        // new place, and the GameObject wrappers held in their fields that point at a moved
        // GameObject follow it
        static void rebindLuaScripts(Scene* from, Scene* to, const std::unordered_map<Entity, Entity>& moved);

        // The table of the methods every Lua script instance has after its own class's
        // (getScript...; ScriptInstanceBase): features add theirs to it
        static void pushScriptInstanceBase(lua_State* L);
        // t[key] of the value at `index` in a protected call (a class's __index may raise):
        // pushes the value, or nil and false on an error
        static bool protectedGetField(lua_State* L, int index, const char* key);
        // The engine members of a Lua script instance (enabled, isActiveAndEnabled, gameObject),
        // plain fields of a table the instance reads through: ScriptRuntime keeps them current
        static void syncScriptMembers(Scene* scene, Entity entity, const ScriptEntry& entry, bool activeAndEnabled);
        // Pushes the Lua instance of a script entry; false (nothing pushed) without one
        static bool pushScriptInstance(lua_State* L, const ScriptEntry& entry);

        // A Lua wrapper class over a GameObject (lua-api.md 1.2, 4): `has` tells whether the
        // GameObject has the wrapper's component (null: the wrapper is of the GameObject itself:
        // EntityHandle, GameObject, Primitive); `push` pushes the wrapper (nil and false on failure);
        // `addsComponent`: constructing it over a GameObject without the component adds one, so a
        // typed reference checks `has` first (pushEntityHandleByType)
        struct LuaWrapperType {
            const char* name;
            bool (*has)(Scene* scene, Entity entity);
            bool (*push)(lua_State* L, Scene* scene, Entity entity);
            bool addsComponent;
        };
        // every wrapper class this build binds (binding/ComponentWrappersLua.cpp)
        static const std::vector<LuaWrapperType>& getWrapperTypes();
        // by its exact name, or ignoring case; null when none
        static const LuaWrapperType* findWrapperType(const std::string& name, bool ignoreCase = false);

        // Pushes the wrapper of that type name (case-insensitive, "Sprite", "camera"...) for the
        // GameObject; an unknown name gives an EntityHandle (with a warning), and so does a wrapper
        // whose construction would add its missing component: a reference never changes the scene
        static bool pushEntityHandleByType(lua_State* L, Scene* scene, Entity entity, const std::string& ptrTypeName);
        // Pushes what a script sees for a GameObject: its Lua script instance of class
        // `className` (its first one when empty), else a handle typed after className
        static bool pushScriptObject(lua_State* L, Scene* scene, Entity entity, const std::string& className);
        // Calls `method` on every enabled Lua script instance of the GameObject that defines it,
        // with `args` spread as its parameters (an Animation Player's clip event, animation clips
        // spec 3.5). True when at least one script defines it. ScriptMessages::sendNamed.
        // `integers`: whole numbers are passed as Lua integers (an Animator Controller's
        // onStateEnter layer index), else as floats
        static bool callLuaScriptMethod(Scene* scene, Entity entity, const std::string& method, const std::vector<AnimationEventArg>& args,
                                        bool integers = false);
        // A clip's property track on a Lua script field (anim-properties spec 5.7): the declared
        // `properties` field `name` of the GameObject's first enabled (else first) Lua script
        // `className`, as floats of its type (Bool 0/1, Int, Float, Vector2-4, Color3/4 as stored:
        // linear). The read takes the instance field (self.<name>) when the instance exists, else
        // ScriptProperty::value; the write sets both (the instance field raw, a fresh Vector
        // userdata for vectors: a script holding the old one never sees it change). False when
        // the script or the declared field is missing. `index`: the script at that index of the
        // GameObject's scripts (a binding picks it once; false when it is not a `className`
        // Lua script any more). Main thread.
        static bool getLuaScriptProperty(Scene* scene, Entity entity, const std::string& className, const std::string& name,
                                         ScriptPropertyType type, float* out, size_t index = SIZE_MAX);
        static bool setLuaScriptProperty(Scene* scene, Entity entity, const std::string& className, const std::string& name,
                                         ScriptPropertyType type, const float* in, size_t index = SIZE_MAX);
        static void clearLoadedProjectModules();
        // Project Settings > Scripting > Shared Script Modules (#565). Off (the default): every
        // attached instance runs its file's chunk and gets a class of its own, and require() of
        // that file runs it once more (a warning, once per run and file, says so when both
        // exist). On: a file runs once; its module is every attached instance's class and what
        // require() returns, whatever spelling names the file. Set before a run's first script
        // (Play start, a game's start).
        static void setSharedScriptModules(bool shared);
        static bool sharedScriptModules();
        // The shared module of a script file (`path` relative to the Lua root, as a Script
        // component names it), pushed; false (nothing pushed) when no run made it yet
        static bool pushSharedScriptModule(lua_State* L, const std::string& path);
        // With content views a copy a bundle holds has its own shared module, by its identity
        // (LuaChunkSource::identity): pushed (false, nothing pushed, when no run made it), and kept
        // as the value at `index` (a content change's reload, reloadForContentChange)
        static bool pushSharedScriptModuleCopy(lua_State* L, const std::string& identity);
        static void setSharedScriptModuleCopy(lua_State* L, const std::string& identity, int index);
        // The editor's Plays share one Lua state. At a Play's start the globals the last Play
        // set, changed or removed go back to what they were before it (unless edit mode changed
        // them since) and the globals are noted; at its stop what the Play changed is recorded
        // (it stays readable until the next start), the project modules are cleared
        // (clearLoadedProjectModules) and the Lua garbage is collected
        static void beginPlaySession();
        static void endPlaySession();

        static std::string getLuaStackErrorString(lua_State* L, int index = -1);
        // A Lua error (its traceback is in the text): category lua, no C++ backtrace
        static void logLuaError(const char* format, ...) JE_PRINTF_FORMAT(1, 2);
        // Called (main thread) for every Lua error logLuaError reports, whatever the log level:
        // content bundles' startup protection (R30) counts them; null: none
        static void setScriptErrorObserver(void (*observer)());
        // tells the observer of a Lua error reported elsewhere (a coroutine's, a timer's)
        static void notifyScriptError();
        // Logs text with the calling Lua function's chunk and line as its source; a stackTrace
        // (a Lua traceback) goes under it, and to the Log buffer as the line's own (Log::emitEntry)
        static void logFromLua(lua_State* L, LogLevel level, const LogCategory& category, std::string_view text,
                               const std::string& stackTrace = std::string());

        // The math classes (Vector2/3/4, Quaternion, Matrix..., Color) in another state: the
        // editor's sandboxed editor-script state
        static void registerMathClassesIn(lua_State* L);

        // ---- for the hot reload during Play (LuaReload.cpp)

        // The compiled chunk of a script path becomes the function at `index`: instances made
        // from now on run it
        static void setScriptChunk(lua_State* L, const std::string& path, int index);
        // A private preview reads a saved script again without unloading unrelated modules.
        static void invalidateScriptChunk(const std::string& path);
        // The paths of the compiled chunks kept (a reload drops those of its file)
        static std::vector<std::string> scriptChunkPaths();
        // The engine member (enabled, isActiveAndEnabled, gameObject) the class at moduleIndex
        // defines itself, which no script may; nullptr when it defines none
        static const char* scriptClassReservedMember(lua_State* L, int moduleIndex);
        // The live instance at instanceIndex takes the class at moduleIndex as it would at its
        // creation (ScriptInstanceBase's methods, the members table), keeping the values of its
        // engine members
        static void rebindScriptClass(lua_State* L, int instanceIndex, int moduleIndex);

        // ---- content bundles: each bundle's view of the Lua (LuaContentViews.h, content-bundles R19, R21)
        //
        // With views installed (setLuaContentViews), require from a function resolves in the view
        // of the copy that function came from: the chunk that defined it, whatever called it
        // (pcall, a coroutine, another bundle's code). A function is known by the _ENV upvalue
        // its chunk gave it, so one that reaches require only through a local alias and uses no
        // global resolves in the view of the nearest known caller on the stack (else -1). Chunks
        // keep the name "@<path>", so messages and tracebacks read path:line for every copy.
        //
        // A module a bundle holds has one instance per identity (LuaChunkSource::identity), kept
        // in the registry, not as a plain entry of package.loaded: package.loaded[name] read or
        // written by a script of view V is the instance of the copy V sees (nil until loaded;
        // nil written makes the next require load it again, for every view sharing that copy),
        // and pairs(package.loaded) lists the plain entries only. Names no bundle holds stay
        // plain entries as before, read from lua:// and shared by every view; a plain entry made
        // before a bundle held its name keeps answering for it. Attached scripts load through
        // the view of their scene's bundle (bundleOfScene), compiled once per copy. The bundle
        // runtime changes generation() at a mount; the loader asks again from then on.

        // The view and identity of the copy the Lua function at `index` came from; false when it
        // is not a known copy (always, without views)
        static bool getLuaFunctionCopy(lua_State* L, int index, int* view, std::string* identity);
        struct LuaCopy {
            std::string path;          // "shared/Economy.lua"
            std::string identity;
            int chunkView = -1;        // where its own requires resolve
            std::vector<int> views;    // the views that got it (require, a scene's attached script)
            bool module = true;        // false: an attached script's compiled copy
        };
        // The module instances and compiled attached scripts loaded from the bundles, by path
        // (two of one path: an old bundle's own copy beside the newest, Bundles.list()'s private
        // modules that are in use)
        static std::vector<LuaCopy> getLuaCopies();
        // R19 When Mounted, after the views changed (a new generation): each module and attached
        // script of these paths whose view now gets another copy is hot reloaded with
        // lua_reload (source or bytecode; instances keep their tables and fields, a module its
        // table; a failed reload keeps the old code and says so in its report). Limits:
        // - A module copy shared by views of which only some now get another copy is not
        //   reloaded (it is still theirs): the others load theirs at their next require. Nor is
        //   one whose new copy is loaded already: those views get that instance at their next
        //   require. Either way a report with a warning tells, and the tables, functions and
        //   upvalues scripts captured from the old instance keep pointing at it: Lua references
        //   cannot be redirected.
        // - Attached scripts reload per copy; when some instances of the old copy stay on it,
        //   the old copy's anonymous callbacks are not retired (they cannot be told apart).
        //   Their declared properties are the instances' own (a player parses no script).
        // Main thread, between frames.
        static void reloadForContentChange(const std::vector<std::string>& luaPaths, std::vector<lua_reload::Report>& reports);
        // Pushes a script property's value as an instance field gets it at creation (an unset
        // prefab or asset is nil; an EntityReference is resolved in `scene` like init's pass 2)
        static void pushScriptPropertyValue(lua_State* L, Scene* scene, const ScriptProperty& property);
        // RegisterEvent's work for `self` (index) on the event at eventIndex, in a protected
        // call: false and the error when it failed
        static bool replayScriptEvent(lua_State* L, int eventIndex, int selfIndex, const std::string& method,
                                      const std::string& tag, bool guarded, std::string& error);
        
    };
    
}

#endif /* luabinding_h */
