// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Content bundles (docs/specs/content-bundles.md R8 to R14, R27, R49, R65): `build --bundle` cooks
// each named bundle alone with the prebuilt build's own steps (cookContent, restricted by a
// BundleCook), packs it into a signed `.jbundle`, merges it into the folder's catalog and writes
// its report; and a player build of a project with a signing key ships base and its Include In
// Build bundles, stored once, with one manifest each (R11). Nothing here runs for a project
// without a signing key (R7).
//
// Protect Content (R50 to R62) is decided here too (prepareProtection): a release build or bundle
// export of a project that sets it ships its Lua as bytecode, encrypts its bundles and catalog, and
// a player build stores its content in one encrypted pack with the key hidden in the build. Without
// it nothing of that runs (R57).

#include "Exporter.h"

#include "EditorHost.h"
#include "Out.h"
#include "audio/AudioImportRegistry.h"
#include "bundle/BundleCatalog.h"
#include "bundle/BundleExport.h"
#include "bundle/BundleKeys.h"
#include "bundle/BundlePackWriter.h"
#include "bundle/BundleContentCipher.h"
#include "bundle/BundleSigning.h"
#include "bundle/ContentKeyVaultWriter.h"
#include "bundle/ContentProtection.h"
#include "bundle/LuaApiScan.h"
#include "component/AudioSourceComponent.h"
#include "component/ScriptComponent.h"
#include "asset/Guid.h"
#include "cook/BuildReport.h"
#include "io/AtomicFile.h"
#include "model/ModelImportSettings.h"
#include "platform/AndroidPackager.h"
#include "pool/ShaderPool.h"
#include "serialization/CookedScene.h"
#include "texture/CookedTextures.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"
#include "util/ProjectUtils.h"
#include "util/Sha256.h"

#include "json.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <future>
#include <iterator>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    bool bundleExportReadText(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream text;
        text << in.rdbuf();
        out = text.str();
        return !in.bad();
    }

    bool bundleExportWrite(const fs::path& path, const std::string& text, std::string& error) {
        const io::WriteResult written = io::writeFileAtomic(path, text);
        if (written.ok()) return true;
        error = io::describeWriteError(written);
        return false;
    }

    // R23: what the Lua check cannot see, where the developer reads the export
    const char* const kBundleLuaNotDetected =
        "not detected: methods called on objects, names built in code, a renamed callback of an attached script, and a function "
        "that kept its name and changed its behaviour (raise its ---@compat)";

}

std::optional<std::vector<uint32_t>> editor::Exporter::profileSceneIds() const {
    if (!buildProfile || !buildProfile->scenes) return std::nullopt;
    std::vector<uint32_t> ids;
    for (const BuildProfileScene& listed : *buildProfile->scenes) {
        const Guid wanted = Guid::parse(listed.guid);
        for (const SceneProject& scene : project->getScenes()) {
            if (scene.filepath.empty() || project->getAssetDatabase().getAssetGuid(scene.filepath) != wanted) continue;
            std::vector<uint32_t> involved;
            project->collectInvolvedScenesForExport(scene.id, involved);
            for (uint32_t id : involved)
                if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
    }
    return ids;
}

bool editor::Exporter::cookBundle(const BundlePlan& plan, const std::string& name, uint64_t stamp, CookedBundle& out) {
    const BundleContents* contents = plan.closure.find(name);
    if (!contents) {
        setError("Bundle '" + name + "' has no contents: " + (plan.errorsOf(name).empty() ? std::string("its definition cannot be read") : plan.errorsOf(name).front()));
        return false;
    }
    bundleCook = std::make_shared<const BundleCook>(bundles::cookOf(plan, {name}, true));
    // a cook of its own: the steps write into the export tree and the shaders folder, which must
    // hold nothing of another bundle's
    std::error_code ec;
    fs::remove_all(getExportProjectRoot(), ec);
    fs::remove_all(config.targetDir / "shaders", ec);
    fs::remove_all(config.targetDir / "licenses", ec);
    contentDir = config.targetDir / "bundles" / FileUtils::pathFromUtf8(name);
    fs::remove_all(contentDir, ec);
    fs::create_directories(contentDir, ec);
    if (ec) {
        setError("Failed to clear the build cache for bundle '" + name + "': " + ec.message());
        return false;
    }
    setProgressRaw("Cooking bundle '" + name + "'...", 0.1f);
    Out::info("Cooking bundle '%s': %zu scenes, %zu files", name.c_str(), bundleCook->scenes.size(), bundleCook->files.size());
    if (!cookContent(false)) return false;

    BundleManifestSource& manifest = out.manifest;
    manifest.name = name;
    manifest.stamp = stamp;
    manifest.platform = buildPlatformName(config.platform);
    manifest.shaderLanguage.clear();
    for (const fs::directory_entry& entry : fs::directory_iterator(contentDir / "assets" / "shaders", ec)) {
        if (entry.path().extension() != ".sdat") continue;
        manifest.shaderLanguage = ShaderPool::getShaderLangStr(*config.selectedBackends.begin());
        break;
    }
    manifest.textureFamilies.clear();
    for (const char* family : {"desktop", "mobile", "android_etc2", "web"})
        if (fs::is_directory(contentDir / "assets" / CookedTextures::kCookedDir / family, ec)) manifest.textureFamilies.push_back(family);
    manifest.contentFormat = ::jasperengine::cook::buildContentFormatVersion(buildProfile != nullptr);
    manifest.modules = moduleUsage.list();
    // R9, R25: the C++ script classes of its scenes, and of the prefabs it holds (those its scenes
    // place, the nested ones, those script properties name: the closure's prefabs)
    std::set<std::string> scriptClasses = bundleScriptClasses;
    for (const std::string& prefab : bundleCook->prefabFiles)
        bundles::cppScriptClassesOf(project->getProjectPath() / FileUtils::pathFromUtf8(prefab), scriptClasses);
    manifest.scriptClasses.assign(scriptClasses.begin(), scriptClasses.end());
    fillGameConfig(manifest.game);
    manifest.base = name == BundleClosure::BASE;
    if (const BundleEntry* entry = plan.entry(name); entry && entry->readable) {
        manifest.data = entry->definition.data;
        manifest.ownKey = entry->definition.key == BundleKey::Own;
    }

    // R48: each namespace's cooked files ("assets/l10n/<namespace>.<language>.strbin")
    const fs::path tablesDir = contentDir / "assets" / "l10n";
    for (const std::string& ns : bundleCook->stringTables) {
        std::vector<std::string>& keys = manifest.stringTables[ns];
        for (const fs::directory_entry& entry : fs::directory_iterator(tablesDir, ec)) {
            const std::string file = FileUtils::pathToUtf8(entry.path().filename());
            const std::string suffix = ".strbin";
            if (file.size() <= ns.size() + 1 + suffix.size() || file.compare(0, ns.size() + 1, ns + ".") != 0 ||
                file.compare(file.size() - suffix.size(), suffix.size(), suffix) != 0)
                continue;
            const std::string language = file.substr(ns.size() + 1, file.size() - ns.size() - 1 - suffix.size());
            if (language.find('.') == std::string::npos) keys.push_back("assets/l10n/" + file);
        }
        std::sort(keys.begin(), keys.end());
    }

    // R20, R21: every Lua file's source, what the attached ones declare, what the scenes set
    const fs::path luaRoot = contentDir / "lua";
    for (fs::recursive_directory_iterator it(luaRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileError;
        if (!it->is_regular_file(fileError) || it->path().extension() != ".lua") continue;
        std::string text;
        if (!bundleExportReadText(it->path(), text)) {
            setError("Bundle '" + name + "': cannot read " + FileUtils::pathToGenericUtf8(it->path()));
            return false;
        }
        manifest.luaSources["lua/" + FileUtils::pathToGenericUtf8(it->path().lexically_relative(luaRoot))] = std::move(text);
    }
    for (const auto& [script, properties] : bundleSceneProperties) {
        std::vector<jasperengine::bundle::ScriptProperty>& assigned = manifest.sceneProperties[script];
        for (const auto& [property, kind] : properties) assigned.push_back({property, kind});
        const auto source = manifest.luaSources.find(script);
        if (source == manifest.luaSources.end()) continue;
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        ProjectUtils::loadLuaScriptPropertiesFromString(entry, source->second, script);
        std::vector<jasperengine::bundle::ScriptProperty>& declared = manifest.declared[script];
        for (const DeclaredScriptProperty& property : declaredScriptProperties(entry.properties)) declared.push_back({property.name, property.kind});
    }

    // R49: the clips a player holds in memory; every other sound may be streamed
    std::vector<std::string> problems;
    for (const auto& [clip, clipSettings] : AudioImportRegistry::collect(*project, problems)) {
        if (clipSettings.loadType == AudioLoadType::DecompressOnLoad || clipSettings.loadType == AudioLoadType::CompressedInMemory) out.heldInMemory.insert(clip);
    }
    out.contentDir = contentDir;
    out.sources = contents->files;
    out.warnings = contents->warnings;
    return true;
}

bool editor::Exporter::exportBundle(const BundlePlan& plan, const std::string& name, uint64_t stamp, const BundleSigningKey& key) {
    CookedBundle cooked;
    if (!cookBundle(plan, name, stamp, cooked)) return false;
    // R55: the analyses read the source (cookBundle); the bundle ships the bytecode
    std::string error;
    if (protection && !compileLuaTree(cooked.contentDir / "lua", protection->stripLuaLineNumbers, error)) {
        setError("Bundle '" + name + "': a script does not compile: " + error);
        return false;
    }
    setProgressRaw("Packing bundle '" + name + "'...", 0.9f);

    BundlePackOptions options;
    options.envelope.name = name;
    options.envelope.buildStamp = stamp;
    options.envelope.platform = cooked.manifest.platform;
    options.envelope.shaderLanguage = cooked.manifest.shaderLanguage;
    // R50 to R52, R54: encrypted with the project's current content key, or with a key of its own
    // (derived from the project's secret, the bundle's name and the stamp, so an export of the same
    // stamp gives the same bytes, R10), written beside the bundle and into no build
    jasperengine::bundle::CipherKey cipherKey{};
    bool encrypted = false;
    if (cooked.manifest.ownKey) {
        std::vector<uint8_t> label(name.begin(), name.end());
        label.push_back(0);
        for (int i = 0; i < 8; i++) label.push_back(static_cast<uint8_t>(stamp >> (8 * i)));
        jasperengine::bundle::CipherKey secret{};
        std::memcpy(secret.data(), key.seed.data(), secret.size());
        cipherKey = jasperengine::bundle::deriveKey(secret, "jasperengine.bundle.own-key", label);
        jasperengine::bundle::wipe(secret);
        encrypted = true;
    } else if (protection) {
        cipherKey = protection->keys.front().key;
        encrypted = true;
    }
    if (encrypted) {
        options.envelope.keyId = jasperengine::bundle::ownKeyId(cipherKey);
        options.cipher = jasperengine::bundle::makeContentCipher(cipherKey);
        const jasperengine::bundle::CipherKey nonceKey = cipherKey;
        options.nonces = [nonceKey](std::string_view path, std::span<const uint8_t, 32> sha) { return jasperengine::bundle::contentNonce(nonceKey, path, sha); };
    }
    // R27: signed with the project's key; the seed stays in `key`, wiped when the export ends
    const BundleSigningKey* signing = &key;
    options.sign = [signing](const Sha256::Digest& digest, jasperengine::bundle::PackSignature& signature, std::string&) {
        signature.keyId = jasperengine::bundle::keyId(signing->publicKey);
        signature.signature = jasperengine::bundle::ed25519Sign(signing->seed, std::span<const uint8_t>(digest.data(), digest.size()));
        return true;
    };
    BundlePackWriter writer(options);
    if (!writer.add(bundles::packInputs(cooked.contentDir, cooked.heldInMemory), error)) {
        setError("Bundle '" + name + "': " + error);
        return false;
    }
    uint64_t unpacked = 0;
    for (const BundlePackEntryStats& entry : writer.entries()) {
        jasperengine::bundle::BundleFile file;
        file.storedSize = entry.storedBytes;
        file.size = entry.unpackedBytes;
        file.method = entry.method == jasperengine::bundle::PackMethod::Zstd ? "zstd" : "store";
        file.sha256 = Sha256::toHex(entry.sha256);
        cooked.manifest.files[entry.path] = file;
        unpacked += entry.unpackedBytes;
    }
    const jasperengine::bundle::BundleManifest manifest = bundles::buildManifest(cooked.manifest);
    BundlePackInput manifestFile;
    manifestFile.path = "bundle.json";
    const std::string manifestText = manifest.toJson().dump(2) + "\n";
    manifestFile.bytes.assign(manifestText.begin(), manifestText.end());
    std::vector<BundlePackInput> manifestInputs;
    manifestInputs.push_back(std::move(manifestFile));
    if (!writer.add(std::move(manifestInputs), error)) {
        setError("Bundle '" + name + "': " + error);
        return false;
    }
    const std::string fileName = bundles::bundleFileName(name, config.platform, config.graphicBackend);
    const fs::path output = config.destinationDir / FileUtils::pathFromUtf8(fileName);
    BundlePackStats stats;
    if (!writer.write(output, stats, error)) {
        setError("Bundle '" + name + "': " + error);
        jasperengine::bundle::wipe(cipherKey);
        return false;
    }
    // R54: the key the game's server hands out, beside the bundle, as Bundles.unlock takes it
    if (cooked.manifest.ownKey) {
        std::string text = bundlekeys::hex(cipherKey.data(), cipherKey.size()) + "\n";
        const io::WriteResult written = io::writeFileAtomic(config.destinationDir / FileUtils::pathFromUtf8(fileName + ".key"), text);
        jasperengine::bundle::wipe(std::span<uint8_t>(reinterpret_cast<uint8_t*>(text.data()), text.size()));
        if (!written.ok()) {
            jasperengine::bundle::wipe(cipherKey);
            setError("Bundle '" + name + "': its key file: " + io::describeWriteError(written));
            return false;
        }
    }
    jasperengine::bundle::wipe(cipherKey);

    // R13: the report
    ExportedBundle exported;
    exported.name = name;
    exported.file = output;
    exported.stamp = stamp;
    exported.downloadBytes = stats.fileBytes;
    exported.unpackedBytes = unpacked;
    exported.files = cooked.manifest.files.size();
    BuildReport report;
    for (const char* tree : {"assets", "lua", "scenes", "prefabs"}) {
        std::error_code ec;
        if (fs::is_directory(cooked.contentDir / tree, ec)) report.addTree(cooked.contentDir / tree, {}, {}, std::string(tree) + "/");
    }
    exported.categories = report.categories;
    for (size_t i = 0; i < report.largest.size() && i < 10; i++) exported.largestFiles.emplace_back(report.largest[i].path, report.largest[i].bytes);
    nlohmann::json sources = nlohmann::json::array();
    for (const BundleContentFile& file : cooked.sources) {
        std::error_code ec;
        const uintmax_t size = fs::file_size(project->getProjectPath() / FileUtils::pathFromUtf8(file.path), ec);
        const uint64_t bytes = ec ? 0 : static_cast<uint64_t>(size);
        if (!file.alsoIn.empty()) exported.alsoInBytes += bytes;
        sources.push_back({{"path", file.path}, {"bytes", bytes}, {"reason", file.reason.kind}, {"via", file.reason.via}, {"field", file.reason.field},
                           {"line", file.reason.line}, {"alsoIn", file.alsoIn}});
    }
    for (const BundleDiagnostic& diagnostic : cooked.warnings) {
        warn(diagnostic.code, diagnostic.message);
        exported.warnings.push_back({diagnostic.code, diagnostic.message});
    }
    // the Download Budget of the platform's family holds each bundle (R13)
    ModelFamily family{};
    if (BuildReport::budgetFamilyOf(buildPlatformName(config.platform), family)) {
        const uint64_t budget = BuildReport::budgetBytesOf(project->getDownloadBudgetMB(family));
        if (budget > 0 && exported.downloadBytes > budget) {
            const std::string message = "bundle '" + name + "' downloads " + BuildReport::formatBytes(exported.downloadBytes) + ", over the " +
                                        modelFamilyName(family) + " Download Budget of " + BuildReport::formatBytes(budget) +
                                        " (Project Settings > Player > Build): move scenes to another bundle, or raise the budget";
            warn("W-BUILD-OVER-BUDGET", message);
            exported.warnings.push_back({"W-BUILD-OVER-BUDGET", message});
        }
    }

    // R65: the folder's catalog, this bundle's entry replaced
    jasperengine::bundle::BundleCatalog target;
    target.platform = buildPlatformName(config.platform);
    target.backend = bundles::backendSuffix(config.platform, config.graphicBackend);
    target.shaderLanguage = ShaderPool::getShaderLangStr(*config.selectedBackends.begin());
    jasperengine::bundle::CatalogEntry entry;
    entry.name = name;
    entry.stamp = static_cast<int64_t>(stamp);
    entry.version = manifest.version;
    entry.file = fileName;
    entry.downloadSize = stats.fileBytes;
    entry.unpackedSize = unpacked;
    entry.sha256 = Sha256::toHex(stats.fileSha256);
    entry.contentFormat = cooked.manifest.contentFormat;
    entry.modules = manifest.modules;
    entry.cppClasses = manifest.scriptClasses;
    entry.textureFamilies = manifest.textureFamilies;
    entry.ownKey = cooked.manifest.ownKey;
    entry.data = manifest.data;
    exported.catalog = config.destinationDir / FileUtils::pathFromUtf8(jasperengine::bundle::catalogFileName(target.platform, target.backend));
    std::string warning;
    // R65: encrypted with the current content key under Protect Content, never a bundle's own
    if (!bundles::updateCatalog(exported.catalog, target, entry, key, bundlekeys::publicKeys(project->getProjectPath()),
                                protection ? &protection->keys.front().key : nullptr, warning, error)) {
        setError(error);
        return false;
    }
    if (!warning.empty()) {
        warn("W-BUNDLE-CATALOG-REPLACED", warning);
        exported.warnings.push_back({"W-BUNDLE-CATALOG-REPLACED", warning});
    }

    nlohmann::json categories = nlohmann::json::object();
    for (const std::string& category : BuildReport::categoryNames()) categories[category] = exported.categories.count(category) ? exported.categories.at(category) : 0;
    nlohmann::json largest = nlohmann::json::array();
    for (const auto& [path, bytes] : exported.largestFiles) largest.push_back({{"path", path}, {"bytes", bytes}});
    nlohmann::json packed = nlohmann::json::array();
    for (const auto& [path, file] : cooked.manifest.files)
        packed.push_back({{"path", path}, {"stored", file.storedSize}, {"size", file.size}, {"method", file.method}});
    nlohmann::json warnings = nlohmann::json::array();
    for (const BuildWarning& item : exported.warnings) warnings.push_back({{"code", item.code}, {"message", item.message}});
    const nlohmann::json text = {{"bundle", name}, {"file", fileName}, {"stamp", stamp}, {"platform", target.platform}, {"backend", target.backend},
                                 {"downloadBytes", exported.downloadBytes}, {"unpackedBytes", exported.unpackedBytes},
                                 {"alsoInBytes", exported.alsoInBytes}, {"categories", categories}, {"largest", largest}, {"packed", packed},
                                 {"sources", sources}, {"warnings", warnings}, {"lua", kBundleLuaNotDetected}};
    exported.report = config.destinationDir / FileUtils::pathFromUtf8(fileName.substr(0, fileName.size() - 8) + ".report.json");
    if (!bundleExportWrite(exported.report, text.dump(2) + "\n", error)) {
        setError("The report of bundle '" + name + "': " + error);
        return false;
    }
    Out::info("Bundle %s: %s, %s to download, %s unpacked (%s also in other bundles)", name.c_str(), FileUtils::pathToGenericUtf8(output).c_str(),
              BuildReport::formatBytes(exported.downloadBytes).c_str(), BuildReport::formatBytes(exported.unpackedBytes).c_str(),
              BuildReport::formatBytes(exported.alsoInBytes).c_str());
    std::lock_guard<std::mutex> lock(progressMutex);
    result.bundles.push_back(std::move(exported));
    return true;
}

void editor::Exporter::runBundleExport() {
    progressScale = 1.0f;
    if (config.destinationDir.empty()) {
        setError("Destination directory not specified");
        return;
    }
    config.destinationDir = fs::absolute(config.destinationDir).lexically_normal();
    config.targetDir = project->getProjectInternalPath() / "export" / ("bundle-" + std::string(buildPlatformName(config.platform)));
    config.shaderOutputFormat = ShaderOutputFormat::Binary;
    config.selectedBackends = {shaderBackendOf(config.platform, config.graphicBackend)};
    std::error_code ec;
    fs::create_directories(config.destinationDir, ec);
    fs::create_directories(config.targetDir, ec);

    // R14, R27: no export without the signing key, before anything is cooked
    BundleSigningKey key;
    std::string error;
    if (!bundlekeys::loadSigningKey(project->getProjectPath(), key, error)) {
        setError("Cannot export bundles: " + error);
        return;
    }
    // R50: a release export of a project with Protect Content is encrypted, its Lua bytecode
    if (!prepareProtection(BuildMethod::Prebuilt)) return;
    {
        // the result names a build's protection, not an export's
        std::lock_guard<std::mutex> lock(progressMutex);
        result.protection.clear();
    }

    setProgressRaw("Planning the bundles...", 0.05f);
    BundlePlan plan;
    std::promise<void> planned;
    auto plannedFuture = planned.get_future();
    editor::getEditorHost().enqueueMainThreadTask([this, &plan, &planned]() {
        try {
            project->getAssetIndex().waitUntilReady();
            plan = bundles::plan(*project, contentFilter.empty() ? nullptr : &contentFilter, profileSceneIds());
            planned.set_value();
        } catch (...) {
            planned.set_exception(std::current_exception());
        }
    });
    try {
        plannedFuture.get();
    } catch (const std::exception& e) {
        setError(std::string("Bundles: ") + e.what());
        return;
    }

    std::vector<std::string> names;
    if (config.bundle == "all") {
        for (const BundleContents& contents : plan.closure.bundles) names.push_back(contents.name);
        for (const BundleEntry& entry : plan.entries)
            if (std::find(names.begin(), names.end(), entry.name) == names.end()) names.push_back(entry.name);
    } else {
        names.push_back(config.bundle);
    }
    std::string failures;
    for (const std::string& name : names) {
        if (name != BundleClosure::BASE && !plan.entry(name)) {
            std::string known = BundleClosure::BASE;
            for (const BundleEntry& entry : plan.entries) known += ", " + entry.name;
            setError("Cannot export bundle '" + name + "': the project has no such bundle (it has " + known +
                     "): add it in Build Settings > Bundles, or name one of those");
            return;
        }
        for (const std::string& message : plan.errorsOf(name)) failures += "\n  " + name + ": " + message;
    }
    if (!failures.empty()) {
        setError("Cannot export " + std::string(names.size() == 1 ? "bundle '" + names.front() + "'" : "the bundles") + ":" + failures);
        return;
    }

    // R10: one stamp for every bundle of this export
    const uint64_t stamp = bundles::exportStamp(config.bundleStamp);
    // as runPrebuilt: no FBX import changes while the bundles cook
    struct FbxImportPause {
        Project* project;
        explicit FbxImportPause(Project* paused): project(paused) { project->setFbxImportsPaused(true); }
        ~FbxImportPause() { project->setFbxImportsPaused(false); }
    } fbxImportPause(project);
    project->importFbxModels();
    for (const std::string& name : names) {
        if (isCancelled()) {
            setError("Build cancelled");
            bundleCook.reset();
            return;
        }
        if (!exportBundle(plan, name, stamp, key)) {
            bundleCook.reset();
            protection.reset();
            return;
        }
    }
    bundleCook.reset();
    protection.reset();
    setProgressRaw("Bundles exported", 1.0f);
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        progress.finished = true;
    }
    Out::info("Exported %zu bundle(s) with stamp %llu into %s", names.size(), (unsigned long long)stamp, config.destinationDir.string().c_str());
}

bool editor::Exporter::prepareEmbeddedBundles(std::vector<CookedBundle>& embedded, uint64_t& stamp) {
    setProgressRaw("Planning the bundles...", 0.05f);
    BundlePlan plan;
    std::promise<void> planned;
    auto plannedFuture = planned.get_future();
    editor::getEditorHost().enqueueMainThreadTask([this, &plan, &planned]() {
        try {
            project->getAssetIndex().waitUntilReady();
            plan = bundles::plan(*project, contentFilter.empty() ? nullptr : &contentFilter, profileSceneIds());
            planned.set_value();
        } catch (...) {
            planned.set_exception(std::current_exception());
        }
    });
    try {
        plannedFuture.get();
    } catch (const std::exception& e) {
        setError(std::string("Bundles: ") + e.what());
        return false;
    }
    // base and the Include In Build bundles (R11); a bundle that cannot export cannot ship either
    std::vector<std::string> names;
    std::string failures;
    for (const BundleContents& contents : plan.closure.bundles) {
        if (!plan.includeInBuild(contents.name)) continue;
        names.push_back(contents.name);
        for (const std::string& message : plan.errorsOf(contents.name)) failures += "\n  " + contents.name + ": " + message;
    }
    if (!failures.empty()) {
        setError("The bundles this build ships cannot be made:" + failures);
        return false;
    }
    stamp = bundles::exportStamp(config.bundleStamp);
    // each alone, for its manifest (what it holds is what an export of it holds)
    const fs::path buildContent = contentDir;
    for (const std::string& name : names) {
        CookedBundle cooked;
        if (!cookBundle(plan, name, stamp, cooked)) {
            contentDir = buildContent;
            return false;
        }
        for (const BundleDiagnostic& diagnostic : cooked.warnings) warn(diagnostic.code, diagnostic.message);
        embedded.push_back(std::move(cooked));
    }
    contentDir = buildContent;
    // then the build's cook: their union, stored once, with the licences and tests of any build
    bundleCook = std::make_shared<const BundleCook>(bundles::cookOf(plan, names, false));
    std::error_code ec;
    fs::remove_all(getExportProjectRoot(), ec);
    fs::remove_all(config.targetDir / "shaders", ec);
    fs::remove_all(config.targetDir / "licenses", ec);
    std::lock_guard<std::mutex> lock(progressMutex);
    result.embeddedBundles = names;
    return true;
}

bool editor::Exporter::writeEmbeddedBundles(const std::vector<CookedBundle>& embedded, uint64_t stamp) {
    setProgressRaw("Writing the bundles' manifests...", 0.79f);
    const fs::path dir = contentDir / "bundles";
    std::vector<std::string> names;
    // Only file-backed shaders have a language for the player to check (R25).
    const bool shaderFiles = config.shaderOutputFormat == ShaderOutputFormat::Binary;
    const bool compiled = androidCompile || config.mode != ExportMode::Player;
    for (const CookedBundle& cooked : embedded) {
        BundleManifestSource source = cooked.manifest;
        source.files.clear();
        if (!shaderFiles) source.shaderLanguage.clear();
        size_t missing = 0;
        for (const BundlePackInput& input : bundles::packInputs(cooked.contentDir, {})) {
            // the build's copy, stored once (R11): what the player reads of it. A compiled game's
            // assets and Lua sit beside its content folder.
            if (!shaderFiles && input.path.rfind("assets/shaders/", 0) == 0) continue;
            fs::path shipped = contentDir / FileUtils::pathFromUtf8(input.path);
            std::error_code ec;
            if (compiled && !fs::is_regular_file(shipped, ec)) shipped = getExportProjectRoot() / FileUtils::pathFromUtf8(input.path);
            if (!fs::is_regular_file(shipped, ec)) {
                missing++;
                continue;
            }
            jasperengine::bundle::BundleFile file;
            std::string error;
            if (!sha256File(shipped, file.sha256, &error, &file.size)) {
                setError("Bundle manifests: " + error);
                return false;
            }
            file.storedSize = file.size;
            source.files[input.path] = file;
        }
        if (missing) {
            warn("W-BUNDLE-EMBEDDED-MISSING", "bundle '" + cooked.manifest.name + "': " + std::to_string(missing) +
                                              " of its files are not in this build (its manifest leaves them out): build again, and report it if it stays");
        }
        std::string error;
        if (!bundleExportWrite(dir / FileUtils::pathFromUtf8(cooked.manifest.name + ".json"), bundles::buildManifest(source).toJson().dump(2) + "\n", error)) {
            setError("Bundle manifests: " + error);
            return false;
        }
        names.push_back(cooked.manifest.name);
    }
    std::string error;
    const nlohmann::json index = bundles::embeddedIndex(stamp, names, bundlekeys::publicKeys(project->getProjectPath()));
    if (!bundleExportWrite(dir / "index.json", index.dump(2) + "\n", error)) {
        setError("Bundle manifests: " + error);
        return false;
    }
    Out::info("Bundles in this build: %zu (stamp %llu)", names.size(), (unsigned long long)stamp);
    return true;
}

bool editor::Exporter::prepareProtection(BuildMethod method) {
    protection.reset();
    const bool development = config.developmentBuild || config.buildType == "Debug";
    const ProtectionLevel level = protectionLevel(settings->isProtectContent(), development, method);
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.protection = protectionLevelName(level);
    }
    if (level == ProtectionLevel::None) return true;
    if (config.contentOnly) {
        setError("Patch And Run patches a Development Build's content, and this is a release build with Protect Content (Project Settings > "
                 "Player > Build): turn on Development Build to patch, or make a full build");
        return false;
    }
    auto plan = std::make_shared<BuildProtection>();
    plan->level = level;
    plan->stamp = bundles::exportStamp(config.bundleStamp);
    plan->stripLuaLineNumbers = settings->isStripLuaLineNumbers();
    std::string error;
    if (!bundlekeys::loadContentKeys(project->getProjectPath(), plan->keys, error)) {
        setError("Protect Content: " + error);
        return false;
    }
    // R61: an Android release build is bound to the certificates it may be installed with
    if (config.platform == BuildPlatform::Android && config.bundle.empty()) {
        const AndroidProjectSettings& android = settings->getAndroidProjectSettings();
        if (!parseCertificateDigests(android.allowedSigningCertificates, plan->certificates, error)) {
            setError("Protect Content: " + error);
            return false;
        }
        const size_t listed = plan->certificates.size();
        platform::AndroidPackage package;
        package.settings = android;
        package.keystore = android.keystorePath.empty() || android.keystorePath.is_absolute() ? android.keystorePath
                                                                                             : project->getProjectPath() / android.keystorePath;
        package.keystoreAlias = android.keystoreAlias;
        package.keystorePassword = config.keystorePassword;
        package.keyPassword = config.keyPassword;
        std::vector<BuildWarning> warnings;
        jasperengine::bundle::CertificateDigest own{};
        bool bound = false;
        if (!platform::androidSigningCertificate(package, commandRunner, warnings, own, bound, error)) {
            setError("Protect Content: " + error);
            return false;
        }
        if (!bound) {
            // a debug-signed build is not bound (W-ANDROID-DEBUG-KEY at packaging says it is not for release)
            plan->certificates.clear();
        } else {
            if (std::find(plan->certificates.begin(), plan->certificates.end(), own) == plan->certificates.end()) plan->certificates.push_back(own);
            if (config.androidFormat == AndroidFormat::Aab && config.androidRunAbi.empty() &&
                (listed == 0 || (listed == 1 && plan->certificates.size() == 1)))
                warn("W-ANDROID-PLAY-SIGNING-CERT",
                     "this App Bundle's content opens only on a device whose app is signed with the upload keystore's certificate, and Google "
                     "Play re-signs it with its app signing key: add the SHA-256 of Play Console > Test and release > App integrity > App "
                     "signing key certificate to Project Settings > Android > Allowed Signing Certificates, or the game stops at start "
                     "on every device");
        }
    }
    protection = plan;
    Out::info("Protect Content: %s (content key %s, %zu key%s carried%s)", protectionLevelLabel(level), plan->keys.front().id.c_str(),
              plan->keys.size(), plan->keys.size() == 1 ? "" : "s",
              plan->certificates.empty() ? "" : (", bound to " + std::to_string(plan->certificates.size()) + " signing certificate(s)").c_str());
    return true;
}

bool editor::Exporter::writeProtectedPack(const fs::path& dir, const fs::path& output, const std::vector<std::string>& exclude,
                                          const std::string& playerId, bool withKeyBlock, uint64_t& files, std::string& error) {
    const BundleContentKey& current = protection->keys.front();
    BundlePackOptions options;
    // the envelope names no bundle: the player id, the stamp and the key id are what the vault mixes in
    options.envelope.buildStamp = protection->stamp;
    options.envelope.platform = buildPlatformName(config.platform);
    options.envelope.shaderLanguage = ShaderPool::getShaderLangStr(*config.selectedBackends.begin());
    options.envelope.keyId = jasperengine::bundle::ownKeyId(current.key);
    options.cipher = jasperengine::bundle::makeContentCipher(current.key);
    const jasperengine::bundle::CipherKey nonceKey = current.key;
    options.nonces = [nonceKey](std::string_view path, std::span<const uint8_t, 32> sha) { return jasperengine::bundle::contentNonce(nonceKey, path, sha); };
    if (withKeyBlock) {
        jasperengine::bundle::VaultContext context;
        context.playerId = playerId;
        context.stamp = protection->stamp;
        context.packKeyId = options.envelope.keyId;
        options.clearBlock = vaultwriter::encodeKeyBlock(context, protection->keys, protection->certificates);
    }
    std::vector<BundlePackInput> inputs;
    for (BundlePackInput& input : bundles::packInputs(dir, {})) {
        if (std::find(exclude.begin(), exclude.end(), input.path) != exclude.end()) continue;
        inputs.push_back(std::move(input));
    }
    files = inputs.size();
    BundlePackWriter writer(options);
    BundlePackStats stats;
    if (!writer.add(std::move(inputs), error) || !writer.write(output, stats, error)) return false;
    Out::info("Content pack (protected, %s): %llu files, %llu bytes", protectionLevelLabel(protection->level), (unsigned long long)files,
              (unsigned long long)stats.fileBytes);
    return true;
}
