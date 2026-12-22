// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "export/AssetStripping.h"

#include "asset/AssetFileWrite.h"
#include "asset/AssetIndex.h"
#include "Scene.h"
#include "asset/AssetRefSchema.h"
#include "asset/AssetTypes.h"
#include "asset/TextReferences.h"
#include "bundle/BundleDefinition.h"
#include "bundle/LuaPathPatterns.h"
#include "cook/BuildReport.h"
#include "media/VideoFormats.h"
#include "pixelart/BitmapFont.h"
#include "util/EditorScripts.h"
#include "util/FileUtils.h"
#include "util/Util.h"

#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <limits>
#include <unordered_map>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // "a/b" + "c/../d.png" -> "a/b/d.png"; "" root: the path itself
    std::string strippingJoin(const std::string& root, const std::string& path) {
        const fs::path joined = root.empty() ? FileUtils::pathFromUtf8(path) : FileUtils::pathFromUtf8(root) / FileUtils::pathFromUtf8(path);
        return FileUtils::pathToGenericUtf8(joined.lexically_normal());
    }

}

const char* editor::assetStrippingModeName(AssetStrippingMode mode) {
    return mode == AssetStrippingMode::ReferencedOnly ? "referenced_only" : "ship_all";
}

bool editor::assetStrippingModeFromName(const std::string& name, AssetStrippingMode& mode) {
    if (name == "ship_all") mode = AssetStrippingMode::ShipAll;
    else if (name == "referenced_only") mode = AssetStrippingMode::ReferencedOnly;
    else return false;
    return true;
}

AssetStrippingSettings editor::withBuildGlob(const AssetStrippingSettings& settings, bool exclude, const std::string& glob, bool on) {
    AssetStrippingSettings changed = settings;
    std::vector<std::string>& list = exclude ? changed.exclude : changed.alwaysInclude;
    const auto found = std::find(list.begin(), list.end(), glob);
    if (on && found == list.end()) list.push_back(glob);
    if (!on && found != list.end()) list.erase(found);
    return changed;
}

std::vector<std::string> editor::literalPathCandidates(std::string literal, const AssetIndex::Roots& roots) {
    std::vector<std::string> candidates;
    if (literal.empty() || literal.size() > 1024 || literal.find_first_of("\n\r\\") != std::string::npos) return candidates;
    literal = literal.substr(0, literal.find('?'));
    std::vector<std::string> bases = {roots.assetsDir, std::string(), roots.luaDir};
    if (literal.rfind("asset://", 0) == 0) {
        literal = literal.substr(8);
        bases = {roots.assetsDir};
    } else if (literal.rfind("lua://", 0) == 0) {
        literal = literal.substr(6);
        bases = {roots.luaDir};
    }
    if (literal.empty() || literal[0] == '/' || literal.find(':') != std::string::npos || FileUtils::pathFromUtf8(literal).extension().empty()) return candidates;
    for (const std::string& base : bases) {
        std::string candidate = strippingJoin(base, literal);
        if (candidate.rfind("..", 0) != 0) candidates.push_back(std::move(candidate));
    }
    return candidates;
}

std::vector<std::string> editor::bitmapFontFiles(const std::string& projectRelative, const std::string& assetsDir) {
    std::vector<std::string> files;
    if (!Util::isBitmapFontFile(projectRelative)) return files;
    const std::string assetsRelative = assetsDir.empty() ? projectRelative : FileUtils::pathToGenericUtf8(FileUtils::pathFromUtf8(projectRelative).lexically_relative(FileUtils::pathFromUtf8(assetsDir)));
    if (std::shared_ptr<::jasperengine::pixelart::BitmapFont> font = ::jasperengine::pixelart::BitmapFont::load(assetsRelative)) {
        for (const std::string& dependency : font->getDependencies()) files.push_back(strippingJoin(assetsDir, dependency));
    }
    return files;
}

bool editor::AssetStrippingPlan::isStrippable(const std::string& projectRelative, const std::string& assetsDir) {
    const AssetTypeInfo* info = AssetTypes::find(FileUtils::pathFromUtf8(projectRelative), FileUtils::pathFromUtf8(assetsDir));
    if (!info) return VideoFormats::isVideoPath(projectRelative);
    switch (info->type) {
        case AssetType::Prefab: case AssetType::Material: case AssetType::Texture: case AssetType::Model:
        case AssetType::Audio: case AssetType::Font: case AssetType::UIDocument: case AssetType::Stylesheet:
        case AssetType::ColorLut: case AssetType::ParticleEffect: case AssetType::AnimationClip: case AssetType::PoseAnimation:
        case AssetType::VertexAnimation: case AssetType::AnimatorController: case AssetType::AvatarMask:
        case AssetType::AnimationMontage: case AssetType::AsepriteSprite: case AssetType::Tileset: case AssetType::SoundEvent:
        case AssetType::TitleArt: case AssetType::VoxelVolume: case AssetType::Mesh: case AssetType::TileRules:
        case AssetType::VisualEffect:
            return true;
        default:
            return false;
    }
}

std::string editor::AssetStrippingPlan::leftOutReason(const std::string& projectRelative) const {
    if (const std::string* glob = excludedBy(settings, projectRelative)) return "excluded: " + *glob;
    if (restricted()) return outsideRestriction(projectRelative) ? "not in " + *restriction : "";
    if (!referencedOnly() || kept.count(projectRelative) || !isStrippable(projectRelative, assetsDir)) return "";
    if (buildglob::firstMatch(settings.alwaysInclude, projectRelative)) return "";
    return "unreferenced";
}

const std::string* editor::AssetStrippingPlan::excludedBy(const AssetStrippingSettings& settings, const std::string& projectRelative) {
    return buildglob::firstMatch(settings.exclude, projectRelative);
}

void editor::AssetStrippingPlan::keep(const std::string& projectRelative) {
    // A linked texture cannot widen a bundle beyond the files in its manifest.
    if (!restricted()) kept.insert(projectRelative);
}

editor::AssetStrippingPlan editor::AssetStrippingPlan::forBundles(const AssetStrippingSettings& settings, const std::string& bundles,
                                                                std::set<std::string> files) {
    AssetStrippingPlan plan;
    plan.settings = settings;
    plan.restriction = bundles;
    plan.kept = std::move(files);
    return plan;
}

bool editor::AssetStrippingPlan::outsideRestriction(const std::string& projectRelative) const {
    if (!restriction) return false;
    if (kept.count(projectRelative)) return false;
    // a folder (a folder asset, a walk's directory) that holds one of the files
    const std::string folder = projectRelative + "/";
    const auto next = kept.lower_bound(folder);
    return next == kept.end() || next->compare(0, folder.size(), folder) != 0;
}

std::vector<std::string> editor::AssetStrippingPlan::broadRuntimePathWarnings() const {
    std::vector<std::string> messages;
    for (const RuntimePathKept& entry : runtimeKept) {
        if (!entry.broad) continue;
        messages.push_back(entry.script + ":" + std::to_string(entry.line) + " builds a path at runtime (" + entry.pattern +
                           ") too broad to tell what it loads: Referenced Only keeps the " + std::to_string(entry.count) + " asset(s) it may name, " +
                           BuildReport::formatBytes(entry.bytes) + ". Name the folder in the script (\"/ui/icons/\" .. name) so only it ships, or leave out what "
                           "the game never loads with Exclude From Build (Project Settings > Player > Build).");
    }
    return messages;
}

struct editor::AssetStrippingPlan::Builder::State {
    AssetStrippingPlan plan;
    AssetIndex::Roots roots;
    AssetIndex* index = nullptr;
    std::unordered_map<Guid, std::vector<DepEdge>> overlay;
    const AssetDatabase* database = nullptr;
    fs::path projectPath;
    std::vector<std::string> queue;
    size_t next = 0;
    // the sources and Always Include matches (gathered by the first step), then the queue
    bool seeded = false;
    std::vector<std::string> seeds;
    size_t nextSeed = 0;
    std::vector<std::string> shippedLua;
    bool bundlePaths = false;
    bool runtimePathsDone = false;
    bool finished = false;

    void add(std::string path) {
        const size_t hash = path.find('#');
        if (hash != std::string::npos) path.erase(hash);
        path = strippingJoin(std::string(), path);
        if (path.empty() || path == "." || path == ".." || path.rfind("../", 0) == 0) return;
        if (plan.kept.insert(path).second) queue.push_back(path);
    }

    bool exists(const std::string& path) const {
        std::error_code ec;
        return fs::exists(projectPath / FileUtils::pathFromUtf8(path), ec);
    }

    // D3: a literal that names a file keeps it
    void addLiteral(const std::string& literal) {
        for (const std::string& candidate : literalPathCandidates(literal, roots)) {
            if (exists(candidate)) {
                add(candidate);
                return;
            }
        }
    }

    void follow(const DepEdge& edge) {
        if (!edge.target.isNull()) {
            const AssetDatabase::Resolution found = database->resolve(edge.target, edge.targetPath, edge.expected, true);
            if (found.found()) {
                add(found.path);
                return;
            }
        }
        if (!edge.targetPath.empty() && exists(edge.targetPath)) add(edge.targetPath);
    }

    void followDependencies(const Guid& guid) {
        const auto loaded = overlay.find(guid);
        if (loaded != overlay.end()) {
            for (const DepEdge& edge : loaded->second) follow(edge);
        } else {
            for (const DepEdge& edge : index->fileEdgesOf(guid)) follow(edge);
        }
    }

    // a path a shipped script builds at runtime ("/ui/icons/" .. name .. ".png") names no asset the
    // index can follow: every strippable asset it may name ships, a broad pattern's whole prefix
    // with them (losing an asset a game loads is worse than shipping a few it does not)
    void keepRuntimePaths() {
        std::vector<std::pair<std::string, AssetIndex::RuntimePath>> patterns;
        for (const std::string& script : shippedLua) {
            AssetDatabase::AssetInfo info;
            if (!database->getInfo(FileUtils::pathFromUtf8(script), info)) continue;
            for (const AssetIndex::RuntimePath& pattern : index->runtimePathsOf(info.guid)) patterns.emplace_back(script, pattern);
        }
        if (patterns.empty()) return;
        std::vector<RuntimePathKept> found(patterns.size());
        for (size_t p = 0; p < patterns.size(); p++) {
            found[p].script = patterns[p].first;
            found[p].line = patterns[p].second.line;
            found[p].pattern = patterns[p].second.prefix + "*" + patterns[p].second.suffix;
            found[p].broad = patterns[p].second.broad;
        }
        database->forEachAsset([&](const AssetDatabase::AssetInfo& info) {
            // (what Exclude From Build leaves out does not ship, so it is not counted)
            if (!isStrippable(info.path, plan.assetsDir) || buildglob::firstMatch(plan.settings.exclude, info.path)) return;
            bool matched = false;
            for (size_t p = 0; p < patterns.size(); p++) {
                if (!patterns[p].second.matches(info.path)) continue;
                std::error_code ec;
                const uintmax_t bytes = fs::file_size(projectPath / FileUtils::pathFromUtf8(info.path), ec);
                found[p].count++;
                found[p].bytes += ec ? 0 : static_cast<uint64_t>(bytes);
                matched = true;
            }
            if (matched) add(info.path);
        });
        for (RuntimePathKept& kept : found) {
            if (kept.count > 0 || kept.broad) plan.runtimeKept.push_back(std::move(kept));
        }
        std::sort(plan.runtimeKept.begin(), plan.runtimeKept.end(), [](const RuntimePathKept& a, const RuntimePathKept& b) {
            return a.script != b.script ? a.script < b.script : a.line < b.line;
        });
    }

    // one file of the closure: its index edges, the literals of a source, a bitmap font's files
    void visit(const std::string& path) {
        AssetDatabase::AssetInfo info;
        const bool known = database->getInfo(FileUtils::pathFromUtf8(path), info);
        // a Preset is editor-only (a Preset Manager row names it in project.yaml): what it references
        // is no root of a build (scene-check-presets-build-content R33)
        if (known && info.type == AssetType::Preset) return;
        if (known && AssetIndex::isReferrerType(info.type, path)) {
            followDependencies(info.guid);
        }
        std::string extension = FileUtils::pathToUtf8(FileUtils::pathFromUtf8(path).extension());
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if ((known && info.type == AssetType::Script) || extension == ".json") {
            std::string text;
            if (assetio::readFile(projectPath / FileUtils::pathFromUtf8(path), text)) {
                // Use the exporter's fixed paths for bundled Lua, including a constant
                // joined to a suffix. The index handles runtime patterns separately.
                const bool lua = extension == ".lua";
                if (bundlePaths && lua && text.find("..") != std::string::npos) {
                    const LuaPathScan scan = scanLuaPaths(text);
                    for (const LuaPathLiteral& literal : scan.fixed) addLiteral(literal.text);
                    if (scan.parsed) return;
                }
                for (const std::string& literal : TextReferences::scanStringLiterals(text, lua)) addLiteral(literal);
            }
        }
        for (const std::string& file : bitmapFontFiles(path, roots.assetsDir)) add(file);
    }
};

editor::AssetStrippingPlan::Builder::Builder(Project& project) : state(std::make_unique<State>()) {
    State& s = *state;
    s.plan.settings = project.getAssetStripping();
    s.roots = project.getAssetRoots();
    s.plan.assetsDir = s.roots.assetsDir;
    if (!s.plan.referencedOnly()) {
        s.finished = true;
        return;
    }
    // Play checks the project before any individual cook. Include each bundle's
    // extra roots in this plan only, without changing the project's settings.
    for (const BundleEntry& entry : bundles::view(project.getProjectPath())) {
        if (!entry.readable) continue;
        s.bundlePaths = true;
        const auto& extra = entry.definition.extraPaths;
        s.plan.settings.alwaysInclude.insert(s.plan.settings.alwaysInclude.end(), extra.begin(), extra.end());
    }
    s.index = &project.getAssetIndex();
    s.index->waitUntilReady();
    // Collecting the overlay walks every loaded scene and prefab. Do it once for this
    // plan, including when Play spreads its visits across several frames.
    s.overlay = s.index->overlayEdges();
    s.database = &project.getAssetDatabase();
    s.projectPath = project.getProjectPath();

    // the build's scenes and what project.yaml names (its scene list and standalone prefabs as
    // edges; the window icon, the audio mixer and every other path as literals)
    for (const SceneProject& scene : project.getScenes()) {
        // a scene opened without being listed is in no build (S98 REQ-28)
        if (!scene.filepath.empty() && scene.inBuild) s.add(FileUtils::pathToGenericUtf8(project.normalizeToProjectRelative(s.projectPath / scene.filepath)));
    }
    // a scene never saved ships as the editor holds it (S98 REQ-4), and the index has no file of it
    for (SceneProject& scene : project.getScenes()) {
        if (!scene.filepath.empty() || !scene.scene || !scene.inBuild) continue;
        AssetRefSchema::forEachAssetRef(*scene.scene, [&](AssetRef& ref, const AssetRefSite& site) {
            DepEdge edge;
            edge.target = ref.guid;
            edge.targetPath = AssetIndex::toProjectRelative(s.roots, site.base, ref.path);
            edge.expected = site.expected;
            s.follow(edge);
        });
    }
    s.followDependencies(AssetIndex::projectReferrer());
    try {
        std::function<void(const YAML::Node&)> walk = [&](const YAML::Node& node) {
            if (node.IsScalar()) s.addLiteral(node.Scalar());
            else if (node.IsSequence()) for (const YAML::Node& item : node) walk(item);
            else if (node.IsMap()) for (const auto& item : node) walk(item.second);
        };
        walk(YAML::LoadFile(FileUtils::pathToUtf8(s.projectPath / "project.yaml")));
    } catch (const std::exception&) {
        // an unreadable project.yaml names nothing more
    }
}

editor::AssetStrippingPlan::Builder::~Builder() = default;

bool editor::AssetStrippingPlan::Builder::step(double budgetMs) {
    State& s = *state;
    if (s.finished) return true;
    const auto start = std::chrono::steady_clock::now();
    auto over = [&]() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() >= budgetMs; };
    // Lua and C++ sources ship whole, so what they name counts (and data files, which ship)
    if (!s.seeded) {
        s.database->forEachAsset([&](const AssetDatabase::AssetInfo& info) {
            const bool source = info.type == AssetType::Script ||
                                (info.type == AssetType::Data && FileUtils::pathFromUtf8(info.path).extension() == ".json");
            if (source || buildglob::firstMatch(s.plan.settings.alwaysInclude, info.path)) s.seeds.push_back(info.path);
        });
        s.seeded = true;
        if (over()) return false;
    }
    while (s.nextSeed < s.seeds.size()) {
        const std::string& path = s.seeds[s.nextSeed++];
        const fs::path absolute = s.projectPath / FileUtils::pathFromUtf8(path);
        if (FileUtils::pathFromUtf8(path).extension() == ".lua") {
            if (EditorScripts::isEditorOnlyScript(absolute, s.projectPath)) continue;
            s.shippedLua.push_back(path);
        }
        s.add(path);
        if (over()) return false;
    }
    if (!s.runtimePathsDone) {
        s.keepRuntimePaths();
        s.runtimePathsDone = true;
        if (over()) return false;
    }
    while (s.next < s.queue.size()) {
        const std::string path = s.queue[s.next++];
        s.visit(path);
        if (over() && s.next < s.queue.size()) return false;
    }
    s.finished = true;
    return true;
}

bool editor::AssetStrippingPlan::Builder::done() const {
    return state->finished;
}

editor::AssetStrippingPlan editor::AssetStrippingPlan::Builder::take() {
    return std::move(state->plan);
}

editor::AssetStrippingPlan editor::AssetStrippingPlan::make(Project& project) {
    Builder builder(project);
    builder.step(std::numeric_limits<double>::infinity());
    return builder.take();
}
