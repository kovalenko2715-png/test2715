// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A game that quits by itself, then is started again from the launcher (Android). The scene and its
// objects are globals filled by init, as engine/project/main.cpp shows a native game: a second
// engine run in the same process would run init again over the first run's objects. Back reaches
// lua/QuitProbe.lua's Engine.onBack, which calls Engine.quit (the activity finishes); a tap after
// the relaunch logs "[quit] tap".
//   ANDROID_PROJECT=app-quit ANDROID_ABIS=x86_64 tools/build.sh android
//   tools/android-emulator-test.sh build/android-app-quit/app-debug.apk --quit-relaunch new-process \
//       --ordered --expect-file tools/test-projects/app-quit/android-expect.txt \
//       --forbid '[quit] init 2' --forbid 'Component added to same entity more than once'

#include "JasperEngine.h"
#include "component/ScriptComponent.h"
#include "script/LuaBinding.h"

using namespace jasperengine;

Scene scene;
Polygon quad(&scene);

JASPERENGINE_INIT void init(){
    // the engine runs this process has had
    static int runs = 0;
    Log::print("[quit] init %d", ++runs);

    Engine::setCanvasSize(1000, 480);
    Engine::setScene(&scene);
    scene.setBackgroundColor(0.1f, 0.1f, 0.12f);

    quad.addVertex(0.0f, 0.0f);
    quad.addVertex(400.0f, 0.0f);
    quad.addVertex(0.0f, 300.0f);
    quad.addVertex(400.0f, 300.0f);
    quad.setPosition(300.0f, 90.0f, 0.0f);
    quad.setColor(0.85f, 0.25f, 0.2f);

    ScriptEntry entry;
    entry.type = ScriptType::LUA;
    entry.path = "QuitProbe.lua";
    entry.className = "QuitProbe";
    entry.enabled = true;
    ScriptComponent scripts;
    scripts.scripts.push_back(entry);
    quad.addComponent<ScriptComponent>(scripts);
    LuaBinding::initializeLuaScripts(&scene);
}
