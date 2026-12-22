// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "util/FbxImporter.h"
#include "io/AtomicFile.h"

#include "command/type/SetAssetMetaCmd.h"
#include "model/ModelImportSettings.h"
#include "util/FileUtils.h"
#include "util/SafeWrite.h"
#include "util/GlbBuilder.h"
#include "util/Util.h"
#include "subsystem/MeshSystem.h"

#include "ufbx.h"
#include "json.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace jasperengine::editor {

namespace {

// Bump when the output changes, to redo existing imports (2: submeshes follow the material slots,
// spec S94 F42)
constexpr int IMPORTER_VERSION = 2;
// The first importer whose submeshes follow the material slots: an older import has the Used
// Materials order and no options in its marker
constexpr int SLOT_ORDER_IMPORTER_VERSION = 2;
// Bump when the model parts a scene saves (node entities, submesh indices) change for every file:
// part of the source id, which tells an export that a saved scene's parts are old
constexpr int PARTS_VERSION = 1;
constexpr const char* IMPORT_EXTRAS_KEY = "jasperengineFbxImport";

constexpr size_t MAX_UFBX_WARNINGS = 10;

// A file read within this long of its last write can be written again, at the same size, inside
// the same tick of the clock that dates writes (15.6 ms on Windows, 2 s on FAT): its size and time
// then match the new contents too, so what was read from it is not kept (git's racily clean
// entries). Only a file written that recently is read again.
constexpr std::chrono::seconds STAMP_SETTLE_TIME{2};

// Whether what was read from a file at readAt (taken before its size and time) can be kept until
// its size or time changes
bool isStampTrusted(fs::file_time_type written, fs::file_time_type readAt) {
    return written + STAMP_SETTLE_TIME < readAt;
}

struct FileStamp {
    uintmax_t size = 0;
    fs::file_time_type time;
    bool trusted = false;
    std::string hash;
};

struct Dependency {
    std::string path; // relative to the FBX when possible
    std::string hash;
    bool linked = false; // referenced by URI, not embedded
};

// A texture the FBX names and where it was found, empty when nowhere
struct TextureEntry {
    GlbBuilder::TextureRef texture;
    std::string path;
};

struct ImportInfo {
    int version = 0;
    std::vector<Dependency> files; // the FBX first
    std::vector<TextureEntry> textures;
    std::string options;           // FbxImporter::Options::canonical
    bool materials = true;          // Material Creation Mode Import (absent from the marker)
    std::vector<std::string> warnings;
};

// The Material Creation Mode of an FBX's meta sidecar, read again when the sidecar changes
struct MaterialMode {
    uintmax_t size = 0;
    fs::file_time_type time;
    bool trusted = false;
    std::optional<bool> materials;   // absent: the project's default
};

struct CachedInfo {
    uintmax_t size = 0;
    fs::file_time_type time;
    bool trusted = false;
    ImportInfo info;
};

std::mutex importMutex;
std::mutex cacheMutex;
// the last reimport of each FBX that moved its nodes, by its normalized path (cacheMutex)
struct StoredRelayout {
    FbxImporter::Result::Relayout relayout;
    bool reported = false;
};
std::unordered_map<std::string, StoredRelayout> relayouts;
std::unordered_map<std::string, FileStamp> fileStamps;
std::unordered_map<std::string, CachedInfo> importInfos;
std::unordered_map<std::string, MaterialMode> materialModes;
std::atomic<bool> defaultMaterials{true};
// the open project's FBX Submesh Order is Used Materials (FbxImporter::setDefaultUsedMaterialsOrder)
std::atomic<bool> defaultUsedMaterialsOrder{false};
// the open project's Collapse Single Root (FbxImporter::setDefaultCollapsesSingleRoot)
std::atomic<bool> defaultCollapse{false};

// Whether the FBX's import makes materials (Material Creation Mode Import), its sidecar's mode or
// else the project's: a model without a sidecar costs one failed stat
bool createsMaterials(const fs::path& fbxPath) {
    const fs::path meta = SetAssetMetaCmd::metaPathOf(fbxPath);
    const fs::file_time_type readAt = fs::file_time_type::clock::now();
    std::error_code ec;
    const uintmax_t size = fs::file_size(meta, ec);
    if (ec) {
        return defaultMaterials.load();
    }
    const fs::file_time_type time = fs::last_write_time(meta, ec);
    if (ec) {
        return defaultMaterials.load();
    }
    const std::string key = FileUtils::pathToGenericUtf8(fbxPath.lexically_normal());
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        auto it = materialModes.find(key);
        if (it != materialModes.end() && it->second.trusted && it->second.size == size && it->second.time == time) {
            return it->second.materials.value_or(defaultMaterials.load());
        }
    }
    // a section that does not read is the default
    ModelImportSettings settings;
    ModelImportSettings::parse(SetAssetMetaCmd::read(fbxPath, ModelImportSettings::metaKey), settings);
    std::optional<bool> materials;
    if (settings.materialCreationMode) {
        materials = *settings.materialCreationMode == MaterialCreationMode::Import;
    }
    std::lock_guard<std::mutex> lock(cacheMutex);
    materialModes[key] = {size, time, isStampTrusted(time, readAt), materials};
    return materials.value_or(defaultMaterials.load());
}

// FNV-1a, since mtimes do not survive a git clone
std::string hashContents(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    uint64_t hash = 1469598103934665603ull;
    std::vector<char> chunk(1 << 20);
    while (file) {
        file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize count = file.gcount();
        for (std::streamsize i = 0; i < count; i++) {
            hash ^= static_cast<unsigned char>(chunk[static_cast<size_t>(i)]);
            hash *= 1099511628211ull;
        }
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

// Cached until the file's size or mtime changes
std::string hashFile(const fs::path& path) {
    const fs::file_time_type readAt = fs::file_time_type::clock::now();
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (ec) {
        return {};
    }
    const fs::file_time_type time = fs::last_write_time(path, ec);
    if (ec) {
        return {};
    }

    const std::string key = FileUtils::pathToGenericUtf8(path.lexically_normal());
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        auto it = fileStamps.find(key);
        if (it != fileStamps.end() && it->second.trusted && it->second.size == size && it->second.time == time) {
            return it->second.hash;
        }
    }

    std::string hash = hashContents(path);
    if (!hash.empty()) {
        std::lock_guard<std::mutex> lock(cacheMutex);
        fileStamps[key] = {size, time, isStampTrusted(time, readAt), hash};
    }
    return hash;
}

bool readGlbJson(const fs::path& path, Json& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    // magic, version, length, then the first chunk's length and type
    uint32_t header[5];
    if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) {
        return false;
    }
    if (header[0] != 0x46546C67u || header[1] != 2 || header[4] != 0x4E4F534Au) {
        return false;
    }
    std::string text(header[3], '\0');
    if (!file.read(text.data(), static_cast<std::streamsize>(text.size()))) {
        return false;
    }
    out = Json::parse(text, nullptr, false);
    return !out.is_discarded();
}

ImportInfo readImportInfo(const fs::path& glbPath) {
    const fs::file_time_type readAt = fs::file_time_type::clock::now();
    std::error_code ec;
    const uintmax_t size = fs::file_size(glbPath, ec);
    if (ec) {
        return {};
    }
    const fs::file_time_type time = fs::last_write_time(glbPath, ec);
    if (ec) {
        return {};
    }

    const std::string key = FileUtils::pathToGenericUtf8(glbPath.lexically_normal());
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        auto it = importInfos.find(key);
        if (it != importInfos.end() && it->second.trusted && it->second.size == size && it->second.time == time) {
            return it->second.info;
        }
    }

    ImportInfo info;
    Json doc;
    if (readGlbJson(glbPath, doc)) {
        // A file without the marker, or a damaged one, reads as no import
        try {
            const Json& data = doc.at("asset").at("extras").at(IMPORT_EXTRAS_KEY);
            info.version = data.value("version", 0);
            info.options = data.value("options", "");
            for (const Json& entry : data.value("files", Json::array())) {
                Dependency dependency;
                dependency.path = entry.at("path").get<std::string>();
                dependency.hash = entry.value("hash", "");
                dependency.linked = entry.value("linked", false);
                info.files.push_back(dependency);
            }
            for (const Json& entry : data.value("textures", Json::array())) {
                info.textures.push_back({{entry.value("filename", ""), entry.value("relative", ""), entry.value("absolute", "")},
                    entry.value("path", "")});
            }
            info.materials = data.value("materials", true);
            for (const Json& warning : data.value("warnings", Json::array())) {
                if (warning.is_string()) info.warnings.push_back(warning.get<std::string>());
            }
        } catch (const Json::exception&) {
            info = ImportInfo();
        }
    }

    std::lock_guard<std::mutex> lock(cacheMutex);
    importInfos[key] = {size, time, isStampTrusted(time, readAt), info};
    return info;
}

// The marker of a loaded model
ImportInfo readImportInfo(const tinygltf::Model& model) {
    ImportInfo info;
    auto text = [](const tinygltf::Value& object, const char* key) {
        return object.Has(key) && object.Get(key).IsString() ? object.Get(key).Get<std::string>() : std::string();
    };
    if (!model.asset.extras.Has(IMPORT_EXTRAS_KEY) || !model.asset.extras.Get(IMPORT_EXTRAS_KEY).Has("files")) {
        return info;
    }
    const tinygltf::Value& data = model.asset.extras.Get(IMPORT_EXTRAS_KEY);
    if (data.Has("version")) {
        info.version = data.Get("version").GetNumberAsInt();
    }
    info.options = text(data, "options");
    const tinygltf::Value& files = data.Get("files");
    for (size_t i = 0; i < files.ArrayLen(); i++) {
        const tinygltf::Value& entry = files.Get(i);
        Dependency dependency;
        dependency.path = text(entry, "path");
        dependency.hash = text(entry, "hash");
        dependency.linked = entry.Has("linked") && entry.Get("linked").IsBool() && entry.Get("linked").Get<bool>();
        info.files.push_back(dependency);
    }
    return info;
}

// An atomic write (io::writeFileAtomic, Cache: the import is made again from the .fbx), so a
// reader never sees half a file; the temporary sibling is named by this process and a counter,
// so another writer (a second editor on the project) cannot truncate or take it, and the
// publish is retried while a reader or virus scan holds the target on Windows
bool writeFile(const fs::path& path, const std::vector<unsigned char>& bytes, std::string& error) {
    io::AtomicWriteOptions options;
    options.durability = io::Durability::Cache;
    const io::WriteResult written = io::writeFileAtomic(path,
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), options);
    if (!written.ok()) {
        error = "Could not write " + FileUtils::pathToUtf8(path) + ": " + io::describeWriteError(written);
        return false;
    }
    return true;
}

fs::path resolveDependency(const fs::path& fbxPath, const std::string& path) {
    fs::path file = FileUtils::pathFromUtf8(path);
    if (file.is_relative()) {
        file = fbxPath.parent_path() / file;
    }
    return file.lexically_normal();
}

std::string optionsHash(const std::string& text) {
    uint32_t hash = 2166136261u;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 16777619u;
    }
    char out[9];
    std::snprintf(out, sizeof(out), "%08x", static_cast<unsigned>(hash));
    return out;
}

// Options that change the parts (a rest pose moves the nodes) give another id
std::string makeSourceId(const std::string& hash, const std::string& options) {
    if (hash.empty()) {
        return {};
    }
    return std::to_string(PARTS_VERSION) + "-" + hash + (options.empty() ? std::string() : "-" + optionsHash(options));
}

// The glTF JSON of .glb bytes
bool glbJsonOf(const std::vector<unsigned char>& bytes, Json& out) {
    uint32_t header[5];
    if (bytes.size() < sizeof(header)) {
        return false;
    }
    std::memcpy(header, bytes.data(), sizeof(header));
    if (header[0] != 0x46546C67u || header[4] != 0x4E4F534Au || bytes.size() < sizeof(header) + header[3]) {
        return false;
    }
    out = Json::parse(bytes.begin() + sizeof(header), bytes.begin() + sizeof(header) + header[3], nullptr, false);
    return !out.is_discarded();
}

// Each mesh's submeshes by material name, to tell what a reimport moved
std::vector<std::pair<std::string, std::vector<std::string>>> submeshMaterials(const Json& doc) {
    std::vector<std::pair<std::string, std::vector<std::string>>> out;
    const Json materials = doc.value("materials", Json::array());
    for (const Json& mesh : doc.value("meshes", Json::array())) {
        std::vector<std::string> names;
        for (const Json& primitive : mesh.value("primitives", Json::array())) {
            const bool empty = primitive.contains("extras") && primitive["extras"].value("fbxEmptySlot", false);
            const int material = primitive.value("material", -1);
            names.push_back(empty ? std::string("(empty slot)") : material >= 0 && material < static_cast<int>(materials.size())
                ? materials[static_cast<size_t>(material)].value("name", std::string()) : std::string());
        }
        out.emplace_back(mesh.value("name", std::string()), names);
    }
    return out;
}

// Where each node of an import stands under the model, by its name (the importer's names are
// unique): ModelSubClips' rule, a collapsed root ("" , the model itself) leaving its children
// without a parent; and that root's index (-1 without one)
struct NodeLayout {
    std::map<std::string, std::string> paths;
    int collapsed = -1;
};

NodeLayout nodeLayoutOf(const Json& doc) {
    NodeLayout out;
    const Json nodes = doc.value("nodes", Json::array());
    const Json scenes = doc.value("scenes", Json::array());
    const int sceneIndex = doc.value("scene", 0);
    if (sceneIndex >= 0 && static_cast<size_t>(sceneIndex) < scenes.size()) {
        const Json& root = scenes[static_cast<size_t>(sceneIndex)];
        const Json roots = root.value("nodes", Json::array());
        const Json extras = root.value("extras", Json::object());
        if (roots.size() == 1 && roots[0].is_number_integer() && extras.is_object() &&
                extras.value(MeshSystem::GLTF_COLLAPSED_ROOT_KEY, false)) {
            out.collapsed = roots[0].get<int>();
        }
    }
    std::vector<int> parents(nodes.size(), -1);
    for (size_t i = 0; i < nodes.size(); i++) {
        if (static_cast<int>(i) == out.collapsed) {
            continue;
        }
        for (const Json& child : nodes[i].value("children", Json::array())) {
            if (child.is_number_integer() && child.get<int>() >= 0 && child.get<size_t>() < nodes.size() && child.get<size_t>() != i) {
                parents[child.get<size_t>()] = static_cast<int>(i);
            }
        }
    }
    auto nameOf = [&](size_t i) {
        const std::string name = nodes[i].value("name", std::string());
        return name.empty() ? "Node " + std::to_string(i) : name;
    };
    for (size_t i = 0; i < nodes.size(); i++) {
        std::string path;
        if (static_cast<int>(i) != out.collapsed) {
            path = nameOf(i);
            int current = parents[i];
            for (size_t steps = 0; current >= 0 && steps <= nodes.size(); steps++) {
                path = nameOf(static_cast<size_t>(current)) + "/" + path;
                current = parents[static_cast<size_t>(current)];
            }
        }
        out.paths[nameOf(i)] = path;
    }
    return out;
}

// What a reimport changed in where the nodes stand (Collapse Single Root turned on or off)
FbxImporter::Result::Relayout relayoutOf(const Json& previous, const Json& current) {
    FbxImporter::Result::Relayout out;
    const NodeLayout before = nodeLayoutOf(previous);
    const NodeLayout after = nodeLayoutOf(current);
    for (const auto& [name, path] : after.paths) {
        auto old = before.paths.find(name);
        if (old != before.paths.end() && old->second != path) {
            out.paths.emplace_back(old->second, path);
        }
    }
    out.changed = !out.paths.empty() || (before.collapsed >= 0) != (after.collapsed >= 0);
    if (!out.changed) {
        return out;
    }
    out.collapsed = after.collapsed >= 0;
    const Json& doc = out.collapsed ? current : previous;
    const int root = out.collapsed ? after.collapsed : before.collapsed;
    const Json nodes = doc.value("nodes", Json::array());
    if (root >= 0 && static_cast<size_t>(root) < nodes.size()) {
        const Json& node = nodes[static_cast<size_t>(root)];
        out.rootName = node.value("name", std::string());
        out.rootTranslation = node.value("translation", std::vector<double>());
        out.rootRotation = node.value("rotation", std::vector<double>());
        out.rootScale = node.value("scale", std::vector<double>());
    }
    return out;
}

std::string joinedNames(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ", ") + (name.empty() ? std::string("(no material)") : name);
    }
    return out;
}

// The marker that ties a .glb to the files it was imported from, with what the import made of it
// (its options, no materials) and its warnings (the import report: inspect_models, the Model Importer)
tinygltf::Value describeImport(const GlbBuilder& builder, const fs::path& fbxPath, const fs::path& assetsRoot, const std::string& options,
                               bool materials, const std::vector<std::string>& warnings) {
    const fs::path fbxDir = fbxPath.parent_path().lexically_normal();
    // Relative to the FBX when part of the project
    auto pathOf = [&](const fs::path& path) {
        const fs::path normal = path.lexically_normal();
        const bool relative = Util::isInsidePath(normal, fbxDir) || Util::isInsidePath(normal, assetsRoot);
        return FileUtils::pathToGenericUtf8(relative ? normal.lexically_relative(fbxDir) : normal);
    };
    auto describe = [&](const fs::path& path) {
        tinygltf::Value::Object entry;
        entry["path"] = tinygltf::Value(pathOf(path));
        entry["hash"] = tinygltf::Value(hashFile(path.lexically_normal()));
        if (builder.isLinked(path)) {
            entry["linked"] = tinygltf::Value(true);
        }
        return tinygltf::Value(entry);
    };

    tinygltf::Value::Array files = {describe(fbxPath)};
    for (const fs::path& dependency : builder.getDependencies()) {
        files.push_back(describe(dependency));
    }
    tinygltf::Value::Array textures;
    for (const GlbBuilder::TextureLookup& lookup : builder.getTextureLookups()) {
        textures.emplace_back(tinygltf::Value::Object{{"filename", tinygltf::Value(lookup.texture.filename)},
            {"relative", tinygltf::Value(lookup.texture.relative)}, {"absolute", tinygltf::Value(lookup.texture.absolute)},
            {"path", tinygltf::Value(lookup.found.empty() ? std::string() : pathOf(lookup.found))}});
    }
    tinygltf::Value::Object marker;
    marker["version"] = tinygltf::Value(IMPORTER_VERSION);
    marker["files"] = tinygltf::Value(files);
    if (!options.empty()) {
        marker["options"] = tinygltf::Value(options);
    }
    if (!textures.empty()) {
        marker["textures"] = tinygltf::Value(textures);
    }
    if (!materials) {
        marker["materials"] = tinygltf::Value(false);
    }
    if (!warnings.empty()) {
        tinygltf::Value::Array list;
        for (const std::string& warning : warnings) {
            list.emplace_back(warning);
        }
        marker["warnings"] = tinygltf::Value(list);
    }
    return tinygltf::Value(tinygltf::Value::Object{{IMPORT_EXTRAS_KEY, tinygltf::Value(marker)}});
}

} // namespace

std::string FbxImporter::Options::canonical() const {
    std::string out;
    if (firstFrameRestPose) {
        out += "restPose=first_frame;take=" + restPoseTake + ";";
    }
    if (smoothingGroups) {
        out += "smoothingGroups;";
    }
    if (usedMaterialsOrder) {
        out += "submeshOrder=used_materials;";
    }
    if (collapseSingleRoot) {
        out += "collapseSingleRoot;";
    }
    return out;
}

void FbxImporter::setDefaultUsedMaterialsOrder(bool usedMaterials) {
    defaultUsedMaterialsOrder.store(usedMaterials);
}

FbxImporter::Options FbxImporter::readOptions(const fs::path& fbxPath) {
    Options options;
    options.usedMaterialsOrder = defaultUsedMaterialsOrder.load();
    options.collapseSingleRoot = defaultCollapse.load();
    ModelImportSettings settings;
    const YAML::Node section = SetAssetMetaCmd::read(fbxPath, ModelImportSettings::metaKey);
    // a malformed section imports with the defaults (its error is the Inspector's and the audit's)
    if (!section || section.IsNull() || !ModelImportSettings::parse(section, settings)) {
        return options;
    }
    const ModelSettingValues& values = settings.values;
    options.firstFrameRestPose = values.restPose == RestPose::FirstFrame;
    if (options.firstFrameRestPose && values.restPoseTake) {
        options.restPoseTake = *values.restPoseTake;
    }
    options.smoothingGroups = values.smoothnessSource && *values.smoothnessSource != SmoothnessSource::FromAngle;
    options.collapseSingleRoot = settings.collapseSingleRoot.value_or(options.collapseSingleRoot);
    return options;
}

void FbxImporter::setDefaultCreatesMaterials(bool materials) {
    defaultMaterials.store(materials);
}

void FbxImporter::setDefaultCollapsesSingleRoot(bool collapse) {
    defaultCollapse.store(collapse);
}

bool FbxImporter::getRelayout(const fs::path& fbxPath, Result::Relayout& out, bool* firstReport) {
    std::lock_guard<std::mutex> lock(cacheMutex);
    auto it = relayouts.find(FileUtils::pathToGenericUtf8(fbxPath.lexically_normal()));
    if (it == relayouts.end()) {
        return false;
    }
    out = it->second.relayout;
    if (firstReport) {
        *firstReport = !it->second.reported;
        it->second.reported = true;
    }
    return true;
}

bool FbxImporter::takeRelayout(const fs::path& fbxPath, Result::Relayout& out) {
    std::lock_guard<std::mutex> lock(cacheMutex);
    auto it = relayouts.find(FileUtils::pathToGenericUtf8(fbxPath.lexically_normal()));
    if (it == relayouts.end()) {
        return false;
    }
    out = it->second.relayout;
    relayouts.erase(it);
    return true;
}

bool FbxImporter::isFbxFile(const fs::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".fbx";
}

FbxImporter::State FbxImporter::getState(const fs::path& fbxPath, const fs::path& glbPath, const fs::path& assetsRoot) {
    std::error_code ec;
    if (!fs::exists(glbPath, ec)) {
        return State::Missing;
    }

    const ImportInfo info = readImportInfo(glbPath);
    if (info.files.empty() || info.version != IMPORTER_VERSION || info.options != readOptions(fbxPath).canonical() ||
            info.materials != createsMaterials(fbxPath)) {
        return State::Stale;
    }
    for (const Dependency& file : info.files) {
        const std::string hash = hashFile(resolveDependency(fbxPath, file.path));
        // A deleted file keeps its last import: a reimport could only drop it
        if (!hash.empty() && hash != file.hash) {
            return State::Stale;
        }
    }
    // A texture added since, or a copy the search now prefers
    for (const TextureEntry& entry : info.textures) {
        const fs::path found = GlbBuilder::findTextureFile(entry.texture, fbxPath, assetsRoot);
        if (!found.empty() && (entry.path.empty() || found != resolveDependency(fbxPath, entry.path))) {
            return State::Stale;
        }
    }
    return State::UpToDate;
}

std::string FbxImporter::getSourceId(const fs::path& fbxPath) {
    return makeSourceId(hashFile(fbxPath), readOptions(fbxPath).canonical());
}

std::string FbxImporter::getImportId(const tinygltf::Model& model) {
    const ImportInfo info = readImportInfo(model);
    if (info.files.empty()) {
        return std::string();
    }
    const std::string id = makeSourceId(info.files.front().hash, info.options);
    // an import made before the submeshes followed the material slots has the Used Materials order
    return info.version < SLOT_ORDER_IMPORTER_VERSION ? legacySourceId(id) : id;
}

std::string FbxImporter::legacySourceId(const std::string& sourceId) {
    const size_t dash = sourceId.find('-');
    if (dash == std::string::npos || dash == 0 || dash + 1 == sourceId.size() || sourceId.find('-', dash + 1) != std::string::npos) {
        return sourceId;
    }
    Options usedMaterials;
    usedMaterials.usedMaterialsOrder = true;
    return sourceId + "-" + optionsHash(usedMaterials.canonical());
}

bool FbxImporter::isCurrentImport(const tinygltf::Model& model, const fs::path& glbPath) {
    const ImportInfo loaded = readImportInfo(model);
    const ImportInfo current = readImportInfo(glbPath);
    return !loaded.files.empty() && loaded.version == current.version && loaded.options == current.options &&
        loaded.files.size() == current.files.size() &&
        std::equal(loaded.files.begin(), loaded.files.end(), current.files.begin(), [](const Dependency& a, const Dependency& b) {
            return a.path == b.path && a.hash == b.hash && a.linked == b.linked;
        });
}

bool ModelImportNodes::sameNodes(const ModelImportNodes& other) const {
    return names == other.names && children == other.children && meshes == other.meshes && skinned == other.skinned &&
        collapsedRoot == other.collapsedRoot;
}

bool FbxImporter::readNodes(const fs::path& glbPath, ModelImportNodes& out) {
    out = ModelImportNodes();
    Json doc;
    if (!readGlbJson(glbPath, doc) || !doc.is_object()) {
        return false;
    }
    const Json nodes = doc.value("nodes", Json::array());
    if (!nodes.is_array()) {
        return false;
    }
    for (const Json& node : nodes) {
        if (!node.is_object()) {
            return false;
        }
        std::vector<int> children;
        for (const Json& child : node.value("children", Json::array())) {
            children.push_back(child.is_number_integer() ? child.get<int>() : -1);
        }
        out.names.push_back(node.value("name", std::string()));
        out.children.push_back(std::move(children));
        out.meshes.push_back(node.contains("mesh"));
        out.skinned.push_back(node.contains("skin"));
    }
    out.collapsedRoot = nodeLayoutOf(doc).collapsed;
    const Json skins = doc.value("skins", Json::array());
    const Json animations = doc.value("animations", Json::array());
    out.skins = skins.is_array() ? skins.size() : 0;
    out.animations = animations.is_array() ? animations.size() : 0;
    return true;
}

void FbxImporter::readNodes(const tinygltf::Model& model, ModelImportNodes& out) {
    out = ModelImportNodes();
    for (const tinygltf::Node& node : model.nodes) {
        out.names.push_back(node.name);
        out.children.push_back(node.children);
        out.meshes.push_back(node.mesh >= 0);
        out.skinned.push_back(node.skin >= 0);
    }
    // the marked root as nodeLayoutOf reads it from the JSON
    const int sceneIndex = model.defaultScene >= 0 ? model.defaultScene : 0;
    if (sceneIndex < static_cast<int>(model.scenes.size())) {
        const tinygltf::Scene& scene = model.scenes[static_cast<size_t>(sceneIndex)];
        const tinygltf::Value& extras = scene.extras;
        if (scene.nodes.size() == 1 && extras.IsObject() && extras.Has(MeshSystem::GLTF_COLLAPSED_ROOT_KEY) &&
                extras.Get(MeshSystem::GLTF_COLLAPSED_ROOT_KEY).IsBool() && extras.Get(MeshSystem::GLTF_COLLAPSED_ROOT_KEY).Get<bool>()) {
            out.collapsedRoot = scene.nodes[0];
        }
    }
    out.skins = model.skins.size();
    out.animations = model.animations.size();
}

std::vector<std::string> FbxImporter::getImportWarnings(const fs::path& glbPath) {
    return readImportInfo(glbPath).warnings;
}

std::string FbxImporter::summarizeWarnings(const std::string& fileName, const std::vector<std::string>& warnings) {
    if (warnings.empty()) {
        return std::string();
    }
    auto startsWith = [](const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; };
    std::vector<std::string> missing;
    size_t tiled = 0;
    std::vector<std::string> others;
    for (const std::string& warning : warnings) {
        if (startsWith(warning, GlbBuilder::TEXTURE_NOT_FOUND)) {
            missing.push_back(warning.substr(std::char_traits<char>::length(GlbBuilder::TEXTURE_NOT_FOUND)));
        } else if (startsWith(warning, GlbBuilder::TEXTURE_UV_TRANSFORM)) {
            tiled++;
        } else {
            others.push_back(warning);
        }
    }
    auto plural = [](size_t count, const char* word) { return std::to_string(count) + " " + word + (count == 1 ? "" : "s"); };
    std::vector<std::string> parts;
    if (!missing.empty()) {
        std::string names;
        for (size_t i = 0; i < missing.size() && i < 2; i++) {
            names += (i ? ", " : "") + missing[i];
        }
        if (missing.size() > 2) {
            names += ", +" + std::to_string(missing.size() - 2);
        }
        parts.push_back(plural(missing.size(), "texture") + " not found (" + names + ")");
    }
    if (tiled > 0) {
        parts.push_back("tiling/offset not imported on " + plural(tiled, "texture"));
    }
    if (others.size() == 1) {
        parts.push_back(others.front());
    } else if (others.size() > 1) {
        parts.push_back(plural(others.size(), "other warning"));
    }
    std::string text = fileName + ": ";
    for (size_t i = 0; i < parts.size(); i++) {
        text += (i ? "; " : "") + parts[i];
    }
    // the whole list stays with the model
    if (warnings.size() > 1) {
        text += " (all " + std::to_string(warnings.size()) + " in its import report: inspect_models, the Model Importer)";
    }
    return text;
}

std::vector<fs::path> FbxImporter::findMissingLinkedFiles(const fs::path& fbxPath, const fs::path& glbPath) {
    std::vector<fs::path> missing;
    for (const Dependency& file : readImportInfo(glbPath).files) {
        std::error_code ec;
        const fs::path path = resolveDependency(fbxPath, file.path);
        if (file.linked && !fs::exists(path, ec)) {
            missing.push_back(path);
        }
    }
    return missing;
}

std::vector<fs::path> FbxImporter::findLinkedFiles(const fs::path& fbxPath, const fs::path& glbPath) {
    std::vector<fs::path> linked;
    for (const Dependency& file : readImportInfo(glbPath).files) {
        if (file.linked) linked.push_back(resolveDependency(fbxPath, file.path));
    }
    return linked;
}

FbxImporter::Result FbxImporter::import(const fs::path& fbxPath, const fs::path& glbPath, const fs::path& assetsRoot, bool force) {
    std::lock_guard<std::mutex> lock(importMutex);

    Result result;
    // Another thread may have imported it while this one waited for the lock
    if (!force && getState(fbxPath, glbPath, assetsRoot) == State::UpToDate) {
        result.success = true;
        return result;
    }

    const Options importOptions = readOptions(fbxPath);
    ufbx_load_opts options = {};
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1.0;
    options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_MODIFY_GEOMETRY;
    options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_COMPENSATE;
    options.pivot_handling = UFBX_PIVOT_HANDLING_ADJUST_TO_PIVOT;
    options.geometry_transform_helper_name.data = "GeometryTransformHelper";
    options.geometry_transform_helper_name.length = SIZE_MAX;
    options.scale_helper_name.data = "ScaleHelper";
    options.scale_helper_name.length = SIZE_MAX;
    options.target_camera_axes = ufbx_axes_right_handed_y_up;
    options.target_light_axes = ufbx_axes_right_handed_y_up;
    options.node_depth_limit = 512;
    options.clean_skin_weights = true;
    options.generate_missing_normals = true;
    options.use_blender_pbr_material = true;
    // ByPolygon smoothing groups are bit masks ufbx keeps only in the DOM
    options.retain_dom = importOptions.smoothingGroups;

    ufbx_error error;
    ufbx_scene* scene = ufbx_load_file(FileUtils::pathToUtf8(fbxPath).c_str(), &options, &error);
    if (!scene) {
        char message[1024];
        ufbx_format_error(message, sizeof(message), &error);
        result.error = message;
        return result;
    }
    std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> sceneGuard(scene, &ufbx_free_scene);

    for (const ufbx_warning& warning : scene->metadata.warnings) {
        if (result.warnings.size() >= MAX_UFBX_WARNINGS) {
            break;
        }
        result.warnings.emplace_back(warning.description.data, warning.description.length);
    }

    GlbBuilder::Options buildOptions;
    buildOptions.smoothingGroups = importOptions.smoothingGroups;
    buildOptions.firstFrameRestPose = importOptions.firstFrameRestPose;
    buildOptions.restPoseTake = importOptions.restPoseTake;
    buildOptions.usedMaterialsOrder = importOptions.usedMaterialsOrder;
    buildOptions.collapseSingleRoot = importOptions.collapseSingleRoot;

    // what the last import drew, by mesh and submesh
    Json previous;
    {
        std::ifstream oldFile(glbPath, std::ios::binary);
        std::vector<unsigned char> oldBytes((std::istreambuf_iterator<char>(oldFile)), std::istreambuf_iterator<char>());
        if (!glbJsonOf(oldBytes, previous)) {
            previous = Json();
        }
    }

    std::vector<unsigned char> glb;
    try {
        const bool materials = createsMaterials(fbxPath);
        buildOptions.createMaterials = materials;
        GlbBuilder builder(scene, fbxPath, assetsRoot, buildOptions);
        const bool built = builder.build(result.error);
        result.warnings.insert(result.warnings.end(), builder.getWarnings().begin(), builder.getWarnings().end());
        result.notes.insert(result.notes.end(), builder.getNotes().begin(), builder.getNotes().end());
        if (!built) {
            return result;
        }
        glb = builder.write(describeImport(builder, fbxPath, assetsRoot, importOptions.canonical(), materials, result.warnings));
    } catch (const std::exception& e) {
        result.error = e.what();
        return result;
    }
    if (glb.empty()) {
        result.error = "the glTF data could not be encoded";
        return result;
    }
    // Submeshes follow the FBX material slots since importer version 2 (unless the project keeps
    // Used Materials): a mesh whose order moved is named, so a material set on a submesh by its
    // index can be checked (spec S94 F42)
    Json current;
    if (previous.is_object() && glbJsonOf(glb, current)) {
        const auto before = submeshMaterials(previous);
        const auto after = submeshMaterials(current);
        for (size_t i = 0; i < before.size() && i < after.size(); i++) {
            if (before[i].first == after[i].first && before[i].second != after[i].second) {
                result.notes.push_back("mesh '" + after[i].first + "': its submeshes are now " + joinedNames(after[i].second) +
                    " (were " + joinedNames(before[i].second) + "): submeshes follow the FBX material slots");
            }
        }
        result.relayout = relayoutOf(previous, current);
    }

    if (!writeFile(glbPath, glb, result.error)) {
        return result;
    }
    // A coarse mtime could match the old file's
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        importInfos.erase(FileUtils::pathToGenericUtf8(glbPath.lexically_normal()));
        // the latest import decides what moved
        const std::string key = FileUtils::pathToGenericUtf8(fbxPath.lexically_normal());
        if (result.relayout.changed) {
            relayouts[key] = {result.relayout, false};
        } else {
            relayouts.erase(key);
        }
    }

    result.success = true;
    return result;
}

}
