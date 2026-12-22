// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxDesignerPrefs.h"

#include "DocumentFile.h"
#include "Out.h"
#include "Workspace.h"
#include "util/FileUtils.h"
#include "util/SafeWrite.h"

#include <exception>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    // the node of `key` when it holds a scalar (null otherwise)
    YAML::Node vfxPrefsScalar(const YAML::Node& root, const std::string& key) {
        if (!root || !root.IsMap()) return YAML::Node();
        const YAML::Node node = root[key];
        if (!node || !node.IsScalar()) return YAML::Node();
        return node;
    }

    bool vfxPrefsHas(const YAML::Node& root, const std::string& key) {
        if (!root || !root.IsMap()) return false;
        // a const lookup: the non-const one would add the key
        const YAML::Node node = root[key];
        return node.IsDefined() && !node.IsNull();
    }

}

vfxedit::VfxDesignerPrefs& vfxedit::VfxDesignerPrefs::editor() {
    static VfxDesignerPrefs prefs;
    return prefs;
}

void vfxedit::VfxDesignerPrefs::clear() {
    project.clear();
    path.clear();
    root = YAML::Node(YAML::NodeType::Map);
    dirty = false;
}

void vfxedit::VfxDesignerPrefs::load(const fs::path& projectPath) {
    clear();
    if (projectPath.empty()) return;
    project = projectPath;
    path = Workspace::getUserDirectory(projectPath) / "visual-effect-designer.yaml";
    std::error_code ec;
    if (!fs::exists(path, ec)) return;
    try {
        const YAML::Node loaded = YAML::LoadFile(path.string());
        if (loaded && loaded.IsMap()) root = loaded;
    } catch (const std::exception& e) {
        Out::warning("Visual Effect Designer: %s could not be read (%s); its view state starts empty", path.string().c_str(), e.what());
    }
}

bool vfxedit::VfxDesignerPrefs::save() {
    if (path.empty() || !dirty) return true;
    const std::string text = "# The Visual Effect Designer's view state for this checkout only (not committed).\n" + YAML::Dump(root) + "\n";
    std::error_code ec;
    safewrite::EditorInternal token(path.parent_path());
    FileUtils::createDirectories(path.parent_path(), ec);
    const io::WriteResult written = DocumentFiles::write(path, text);
    if (!written.ok()) {
        Out::error(DocumentFiles::saveFailureMessage(path, written));
        return false;
    }
    dirty = false;
    return true;
}

std::vector<std::string> vfxedit::VfxDesignerPrefs::strings(const std::string& key) const {
    std::vector<std::string> out;
    if (!vfxPrefsHas(root, key)) return out;
    const YAML::Node& map = root;
    const YAML::Node node = map[key];
    if (!node || !node.IsSequence()) return out;
    for (const YAML::Node& entry : node) {
        if (entry.IsScalar()) out.push_back(entry.Scalar());
    }
    return out;
}

void vfxedit::VfxDesignerPrefs::setStrings(const std::string& key, const std::vector<std::string>& values) {
    if (vfxPrefsHas(root, key) && strings(key) == values) return;
    YAML::Node list(YAML::NodeType::Sequence);
    for (const std::string& value : values) list.push_back(value);
    root[key] = list;
    dirty = true;
}

float vfxedit::VfxDesignerPrefs::number(const std::string& key, float fallback) const {
    const YAML::Node node = vfxPrefsScalar(root, key);
    if (!node) return fallback;
    try {
        return node.as<float>();
    } catch (const std::exception&) {
        return fallback;
    }
}

void vfxedit::VfxDesignerPrefs::setNumber(const std::string& key, float value) {
    if (vfxPrefsScalar(root, key) && number(key, value + 1.0f) == value) return;
    root[key] = value;
    dirty = true;
}

bool vfxedit::VfxDesignerPrefs::flag(const std::string& key, bool fallback) const {
    const YAML::Node node = vfxPrefsScalar(root, key);
    if (!node) return fallback;
    try {
        return node.as<bool>();
    } catch (const std::exception&) {
        return fallback;
    }
}

void vfxedit::VfxDesignerPrefs::setFlag(const std::string& key, bool value) {
    if (vfxPrefsScalar(root, key) && flag(key, !value) == value) return;
    root[key] = value;
    dirty = true;
}

std::string vfxedit::VfxDesignerPrefs::text(const std::string& key, const std::string& fallback) const {
    const YAML::Node node = vfxPrefsScalar(root, key);
    return node ? node.Scalar() : fallback;
}

void vfxedit::VfxDesignerPrefs::setText(const std::string& key, const std::string& value) {
    if (vfxPrefsScalar(root, key) && text(key) == value) return;
    root[key] = value;
    dirty = true;
}
