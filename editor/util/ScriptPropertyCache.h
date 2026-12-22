// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SCRIPTPROPERTYCACHE_H
#define SCRIPTPROPERTYCACHE_H

#include "component/ScriptComponent.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // A stored value a refresh moved to its property's new default, because it held the old one:
    // the scene file changes with the next save
    struct FollowedDefault {
        std::string owner;     // the scene, or the prefab file
        std::string script;    // the script's file, as its entry names it
        std::string property;
        std::string from;      // the old default, as JSON
        std::string to;        // the new default, as JSON
        int count = 1;         // GameObjects
    };

    // The declared properties of script files for one refresh pass (Play, a scene opened, files
    // changed): each Lua file runs once and each C++ header is parsed once, however many
    // GameObjects use it. Saved files only, never code being edited.
    class ScriptPropertyCache {
    public:
        ScriptPropertyCache() = default;
        ScriptPropertyCache(const ScriptPropertyCache&) = delete;
        ScriptPropertyCache& operator=(const ScriptPropertyCache&) = delete;
        // logs the values the pass moved to new defaults that nobody took
        ~ScriptPropertyCache();

        // entry's properties as its saved Lua file declares them; entry keeps its own on a load
        // or run error (reported once per file)
        void loadLua(ScriptEntry& entry, const std::filesystem::path& luaFile);
        // the DPROPERTY fields of a C++ script header; none when it can't be read (missing)
        std::optional<std::vector<ScriptProperty>> cppProperties(const std::filesystem::path& header);

        // a value of the pass that followed its new default (counted with the same ones)
        void addFollowedDefault(const FollowedDefault& followed);
        // what the pass followed so far, forgotten (no longer logged by the destructor)
        std::vector<FollowedDefault> takeFollowedDefaults();
        // one Console line per property and owner
        static void logFollowedDefaults(const std::vector<FollowedDefault>& followed);

    private:
        struct LuaFile {
            bool ok = false;
            std::vector<ScriptProperty> properties;
        };
        std::map<std::filesystem::path, LuaFile> luaFiles;
        std::map<std::filesystem::path, std::optional<std::vector<ScriptProperty>>> headers;
        std::vector<FollowedDefault> followedDefaults;
    };

}

#endif // SCRIPTPROPERTYCACHE_H
