// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleManifest.h"

#include <cstdio>

namespace jasperengine::bundle {

using nlohmann::json;

namespace {

    json manifestPropertiesJson(const std::vector<ScriptProperty>& properties) {
        json out = json::array();
        for (const ScriptProperty& property : properties) out.push_back({{"name", property.name}, {"kind", property.kind}});
        return out;
    }

    std::vector<ScriptProperty> manifestPropertiesFrom(const json& in) {
        std::vector<ScriptProperty> out;
        for (const json& property : in) out.push_back({property.at("name").get<std::string>(), property.at("kind").get<std::string>()});
        return out;
    }

    // "1.14" -> 1, 14; false for anything else
    bool manifestParseFormat(const std::string& text, uint16_t& major, uint16_t& minor) {
        unsigned a = 0, b = 0;
        char tail = 0;
        if (std::sscanf(text.c_str(), "%u.%u%c", &a, &b, &tail) != 2 || a > 0xFFFF || b > 0xFFFF) return false;
        major = uint16_t(a);
        minor = uint16_t(b);
        return true;
    }

}

json BundleManifest::toJson() const {
    json out;
    out["schemaVersion"] = SCHEMA_MAJOR;
    out["schemaMinor"] = SCHEMA_MINOR;
    out["name"] = name;
    out["buildStamp"] = buildStamp;
    out["version"] = version;
    out["platform"] = platform;
    out["shaderLanguage"] = shaderLanguage;
    out["textureFamilies"] = textureFamilies;
    out["contentFormat"] = std::to_string(contentMajor) + "." + std::to_string(contentMinor);
    out["modules"] = modules;
    out["scriptClasses"] = scriptClasses;
    out["scenes"] = json::array();
    for (const BundleScene& scene : scenes)
        out["scenes"].push_back({{"id", scene.id}, {"name", scene.name}, {"file", scene.file}, {"involved", scene.involved}, {"active", scene.active}});
    out["prefabs"] = json::array();
    for (const BundlePrefab& prefab : prefabs) out["prefabs"].push_back({{"guid", prefab.guid}, {"name", prefab.name}, {"file", prefab.file}});
    out["data"] = data;
    if (!settings.is_null()) out["settings"] = settings;
    if (startScene != 0) out["startScene"] = startScene;
    out["key"] = key == BundleKey::Own ? "own" : "project";
    json fileMap = json::object();
    for (const auto& [path, file] : files)
        fileMap[path] = {{"stored", file.storedSize}, {"size", file.size}, {"method", file.method}, {"sha256", file.sha256}};
    out["files"] = std::move(fileMap);
    out["stringTables"] = stringTables;
    json luaMap = json::object();
    for (const auto& [path, file] : lua) {
        json entry;
        entry["uses"] = file.uses;
        if (file.exportsOpen) {
            entry["exports"] = "open";
        } else {
            entry["exports"] = file.exports;
        }
        if (file.compat != 0) entry["compat"] = file.compat;
        if (file.singleCopy) entry["singleCopy"] = true;
        if (!file.sha256.empty()) entry["sha256"] = file.sha256;
        if (!file.properties.empty()) entry["properties"] = manifestPropertiesJson(file.properties);
        luaMap[path] = std::move(entry);
    }
    out["lua"] = std::move(luaMap);
    json setMap = json::object();
    for (const auto& [script, properties] : scriptProperties) setMap[script] = manifestPropertiesJson(properties);
    out["scriptProperties"] = std::move(setMap);
    return out;
}

ManifestRead BundleManifest::fromJson(const json& in, BundleManifest& out, std::string& error) {
    try {
        if (!in.is_object() || !in.contains("schemaVersion")) {
            error = "bundle.json has no schemaVersion: the bundle is corrupt, export it again";
            return ManifestRead::Malformed;
        }
        const int schema = in.at("schemaVersion").get<int>();
        if (schema > SCHEMA_MAJOR) {
            error = "bundle.json is schema " + std::to_string(schema) + ", this player reads " + std::to_string(SCHEMA_MAJOR) +
                    ": update the app, or export the bundle with the editor of this player's version";
            return ManifestRead::NewerSchema;
        }
        if (schema < 1) {
            error = "bundle.json is schema " + std::to_string(schema) + ": the bundle is corrupt, export it again";
            return ManifestRead::Malformed;
        }
        BundleManifest manifest;
        manifest.name = in.value("name", std::string());
        if (!isValidBundleName(manifest.name)) {
            error = "bundle.json names the bundle '" + manifest.name + "', not a bundle name (lowercase letters, digits, - and _)";
            return ManifestRead::Malformed;
        }
        if (!in.contains("buildStamp")) {
            error = "bundle.json of '" + manifest.name + "' has no buildStamp: export it again";
            return ManifestRead::Malformed;
        }
        manifest.buildStamp = in.at("buildStamp").get<uint64_t>();
        const std::string format = in.value("contentFormat", std::string());
        if (!manifestParseFormat(format, manifest.contentMajor, manifest.contentMinor)) {
            error = "bundle.json of '" + manifest.name + "' has no content format (\"" + format + "\"): export it again";
            return ManifestRead::Malformed;
        }
        manifest.version = in.value("version", std::string());
        manifest.platform = in.value("platform", std::string());
        manifest.shaderLanguage = in.value("shaderLanguage", std::string());
        manifest.textureFamilies = in.value("textureFamilies", std::vector<std::string>{});
        manifest.modules = in.value("modules", std::vector<std::string>{});
        manifest.scriptClasses = in.value("scriptClasses", std::vector<std::string>{});
        for (const json& scene : in.value("scenes", json::array())) {
            BundleScene item;
            item.id = scene.at("id").get<uint32_t>();
            item.name = scene.value("name", std::string());
            item.file = scene.value("file", std::string());
            item.involved = scene.value("involved", std::vector<uint32_t>{item.id});
            item.active = scene.value("active", std::vector<uint32_t>{item.id});
            manifest.scenes.push_back(std::move(item));
        }
        for (const json& prefab : in.value("prefabs", json::array()))
            manifest.prefabs.push_back({prefab.at("guid").get<std::string>(), prefab.value("name", std::string()), prefab.value("file", std::string())});
        manifest.data = in.value("data", std::map<std::string, std::string>{});
        if (const auto it = in.find("settings"); it != in.end()) manifest.settings = *it;
        manifest.startScene = in.value("startScene", 0u);
        const std::string key = in.value("key", std::string("project"));
        if (key != "project" && key != "own") {
            error = "bundle.json of '" + manifest.name + "' has key \"" + key + "\" (project or own): export it again";
            return ManifestRead::Malformed;
        }
        manifest.key = key == "own" ? BundleKey::Own : BundleKey::Project;
        // (named values: items() of a temporary dangles in a range-for before C++23)
        const json fileMap = in.value("files", json::object());
        for (const auto& [path, file] : fileMap.items()) {
            BundleFile item;
            item.storedSize = file.value("stored", uint64_t(0));
            item.size = file.value("size", uint64_t(0));
            item.method = file.value("method", std::string("store"));
            item.sha256 = file.value("sha256", std::string());
            manifest.files.emplace(path, std::move(item));
        }
        manifest.stringTables = in.value("stringTables", std::map<std::string, std::vector<std::string>>{});
        const json luaMap = in.value("lua", json::object());
        for (const auto& [path, entry] : luaMap.items()) {
            LuaFile item;
            item.uses = entry.value("uses", std::map<std::string, std::vector<std::string>>{});
            // absent or anything but a list: open, as the analyser does what it cannot follow (R20)
            const auto exports = entry.find("exports");
            item.exportsOpen = exports == entry.end() || !exports->is_array();
            if (!item.exportsOpen) item.exports = exports->get<std::vector<std::string>>();
            item.compat = entry.value("compat", 0);
            item.singleCopy = entry.value("singleCopy", false);
            item.sha256 = entry.value("sha256", std::string());
            if (const auto properties = entry.find("properties"); properties != entry.end())
                item.properties = manifestPropertiesFrom(*properties);
            manifest.lua.emplace(path, std::move(item));
        }
        const json setMap = in.value("scriptProperties", json::object());
        for (const auto& [script, properties] : setMap.items()) manifest.scriptProperties.emplace(script, manifestPropertiesFrom(properties));
        out = std::move(manifest);
        return ManifestRead::Ok;
    } catch (const json::exception& e) {
        error = std::string("bundle.json: ") + e.what() + ": the bundle is corrupt, export it again";
        return ManifestRead::Malformed;
    }
}

ManifestRead BundleManifest::parse(std::string_view text, BundleManifest& out, std::string& error) {
    const json parsed = json::parse(text.begin(), text.end(), nullptr, false);
    if (parsed.is_discarded()) {
        error = "bundle.json is not valid JSON: the bundle is corrupt, export it again";
        return ManifestRead::Malformed;
    }
    return fromJson(parsed, out, error);
}

bool isValidBundleName(std::string_view name) {
    if (name.empty()) return false;
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    return true;
}

std::string luaModulePackKey(std::string_view requireName) {
    std::string key = "lua/";
    key.reserve(requireName.size() + 8);
    for (const char c : requireName) key += c == '.' ? '/' : c;
    key += ".lua";
    return key;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
