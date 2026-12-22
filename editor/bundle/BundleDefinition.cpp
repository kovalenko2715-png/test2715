// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleDefinition.h"

#include "Project.h"
#include "asset/Guid.h"
#include "util/AssetDatabase.h"
#include "util/BuildGlob.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <fstream>
#include <set>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    const char* const kBundleKnownKeys[] = {"formatVersion", "scenes", "extraPaths", "includeInBuild", "data", "key"};

    bool isBundleKey(const std::string& key) {
        for (const char* known : kBundleKnownKeys)
            if (key == known) return true;
        return false;
    }

    std::string bundleLower(std::string text) {
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    // what the bundles folder holds now, by name, time and size
    std::string bundleStamp(const fs::path& projectPath) {
        std::string stamp;
        std::error_code ec;
        const fs::path dir = BundleFile::directory(projectPath);
        if (!fs::is_directory(dir, ec)) return stamp;
        std::vector<fs::path> files;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) files.push_back(it->path());
        std::sort(files.begin(), files.end());
        for (const fs::path& file : files) {
            const auto time = fs::last_write_time(file, ec);
            const auto size = fs::file_size(file, ec);
            stamp += FileUtils::pathToUtf8(file.filename()) + ":" + std::to_string(static_cast<long long>(time.time_since_epoch().count())) + ":" +
                     std::to_string(size) + "\n";
        }
        return stamp;
    }

    std::atomic<uint64_t> bundleRevision{1};

}

// ---------------------------------------------------------------- file

fs::path BundleFile::directory(const fs::path& projectPath) {
    return projectPath / "EditorSettings" / "Bundles";
}

fs::path BundleFile::pathOf(const fs::path& projectPath, const std::string& name) {
    return directory(projectPath) / FileUtils::pathFromUtf8(name + EXTENSION);
}

bool BundleFile::isValidName(const std::string& name, std::string* why) {
    auto fail = [why](const std::string& message) {
        if (why) *why = message;
        return false;
    };
    if (name.empty() || name.size() > 64) return fail("a bundle name is 1 to 64 characters");
    auto allowed = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; };
    if (!std::all_of(name.begin(), name.end(), allowed)) {
        // the name it would be: lowercase, anything else an underscore
        std::string suggestion = bundleLower(name);
        for (char& c : suggestion)
            if (!allowed(c)) c = '_';
        return fail("a bundle name is lowercase letters, digits, '-' and '_': \"" + name + "\" could be \"" + suggestion + "\"");
    }
    if (name == BundleDefinition::BASE)
        return fail("base is the implicit bundle (the start scene, the loading scene and every Scenes In Build scene no bundle names): "
                    "pick another name");
    return true;
}

bool BundleFile::parse(const std::string& text, BundleDefinition& out, std::string& error, bool* newer) {
    if (newer) *newer = false;
    YAML::Node root;
    try {
        root = YAML::Load(text);
    } catch (const YAML::Exception& e) {
        error = std::string("not YAML: ") + e.what();
        return false;
    }
    if (!root.IsMap()) {
        error = "not a bundle (a YAML map with formatVersion)";
        return false;
    }
    BundleDefinition bundle;
    bundle.name = out.name;
    try {
        const YAML::Node version = root["formatVersion"];
        if (!version.IsDefined() || !version.IsScalar()) {
            error = "formatVersion is missing";
            return false;
        }
        int format = 0;
        try {
            format = version.as<int>();
        } catch (const YAML::Exception&) {
            error = "formatVersion must be a number";
            return false;
        }
        if (format > BundleDefinition::FORMAT_VERSION) {
            if (newer) *newer = true;
            error = "made by a newer editor: update to edit or export it (formatVersion " + std::to_string(format) + ")";
            return false;
        }
        if (format < 1) {
            error = "formatVersion must be 1";
            return false;
        }
        if (const YAML::Node scenes = root["scenes"]; scenes.IsDefined() && !scenes.IsNull()) {
            if (!scenes.IsSequence()) {
                error = "scenes must be a list of {guid, path}";
                return false;
            }
            for (const YAML::Node& item : scenes) {
                if (!item.IsMap() || !item["guid"].IsScalar()) {
                    error = "scenes must be a list of {guid, path}";
                    return false;
                }
                BundleScene scene;
                scene.guid = item["guid"].Scalar();
                if (item["path"].IsScalar()) scene.path = item["path"].Scalar();
                bundle.scenes.push_back(std::move(scene));
            }
        }
        if (const YAML::Node paths = root["extraPaths"]; paths.IsDefined() && !paths.IsNull()) {
            if (!paths.IsSequence()) {
                error = "extraPaths must be a list of project-relative globs";
                return false;
            }
            for (const YAML::Node& item : paths) {
                if (!item.IsScalar()) {
                    error = "extraPaths must be a list of project-relative globs";
                    return false;
                }
                bundle.extraPaths.push_back(item.Scalar());
            }
        }
        if (const YAML::Node include = root["includeInBuild"]; include.IsDefined() && !include.IsNull()) {
            try {
                bundle.includeInBuild = include.as<bool>();
            } catch (const YAML::Exception&) {
                error = "includeInBuild must be true or false";
                return false;
            }
        }
        if (const YAML::Node data = root["data"]; data.IsDefined() && !data.IsNull()) {
            if (!data.IsMap()) {
                error = "data must be a map of strings to strings";
                return false;
            }
            for (const auto& entry : data) {
                if (!entry.first.IsScalar() || !entry.second.IsScalar()) {
                    error = "data must be a map of strings to strings";
                    return false;
                }
                bundle.data.emplace_back(entry.first.Scalar(), entry.second.Scalar());
            }
        }
        if (const YAML::Node key = root["key"]; key.IsDefined() && !key.IsNull()) {
            if (!key.IsScalar() || !bundles::parseKey(key.Scalar(), bundle.key)) {
                error = "key must be project or own";
                return false;
            }
        }
        bundle.unknown = YAML::Node(YAML::NodeType::Map);
        for (const auto& entry : root) {
            const std::string key = entry.first.Scalar();
            if (!isBundleKey(key)) bundle.unknown[key] = YAML::Clone(entry.second);
        }
    } catch (const YAML::Exception& e) {
        error = e.what();
        return false;
    }
    out = std::move(bundle);
    return true;
}

bool BundleFile::read(const fs::path& file, BundleDefinition& out, std::string& error, bool* newer) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        error = "cannot be read";
        if (newer) *newer = false;
        return false;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    out.name = FileUtils::pathToUtf8(file.stem());
    return parse(text.str(), out, error, newer);
}

std::string BundleFile::encode(const BundleDefinition& bundle) {
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "formatVersion" << YAML::Value << BundleDefinition::FORMAT_VERSION;
    if (!bundle.scenes.empty()) {
        out << YAML::Key << "scenes" << YAML::Value << YAML::BeginSeq;
        for (const BundleScene& scene : bundle.scenes) {
            out << YAML::Flow << YAML::BeginMap << YAML::Key << "guid" << YAML::Value << scene.guid;
            if (!scene.path.empty()) out << YAML::Key << "path" << YAML::Value << scene.path;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
    }
    if (!bundle.extraPaths.empty()) {
        out << YAML::Key << "extraPaths" << YAML::Value << YAML::BeginSeq;
        for (const std::string& path : bundle.extraPaths) out << YAML::DoubleQuoted << path;
        out << YAML::EndSeq;
    }
    if (bundle.includeInBuild) out << YAML::Key << "includeInBuild" << YAML::Value << true;
    if (!bundle.data.empty()) {
        out << YAML::Key << "data" << YAML::Value << YAML::BeginMap;
        for (const auto& [key, value] : bundle.data) out << YAML::Key << YAML::DoubleQuoted << key << YAML::Value << YAML::DoubleQuoted << value;
        out << YAML::EndMap;
    }
    if (bundle.key != BundleKey::Project) out << YAML::Key << "key" << YAML::Value << bundles::keyName(bundle.key);
    if (bundle.unknown.IsMap()) {
        for (const auto& entry : bundle.unknown) out << YAML::Key << entry.first << YAML::Value << entry.second;
    }
    out << YAML::EndMap;
    return std::string(out.c_str()) + "\n";
}

io::WriteResult BundleFile::write(const fs::path& file, const BundleDefinition& bundle) {
    return io::writeFileAtomic(file, encode(bundle));
}

// ---------------------------------------------------------------- the project's bundles

const char* bundles::keyName(BundleKey key) {
    return key == BundleKey::Own ? "own" : "project";
}

bool bundles::parseKey(const std::string& name, BundleKey& out) {
    if (name == "project") out = BundleKey::Project;
    else if (name == "own") out = BundleKey::Own;
    else return false;
    return true;
}

std::vector<BundleEntry> bundles::list(const fs::path& projectPath) {
    std::vector<BundleEntry> entries;
    std::error_code ec;
    const fs::path dir = BundleFile::directory(projectPath);
    if (projectPath.empty() || !fs::is_directory(dir, ec)) return entries;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != BundleFile::EXTENSION || !it->is_regular_file(ec)) continue;
        BundleEntry entry;
        entry.file = it->path();
        entry.name = FileUtils::pathToUtf8(it->path().stem());
        entry.readable = BundleFile::read(entry.file, entry.definition, entry.error, &entry.newer);
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const BundleEntry& a, const BundleEntry& b) { return bundleLower(a.name) < bundleLower(b.name); });
    return entries;
}

const BundleEntry* bundles::find(const std::vector<BundleEntry>& entries, const std::string& name) {
    for (const BundleEntry& entry : entries)
        if (bundleLower(entry.name) == bundleLower(name)) return &entry;
    return nullptr;
}

bool bundles::load(const fs::path& projectPath, const std::string& name, BundleDefinition& out, std::string& error) {
    const std::vector<BundleEntry> entries = list(projectPath);
    const BundleEntry* entry = find(entries, name);
    if (!entry) {
        std::string names;
        for (const BundleEntry& e : entries) names += (names.empty() ? "" : ", ") + e.name;
        error = "no bundle '" + name + "'" +
                (names.empty() ? std::string(" (the project has none: edit_bundle create makes one)") : " (the project has " + names + ")");
        return false;
    }
    if (!entry->readable) {
        error = "bundle '" + entry->name + "' " + entry->error;
        return false;
    }
    out = entry->definition;
    return true;
}

uint64_t bundles::revision() {
    return bundleRevision.load();
}

void bundles::touch() {
    bundleRevision.fetch_add(1);
}

const std::vector<BundleEntry>& bundles::view(const fs::path& projectPath) {
    static fs::path project;
    static uint64_t seen = 0;
    static std::vector<BundleEntry> entries;
    static std::string stamp;
    static std::chrono::steady_clock::time_point checked;
    const auto now = std::chrono::steady_clock::now();
    if (project != projectPath || now - checked > std::chrono::seconds(1)) {
        checked = now;
        std::string latest = bundleStamp(projectPath);
        if (project != projectPath || latest != stamp) {
            stamp = std::move(latest);
            touch();
        }
    }
    if (project != projectPath || seen != revision()) {
        project = projectPath;
        seen = revision();
        entries = list(projectPath);
    }
    return entries;
}

// ---------------------------------------------------------------- the registry

BundleRegistry::BundleRegistry(const Project& project) : project(project), list(bundles::view(project.getProjectPath())) {
    readProject();
}

BundleRegistry::BundleRegistry(const Project& project, std::vector<BundleEntry> entries) : project(project), list(std::move(entries)) {
    readProject();
}

void BundleRegistry::readProject() {
    const AssetDatabase& database = project.getAssetDatabase();
    auto guidOf = [&](uint32_t sceneId) {
        for (const SceneProject& scene : project.getScenes())
            if (scene.id == sceneId && !scene.filepath.empty()) {
                const Guid guid = database.getAssetGuid(scene.filepath);
                return guid.isNull() ? std::string() : guid.str();
            }
        return std::string();
    };
    startGuid = project.getStartSceneId() != 0 ? guidOf(project.getStartSceneId()) : std::string();
    loadingGuid = project.getLoadingSettings().sceneId != 0 ? guidOf(project.getLoadingSettings().sceneId) : std::string();
    for (const SceneProject& scene : project.getScenes()) {
        if (!scene.inBuild || scene.filepath.empty()) continue;
        const Guid guid = database.getAssetGuid(scene.filepath);
        if (!guid.isNull()) inBuild.push_back(guid.str());
    }
}

std::vector<std::string> BundleRegistry::names() const {
    std::vector<std::string> out = {BundleDefinition::BASE};
    for (const BundleEntry& entry : list) out.push_back(entry.name);
    return out;
}

std::string BundleRegistry::bundleOfScene(const std::string& sceneGuid) const {
    const std::string wanted = Guid::parse(sceneGuid).str();
    if (wanted.empty()) return BundleDefinition::BASE;
    for (const BundleEntry& entry : list) {
        if (!entry.readable) continue;
        for (const BundleScene& scene : entry.definition.scenes)
            if (Guid::parse(scene.guid).str() == wanted) return entry.name;
    }
    return BundleDefinition::BASE;
}

std::vector<std::string> BundleRegistry::baseScenes() const {
    std::vector<std::string> out;
    auto add = [&out](const std::string& guid) {
        if (!guid.empty() && std::find(out.begin(), out.end(), guid) == out.end()) out.push_back(guid);
    };
    add(startGuid);
    add(loadingGuid);
    for (const std::string& guid : inBuild)
        if (bundleOfScene(guid) == BundleDefinition::BASE) add(guid);
    return out;
}

std::vector<std::string> BundleRegistry::scenesOf(const std::string& bundle) const {
    if (bundle == BundleDefinition::BASE) return baseScenes();
    std::vector<std::string> out;
    if (const BundleEntry* entry = bundles::find(list, bundle); entry && entry->readable)
        for (const BundleScene& scene : entry->definition.scenes) out.push_back(Guid::parse(scene.guid).str());
    return out;
}

std::string BundleRegistry::scenePath(const BundleScene& scene) const {
    const fs::path path = project.getAssetDatabase().getPath(Guid::parse(scene.guid));
    return path.empty() ? scene.path : FileUtils::pathToGenericUtf8(path);
}

std::vector<BundleFinding> BundleRegistry::validate() const {
    std::vector<BundleFinding> findings;
    for (const BundleEntry& entry : list) {
        std::vector<BundleFinding> own = validate(entry.name);
        findings.insert(findings.end(), own.begin(), own.end());
    }
    return findings;
}

std::vector<BundleFinding> BundleRegistry::validate(const std::string& bundle) const {
    std::vector<BundleFinding> findings;
    auto add = [&](BundleFinding::Kind kind, const std::string& message) { findings.push_back({bundle, kind, "bundle " + bundle + ": " + message}); };
    const BundleEntry* entry = nullptr;
    for (const BundleEntry& candidate : list)
        if (candidate.name == bundle) entry = &candidate;
    if (!entry) return findings;
    if (!entry->readable) {
        add(BundleFinding::Kind::Unreadable,
            entry->error + (entry->newer ? "" : ": fix or delete EditorSettings/Bundles/" + FileUtils::pathToUtf8(entry->file.filename())));
        return findings;
    }
    const BundleDefinition& definition = entry->definition;
    std::string why;
    if (bundle == BundleDefinition::BASE) {
        add(BundleFinding::Kind::Reserved, "base is the implicit bundle and never a file: rename it");
        if (definition.key == BundleKey::Own)
            add(BundleFinding::Kind::KeyBase, "Key Own cannot apply to base: the first start of a game has no key from its server");
    } else if (!BundleFile::isValidName(bundle, &why)) {
        add(BundleFinding::Kind::Name, why);
    }
    for (const BundleEntry& other : list)
        if (&other != entry && bundleLower(other.name) == bundleLower(bundle)) {
            add(BundleFinding::Kind::Duplicate, "another bundle is named " + other.name + ": rename one of them");
            break;
        }

    if (definition.scenes.empty()) add(BundleFinding::Kind::NoScenes, "it has no scenes: add one from Scenes In Build (a bundle is its scenes and what they use)");
    std::set<std::string> listed;
    for (const BundleScene& scene : definition.scenes) {
        const std::string guid = Guid::parse(scene.guid).str();
        const std::string label = scenePath(scene).empty() ? scene.guid : scenePath(scene);
        const fs::path path = project.getAssetDatabase().getPath(Guid::parse(scene.guid));
        if (path.empty() || path.extension() != ".scene") {
            add(BundleFinding::Kind::SceneMissing, "scene " + label + " is no longer in the project: remove it from the bundle");
            continue;
        }
        if (!listed.insert(guid).second) {
            add(BundleFinding::Kind::SceneTwice, "scene " + label + " is listed twice: remove one");
            continue;
        }
        if (std::find(inBuild.begin(), inBuild.end(), guid) == inBuild.end())
            add(BundleFinding::Kind::SceneNotInBuild,
                "scene " + label + " is not in Scenes In Build: add it there (edit_build_scenes) or remove it from the bundle");
        if (guid == startGuid)
            add(BundleFinding::Kind::StartScene, "scene " + label + " is the start scene, which belongs to base: remove it from the bundle or pick another start scene");
        if (guid == loadingGuid)
            add(BundleFinding::Kind::LoadingScene,
                "scene " + label + " is the loading scene, which belongs to base: remove it from the bundle or pick another loading scene");
        for (const BundleEntry& other : list) {
            if (&other == entry || !other.readable) continue;
            const bool named = std::any_of(other.definition.scenes.begin(), other.definition.scenes.end(),
                                           [&guid](const BundleScene& theirs) { return Guid::parse(theirs.guid).str() == guid; });
            if (named) add(BundleFinding::Kind::SceneTwice, "scene " + label + " is also in bundle " + other.name + ": a scene belongs to one bundle, remove it from one");
        }
    }
    for (const std::string& glob : definition.extraPaths) {
        std::string error;
        if (!buildglob::isValid(glob, error)) add(BundleFinding::Kind::ExtraPath, "Extra Path \"" + glob + "\": " + error);
    }
    std::set<std::string> keys;
    for (const auto& [key, value] : definition.data) {
        if (key.empty()) add(BundleFinding::Kind::Data, "a Data row has no key: name it or remove it");
        else if (!keys.insert(key).second) add(BundleFinding::Kind::Data, "Data key " + key + " is listed twice: keep one");
    }
    return findings;
}
