// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The platform lifecycle the engine owns (platform-lifecycle spec D4, D9): the window's
// visibility, a view destroyed that was never loaded, a loading-thread scope opened on the
// main thread before the view exists, and a native game's global Scene destroyed at exit.

#include "Engine.h"
#include "LogCapture.h"
#include "Scene.h"
#include "audio/AudioMixer.h"
#include "component/ScriptComponent.h"
#include "log/Logger.h"
#include "object/ui/Image.h"
#include "script/LuaBinding.h"
#include "script/LuaReload.h"
#include "script/ScriptBase.h"
#include "script/ScriptMessages.h"
#include "script/ScriptRuntime.h"
#include "support/JobsTestSystem.h"
#include "support/JobsTestUtil.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace EngineLifecycleTest_cpp {

using namespace jasperengine;

namespace {

    const char* engineLifecycleCallbackTag = "core-tests-engine-lifecycle";

    struct ExitScript : public ScriptBase {
        using ScriptBase::ScriptBase;
    };

    // set by the test while its death test children start: they make the game's globals
    const char* globalSceneVariable = "JASPER_TEST_GLOBAL_SCENE";

    void setGlobalSceneVariable(const char* value){
#if defined(_WIN32)
        _putenv_s(globalSceneVariable, value ? value : "");
#else
        if (value) ::setenv(globalSceneVariable, value, 1);
        else ::unsetenv(globalSceneVariable);
#endif
    }

    // A native game's globals (engine/project/main.cpp: `Scene scene; Image image(&scene);`), made
    // as the game's are: by the static initialisation of the test binary's own objects, which runs
    // before the static engine library's. So, as the game's, the exit handlers destroy them after
    // every engine static made later: the engine's scene list, the script runtime's states. Only in
    // a child of the test below; there the destructor reads what the engine and the runtime know of
    // the scene, deletes the image and then the scene, and ends the child with the verdict.
    struct GameGlobals {
        Scene* scene = nullptr;
        Image* image = nullptr;
        const void* script = nullptr;
        bool running = false;
        bool armed = false;

        GameGlobals(){
            const char* value = std::getenv(globalSceneVariable);
            if (value && *value){
                scene = new Scene();
                image = new Image(scene);
            }
        }

        ~GameGlobals(){
            if (!armed)
                return;
            // the runtime still knows its script; the engine still runs the scene, and its scripts
            // are still started, unless the engine shut down (which let go of both)
            const bool known = ScriptRuntime::getState(script) != nullptr && Engine::isSceneRunning(scene) == running &&
                               (Engine::getMainScene() == scene) == running && ScriptRuntime::hasStarted(scene) == running;
            delete image;
            Scene* gone = scene;
            delete scene;
            // and the scene's destructor took it out of both
            const bool forgotten = !Engine::isSceneRunning(gone) && Engine::getMainScene() == nullptr &&
                                   ScriptRuntime::getState(script) == nullptr && !ScriptRuntime::hasStarted(gone);
            std::_Exit(known ? (forgotten ? 0 : 4) : 3);
        }
    };
    GameGlobals gameGlobals;

    // the child's game (its globals made before main): its scene set and started, with a C++ script
    // on the image; then the exit handlers
    void runGameAndExit(bool shutdown){
        Scene* scene = gameGlobals.scene;
        if (!scene)
            std::_Exit(2);
        const Entity entity = gameGlobals.image->getEntity();
        ExitScript* script = new ExitScript(scene, entity);
        ScriptEntry entry;
        entry.type = ScriptType::CPP;
        entry.className = "ExitScript";
        entry.enabled = true;
        entry.instance = script;
        entry.cppScript = ScriptMessages::asScriptBase(script);
        entry.cppMessageMask = ScriptMessages::cppMask<ExitScript>();
        ScriptComponent scripts;
        scripts.scripts.push_back(entry);
        scene->addComponent<ScriptComponent>(entity, scripts);
        gameGlobals.script = script;
        Engine::setScene(scene);
        ScriptRuntime::awakeScene(scene);
        if (!ScriptRuntime::hasStarted(scene) || ScriptRuntime::getState(script) == nullptr)
            std::_Exit(2);
        gameGlobals.running = !shutdown;
        gameGlobals.armed = true;
        if (shutdown)
            Engine::systemShutdown();
        // (the script object is the game's: it outlives the process)
        std::exit(0);
    }

}

TEST(EngineVisibility, ChangeEventsOnceAndResets){
    Engine::resetApplicationState();
    ASSERT_TRUE(Engine::isVisible());

    std::vector<bool> events;
    Engine::onVisibilityChanged.add(engineLifecycleCallbackTag, [&events](bool visible) { events.push_back(visible); });

    Engine::systemVisibilityChanged(false);
    Engine::systemVisibilityChanged(false);
    EXPECT_FALSE(Engine::isVisible());
    EXPECT_EQ(events, std::vector<bool>({false}));

    Engine::systemVisibilityChanged(true);
    EXPECT_TRUE(Engine::isVisible());
    EXPECT_EQ(events, std::vector<bool>({false, true}));

    Logger::flush();
    const test::LogCapture log = test::LogCapture::sinceTestStart();
    EXPECT_TRUE(log.contains("Window hidden: updating at 60 Hz without drawing"));
    EXPECT_TRUE(log.contains("Window visible: drawing again"));

    // Play start and stop in the editor: visible again, without an event
    Engine::systemVisibilityChanged(false);
    Engine::resetApplicationState();
    EXPECT_TRUE(Engine::isVisible());
    EXPECT_EQ(events.size(), 3u);

    Engine::onVisibilityChanged.remove(engineLifecycleCallbackTag);
}

namespace {

    // what the game hears of the app's lifecycle, in order
    struct LifecycleEvents {
        std::vector<std::string> events;
        LifecycleEvents(){
            Engine::resetApplicationState();
            Engine::onPause.add(engineLifecycleCallbackTag, [this]() { events.push_back("pause"); });
            Engine::onResume.add(engineLifecycleCallbackTag, [this]() { events.push_back("resume"); });
            Engine::onFocus.add(engineLifecycleCallbackTag, [this](bool focused) { events.push_back(focused ? "focus" : "blur"); });
        }
        ~LifecycleEvents(){
            Engine::onPause.remove(engineLifecycleCallbackTag);
            Engine::onResume.remove(engineLifecycleCallbackTag);
            Engine::onFocus.remove(engineLifecycleCallbackTag);
            Engine::resetApplicationState();
        }
    };

}

// Android, leaving through a notification of another app: the shade takes the focus, the tap
// pauses, the shade goes and the game's window has the focus back for a moment, then the other
// app covers it (onStop). That focus is no resume: the game stays paused, its audio too, until
// onResume, which brings the focus gained meanwhile after it
TEST(EngineLifecycle, FocusGainWhilePausedWaitsForTheResume){
    LifecycleEvents lifecycle;
    Engine::systemFocusChanged(false);
    Engine::systemFocus(false);
    Engine::systemPause();
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "pause"}));

    Engine::systemFocusChanged(true);
    Engine::systemFocus(true);
    // onStop: a pause again changes nothing
    Engine::systemPause();
    EXPECT_TRUE(Engine::isPaused());
    EXPECT_TRUE(AudioMixer::isPlatformPaused());
    EXPECT_FALSE(Engine::isFocused());
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "pause"}));

    // back: onResume, then the focus the window got while paused; a gain after it adds nothing
    Engine::systemResume();
    Engine::systemFocusChanged(true);
    Engine::systemFocus(true);
    EXPECT_FALSE(Engine::isPaused());
    EXPECT_FALSE(AudioMixer::isPlatformPaused());
    EXPECT_TRUE(Engine::isFocused());
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "pause", "resume", "focus"}));
}

// the focus the paused window got for a moment and lost again is not brought by the resume: the
// next gain is
TEST(EngineLifecycle, FocusLostAgainWhilePausedIsNotBroughtByTheResume){
    LifecycleEvents lifecycle;
    Engine::systemPause();
    Engine::systemFocus(true);
    Engine::systemFocus(false);
    Engine::systemResume();
    EXPECT_FALSE(Engine::isPaused());
    EXPECT_FALSE(Engine::isFocused());
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "pause", "resume"}));

    Engine::systemFocus(true);
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "pause", "resume", "focus"}));
}

// the usual return (onResume, then the focus) and a dialog over a running game are as before: one
// resume, one focus; a focus change alone pauses nothing
TEST(EngineLifecycle, ResumeThenFocusAndFocusAloneAreUnchanged){
    LifecycleEvents lifecycle;
    Engine::systemPause();
    Engine::systemResume();
    Engine::systemResume();
    Engine::systemFocus(true);
    EXPECT_FALSE(Engine::isPaused());
    EXPECT_FALSE(AudioMixer::isPlatformPaused());
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "pause", "resume", "focus"}));

    lifecycle.events.clear();
    Engine::systemFocus(false);
    EXPECT_FALSE(Engine::isPaused());
    Engine::systemFocus(true);
    EXPECT_FALSE(Engine::isPaused());
    EXPECT_EQ(lifecycle.events, (std::vector<std::string>{"blur", "focus"}));
}

// A macOS launch that fails before systemViewLoaded quits through applicationWillTerminate, which
// calls systemViewDestroyed: nothing may run then (no onViewDestroyed, no sg_shutdown without
// sg_setup). In a child process: the destroy without the guard tears the render system down.
TEST(EngineLifecycle, ViewDestroyedWithoutViewIsIgnored){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        if (Engine::isViewLoaded())
            Engine::systemViewDestroyed();
        int calls = 0;
        Engine::onViewDestroyed.add(engineLifecycleCallbackTag, [&calls]() { calls++; });
        Engine::systemViewDestroyed();
        std::exit(calls == 0 && !Engine::isViewLoaded() ? 0 : 1);
    }, ::testing::ExitedWithCode(0), "");
}

// A script's init runs on the main thread before the view loads, and a prebuilt player's script
// may call Engine.startAsyncThread there: the main thread is the one that runs the render queue,
// so the scope must not wait for it (the players hung there on every backend). In a child process:
// the view is not loaded there, and a hang is ended by the watchdog.
TEST(EngineLifecycle, LoadingThreadScopeOnTheMainThreadNeverWaits){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        bool mainThreadAllAlong = true;
        testsupport::runWithWatchdog(30.0, "loading-thread scopes on the main thread", [&mainThreadAllAlong]() {
            // twice: a second commit before a frame ran the first waits too
            for (int scope = 0; scope < 2; scope++){
                Engine::startAsyncThread();
                mainThreadAllAlong = mainThreadAllAlong && !Engine::isAsyncThread();
                Engine::commitThreadQueue();
                Engine::endAsyncThread();
            }
        });
        std::_Exit(mainThreadAllAlong && !Engine::isViewLoaded() ? 0 : 1);
    }, ::testing::ExitedWithCode(0), "");
}

namespace {

    // A Lua instance is a registry ref of the run's state; the next run's state numbers its instances
    // again. The run ends (Engine::systemShutdown): the runtime forgets the run's Lua instances (a
    // kept one made the next run skip the init of a new instance with the same ref: Android's second
    // run in the same process, its HTML form never focused), and keeps a C++ one (the game's object,
    // known until its scene is deleted). Exit 0 when so; 2: not set up; 3: the Lua state was kept;
    // 4: the C++ one was dropped.
    void runAndShutdownWithALuaInstance(){
        Scene* scene = new Scene();
        Image* image = new Image(scene);
        const Entity entity = image->getEntity();
        // (a ref the next run's Lua state hands out again)
        void* luaInstance = reinterpret_cast<void*>(static_cast<intptr_t>(7));
        ExitScript* cppScript = new ExitScript(scene, entity);
        ScriptEntry lua;
        lua.type = ScriptType::LUA;
        lua.className = "Form";
        lua.enabled = true;
        lua.instance = luaInstance;
        ScriptEntry cpp;
        cpp.type = ScriptType::CPP;
        cpp.className = "ExitScript";
        cpp.enabled = true;
        cpp.instance = cppScript;
        cpp.cppScript = ScriptMessages::asScriptBase(cppScript);
        cpp.cppMessageMask = ScriptMessages::cppMask<ExitScript>();
        ScriptComponent scripts;
        scripts.scripts.push_back(lua);
        scripts.scripts.push_back(cpp);
        scene->addComponent<ScriptComponent>(entity, scripts);
        Engine::setScene(scene);
        ScriptRuntime::awakeScene(scene);
        if (ScriptRuntime::getState(luaInstance) == nullptr || ScriptRuntime::getState(cppScript) == nullptr)
            std::_Exit(2);
        Engine::systemShutdown();
        if (ScriptRuntime::getState(luaInstance) != nullptr)
            std::_Exit(3);
        if (ScriptRuntime::getState(cppScript) == nullptr)
            std::_Exit(4);
        std::_Exit(0);
    }

    // The engine runs a scene with a Lua script, the run ends (onApplicationQuit and the unload, then
    // the Lua state closes: Engine::systemShutdown's order) and the next run, in the same process
    // with a fresh state, runs another scene with the same script. Its init must run: its instance
    // gets the same registry ref as the first run's, whose finished state the runtime kept (on
    // Android a relaunch in the same process: its HTML form never focused). Exit 0 when the second
    // init ran; 2: not set up; 3: the second run's init did not run.
    void runLuaScriptInTwoRuns(){
        auto loadScript = [](){
            lua_State* L = LuaBinding::getLuaState();
            if (!L)
                std::_Exit(2);
            static const char* code = "local Flag = {} function Flag:init() initRuns = (initRuns or 0) + 1 end return Flag";
            const std::string chunk = lua_reload::chunkName("Flag.lua");
            if (luaL_loadbuffer(L, code, std::strlen(code), chunk.c_str()) != LUA_OK)
                std::_Exit(2);
            LuaBinding::setScriptChunk(L, "Flag.lua", -1);
            lua_pop(L, 1);
        };
        auto runScene = [](){
            Scene* scene = new Scene();
            Image* image = new Image(scene);
            ScriptEntry entry;
            entry.type = ScriptType::LUA;
            entry.path = "Flag.lua";
            entry.className = "Flag";
            entry.enabled = true;
            ScriptComponent scripts;
            scripts.scripts.push_back(entry);
            scene->addComponent<ScriptComponent>(image->getEntity(), scripts);
            LuaBinding::initializeLuaScripts(scene);
            // (the game's: they outlive the run, as a native game's globals do)
            return scene;
        };
        auto initRuns = [](){
            lua_State* L = LuaBinding::getLuaState();
            lua_getglobal(L, "initRuns");
            const lua_Integer runs = lua_tointeger(L, -1);
            lua_pop(L, 1);
            return runs;
        };
        loadScript();
        runScene();
        if (initRuns() != 1)
            std::_Exit(2);
        // the first run ends
        ScriptRuntime::quitAll();
        LuaBinding::recreateLuaState();
        // the second, in the same process
        loadScript();
        runScene();
        std::_Exit(initRuns() == 1 ? 0 : 3);
    }


    // The first run ends paused (Android: CLEAR_TASK, the old activity paused and destroyed); the second
    // run in the same process starts unpaused, focused, and with its audio playing: the mixer's platform
    // pause is a process static the first run's pause set. Exit 0 when so; 2: not set up; 3: the
    // mixer stayed paused; 4: the engine stayed paused or unfocused.
    void secondRunAfterAPausedRun(){
        Engine::systemPause();
        if (!Engine::isPaused() || !AudioMixer::isPlatformPaused())
            std::_Exit(2);
        char name[] = "core-tests";
        char* argv[] = {name, nullptr};
        Engine::systemInit(1, argv, new testsupport::JobsTestSystem(), false);
        if (AudioMixer::isPlatformPaused())
            std::_Exit(3);
        std::_Exit(!Engine::isPaused() && Engine::isFocused() ? 0 : 4);
    }
}

// A second engine run in the same process runs its Lua scripts' init (the first run's instance states
// are not taken for the new instances with the same refs)
TEST(EngineLifecycle, SecondRunInitsItsLuaScripts){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(runLuaScriptInTwoRuns(), ::testing::ExitedWithCode(0), "");
}

// A second engine run after a first one that ended paused plays its audio (Android's CLEAR_TASK
// relaunch came back silent)
TEST(EngineLifecycle, SecondRunAfterAPausedRunIsNotPaused){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(secondRunAfterAPausedRun(), ::testing::ExitedWithCode(0), "");
}

// Android runs the engine again in the same process when its activity is made again (a relaunch):
// the first run's Lua instances must not be known to the second
TEST(EngineLifecycle, ShutdownForgetsTheRunsLuaInstances){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(runAndShutdownWithALuaInstance(), ::testing::ExitedWithCode(0), "");
}

// A native game keeps its Scene and Image as globals (engine/project/main.cpp): made before the engine
// library's statics, they are destroyed by the exit handlers after them. Their destructors leave the
// engine's scene list and the script runtime then, which must still be there (Windows faulted in
// ScriptRuntime::forgetScene). Both exits: the players' (the engine shuts down, then main returns)
// and std::exit with the scene still running. Exit code 2: the child had no globals; 3: the
// engine or the runtime had lost the scene before its destructor ran; 4: the destructor left it there.
TEST(EngineLifecycle, GlobalSceneOutlivesTheEngineStatics){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    setGlobalSceneVariable("1");
    EXPECT_EXIT(runGameAndExit(true), ::testing::ExitedWithCode(0), "");
    EXPECT_EXIT(runGameAndExit(false), ::testing::ExitedWithCode(0), "");
    setGlobalSceneVariable(nullptr);
}

}  // namespace EngineLifecycleTest_cpp
