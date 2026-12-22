// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Lua bytecode in a game (docs/specs/content-bundles.md R55, R56, R62): the engine's loaders run
// a binary chunk from the game's content (main.lua, require, script instances); load, loadfile
// and dofile called by a script refuse one in a release player and take one in a Development
// Build; errors from a chunk that kept its lines name path:line through the engine's handler;
// what read source text or local names works on a chunk without them.

#include "script/LuaBinding.h"
#include "script/LuaReload.h"
#include "debug/ConsoleCommands.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "ecs/EcsTestUtil.h"
#include "Engine.h"
#include "Scene.h"
#include "TestSystem.h"
#include "support/TestTempDir.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <string>

namespace LuaBytecodeLoadTest_cpp {

using namespace jasperengine;

namespace {

    enum class ChunkDebug { KeepLines, Strip };

    int appendChunkBytes(lua_State*, const void* bytes, size_t size, void* data) {
        static_cast<std::string*>(data)->append(static_cast<const char*>(bytes), size);
        return 0;
    }

    // `source` compiled as the editor's export does (editor/bundle/LuaBytecode.cpp): a private
    // state, chunk "@<path>"
    std::string bytecode(const std::string& source, const std::string& path, ChunkDebug debug = ChunkDebug::KeepLines) {
        lua_State* L = luaL_newstate();
        std::string out;
        EXPECT_EQ(luaL_loadbufferx(L, source.data(), source.size(), lua_reload::chunkName(path).c_str(), "t"), LUA_OK)
            << lua_tostring(L, -1);
        EXPECT_EQ(debug == ChunkDebug::KeepLines ? lua_dumpkeeplines(L, appendChunkBytes, &out) : lua_dump(L, appendChunkBytes, &out, 1), 0);
        lua_close(L);
        return out;
    }

    // runs `code` in the engine's state: "" or the error
    std::string runLua(const std::string& code) {
        lua_State* L = LuaBinding::getLuaState();
        const int top = lua_gettop(L);
        std::string error;
        if (luaL_loadbuffer(L, code.data(), code.size(), "=test") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK)
            error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
        lua_settop(L, top);
        return error;
    }

    // the engine's development flag for one test, then back
    class DevelopmentBuildScope {
    public:
        explicit DevelopmentBuildScope(bool development) : previous(Engine::isDevelopmentBuild()) {
            Engine::setDevelopmentBuild(development);
        }
        ~DevelopmentBuildScope() { Engine::setDevelopmentBuild(previous); }
    private:
        bool previous;
    };

    // a binary chunk written where loadfile and dofile read it, beside a text one
    struct ChunkFiles {
        test::TestTempDir dir{"lua-bytecode-files"};
        ChunkFiles() {
            test::TestTempDir::write(dir / "binary.luac", bytecode("return 7", "binary.lua"));
            test::TestTempDir::write(dir / "text.lua", "return 8");
            EXPECT_EQ(runLua("BytecodeBinaryFile = '" + (dir / "binary.luac").generic_string() + "'\n"
                             "BytecodeTextFile = '" + (dir / "text.lua").generic_string() + "'\n"), "");
        }
        ~ChunkFiles() {
            runLua("BytecodeBinaryFile = nil; BytecodeTextFile = nil; BytecodeChunk = nil");
        }
    };

    std::string setChunkGlobal() {
        return runLua("BytecodeChunk = string.dump(function() return 7 end)");
    }

}

TEST(LuaBytecodeLoad, EngineLoadersRunBytecodeFromContent) {
    test::TestTempDir dir("lua-bytecode-content");
    test::TestTempDir::write(dir / "main.lua", bytecode("MainRan = 'from bytecode'\n", "main.lua"));
    test::TestTempDir::write(dir / "util.lua", bytecode("return { value = 7 }\n", "util.lua"));
    // a module of an Editor folder whose bytes hold an annotation's text as a string constant:
    // bytecode is never an editor script (the export leaves those out)
    test::TestTempDir::write(dir / "Editor/labels.lua", bytecode("return { label = '---@menu Tools/Label' }\n", "Editor/labels.lua"));
    test::TestTempDir::write(dir / "scripts/counter.lua",
                             bytecode("local Counter = {}\nfunction Counter:init() CounterInits = (CounterInits or 0) + 1 end\nreturn Counter\n",
                                      "scripts/counter.lua"));
    const std::string luaDir = dir.path().string();
    test::TestSystem::get().setPathProvider({nullptr, [luaDir]() { return luaDir; }, nullptr});
    LuaBinding::recreateLuaState();
    LuaBinding::init();
    ASSERT_NE(LuaBinding::getLuaState(), nullptr);

    EXPECT_EQ(runLua("assert(MainRan == 'from bytecode', 'main.lua ran')\n"
                     "assert(require('util').value == 7, 'require loaded the module')\n"
                     "assert(require('Editor.labels').label == '---@menu Tools/Label', 'a string constant is no annotation')"), "");

    {
        Scene scene;
        const Entity entity = test::makeTransformEntity(scene);
        ScriptComponent component;
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.path = "scripts/counter.lua";
        entry.className = "Counter";
        entry.enabled = true;
        component.scripts.push_back(entry);
        scene.addComponent<ScriptComponent>(entity, component);
        LuaBinding::initializeLuaScripts(&scene);
        EXPECT_NE(scene.getComponent<ScriptComponent>(entity).scripts[0].instance, nullptr);
        EXPECT_EQ(runLua("assert(CounterInits == 1, 'the instance ran init')"), "");
        LuaBinding::cleanupLuaScripts(&scene);
    }

    test::TestSystem::get().clearPathProvider();
    LuaBinding::recreateLuaState();
}

TEST(LuaBytecodeLoad, ScriptLoadRefusesBinaryInARelease) {
    DevelopmentBuildScope release(false);
    ChunkFiles files;
    ASSERT_EQ(setChunkGlobal(), "");
    EXPECT_EQ(runLua(R"(
        local refused = "binary chunks are loaded only from the game's content"
        local f, why = load(BytecodeChunk)
        assert(f == nil and why == refused, tostring(why))
        f, why = load(BytecodeChunk, "chunk", "b")
        assert(f == nil and why == refused, tostring(why))
        local pieces = { BytecodeChunk:sub(1, 3), BytecodeChunk:sub(4) }
        f, why = load(function() return table.remove(pieces, 1) end)
        assert(f == nil and why == refused, "a reader's pieces: " .. tostring(why))
        f, why = loadfile(BytecodeBinaryFile)
        assert(f == nil and why == refused, "loadfile: " .. tostring(why))
        local ok, err = pcall(dofile, BytecodeBinaryFile)
        assert(not ok and err == refused, "dofile: " .. tostring(err))
        -- text keeps working, with its chunk name, mode and environment
        assert(load("return 8")() == 8)
        assert(load("return x", "=env", "t", { x = 3 })() == 3)
        f, why = load("return (", "=broken")
        assert(f == nil and why:find("broken:1:"), tostring(why))
        assert(loadfile(BytecodeTextFile)() == 8 and dofile(BytecodeTextFile) == 8)
        f, why = load("return 8", "text", "b")
        assert(f == nil and why:find("attempt to load a text chunk"), "a script that asks for binary only: " .. tostring(why))
    )"), "");
}

TEST(LuaBytecodeLoad, ScriptLoadTakesBinaryInADevelopmentBuild) {
    DevelopmentBuildScope development(true);
    ChunkFiles files;
    ASSERT_EQ(setChunkGlobal(), "");
    EXPECT_EQ(runLua(R"(
        assert(load(BytecodeChunk)() == 7)
        assert(loadfile(BytecodeBinaryFile)() == 7 and dofile(BytecodeBinaryFile) == 7)
        local f, why = load(BytecodeChunk, "chunk", "t")
        assert(f == nil and why:find("attempt to load a binary chunk"), "the script's own mode still holds: " .. tostring(why))
    )"), "");
}

TEST(LuaBytecodeLoad, TracebacksNameThePathUnlessStripped) {
    lua_State* L = LuaBinding::getLuaState();
    const std::string source = "local function fail()\n    error('boom')\nend\nfail()\n";
    for (const ChunkDebug debug : {ChunkDebug::KeepLines, ChunkDebug::Strip}) {
        const std::string chunk = bytecode(source, "scripts/boom.lua", debug);
        const int top = lua_gettop(L);
        ASSERT_EQ(luaL_loadbuffer(L, chunk.data(), chunk.size(), "=unused"), LUA_OK);
        ASSERT_NE(LuaBinding::pcallWithTraceback(L, 0, 0), LUA_OK);
        const std::string message = LuaBinding::getLuaStackErrorString(L, -1);
        lua_settop(L, top);
        if (debug == ChunkDebug::KeepLines) {
            EXPECT_EQ(message.rfind("scripts/boom.lua:2: boom", 0), 0u) << message;
            EXPECT_NE(message.find("scripts/boom.lua:4:"), std::string::npos) << "the traceback's caller line: " << message;
        } else {
            EXPECT_EQ(message.rfind("boom", 0), 0u) << message;
            EXPECT_EQ(message.find("boom.lua"), std::string::npos) << message;
        }
    }
}

// DebugOverlay.addCommand's owner is the calling method's self, found by its name; a chunk
// without local names still gives it, so the script's release takes its command
TEST(LuaBytecodeLoad, ConsoleCommandOwnerFromAMethodWithoutNames) {
    lua_State* L = LuaBinding::getLuaState();
    console::reset();
    console::setCommandsEnabled(true);
    const std::string chunk = bytecode(
        "BytecodeOwner = {}\n"
        "function BytecodeOwner:init()\n"
        "    DebugOverlay.addCommand{name = 'bytecodefly', run = function() self.flew = true end}\n"
        "end\n"
        "BytecodeOwner:init()\n", "scripts/owner.lua");
    ASSERT_EQ(luaL_loadbuffer(L, chunk.data(), chunk.size(), "=unused"), LUA_OK);
    ASSERT_EQ(lua_pcall(L, 0, 0, 0), LUA_OK) << lua_tostring(L, -1);
    ASSERT_NE(console::find("bytecodefly"), nullptr);
    lua_getglobal(L, "BytecodeOwner");
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    LuaBinding::removeScriptSubscriptions(ref);
    LuaBinding::releaseLuaRef(ref);
    EXPECT_EQ(console::find("bytecodefly"), nullptr) << "the owner took it";
    runLua("BytecodeOwner = nil");
    console::reset();
}

}  // namespace LuaBytecodeLoadTest_cpp
