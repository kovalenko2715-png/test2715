// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/BundleExport.h"

#include "Project.h"
#include "asset/Guid.h"
#include "bundle/BundleCatalogFile.h"
#include "bundle/BundleContentCipher.h"
#include "bundle/BundleSigning.h"
#include "bundle/LuaApiScan.h"
#include "bundle/LuaPathPatterns.h"
#include "io/AtomicFile.h"
#include "media/VideoFormats.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"
#include "util/Util.h"

#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    bool exportReadBytes(const fs::path& path, std::vector<uint8_t>& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return !in.bad();
    }

    // the project's scene of a bundle file's GUID, 0 when none
    uint32_t exportSceneOfGuid(const Project& project, const std::string& guid) {
        const std::string wanted = Guid::parse(guid).str();
        if (wanted.empty()) return 0;
        for (const SceneProject& scene : project.getScenes()) {
            if (scene.filepath.empty()) continue;
            if (project.getAssetDatabase().getAssetGuid(scene.filepath).str() == wanted) return scene.id;
        }
        return 0;
    }

    std::string exportReasonText(const BundleReason& reason) {
        std::string text = reason.kind;
        if (!reason.field.empty() && reason.field != reason.kind) text += " " + reason.field;
        if (!reason.via.empty()) text += " in " + reason.via + (reason.line ? ":" + std::to_string(reason.line) : std::string());
        if (!reason.object.empty()) text += " (" + reason.object + ")";
        return text;
    }

}

std::string BundleCook::label() const {
    std::string list;
    for (const std::string& name : names) list += (list.empty() ? "'" : ", '") + name + "'";
    return (names.size() == 1 ? "bundle " : "bundles ") + list;
}

const BundleEntry* BundlePlan::entry(const std::string& name) const {
    for (const BundleEntry& item : entries)
        if (item.name == name) return &item;
    return nullptr;
}

std::vector<std::string> BundlePlan::errorsOf(const std::string& name) const {
    std::vector<std::string> out;
    auto add = [&out](const std::string& message) {
        if (std::find(out.begin(), out.end(), message) == out.end()) out.push_back(message);
    };
    const BundleEntry* item = entry(name);
    if (item && !item->readable) add("EditorSettings/Bundles/" + name + ".bundle " + item->error);
    const auto found = findings.find(name);
    if (found != findings.end())
        for (const std::string& message : found->second) add(message);
    for (const BundleDiagnostic& error : closure.errors) add(error.message);
    if (const BundleContents* contents = closure.find(name))
        for (const BundleDiagnostic& error : contents->errors) add(error.message);
    return out;
}

bool BundlePlan::includeInBuild(const std::string& name) const {
    if (name == BundleClosure::BASE) return true;
    const BundleEntry* item = entry(name);
    return item && item->readable && item->definition.includeInBuild;
}

std::string bundles::backendSuffix(BuildPlatform platform, const std::string& backend) {
    if (platformBackends(platform).size() < 2) return std::string();
    const std::string normalized = normalizeBackend(backend);
    return normalized.empty() ? platformBackends(platform).front() : normalized;
}

std::string bundles::bundleFileName(const std::string& name, BuildPlatform platform, const std::string& backend) {
    const std::string suffix = backendSuffix(platform, backend);
    return name + "-" + buildPlatformName(platform) + (suffix.empty() ? std::string() : "-" + suffix) + ".jbundle";
}

uint64_t bundles::exportStamp(uint64_t requested) {
    if (requested != 0) return requested;
    // reproducible builds (R10): the same source date gives the same bytes
    if (const char* epoch = std::getenv("SOURCE_DATE_EPOCH"); epoch && *epoch) {
        char* end = nullptr;
        const unsigned long long value = std::strtoull(epoch, &end, 10);
        if (end && *end == '\0' && value > 0) return static_cast<uint64_t>(value);
    }
    return static_cast<uint64_t>(std::time(nullptr));
}

LuaPaths bundles::luaPathsOf(const std::string& luaSource) {
    const LuaPathScan scan = scanLuaPaths(luaSource);
    LuaPaths paths;
    for (const LuaPathLiteral& literal : scan.fixed) paths.literals.push_back(literal.text);
    // a require's file is looked for from the Lua root, where the loader tries it, then under lua/
    auto add = [](std::vector<LuaNamedPattern>& out, const LuaPathPattern& pattern) {
        if (!pattern.module) {
            out.push_back({pattern.glob, pattern.line});
            return;
        }
        for (const std::string& root : {std::string("lua://"), std::string("lua://lua/")}) out.push_back({root + pattern.glob, pattern.line});
    };
    for (const LuaPathPattern& pattern : scan.patterns) add(paths.patterns, pattern);
    for (const LuaPathPattern& pattern : scan.unresolved) paths.unresolved.push_back({pattern.glob, pattern.line});
    return paths;
}

BundleClosureInput bundles::closureInput(Project& project, const std::vector<BundleEntry>& entries, const BuildContentFilter* filter,
                                         const std::optional<std::vector<uint32_t>>& profileScenes) {
    BundleClosureInput input;
    for (const BundleEntry& entry : entries) {
        if (!entry.readable) continue;
        BundleSpec spec;
        spec.name = entry.name;
        spec.extraPaths = entry.definition.extraPaths;
        for (const BundleScene& scene : entry.definition.scenes) {
            if (const uint32_t id = exportSceneOfGuid(project, scene.guid)) spec.scenes.push_back(id);
        }
        input.bundles.push_back(std::move(spec));
    }
    input.buildScenes = profileScenes;
    input.contentFilter = filter;
    Project* owner = &project;
    input.sceneStringTables = [owner](uint32_t sceneId) {
        const SceneProject* scene = owner->getScene(sceneId);
        return scene ? scene->stringTables : std::vector<AssetRef>();
    };
    input.luaPaths = &bundles::luaPathsOf;
    return input;
}

BundlePlan bundles::plan(Project& project, const BuildContentFilter* filter, const std::optional<std::vector<uint32_t>>& profileScenes) {
    BundlePlan out;
    out.entries = bundles::list(project.getProjectPath());
    const BundleRegistry registry(project, out.entries);
    for (const BundleFinding& finding : registry.validate()) out.findings[finding.bundle].push_back(finding.message);
    out.closure = computeBundleClosure(project, closureInput(project, out.entries, filter, profileScenes));
    return out;
}

BundleCook bundles::cookOf(const BundlePlan& plan, const std::vector<std::string>& names, bool bundleOnly) {
    BundleCook cook;
    cook.bundleOnly = bundleOnly;
    for (const BundleContents& contents : plan.closure.bundles) {
        if (std::find(names.begin(), names.end(), contents.name) == names.end()) continue;
        cook.names.push_back(contents.name);
        if (contents.name == BundleClosure::BASE) cook.base = true;
        cook.scenes.insert(contents.involvedScenes.begin(), contents.involvedScenes.end());
        for (const BundleContentFile& file : contents.files) cook.files.insert(file.path);
        for (const BundlePrefab& prefab : contents.prefabs) {
            cook.prefabGuids.insert(prefab.guid);
            cook.prefabFiles.insert(prefab.path);
        }
        for (const BundleStringTable& table : contents.stringTables) cook.stringTables.insert(table.ns);
    }
    return cook;
}

bool bundles::readInRanges(const std::string& packKey, const std::set<std::string>& heldInMemory) {
    // (a sound first: isVideoPath takes every media file, sounds among them)
    if (Util::isAudioFile(packKey)) return packKey.rfind("assets/", 0) != 0 || !heldInMemory.count(packKey.substr(7));
    return VideoFormats::isVideoPath(packKey);
}

std::vector<BundlePackInput> bundles::packInputs(const fs::path& contentDir, const std::set<std::string>& heldInMemory) {
    std::vector<BundlePackInput> inputs;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(contentDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileError;
        if (!it->is_regular_file(fileError)) continue;
        BundlePackInput input;
        input.path = FileUtils::pathToGenericUtf8(it->path().lexically_relative(contentDir));
        input.source = it->path();
        input.readInRanges = readInRanges(input.path, heldInMemory);
        inputs.push_back(std::move(input));
    }
    std::sort(inputs.begin(), inputs.end(), [](const BundlePackInput& a, const BundlePackInput& b) { return a.path < b.path; });
    return inputs;
}

nlohmann::json bundles::settingsCopy(const player::PlayerConfig& game) {
    nlohmann::json settings = game.toJson();
    // only base carries them (R9): a bundle adds its own scenes and prefabs, it never starts the game
    settings.erase("scenes");
    settings.erase("prefabs");
    settings.erase("startScene");
    return settings;
}

std::string bundles::modulePackKey(const std::string& module, const std::map<std::string, std::string>& luaKeys) {
    const std::vector<std::string> candidates = luaModuleCandidates(module);
    for (const std::string& candidate : candidates)
        if (luaKeys.count("lua/" + candidate)) return "lua/" + candidate;
    return jasperengine::bundle::luaModulePackKey(module);
}

jasperengine::bundle::BundleManifest bundles::buildManifest(const BundleManifestSource& source) {
    jasperengine::bundle::BundleManifest manifest;
    manifest.name = source.name;
    manifest.buildStamp = source.stamp;
    manifest.version = source.game.version;
    manifest.platform = source.platform;
    manifest.shaderLanguage = source.shaderLanguage;
    manifest.textureFamilies = source.textureFamilies;
    unsigned major = 0, minor = 0;
    if (std::sscanf(source.contentFormat.c_str(), "%u.%u", &major, &minor) == 2) {
        manifest.contentMajor = static_cast<uint16_t>(major);
        manifest.contentMinor = static_cast<uint16_t>(minor);
    }
    manifest.modules = source.modules;
    manifest.scriptClasses = source.scriptClasses;
    for (const player::GameScene& scene : source.game.scenes) manifest.scenes.push_back({scene.id, scene.name, scene.file, scene.involved, scene.active});
    for (const player::GamePrefab& prefab : source.game.prefabs) manifest.prefabs.push_back({prefab.guid, prefab.name, prefab.file});
    for (const auto& [key, value] : source.data) manifest.data[key] = value;
    manifest.settings = settingsCopy(source.game);
    manifest.startScene = source.base ? source.game.startScene : 0;
    manifest.key = source.ownKey ? jasperengine::bundle::BundleKey::Own : jasperengine::bundle::BundleKey::Project;
    manifest.files = source.files;
    manifest.stringTables = source.stringTables;
    // R20: what each Lua file uses, exports and declares, read from its source (D9)
    for (const auto& [key, text] : source.luaSources) {
        const LuaApiScan scan = scanLuaApi(text);
        jasperengine::bundle::LuaFile file;
        for (const LuaModuleUse& use : scan.uses) {
            std::vector<std::string>& names = file.uses[modulePackKey(use.module, source.luaSources)];
            names.insert(names.end(), use.names.begin(), use.names.end());
            std::sort(names.begin(), names.end());
            names.erase(std::unique(names.begin(), names.end()), names.end());
        }
        file.exportsOpen = scan.exportsOpen;
        if (!scan.exportsOpen) file.exports = scan.exports;
        file.compat = scan.compat;
        file.singleCopy = scan.singleCopy;
        Sha256 hasher;
        hasher.update(text);
        file.sha256 = hasher.finishHex();
        const auto declared = source.declared.find(key);
        if (declared != source.declared.end()) file.properties = declared->second;
        manifest.lua[key] = std::move(file);
    }
    for (const auto& [script, properties] : source.sceneProperties) {
        std::vector<jasperengine::bundle::ScriptProperty> sorted = properties;
        std::sort(sorted.begin(), sorted.end(), [](const jasperengine::bundle::ScriptProperty& a, const jasperengine::bundle::ScriptProperty& b) {
            return a.name != b.name ? a.name < b.name : a.kind < b.kind;
        });
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        manifest.scriptProperties[script] = std::move(sorted);
    }
    return manifest;
}

std::vector<uint8_t> bundles::encodeSignedCatalog(const jasperengine::bundle::BundleCatalog& catalog, const BundleSigningKey& key,
                                                  const jasperengine::bundle::CipherKey* contentKey) {
    const std::string text = catalog.toJson() + "\n";
    std::vector<uint8_t> payload(text.begin(), text.end());
    jasperengine::bundle::CipherNonce nonce{};
    uint32_t flags = 0;
    if (contentKey) {
        Sha256 hasher;
        hasher.update(payload.data(), payload.size());
        nonce = jasperengine::bundle::contentNonce(*contentKey, "", hasher.finish());
        jasperengine::bundle::makeContentCipher(*contentKey)->apply(nonce, 0, payload);
        flags = jasperengine::bundle::CatalogFileLayout::FLAG_ENCRYPTED;
    }
    std::vector<uint8_t> file = jasperengine::bundle::encodeCatalogFile(payload, flags, nonce);
    // the signer's id is part of what the signature covers: it is written first
    jasperengine::bundle::setCatalogSignature(file, jasperengine::bundle::keyId(key.publicKey), jasperengine::bundle::Ed25519Signature{});
    const Sha256::Digest digest = jasperengine::bundle::catalogSignedDigest(file);
    const jasperengine::bundle::Ed25519Signature signature =
        jasperengine::bundle::ed25519Sign(key.seed, std::span<const uint8_t>(digest.data(), digest.size()));
    jasperengine::bundle::setCatalogSignature(file, jasperengine::bundle::keyId(key.publicKey), signature);
    return file;
}

bool bundles::updateCatalog(const fs::path& file, const jasperengine::bundle::BundleCatalog& target, const jasperengine::bundle::CatalogEntry& entry,
                            const BundleSigningKey& key, const std::vector<jasperengine::bundle::Ed25519PublicKey>& publicKeys,
                            const jasperengine::bundle::CipherKey* contentKey, std::string& warning, std::string& error) {
    jasperengine::bundle::BundleCatalog catalog = target;
    catalog.entries.clear();
    std::error_code ec;
    if (fs::exists(file, ec)) {
        std::vector<uint8_t> bytes;
        jasperengine::bundle::CatalogReadOptions options;
        options.publicKeys = publicKeys;
        const std::shared_ptr<const jasperengine::bundle::PackCipher> cipher =
            contentKey ? jasperengine::bundle::makeContentCipher(*contentKey) : nullptr;
        options.cipher = cipher.get();
        jasperengine::bundle::CatalogReadResult read;
        if (!exportReadBytes(file, bytes)) {
            read.error = "it cannot be read";
        } else {
            read = jasperengine::bundle::readCatalogFile(bytes, options);
        }
        if (read.ok() && read.catalog.platform == target.platform && read.catalog.backend == target.backend) {
            catalog.entries = read.catalog.entries;
            catalog.extra = read.catalog.extra;
        } else {
            const std::string why = read.ok() ? "it is the catalog of " + read.catalog.platform +
                                                    (read.catalog.backend.empty() ? std::string() : " " + read.catalog.backend)
                                              : read.error;
            warning = FileUtils::pathToGenericUtf8(file.filename()) + " was replaced (" + why + "): it now lists bundle '" + entry.name +
                      "' only; export the other bundles again into this folder";
        }
    }
    jasperengine::bundle::mergeEntry(catalog, entry);
    const std::vector<uint8_t> bytes = encodeSignedCatalog(catalog, key, contentKey);
    const io::WriteResult written = io::writeFileAtomic(file, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!written.ok()) {
        error = "the bundle catalog " + FileUtils::pathToGenericUtf8(file) + ": " + io::describeWriteError(written);
        return false;
    }
    return true;
}

nlohmann::json bundles::embeddedIndex(uint64_t stamp, const std::vector<std::string>& names,
                                      const std::vector<jasperengine::bundle::Ed25519PublicKey>& publicKeys) {
    nlohmann::json keys = nlohmann::json::array();
    for (const jasperengine::bundle::Ed25519PublicKey& key : publicKeys)
        keys.push_back({{"id", bundlekeys::keyIdText(key)}, {"key", bundlekeys::hex(key.data(), key.size())}});
    return {{"schemaVersion", 1}, {"stamp", stamp}, {"bundles", names}, {"publicKeys", std::move(keys)}};
}

std::vector<BundleDescription> bundles::describeBundles(Project& project, BuildPlatform platform) {
    const BundlePlan planned = plan(project, nullptr, std::nullopt);
    const std::string backend = platformBackends(platform).front();
    const fs::path projectPath = project.getProjectPath();
    std::vector<BundleDescription> out;
    auto describe = [&](const std::string& name) {
        BundleDescription description;
        description.name = name;
        description.file = bundleFileName(name, platform, backend);
        description.includeInBuild = planned.includeInBuild(name);
        const BundleEntry* entry = planned.entry(name);
        description.key = entry && entry->readable ? keyName(entry->definition.key) : keyName(BundleKey::Project);
        description.errors = planned.errorsOf(name);
        return description;
    };
    for (const BundleContents& contents : planned.closure.bundles) {
        BundleDescription description = describe(contents.name);
        for (uint32_t id : contents.scenes) {
            const SceneProject* scene = project.getScene(id);
            if (!scene) continue;
            description.scenes.push_back(scene->filepath.empty() ? scene->name
                                                                 : FileUtils::pathToGenericUtf8(project.normalizeToProjectRelative(projectPath / scene->filepath)));
        }
        for (const BundleContentFile& file : contents.files) {
            BundleDescriptionFile item;
            item.path = file.path;
            item.reason = exportReasonText(file.reason);
            item.alsoIn = file.alsoIn;
            std::error_code ec;
            const uintmax_t size = fs::file_size(projectPath / FileUtils::pathFromUtf8(file.path), ec);
            item.bytes = ec ? 0 : static_cast<uint64_t>(size);
            description.bytes += item.bytes;
            if (!item.alsoIn.empty()) description.alsoInBytes += item.bytes;
            description.files.push_back(std::move(item));
        }
        description.fileCount = description.files.size();
        description.warnings = contents.warnings;
        out.push_back(std::move(description));
    }
    // a bundle the closure could not take (an unreadable file, a bad name) shows with its errors
    for (const BundleEntry& entry : planned.entries)
        if (!planned.closure.find(entry.name)) out.push_back(describe(entry.name));
    return out;
}

void bundles::cppScriptClassesOf(const fs::path& file, std::set<std::string>& out) {
    YAML::Node root;
    try {
        root = YAML::LoadFile(FileUtils::pathToUtf8(file));
    } catch (const std::exception&) {
        return;
    }
    // every Script component of the file, whatever GameObject holds it: {scripts: [{type, className}]}
    std::function<void(const YAML::Node&)> walk = [&](const YAML::Node& node) {
        if (node.IsSequence()) {
            for (const YAML::Node& item : node) walk(item);
            return;
        }
        if (!node.IsMap()) return;
        const YAML::Node scripts = node["scripts"];
        if (scripts && scripts.IsSequence()) {
            for (const YAML::Node& entry : scripts) {
                if (!entry.IsMap() || !entry["type"] || !entry["className"] || !entry["type"].IsScalar() || !entry["className"].IsScalar()) continue;
                if (entry["type"].Scalar() != "lua" && !entry["className"].Scalar().empty()) out.insert(entry["className"].Scalar());
            }
        }
        for (const auto& item : node) walk(item.second);
    };
    walk(root);
}
