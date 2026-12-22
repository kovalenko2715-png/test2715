// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/BundleClosure.h"

#include "Scene.h"
#include "StreamSchema.h"
#include "asset/AssetFileWrite.h"
#include "asset/AssetIndex.h"
#include "asset/AssetRefSchema.h"
#include "asset/AssetTypes.h"
#include "asset/MissingAssetTracker.h"
#include "asset/TextReferences.h"
#include "buildprofile/BuildProfile.h"
#include "component/ScriptComponent.h"
#include "export/AssetStripping.h"
#include "localization/StringTableCook.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderVariantCollector.h"
#include "util/BuildGlob.h"
#include "util/EditorScripts.h"
#include "util/FileUtils.h"

#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <unordered_map>
#include <unordered_set>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // "a/b" + "c/../d.png" -> "a/b/d.png"; "" (or ".") root: the path itself
    std::string bundleJoin(const std::string& root, const std::string& path) {
        const fs::path joined = root.empty() || root == "." ? FileUtils::pathFromUtf8(path) : FileUtils::pathFromUtf8(root) / FileUtils::pathFromUtf8(path);
        return FileUtils::pathToGenericUtf8(joined.lexically_normal());
    }

    std::string bundleExtension(const std::string& path) {
        const size_t slash = path.rfind('/');
        const size_t dot = path.rfind('.');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return std::string();
        std::string extension = path.substr(dot);
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return extension;
    }

    bool bundleIsCppSource(const std::string& extension) {
        return extension == ".cpp" || extension == ".h" || extension == ".hpp" || extension == ".cc" || extension == ".cxx" ||
               extension == ".c" || extension == ".hh" || extension == ".inl";
    }

    // under `root` (project-relative; "" or "." is the whole project)
    bool bundleUnder(const std::string& path, const std::string& root) {
        if (root.empty() || root == ".") return true;
        return path.size() > root.size() && path.compare(0, root.size(), root) == 0 && path[root.size()] == '/';
    }

    // the files of `sorted` a glob matches, in order: only the range that shares its fixed head
    void bundleMatchGlob(const std::vector<std::string>& sorted, const std::string& glob, std::vector<std::string>& out) {
        const std::string head = glob.substr(0, glob.find_first_of("*?"));
        for (auto it = std::lower_bound(sorted.begin(), sorted.end(), head); it != sorted.end() && it->compare(0, head.size(), head) == 0; ++it) {
            if (buildglob::matches(glob, *it)) out.push_back(*it);
        }
    }

    // where a written path is looked for: "/x" and "asset://x" from the assets root, "lua://x" from
    // the Lua root, anything else from the assets root, the project, then the Lua root (the order
    // of literalPathCandidates)
    std::vector<std::string> bundleWrittenBases(std::string& written, const AssetIndex::Roots& roots) {
        if (written.rfind("asset://", 0) == 0) {
            written.erase(0, 8);
            return {roots.assetsDir};
        }
        if (written.rfind("lua://", 0) == 0) {
            written.erase(0, 6);
            return {roots.luaDir};
        }
        if (!written.empty() && written[0] == '/') {
            written.erase(0, 1);
            return {roots.assetsDir};
        }
        return {roots.assetsDir, std::string(), roots.luaDir};
    }

    // R5: a pattern names a bounded set of files when it fixes a folder before its first run-time
    // part, or a part of the file name besides the extension
    bool bundlePatternBounded(std::string pattern) {
        if (pattern.rfind("asset://", 0) == 0) pattern.erase(0, 8);
        else if (pattern.rfind("lua://", 0) == 0) pattern.erase(0, 6);
        else if (!pattern.empty() && pattern[0] == '/') pattern.erase(0, 1);
        const size_t star = pattern.find('*');
        if (star == std::string::npos) return !pattern.empty();
        const size_t slash = pattern.find('/');
        if (slash != std::string::npos && slash > 0 && slash < star) return true;
        const size_t last = pattern.rfind('/');
        std::string name = pattern.substr(last == std::string::npos ? 0 : last + 1);
        const size_t dot = name.rfind('.');
        if (dot != std::string::npos && name.find('*', dot) == std::string::npos) name.erase(dot);
        return name.find_first_not_of('*') != std::string::npos;
    }

    // a chain with a run-time part is a path when it has a folder or ends with an extension
    // ("Score: " .. n and "Level " .. n are not)
    bool bundleReadsAsPath(std::string pattern) {
        if (pattern.rfind("asset://", 0) == 0) pattern.erase(0, 8);
        else if (pattern.rfind("lua://", 0) == 0) pattern.erase(0, 6);
        if (pattern.empty() || pattern.find_first_of(":\n\r\\") != std::string::npos) return false;
        if (pattern.find('/') != std::string::npos) return true;
        const size_t dot = pattern.rfind('.');
        if (dot == std::string::npos || dot + 1 >= pattern.size() || pattern.size() - dot - 1 > 8) return false;
        return std::all_of(pattern.begin() + static_cast<std::ptrdiff_t>(dot) + 1, pattern.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
    }

    // a String Table key as S87 writes it
    bool bundleKeyShaped(const std::string& text) {
        if (text.empty() || text.size() > 113) return false;
        auto keyChar = [](unsigned char c) { return std::islower(c) || std::isdigit(c) || c == '_' || c == '.' || c == '-'; };
        return text[0] != '.' && text[0] != '-' && std::all_of(text.begin(), text.end(), keyChar);
    }

    bool bundleValidName(const std::string& name) {
        return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::islower(c) || std::isdigit(c) || c == '-' || c == '_'; });
    }

    // a module name as require takes it: "b.BConfig", "shared.ui.Theme"
    bool bundleModuleShaped(const std::string& text) {
        if (text.empty() || text.size() > 200 || text.back() == '.' || std::isdigit(static_cast<unsigned char>(text[0])) || text[0] == '.') return false;
        return std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '.'; });
    }

    struct BundleStringProperty {
        std::string name;
        std::string value;
        uint32_t line = 0;
    };

    // The String properties a scene or prefab gives its Lua scripts, from the file's text as the
    // editor writes it (each property a list item: name, displayName, type, value): a script that
    // requires or loads what a property names (JasperArcade's minigame shell: config: b.BConfig)
    // reaches that file through the scene
    std::vector<BundleStringProperty> bundleStringProperties(const std::string& text) {
        std::vector<BundleStringProperty> out;
        std::string name;
        bool isString = false;
        uint32_t lineNumber = 0;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(pos, end - pos);
            pos = end + 1;
            lineNumber++;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t first = line.find_first_not_of(' ');
            if (first == std::string::npos) continue;
            line.erase(0, first);
            if (line.rfind("- name: ", 0) == 0) {
                name = line.substr(8);
                isString = false;
            } else if (line == "type: String") {
                isString = true;
            } else if (isString && !name.empty() && line.rfind("value: ", 0) == 0) {
                std::string value = line.substr(7);
                if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front()) value = value.substr(1, value.size() - 2);
                if (!value.empty()) out.push_back({name, value, lineNumber});
                isString = false;
            }
        }
        return out;
    }

    // How a reference obliges the bundle: a needed file missing from it is an error when Exclude From
    // Build leaves it out; a literal or a pattern only may name a file; a C++ source is not content
    // (the player holds the class) but what its literals name is
    enum class BundleNeed { Hold, Optional, Scan };

    struct BundleRef {
        std::string target;
        BundleReason reason;
        BundleNeed need = BundleNeed::Hold;
    };

    // What one file names, read once and shared by every bundle
    struct BundleFileRefs {
        std::vector<BundleRef> refs;
        std::vector<LuaNamedPattern> unresolved;
    };

    using BundleScriptMap = std::map<std::string, std::map<std::string, std::string>>;

    // the Lua script entries of a scene or prefab file: {type: lua, path, properties: [{name, type}]}
    void bundleCollectScriptEntries(const YAML::Node& node, const std::string& luaDir, BundleScriptMap& out) {
        if (node.IsSequence()) {
            for (const YAML::Node& item : node) bundleCollectScriptEntries(item, luaDir, out);
            return;
        }
        if (!node.IsMap()) return;
        const YAML::Node scripts = node["scripts"];
        if (scripts && scripts.IsSequence()) {
            for (const YAML::Node& entry : scripts) {
                if (!entry.IsMap() || !entry["type"] || entry["type"].as<std::string>("") != "lua" || !entry["path"]) continue;
                const YAML::Node pathNode = entry["path"];
                const std::string written = pathNode.IsMap() ? pathNode["path"].as<std::string>("") : pathNode.as<std::string>("");
                if (written.empty()) continue;
                std::map<std::string, std::string>& properties = out[bundleJoin(luaDir, written)];
                const YAML::Node list = entry["properties"];
                if (!list || !list.IsSequence()) continue;
                for (const YAML::Node& property : list) {
                    if (!property.IsMap() || !property["name"]) continue;
                    properties.emplace(property["name"].as<std::string>(""), property["type"] ? property["type"].as<std::string>("") : std::string());
                }
            }
        }
        for (const auto& item : node) bundleCollectScriptEntries(item.second, luaDir, out);
    }

    class BundleWalker {
    public:
        BundleWalker(Project& project, const BundleClosureInput& input)
            : project(project), input(input), database(project.getAssetDatabase()), index(project.getAssetIndex()) {
            roots = project.getAssetRoots();
            projectPath = project.getProjectPath();
            stripping = input.stripping ? *input.stripping : project.getAssetStripping();
            luaPaths = input.luaPaths ? input.luaPaths : LuaPathProvider(defaultLuaPaths);
            database.forEachAsset([&](const AssetDatabase::AssetInfo& info) {
                if (info.path.find('#') != std::string::npos) return;
                assets.emplace(info.path, std::make_pair(info.guid, info.type));
                files.push_back(info.path);
            });
            addUnindexedFiles();
            std::sort(files.begin(), files.end());
            files.erase(std::unique(files.begin(), files.end()), files.end());
        }

        BundleClosure run();

    private:
        Project& project;
        const BundleClosureInput& input;
        const AssetDatabase& database;
        AssetIndex& index;
        AssetIndex::Roots roots;
        fs::path projectPath;
        AssetStrippingSettings stripping;
        LuaPathProvider luaPaths;
        // every file of the project the asset database knows, sorted, with its GUID and type
        std::vector<std::string> files;
        std::unordered_map<std::string, std::pair<Guid, AssetType>> assets;
        std::unordered_map<std::string, BundleFileRefs> refsOf;
        std::unordered_map<std::string, bool> editorOnly;
        std::unordered_map<std::string, std::vector<std::pair<std::string, uint32_t>>> keysOf;
        // every edge of the index by referrer, the overlay of unsaved documents applied once (asking
        // per referrer builds the overlay each time)
        std::unordered_map<Guid, std::vector<DepEdge>> edgesOf;

        // one bundle as it is walked
        struct Walk {
            BundleContents* contents = nullptr;
            bool base = false;
            std::unordered_set<std::string> sceneFiles;     // the involved scenes' files: no other scene is held
            std::unordered_map<std::string, BundleReason> held;
            std::unordered_set<std::string> scanned;
            std::vector<std::string> queue;
            std::set<std::string> reported;                 // errors and warnings already given, by key
        };

        // The files under the assets and Lua roots the database does not index (a README, an
        // OBJ's .mtl, data of an extension no asset type has): a build copies them, as Asset
        // Stripping never strips an unknown type, so base holds them as it holds any unreached
        // file, and Extra Paths and patterns match them. A root at the project's top has only the
        // database's files (its walk would take the project's own files); a folder asset is entered
        // by none (its files go with it)
        void addUnindexedFiles() {
            for (const std::string& root : {roots.assetsDir, roots.luaDir}) {
                if (root.empty() || root == ".") continue;
                std::error_code ec;
                for (fs::recursive_directory_iterator it(projectPath / FileUtils::pathFromUtf8(root), fs::directory_options::skip_permission_denied, ec), end;
                     !ec && it != end; it.increment(ec)) {
                    std::error_code typeError;
                    const std::string name = FileUtils::pathToUtf8(it->path().filename());
                    if (it->is_directory(typeError)) {
                        if (AssetTypes::isSkippedDirectoryAt(it->path()) || AssetTypes::isFolderAsset(name)) it.disable_recursion_pending();
                        continue;
                    }
                    if (!it->is_regular_file(typeError) || name.empty() || name[0] == '.' || AssetTypes::isMetaFile(it->path())) continue;
                    std::string file = FileUtils::pathToGenericUtf8(project.normalizeToProjectRelative(it->path()));
                    if (!assets.count(file) && !AssetTypes::isExcludedFile(FileUtils::pathFromUtf8(file))) files.push_back(std::move(file));
                }
            }
        }
        bool exists(const std::string& path) const {
            if (assets.count(path)) return true;
            std::error_code ec;
            return fs::exists(projectPath / FileUtils::pathFromUtf8(path), ec);
        }
        bool isEditorOnly(const std::string& path) {
            auto found = editorOnly.find(path);
            if (found == editorOnly.end()) {
                found = editorOnly.emplace(path, EditorScripts::isEditorOnlyScript(projectPath / FileUtils::pathFromUtf8(path), projectPath)).first;
            }
            return found->second;
        }
        // "" when the file ships, else what leaves it out
        std::string excludedBy(const std::string& path) const {
            if (const std::string* glob = buildglob::firstMatch(stripping.exclude, path)) {
                return "Exclude From Build (" + *glob + ") leaves it out: remove that glob in Project Settings > Player > Build";
            }
            std::string why;
            if (input.contentFilter && input.contentFilter->excludes(path, &why)) {
                return "Build Profile '" + input.contentFilter->profileName() + "' leaves it out (" + why + "): remove that exclusion from the profile";
            }
            return std::string();
        }
        std::string sceneFile(const SceneProject& scene) const {
            if (scene.filepath.empty()) return std::string();
            return FileUtils::pathToGenericUtf8(project.normalizeToProjectRelative(projectPath / scene.filepath));
        }
        std::string readText(const std::string& path) const {
            std::string text;
            if (!assetio::readFile(projectPath / FileUtils::pathFromUtf8(path), text)) text.clear();
            return text;
        }
        // the file a literal names: the S98 rule (a data file under the Lua root is no asset, so the
        // disk answers for what the database does not know), plus "/x" from the assets root as the
        // HTML UI and UIKit read it
        std::string literalTarget(const std::string& literal) const {
            const bool rooted = literal.size() > 1 && literal[0] == '/' && literal[1] != '/';
            for (const std::string& candidate : literalPathCandidates(rooted ? "asset://" + literal.substr(1) : literal, roots)) {
                if (exists(candidate)) return candidate;
            }
            return std::string();
        }
        // the files a pattern matches, from the first root where it matches any
        std::vector<std::string> patternTargets(const std::string& pattern) const {
            std::string written = pattern;
            const std::vector<std::string> bases = bundleWrittenBases(written, roots);
            std::vector<std::string> matched;
            for (const std::string& base : bases) {
                const std::string glob = bundleJoin(base, written);
                if (glob.empty() || glob.rfind("..", 0) == 0) continue;
                bundleMatchGlob(files, glob, matched);
                if (!matched.empty()) break;
            }
            return matched;
        }
        // require("a.b") as the runtime's loader finds it: <lua>/a/b.lua, else <lua>/lua/a/b.lua
        std::string requireTarget(const std::string& module) const {
            const std::string relative = TextReferences::luaModulePath(module);
            for (const std::string& candidate : {bundleJoin(roots.luaDir, relative), bundleJoin(roots.luaDir, "lua/" + relative)}) {
                if (exists(candidate)) return candidate;
            }
            return std::string();
        }
        std::string edgeTarget(const DepEdge& edge) const {
            if (!edge.target.isNull()) {
                const AssetDatabase::Resolution found = database.resolve(edge.target, edge.targetPath, edge.expected, true);
                if (found.found()) return found.path;
            }
            return !edge.targetPath.empty() && exists(edge.targetPath) ? edge.targetPath : std::string();
        }
        std::vector<BundleRef> edgeRefs(const Guid& referrer, const std::string& via, bool skipSceneList) const {
            const auto found = edgesOf.find(referrer);
            std::vector<DepEdge> edges = found == edgesOf.end() ? std::vector<DepEdge>() : found->second;
            std::sort(edges.begin(), edges.end(), [](const DepEdge& a, const DepEdge& b) {
                if (a.field != b.field) return a.field < b.field;
                if (a.ordinal != b.ordinal) return a.ordinal < b.ordinal;
                return a.targetPath < b.targetPath;
            });
            std::vector<BundleRef> refs;
            for (const DepEdge& edge : edges) {
                if (skipSceneList && edge.kind == DepEdgeKind::SceneList) continue;
                std::string target = edgeTarget(edge);
                if (target.empty()) continue;
                refs.push_back({std::move(target), {via, edge.field, depEdgeKindName(edge.kind), edge.entityPath, edge.line},
                                edge.kind == DepEdgeKind::CppScript ? BundleNeed::Scan : BundleNeed::Hold});
            }
            return refs;
        }
        const BundleFileRefs& refs(const std::string& path);
        const std::vector<std::pair<std::string, uint32_t>>& keys(const std::string& path);

        void add(Walk& walk, std::string target, const BundleReason& reason, BundleNeed need);
        void drain(Walk& walk);
        void seedScenes(Walk& walk);
        void addStringTables(Walk& walk, const editor::l10n::ProjectTables& tables, const std::set<std::string>& knownKeys,
                             const std::set<std::string>& namespaces, const std::string& defaultTable);
        void collectScripts(BundleContents& contents);
    };

    const BundleFileRefs& BundleWalker::refs(const std::string& path) {
        auto found = refsOf.find(path);
        if (found != refsOf.end()) return found->second;
        BundleFileRefs out;
        const auto asset = assets.find(path);
        const AssetType type = asset == assets.end() ? AssetType::Unknown : asset->second.second;
        if (asset != assets.end() && AssetIndex::isReferrerType(type, path)) out.refs = edgeRefs(asset->second.first, path, false);
        const std::string extension = bundleExtension(path);
        if (extension == ".scene" || extension == ".prefab") {
            // a String property naming a Lua module or a file of the project
            for (const BundleStringProperty& property : bundleStringProperties(readText(path))) {
                std::string target = bundleModuleShaped(property.value) ? requireTarget(property.value) : std::string();
                if (target.empty()) target = literalTarget(property.value);
                if (!target.empty()) {
                    out.refs.push_back({std::move(target), {path, property.name + ": " + property.value, depEdgeKindName(DepEdgeKind::ScriptProperty),
                                                            std::string(), property.line}, BundleNeed::Optional});
                }
            }
        }
        if (extension == ".lua") {
            const std::string text = readText(path);
            for (const TextReference& reference : TextReferences::scanLua(text)) {
                if (reference.kind != DepEdgeKind::LuaRequire) continue;
                std::string target = requireTarget(reference.target);
                if (!target.empty()) {
                    out.refs.push_back({std::move(target), {path, "text:" + std::to_string(reference.line), depEdgeKindName(DepEdgeKind::LuaRequire), std::string(), reference.line},
                                        BundleNeed::Hold});
                }
            }
            const LuaPaths named = luaPaths(text);
            for (const std::string& literal : named.literals) {
                std::string target = literalTarget(literal);
                // a dotted module name kept as data and required later (JasperArcade's
                // DuoObjects.TYPES = {Door = "duo.objects.DuoDoor"}, require(TYPES[t])): the module's file
                if (target.empty() && literal.find('.') != std::string::npos && bundleModuleShaped(literal)) target = requireTarget(literal);
                if (!target.empty()) out.refs.push_back({std::move(target), {path, literal, BundleReasonKind::Literal, std::string(), 0}, BundleNeed::Optional});
            }
            for (const LuaNamedPattern& pattern : named.patterns) {
                if (!bundlePatternBounded(pattern.pattern)) {
                    out.unresolved.push_back(pattern);
                    continue;
                }
                for (std::string& target : patternTargets(pattern.pattern)) {
                    out.refs.push_back({std::move(target), {path, pattern.pattern, BundleReasonKind::Pattern, std::string(), pattern.line}, BundleNeed::Optional});
                }
            }
            out.unresolved.insert(out.unresolved.end(), named.unresolved.begin(), named.unresolved.end());
        } else if (extension == ".json" || bundleIsCppSource(extension)) {
            // a data file's literals (S98) and a C++ script's: what the code loads by path
            for (const std::string& literal : TextReferences::scanStringLiterals(readText(path), false)) {
                std::string target = literalTarget(literal);
                if (!target.empty()) out.refs.push_back({std::move(target), {path, literal, BundleReasonKind::Literal, std::string(), 0}, BundleNeed::Optional});
            }
        }
        for (std::string& file : bitmapFontFiles(path, roots.assetsDir)) {
            out.refs.push_back({std::move(file), {path, std::string(), BundleReasonKind::BitmapFont, std::string(), 0}, BundleNeed::Hold});
        }
        return refsOf.emplace(path, std::move(out)).first->second;
    }

    const std::vector<std::pair<std::string, uint32_t>>& BundleWalker::keys(const std::string& path) {
        auto found = keysOf.find(path);
        if (found != keysOf.end()) return found->second;
        std::vector<std::pair<std::string, uint32_t>> out;
        const std::string extension = bundleExtension(path);
        auto visit = [&](const std::string& key, int line) { out.emplace_back(key, static_cast<uint32_t>(line)); };
        if (extension == ".html" || extension == ".htm" || extension == ".rml") {
            const std::string text = readText(path);
            if (text.find("data-l10n-") != std::string::npos) editor::l10n::forEachKeyReference(text, "html", visit);
        } else if (extension == ".scene" || extension == ".prefab") {
            const std::string text = readText(path);
            if (text.find("localizationKey") != std::string::npos) editor::l10n::forEachKeyReference(text, "scene", visit);
        } else if (extension == ".lua") {
            // R48: every string literal of a script, not only those a key-taking call is given
            for (const std::string& literal : TextReferences::scanStringLiterals(readText(path), true)) {
                if (bundleKeyShaped(literal)) out.emplace_back(literal, 0);
            }
        }
        return keysOf.emplace(path, std::move(out)).first->second;
    }

    void BundleWalker::add(Walk& walk, std::string target, const BundleReason& reason, BundleNeed need) {
        const size_t hash = target.find('#');
        if (hash != std::string::npos) target.erase(hash);
        target = bundleJoin(std::string(), target);
        if (target.empty() || target == "." || target.rfind("..", 0) == 0 || target[0] == '/') return;
        const std::string extension = bundleExtension(target);
        // a scene comes with its bundle's scenes and their child scenes only (R4)
        if (extension == ".scene" && !walk.sceneFiles.count(target)) return;
        if (extension == ".lua" && isEditorOnly(target)) return;
        if (bundleIsCppSource(extension)) {
            need = BundleNeed::Scan;
            if (!walk.base && (bundleExtension(reason.via) == ".scene" || bundleExtension(reason.via) == ".prefab") && walk.reported.insert("cpp:" + target).second) {
                walk.contents->warnings.push_back({"W-BUNDLE-CPP-SCRIPT",
                    reason.via + " uses the C++ script " + target + ": bundle '" + walk.contents->name +
                        "' mounts only on players built with that class (rebuild and ship the player, or use a Lua script)",
                    reason.via, reason.line});
            }
        }
        const std::string excluded = excludedBy(target);
        if (!excluded.empty()) {
            if (need == BundleNeed::Hold && walk.reported.insert("excluded:" + target).second) {
                walk.contents->errors.push_back({"E-BUNDLE-EXCLUDED",
                    (reason.via.empty() ? std::string("Bundle '") + walk.contents->name + "'" : reason.via) + " needs " + target +
                        ", which bundle '" + walk.contents->name + "' cannot hold: " + excluded + ", or remove the reference",
                    target, 0});
            }
            return;
        }
        if (need == BundleNeed::Scan) {
            if (walk.scanned.insert(target).second) walk.queue.push_back(target);
            return;
        }
        if (walk.held.emplace(target, reason).second) walk.queue.push_back(target);
    }

    void BundleWalker::drain(Walk& walk) {
        for (size_t i = 0; i < walk.queue.size(); i++) {
            const std::string path = walk.queue[i];
            const BundleFileRefs& found = refs(path);
            for (const BundleRef& ref : found.refs) add(walk, ref.target, ref.reason, ref.need);
            for (const LuaNamedPattern& place : found.unresolved) {
                if (!walk.reported.insert("unresolved:" + path + ":" + std::to_string(place.line)).second) continue;
                walk.contents->warnings.push_back({"W-BUNDLE-PATH-UNRESOLVED",
                    path + ":" + std::to_string(place.line) + ": the path " + place.pattern + " is built from values known only at run time: bundle '" +
                        walk.contents->name + "' cannot tell which files it names. Write a fixed folder or file name into it, or add the files to the bundle's Extra Paths",
                    path, place.line});
            }
        }
        walk.queue.clear();
    }

    void BundleWalker::seedScenes(Walk& walk) {
        BundleContents& contents = *walk.contents;
        for (uint32_t id : contents.scenes) project.collectInvolvedScenesForExport(id, contents.involvedScenes);
        for (uint32_t id : contents.involvedScenes) {
            if (const SceneProject* scene = project.getScene(id)) {
                const std::string file = sceneFile(*scene);
                if (!file.empty()) walk.sceneFiles.insert(file);
            }
        }
        const std::set<uint32_t> own(contents.scenes.begin(), contents.scenes.end());
        for (size_t i = 0; i < contents.involvedScenes.size(); i++) {
            SceneProject* scene = project.getScene(contents.involvedScenes[i]);
            if (!scene) continue;
            const std::string file = sceneFile(*scene);
            BundleReason reason{std::string(), "scene", BundleReasonKind::Root, std::string(), 0};
            if (!own.count(scene->id)) {
                // a child scene comes with the first scene of the stack that names it
                for (size_t j = 0; j < i; j++) {
                    const SceneProject* parent = project.getScene(contents.involvedScenes[j]);
                    if (parent && std::any_of(parent->childScenes.begin(), parent->childScenes.end(), [&](const ChildSceneRef& child) { return child.id == scene->id; })) {
                        reason = {sceneFile(*parent), "childScenes", depEdgeKindName(DepEdgeKind::ChildScene), std::string(), 0};
                        break;
                    }
                }
            }
            if (!file.empty()) {
                add(walk, file, reason, BundleNeed::Hold);
            } else if (scene->scene) {
                // a scene never saved ships as the editor holds it, and the index has no file of it
                AssetRefSchema::forEachAssetRef(*scene->scene, [&](AssetRef& ref, const AssetRefSite& site) {
                    DepEdge edge;
                    edge.target = ref.guid;
                    edge.targetPath = AssetIndex::toProjectRelative(roots, site.base, ref.path);
                    edge.expected = site.expected;
                    const std::string target = edgeTarget(edge);
                    if (!target.empty()) add(walk, target, {std::string(), site.locator(), depEdgeKindName(site.kind), scene->name, 0}, BundleNeed::Hold);
                });
            }
        }
    }

    void BundleWalker::addStringTables(Walk& walk, const editor::l10n::ProjectTables& tables, const std::set<std::string>& knownKeys,
                                       const std::set<std::string>& namespaces, const std::string& defaultTable) {
        BundleContents& contents = *walk.contents;
        std::map<std::string, BundleReason> chosen;   // owner path -> why
        // the tables its scenes list
        if (input.sceneStringTables) {
            for (uint32_t id : contents.involvedScenes) {
                const SceneProject* scene = project.getScene(id);
                if (!scene) continue;
                for (const AssetRef& ref : input.sceneStringTables(id)) {
                    const std::string hint = AssetIndex::toProjectRelative(roots, AssetPathBase::Assets, ref.path);
                    const AssetDatabase::Resolution found = database.resolve(ref.guid, hint, AssetType::StringTable, true);
                    const std::string owner = found.found() ? found.path : hint;
                    const bool known = std::any_of(tables.sets.begin(), tables.sets.end(), [&](const editor::l10n::StringTableSet& set) { return set.ownerRelative == owner; });
                    if (!known) {
                        if (walk.reported.insert("table:" + owner).second) {
                            contents.errors.push_back({"E-BUNDLE-STRING-TABLE-MISSING",
                                "Scene '" + scene->name + "' lists the String Table " + (owner.empty() ? ref.guid.str() : owner) +
                                    ", which the project does not have: remove it from the scene's String Tables (Scene Settings), or restore the file",
                                sceneFile(*scene), 0});
                        }
                        continue;
                    }
                    chosen.emplace(owner, BundleReason{sceneFile(*scene), "stringTables", BundleReasonKind::StringTable, std::string(), 0});
                }
            }
        }
        // the tables whose keys its documents, scenes, prefabs and scripts name (R48)
        std::vector<std::string> held;
        held.reserve(walk.held.size());
        for (const auto& entry : walk.held) held.push_back(entry.first);
        std::sort(held.begin(), held.end());
        std::map<std::string, std::string> ownerOfNamespace;
        for (const editor::l10n::StringTableSet& set : tables.sets) ownerOfNamespace.emplace(set.table.ns, set.ownerRelative);
        for (const std::string& path : held) {
            for (const auto& [key, line] : keys(path)) {
                const std::string ns = editor::l10n::keyNamespace(key, knownKeys, namespaces, defaultTable);
                const auto owner = ownerOfNamespace.find(ns);
                if (ns.empty() || owner == ownerOfNamespace.end()) continue;
                chosen.emplace(owner->second, BundleReason{path, key, BundleReasonKind::StringTable, std::string(), line});
            }
        }
        for (const editor::l10n::StringTableSet& set : tables.sets) {
            const auto reason = chosen.find(set.ownerRelative);
            if (reason == chosen.end()) continue;
            BundleStringTable table;
            table.ns = set.table.ns;
            table.path = set.ownerRelative;
            table.reason = reason->second;
            for (const auto& translation : set.translations) {
                table.translations.push_back(FileUtils::pathToGenericUtf8(editor::l10n::translationPathFor(set.owner, translation.first).lexically_relative(projectPath)));
            }
            std::sort(table.translations.begin(), table.translations.end());
            add(walk, table.path, table.reason, BundleNeed::Hold);
            for (const std::string& file : table.translations) add(walk, file, table.reason, BundleNeed::Hold);
            contents.stringTables.push_back(std::move(table));
        }
        walk.queue.clear();
    }

    void BundleWalker::collectScripts(BundleContents& contents) {
        BundleScriptMap scripts;
        auto readFile = [&](const std::string& path) {
            try {
                bundleCollectScriptEntries(YAML::LoadFile(FileUtils::pathToUtf8(projectPath / FileUtils::pathFromUtf8(path))), roots.luaDir, scripts);
            } catch (const std::exception&) {
                // an unreadable file sets nothing; the export's cook reports it
            }
        };
        for (uint32_t id : contents.involvedScenes) {
            SceneProject* scene = project.getScene(id);
            if (!scene) continue;
            if (scene->scene) {
                // an open scene as the editor holds it, saved or not
                auto components = scene->scene->getComponentArray<ScriptComponent>();
                for (size_t i = 0; i < components->size(); i++) {
                    for (const ScriptEntry& entry : components->getComponentFromIndex(i).scripts) {
                        if (entry.type != ScriptType::LUA || entry.path.path.empty()) continue;
                        std::map<std::string, std::string>& properties = scripts[bundleJoin(roots.luaDir, entry.path.path)];
                        for (const ScriptProperty& property : entry.properties) {
                            properties.emplace(property.name, StreamSchema::scriptPropertyType().toString(property.type));
                        }
                    }
                }
            } else {
                const std::string file = sceneFile(*scene);
                if (!file.empty()) readFile(file);
            }
        }
        for (const BundlePrefab& prefab : contents.prefabs) readFile(prefab.path);
        for (const auto& [path, properties] : scripts) {
            BundleScript script;
            script.path = path;
            for (const auto& [name, kind] : properties) script.properties.push_back({name, kind});
            contents.scripts.push_back(std::move(script));
        }
    }

    BundleClosure BundleWalker::run() {
        BundleClosure closure;
        index.waitUntilReady();
        index.forEachEdge([&](const DepEdge& edge) { edgesOf[edge.referrer].push_back(edge); });

        // the build's scenes, in the project's order
        std::vector<uint32_t> projectOrder;
        for (const SceneProject& scene : project.getScenes()) {
            if (scene.inBuild && (!scene.filepath.empty() || scene.scene)) projectOrder.push_back(scene.id);
        }
        const std::vector<uint32_t> buildScenes = input.buildScenes ? *input.buildScenes : projectOrder;
        const std::set<uint32_t> inBuild(buildScenes.begin(), buildScenes.end());
        auto orderOf = [&](uint32_t id) {
            const auto at = std::find(projectOrder.begin(), projectOrder.end(), id);
            return at == projectOrder.end() ? projectOrder.size() : static_cast<size_t>(at - projectOrder.begin());
        };
        const uint32_t startScene = input.startScene ? *input.startScene : project.getStartSceneId();
        const uint32_t loadingScene = input.loadingScene ? *input.loadingScene : project.getLoadingSettings().sceneId;

        // the bundles by name; a reserved, malformed or repeated name names no bundle
        std::vector<const BundleSpec*> specs;
        for (const BundleSpec& spec : input.bundles) specs.push_back(&spec);
        std::stable_sort(specs.begin(), specs.end(), [](const BundleSpec* a, const BundleSpec* b) { return a->name < b->name; });
        closure.bundles.push_back(BundleContents());
        closure.bundles.back().name = BundleClosure::BASE;
        for (size_t i = 0; i < specs.size(); i++) {
            const std::string& name = specs[i]->name;
            if (name == BundleClosure::BASE) {
                closure.errors.push_back({"E-BUNDLE-NAME", "The name 'base' is the implicit bundle's (the start scene and what no bundle names): rename the bundle", std::string(), 0});
                continue;
            }
            if (!bundleValidName(name)) {
                closure.errors.push_back({"E-BUNDLE-NAME", "Bundle name '" + name + "' may hold only lowercase letters, digits, '-' and '_': rename it", std::string(), 0});
                continue;
            }
            if (i > 0 && specs[i - 1]->name == name) {
                closure.errors.push_back({"E-BUNDLE-NAME", "Two bundles are named '" + name + "': rename one of them", std::string(), 0});
                continue;
            }
            BundleContents contents;
            contents.name = name;
            closure.bundles.push_back(std::move(contents));
        }

        // each bundle's scenes (R1, R2, R14)
        std::map<uint32_t, std::vector<BundleContents*>> namedBy;
        size_t next = 1;
        for (const BundleSpec* spec : specs) {
            if (next >= closure.bundles.size() || closure.bundles[next].name != spec->name) continue;
            BundleContents& contents = closure.bundles[next++];
            std::vector<uint32_t> scenes = spec->scenes;
            std::sort(scenes.begin(), scenes.end(), [&](uint32_t a, uint32_t b) { return orderOf(a) != orderOf(b) ? orderOf(a) < orderOf(b) : a < b; });
            scenes.erase(std::unique(scenes.begin(), scenes.end()), scenes.end());
            for (uint32_t id : scenes) {
                const SceneProject* scene = project.getScene(id);
                if (!scene) {
                    contents.errors.push_back({"E-BUNDLE-SCENE-UNKNOWN", "Bundle '" + contents.name + "' names scene id " + std::to_string(id) +
                                                   ", which the project does not have: remove it from the bundle", std::string(), 0});
                    continue;
                }
                const std::string file = sceneFile(*scene);
                if (!scene->inBuild) {
                    contents.errors.push_back({"E-BUNDLE-SCENE-NOT-IN-BUILD", "Scene '" + scene->name + "' of bundle '" + contents.name +
                                                   "' is not in Scenes In Build: add it in Build Settings > Scenes In Build, or remove it from the bundle", file, 0});
                    continue;
                }
                if (id == startScene || id == loadingScene) {
                    contents.errors.push_back({"E-BUNDLE-START-SCENE", "Scene '" + scene->name + "' is the " + (id == startScene ? "start" : "loading") +
                                                   " scene, which the base bundle holds: remove it from bundle '" + contents.name + "'", file, 0});
                    continue;
                }
                namedBy[id].push_back(&contents);
                if (!inBuild.count(id)) {
                    contents.leftOutScenes.push_back(id);
                    continue;
                }
                contents.scenes.push_back(id);
            }
        }
        for (const auto& [id, bundles] : namedBy) {
            if (bundles.size() < 2) continue;
            const SceneProject* scene = project.getScene(id);
            std::string names;
            for (const BundleContents* contents : bundles) names += (names.empty() ? "'" : ", '") + contents->name + "'";
            for (BundleContents* contents : bundles) {
                contents->errors.push_back({"E-BUNDLE-SCENE-TWICE", "Scene '" + scene->name + "' is in bundles " + names +
                                                ": a scene belongs to one bundle; remove it from all but one", sceneFile(*scene), 0});
            }
        }
        // base: the start and loading scenes, then every scene of the build no bundle names; a child
        // scene comes with the bundle whose scene stack holds it
        std::vector<uint32_t> bundleStacks;
        for (size_t b = 1; b < closure.bundles.size(); b++) {
            for (uint32_t id : closure.bundles[b].scenes) project.collectInvolvedScenesForExport(id, bundleStacks);
        }
        const std::set<uint32_t> inBundleStacks(bundleStacks.begin(), bundleStacks.end());
        BundleContents& base = closure.bundles.front();
        for (uint32_t id : {startScene, loadingScene}) {
            if (id != 0 && project.getScene(id) && std::find(base.scenes.begin(), base.scenes.end(), id) == base.scenes.end()) base.scenes.push_back(id);
        }
        for (uint32_t id : buildScenes) {
            if (namedBy.count(id) || inBundleStacks.count(id) || !project.getScene(id)) continue;
            if (std::find(base.scenes.begin(), base.scenes.end(), id) == base.scenes.end()) base.scenes.push_back(id);
        }

        // the files project settings name by path: every bundle carries the settings (R9)
        std::vector<std::pair<std::string, std::string>> settingFiles;
        if (!project.getInputActionsAsset().empty()) {
            settingFiles.emplace_back(FileUtils::pathToGenericUtf8(project.getInputActionsAsset().lexically_normal()), "input_actions");
        }
        const fs::path mixer = project.getAudioMixerFile();
        if (!mixer.empty()) settingFiles.emplace_back(FileUtils::pathToGenericUtf8(project.normalizeToProjectRelative(mixer)), "audio_mixer");

        const editor::l10n::ProjectTables tables = editor::l10n::loadProjectTables(projectPath);
        std::set<std::string> knownKeys, namespaces;
        for (const editor::l10n::StringTableSet& set : tables.sets) {
            namespaces.insert(set.table.ns);
            for (const editor::l10n::TableEntry& entry : set.table.entries) knownKeys.insert(set.table.ns + "." + entry.key);
        }
        const std::string defaultTable = editor::l10n::defaultTableOf(project.getLocalizationSettings(), tables);

        std::vector<Walk> walks(closure.bundles.size());
        for (size_t b = 0; b < closure.bundles.size(); b++) {
            Walk& walk = walks[b];
            walk.contents = &closure.bundles[b];
            walk.base = b == 0;
            seedScenes(walk);
            const BundleSpec* spec = nullptr;
            for (const BundleSpec* candidate : specs) {
                if (!walk.base && candidate->name == walk.contents->name) {
                    spec = candidate;
                    break;
                }
            }
            if (spec) {
                std::vector<std::string> globs = spec->extraPaths;
                std::sort(globs.begin(), globs.end());
                for (const std::string& glob : globs) {
                    std::vector<std::string> matched;
                    bundleMatchGlob(files, glob, matched);
                    for (const std::string& file : matched) add(walk, file, {std::string(), glob, BundleReasonKind::ExtraPath, std::string(), 0}, BundleNeed::Optional);
                }
            }
            for (const auto& [file, setting] : settingFiles) {
                if (exists(file)) add(walk, file, {std::string(), setting, BundleReasonKind::ProjectSetting, std::string(), 0}, BundleNeed::Hold);
            }
            if (walk.base) {
                // what belongs to the game as a whole (R2): main.lua where the runtime looks for it,
                // what project.yaml names but its scene list (standalone prefabs...), Always Include
                for (const std::string& main : {bundleJoin(roots.luaDir, "main.lua"), bundleJoin(roots.luaDir, "lua/main.lua")}) {
                    if (!exists(main)) continue;
                    add(walk, main, {std::string(), "main.lua", BundleReasonKind::Root, std::string(), 0}, BundleNeed::Hold);
                    break;
                }
                for (const BundleRef& ref : edgeRefs(AssetIndex::projectReferrer(), "project.yaml", true)) add(walk, ref.target, ref.reason, ref.need);
                for (const std::string& file : files) {
                    if (const std::string* glob = buildglob::firstMatch(stripping.alwaysInclude, file)) {
                        add(walk, file, {std::string(), *glob, BundleReasonKind::AlwaysInclude, std::string(), 0}, BundleNeed::Optional);
                    }
                }
            }
            drain(walk);
            addStringTables(walk, tables, knownKeys, namespaces, defaultTable);
        }

        // R6: what no bundle reaches follows Asset Stripping, into base
        {
            std::unordered_set<std::string> reached;
            for (const Walk& walk : walks) for (const auto& entry : walk.held) reached.insert(entry.first);
            Walk& baseWalk = walks.front();
            const bool shipAll = stripping.mode == AssetStrippingMode::ShipAll;
            for (const std::string& file : files) {
                if (reached.count(file) || !(bundleUnder(file, roots.assetsDir) || bundleUnder(file, roots.luaDir))) continue;
                const std::string extension = bundleExtension(file);
                if (extension == ".scene" || (extension == ".lua" && isEditorOnly(file)) || !excludedBy(file).empty()) continue;
                if (shipAll) baseWalk.held.emplace(file, BundleReason{std::string(), std::string(), BundleReasonKind::ShipAll, std::string(), 0});
                else if (!AssetStrippingPlan::isStrippable(file, roots.assetsDir)) baseWalk.held.emplace(file, BundleReason{std::string(), std::string(), BundleReasonKind::NotStrippable, std::string(), 0});
            }
            // a table that went to base that way ships its texts from there
            for (const editor::l10n::StringTableSet& set : tables.sets) {
                const auto owner = baseWalk.held.find(set.ownerRelative);
                if (owner == baseWalk.held.end() || reached.count(set.ownerRelative)) continue;
                BundleStringTable table;
                table.ns = set.table.ns;
                table.path = set.ownerRelative;
                table.reason = owner->second;
                for (const auto& translation : set.translations) {
                    table.translations.push_back(FileUtils::pathToGenericUtf8(editor::l10n::translationPathFor(set.owner, translation.first).lexically_relative(projectPath)));
                }
                std::sort(table.translations.begin(), table.translations.end());
                base.stringTables.push_back(std::move(table));
            }
        }

        // missing references of what each bundle holds (S04 R16, R14)
        MissingAssetTracker& tracker = project.getMissingAssets();
        tracker.update(database, index, true);

        std::unordered_map<std::string, std::vector<std::string>> holders;
        for (const Walk& walk : walks) for (const auto& entry : walk.held) holders[entry.first].push_back(walk.contents->name);
        for (Walk& walk : walks) {
            BundleContents& contents = *walk.contents;
            std::vector<std::string> paths;
            paths.reserve(walk.held.size());
            for (const auto& entry : walk.held) paths.push_back(entry.first);
            std::sort(paths.begin(), paths.end());
            std::set<Guid> owners;
            for (const std::string& path : paths) {
                BundleContentFile file;
                file.path = path;
                file.reason = walk.held.at(path);
                for (const std::string& other : holders.at(path)) if (other != contents.name) file.alsoIn.push_back(other);
                contents.files.push_back(std::move(file));
                const std::string extension = bundleExtension(path);
                const auto asset = assets.find(path);
                if (asset != assets.end()) owners.insert(asset->second.first);
                if (extension == ".lua") contents.luaFiles.push_back(path);
                if (extension == ".prefab" && asset != assets.end()) contents.prefabs.push_back({asset->second.first.str(), path});
            }
            for (const MissingAssetTracker::Group& group : tracker.getGroups()) {
                for (const MissingAssetTracker::Referrer& referrer : group.referrers) {
                    if (!owners.count(referrer.owner)) continue;
                    std::string line = referrer.ownerPath;
                    if (!referrer.entityPath.empty()) line += " > " + referrer.entityPath;
                    if (!referrer.component.empty()) line += " > " + referrer.component;
                    line += "." + referrer.field + ": missing " + std::string(assetTypeName(group.expected)) + " " + group.lastPath +
                            (group.guid.isNull() ? std::string() : " (GUID " + group.guid.str() + ")");
                    contents.errors.push_back({"E-BUNDLE-MISSING-ASSET", line + ", which bundle '" + contents.name +
                                                   "' needs: point the reference at an asset or clear it (Window > Assets > Missing Assets)", referrer.ownerPath, 0});
                }
            }
            collectScripts(contents);

            if (input.shaderKeys) {
                std::set<uint32_t> sceneIds(contents.involvedScenes.begin(), contents.involvedScenes.end());
                std::set<ShaderKey> shaderKeys;
                project.collectBuildShaderKeys(shaderKeys, nullptr, &sceneIds);
                const ShaderOverrides& overrides = project.getShaderOverrides();
                if (walk.base) {
                    // what every build ships, the additions and the warm-up list (R4)
                    shaderKeys = project.finishBuildShaderKeys(shaderKeys, overrides.additions, overrides.exclusions);
                } else {
                    ShaderVariantCollector::addDirectionalOnlyTwins(shaderKeys);
                    for (ShaderKey key : overrides.exclusions) shaderKeys.erase(ShaderPool::normalizeKey(key));
                }
                contents.shaderKeys = std::move(shaderKeys);
            }

            std::sort(contents.stringTables.begin(), contents.stringTables.end(), [](const BundleStringTable& a, const BundleStringTable& b) { return a.ns < b.ns; });
            auto byPlace = [](const BundleDiagnostic& a, const BundleDiagnostic& b) {
                if (a.file != b.file) return a.file < b.file;
                if (a.line != b.line) return a.line < b.line;
                if (a.code != b.code) return a.code < b.code;
                return a.message < b.message;
            };
            std::stable_sort(contents.warnings.begin(), contents.warnings.end(), byPlace);
            std::stable_sort(contents.errors.begin(), contents.errors.end(), byPlace);
        }
        return closure;
    }

}

LuaPaths editor::defaultLuaPaths(const std::string& luaSource) {
    LuaPaths paths;
    paths.literals = TextReferences::scanStringLiterals(luaSource, true);
    for (const LuaConcatenation& chain : TextReferences::scanLuaConcatenations(luaSource)) {
        std::string joined;
        bool runtime = false;
        for (const std::optional<std::string>& part : chain.parts) {
            if (part) {
                joined += *part;
            } else {
                runtime = true;
                if (joined.empty() || joined.back() != '*') joined += '*';
            }
        }
        if (!runtime) paths.literals.push_back(joined);
        else if (bundleReadsAsPath(joined)) paths.patterns.push_back({joined, chain.line});
    }
    return paths;
}

const BundleContentFile* editor::BundleContents::findFile(const std::string& path) const {
    const auto found = std::lower_bound(files.begin(), files.end(), path, [](const BundleContentFile& file, const std::string& wanted) { return file.path < wanted; });
    return found != files.end() && found->path == path ? &*found : nullptr;
}

const BundleContents* editor::BundleClosure::find(const std::string& name) const {
    for (const BundleContents& contents : bundles) {
        if (contents.name == name) return &contents;
    }
    return nullptr;
}

bool editor::BundleClosure::hasErrors() const {
    if (!errors.empty()) return true;
    return std::any_of(bundles.begin(), bundles.end(), [](const BundleContents& contents) { return !contents.errors.empty(); });
}

BundleClosure editor::computeBundleClosure(Project& project, const BundleClosureInput& input) {
    return BundleWalker(project, input).run();
}
