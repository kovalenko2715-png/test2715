// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What the Lua loader asks the mounted content bundles (docs/specs/content-bundles.md R21): which
// copy of a Lua file the scripts of a bundle see. Installed by the bundle runtime when a game has
// bundles; without one the loader reads lua:// through Data::open as it always did.

#include "Export.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine {

    struct LuaChunkSource {
        int bundle = -1;            // the view later requires from this chunk resolve in (-1: none)
        std::string identity;       // one module instance per identity: the path and its content hash
        std::vector<uint8_t> bytes; // the file: source text or bytecode
    };

    class JASPERENGINE_API LuaContentViews {
    public:
        virtual ~LuaContentViews() = default;
        // The copy of lua://<luaPath> ("shared/Economy.lua") that scripts of viewBundle see
        // (-1: the newest copy any active bundle holds). False: no bundle holds it.
        virtual bool readLua(int viewBundle, const std::string& luaPath, LuaChunkSource& out) = 0;
        // The bundle a scene came from: its attached scripts load through that view (-1: none)
        virtual int bundleOfScene(uint32_t sceneId) = 0;
        // Changes whenever the answers above may have changed (a mount)
        virtual uint64_t generation() = 0;
    };

    // nullptr (the default): no bundles. Main thread; the object must outlive its installation.
    JASPERENGINE_API void setLuaContentViews(LuaContentViews* views);
    JASPERENGINE_API LuaContentViews* luaContentViews();

}
