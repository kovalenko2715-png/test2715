// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScriptOverrideNames.h"

#include "component/ScriptComponent.h"

namespace jasperengine::editor::ScriptOverrideNames {

namespace {

    constexpr const char* PREFIX = "scripts[";
    constexpr size_t PREFIX_SIZE = 8;

    bool allDigits(const std::string& text) {
        if (text.empty()) {
            return false;
        }
        for (char c : text) {
            if (c < '0' || c > '9') {
                return false;
            }
        }
        return true;
    }

    // A class name the form can carry: not an index, nothing the form itself uses
    bool usableClassName(const std::string& name) {
        return !name.empty() && !(name[0] >= '0' && name[0] <= '9') && name.find_first_of("[]#") == std::string::npos;
    }

    const std::vector<ScriptEntry>* scriptsOf(EntityRegistry* registry, Entity entity, ComponentType type) {
        if (type != ComponentType::ScriptComponent || !registry || entity == NULL_ENTITY || !registry->isEntityCreated(entity)) {
            return nullptr;
        }
        const ScriptComponent* component = registry->findComponent<ScriptComponent>(entity);
        return component ? &component->scripts : nullptr;
    }

}

bool split(const std::string& name, std::string& script, std::string& field) {
    if (name.compare(0, PREFIX_SIZE, PREFIX) != 0) {
        return false;
    }
    const size_t close = name.find(']', PREFIX_SIZE);
    if (close == std::string::npos || close == PREFIX_SIZE || close + 2 >= name.size() || name[close + 1] != '.') {
        return false;
    }
    script = name.substr(PREFIX_SIZE, close - PREFIX_SIZE);
    field = name.substr(close + 2);
    return true;
}

size_t findScript(const std::vector<ScriptEntry>& scripts, const std::string& script) {
    if (allDigits(script)) {
        // (as the Catalog reads an index: at most 9 digits)
        if (script.size() > 9) {
            return scripts.size();
        }
        const size_t index = static_cast<size_t>(std::stoul(script));
        return index < scripts.size() ? index : scripts.size();
    }
    std::string className = script;
    size_t occurrence = 0;
    const size_t hash = script.rfind('#');
    if (hash != std::string::npos) {
        const std::string count = script.substr(hash + 1);
        if (!allDigits(count) || count.size() > 9) {
            return scripts.size();
        }
        className = script.substr(0, hash);
        occurrence = static_cast<size_t>(std::stoul(count));
    }
    if (!usableClassName(className)) {
        return scripts.size();
    }
    size_t seen = 0;
    for (size_t i = 0; i < scripts.size(); i++) {
        if (scripts[i].className == className) {
            if (seen == occurrence) {
                return i;
            }
            seen++;
        }
    }
    return scripts.size();
}

std::string scriptName(const std::vector<ScriptEntry>& scripts, size_t index) {
    if (index >= scripts.size() || !usableClassName(scripts[index].className)) {
        return std::to_string(index);
    }
    size_t earlier = 0;
    for (size_t i = 0; i < index; i++) {
        if (scripts[i].className == scripts[index].className) {
            earlier++;
        }
    }
    return earlier == 0 ? scripts[index].className : scripts[index].className + "#" + std::to_string(earlier);
}

std::string stableName(EntityRegistry* registry, Entity entity, ComponentType type, const std::string& name) {
    const std::vector<ScriptEntry>* scripts = scriptsOf(registry, entity, type);
    std::string script;
    std::string field;
    if (!scripts || !split(name, script, field) || !allDigits(script)) {
        return name;
    }
    const size_t index = findScript(*scripts, script);
    if (index >= scripts->size()) {
        return name;
    }
    return PREFIX + scriptName(*scripts, index) + "]." + field;
}

std::string indexName(EntityRegistry* registry, Entity entity, ComponentType type, const std::string& name) {
    const std::vector<ScriptEntry>* scripts = scriptsOf(registry, entity, type);
    std::string script;
    std::string field;
    if (!scripts || !split(name, script, field) || allDigits(script)) {
        return name;
    }
    const size_t index = findScript(*scripts, script);
    if (index >= scripts->size()) {
        return name;
    }
    return PREFIX + std::to_string(index) + "]." + field;
}

std::vector<std::string> indexNames(EntityRegistry* registry, Entity entity, ComponentType type, const std::vector<std::string>& names) {
    if (!scriptsOf(registry, entity, type)) {
        return names;
    }
    std::vector<std::string> converted;
    converted.reserve(names.size());
    for (const std::string& name : names) {
        converted.push_back(indexName(registry, entity, type, name));
    }
    return converted;
}

bool sameProperty(EntityRegistry* registry, Entity entity, ComponentType type, const std::string& a, const std::string& b) {
    return a == b || indexName(registry, entity, type, a) == indexName(registry, entity, type, b);
}

std::string findIn(EntityRegistry* registry, Entity entity, ComponentType type, const std::set<std::string>& names, const std::string& name) {
    if (names.count(name)) {
        return name;
    }
    if (!scriptsOf(registry, entity, type)) {
        return std::string();
    }
    const std::string wanted = indexName(registry, entity, type, name);
    for (const std::string& stored : names) {
        if (indexName(registry, entity, type, stored) == wanted) {
            return stored;
        }
    }
    return std::string();
}

}
