// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScriptPropertyCache.h"
#ifdef JASPERENGINE_TEST_RECEIPTS
    #include "../tests/support/ScriptPropertyRuns.h"
#endif

#include "Out.h"
#include "util/ProjectChecks.h"
#include "util/ProjectUtils.h"
#include "util/ScriptParser.h"

using namespace jasperengine;
using namespace jasperengine::editor;

void ScriptPropertyCache::loadLua(ScriptEntry& entry, const std::filesystem::path& luaFile) {
    const std::filesystem::path key = luaFile.lexically_normal();
    auto found = luaFiles.find(key);
    if (found == luaFiles.end()) {
        LuaFile file;
        std::string code;
        if (!ProjectChecks::readFile(key, code)) {
            Out::error("Failed to load Lua script \"%s\": cannot open it", key.string().c_str());
        } else {
            ScriptEntry probe;
#ifdef JASPERENGINE_TEST_RECEIPTS
            ++jasperengine::editor::test::cachedLuaRuns;
#endif
            const ProjectUtils::LuaPropertiesResult result = ProjectUtils::readLuaScriptProperties(probe, code, key.string());
            if (result.status == ProjectUtils::LuaPropertiesResult::LoadError || result.status == ProjectUtils::LuaPropertiesResult::RunError) {
                Out::error("Failed to load Lua script \"%s\": %s", key.string().c_str(), result.message.c_str());
            } else if (result.status == ProjectUtils::LuaPropertiesResult::PropertyError) {
                Out::error("Failed to read the properties of Lua script \"%s\": %s", key.string().c_str(), result.message.c_str());
            } else {
                // a module that returns no table runs as no script, and a `properties` that is not a
                // table declares nothing readable: the fields stay, as an uncached read keeps them
                file.ok = result.returnedTable && (result.noPropertiesField || result.propertiesTable);
                file.properties = probe.properties;
            }
        }
        found = luaFiles.emplace(key, std::move(file)).first;
    }
    if (found->second.ok) {
        entry.properties = found->second.properties;
    }
}

std::optional<std::vector<ScriptProperty>> ScriptPropertyCache::cppProperties(const std::filesystem::path& header) {
    const std::filesystem::path key = header.lexically_normal();
    auto found = headers.find(key);
    if (found == headers.end()) {
        std::optional<std::vector<ScriptProperty>> parsed;
        std::string code;
        if (ProjectChecks::readFile(key, code)) {
            parsed = ScriptParser::parseScriptPropertiesFromString(code, key.string());
        }
        found = headers.emplace(key, std::move(parsed)).first;
    }
    return found->second;
}

ScriptPropertyCache::~ScriptPropertyCache() {
    logFollowedDefaults(followedDefaults);
}

void ScriptPropertyCache::addFollowedDefault(const FollowedDefault& followed) {
    for (FollowedDefault& known : followedDefaults) {
        if (known.owner == followed.owner && known.script == followed.script && known.property == followed.property &&
                known.from == followed.from && known.to == followed.to) {
            known.count += followed.count;
            return;
        }
    }
    followedDefaults.push_back(followed);
}

std::vector<FollowedDefault> ScriptPropertyCache::takeFollowedDefaults() {
    std::vector<FollowedDefault> taken;
    taken.swap(followedDefaults);
    return taken;
}

void ScriptPropertyCache::logFollowedDefaults(const std::vector<FollowedDefault>& followed) {
    for (const FollowedDefault& item : followed) {
        Out::info("%s: property '%s' of %s changed its default from %s to %s; %d GameObject%s holding the old default now hold%s "
                  "the new one (written with the next save; set one back to %s to keep it).",
                  item.owner.c_str(), item.property.c_str(), item.script.c_str(), item.from.c_str(), item.to.c_str(), item.count,
                  item.count == 1 ? "" : "s", item.count == 1 ? "s" : "", item.from.c_str());
    }
}
