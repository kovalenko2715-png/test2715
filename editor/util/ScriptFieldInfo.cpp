// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScriptFieldInfo.h"

#include "Project.h"
#include "util/ProjectChecks.h"
#include "util/ProjectUtils.h"

#include <map>
#include <mutex>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    struct FieldInfoStore {
        std::mutex mutex;
        // by the script's absolute, lexically normal path; a file whose read failed holds nothing
        std::map<fs::path, std::map<std::string, ScriptPropertyAttributes>> files;
    };

    FieldInfoStore& fieldInfoStore() {
        static auto* store = new FieldInfoStore();
        return *store;
    }

    bool storedAttributes(const fs::path& file, const std::string& property, bool& known, ScriptPropertyAttributes& out) {
        FieldInfoStore& store = fieldInfoStore();
        std::scoped_lock lock(store.mutex);
        const auto found = store.files.find(file);
        known = found != store.files.end();
        if (!known) return false;
        const auto declared = found->second.find(property);
        if (declared == found->second.end()) return false;
        out = declared->second;
        return true;
    }

}

void ScriptFieldInfo::record(const fs::path& file, const std::vector<ScriptProperty>& properties) {
    std::map<std::string, ScriptPropertyAttributes> declared;
    for (const ScriptProperty& property : properties) declared[property.name] = property.attributes;
    FieldInfoStore& store = fieldInfoStore();
    std::scoped_lock lock(store.mutex);
    store.files[file.lexically_normal()] = std::move(declared);
}

ScriptPropertyAttributes ScriptFieldInfo::attributes(Project* project, const ScriptEntry& entry, const std::string& property) {
    ScriptPropertyAttributes out;
    if (!project || entry.type != ScriptType::LUA) return out;
    const fs::path file = project->scriptPropertyFile(entry);
    if (file.empty()) return out;
    bool known = false;
    if (storedAttributes(file, property, known, out) || known) return out;

    // not read in this session (a GameObject whose scene refresh has not run): read once, quietly (a
    // successful read records itself). A read that declares nothing leaves an empty record, so the next
    // look does not run the file again
    ScriptEntry probe = entry;
    std::string code;
    if (ProjectChecks::readFile(file, code)) ProjectUtils::readLuaScriptProperties(probe, code, file.string());
    {
        FieldInfoStore& store = fieldInfoStore();
        std::scoped_lock lock(store.mutex);
        store.files.emplace(file, std::map<std::string, ScriptPropertyAttributes>());
    }
    storedAttributes(file, property, known, out);
    return out;
}

ScriptProperty ScriptFieldInfo::withAttributes(Project* project, const ScriptEntry& entry, const ScriptProperty& property) {
    ScriptProperty out = property;
    out.attributes = attributes(project, entry, property.name);
    return out;
}

std::vector<ScriptPropertyIssue> ScriptFieldInfo::issues(Project* project, const ScriptEntry& entry, const ScriptProperty& property) {
    return scriptPropertyIssues(withAttributes(project, entry, property));
}
