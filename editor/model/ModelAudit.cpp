// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ModelAudit.h"

#include "Project.h"
#include "Scene.h"
#include "animation/AnimationClipIO.h"
#include "animation/AnimatorAssetIO.h"
#include "component/ModelComponent.h"
#include "math/Matrix4.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "model/ModelCooker.h"
#include "subsystem/MeshSystem.h"
#include "util/FbxImporter.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // where a model's LOD levels start to pay off: below this a mesh is cheap enough
    constexpr long long kLodWorthTriangles = 5000;
    // a download above this with Lossless or Off is worth a lossy level
    constexpr uint64_t kLargeDownload = 2ull << 20;

}

std::string ModelAudit::formatBytes(uint64_t bytes){
    char text[32];
    if (bytes >= (1ull << 20)) std::snprintf(text, sizeof(text), "%.1f MB", bytes / 1048576.0);
    else if (bytes >= 1024) std::snprintf(text, sizeof(text), "%.1f KB", bytes / 1024.0);
    else std::snprintf(text, sizeof(text), "%llu B", (unsigned long long)bytes);
    return text;
}

std::string ModelAudit::snakeOf(const std::string& metaKey){
    std::string out;
    for (char c : metaKey){
        if (std::isupper((unsigned char)c)){
            out += '_';
            out += (char)std::tolower((unsigned char)c);
        }else{
            out += c;
        }
    }
    return out;
}

std::string ModelAudit::metaKeyOf(const std::string& snakeKey){
    std::string out;
    bool upper = false;
    for (char c : snakeKey){
        if (c == '_'){
            upper = true;
            continue;
        }
        out += upper ? (char)std::toupper((unsigned char)c) : c;
        upper = false;
    }
    return out;
}

long long ModelAuditRow::triangles() const{
    return hasState && state.status == ModelCookStatus::Cooked ? state.record.after.triangles : header.triangles;
}

long long ModelAuditRow::vertices() const{
    return hasState && state.status == ModelCookStatus::Cooked ? state.record.after.vertices : header.vertices;
}

uint64_t ModelAuditRow::memoryBytes() const{
    return hasState && state.status == ModelCookStatus::Cooked ? state.record.after.memoryBytes() : header.vertexBytes + header.indexBytes;
}

uint64_t ModelAuditRow::downloadBytes() const{
    return hasState && state.status == ModelCookStatus::Cooked ? state.record.diskBytes : header.fileBytes;
}

int ModelAuditRow::lodLevels() const{
    return hasState && state.status == ModelCookStatus::Cooked ? (int)state.record.lods.size() : 0;
}

std::string ModelAuditRow::status() const{
    if (obj) return "source";
    if (!hasState) return "not cooked";
    if (state.status == ModelCookStatus::Cooked) return state.stale ? "cooking" : "cooked";
    if (state.status == ModelCookStatus::Queued || state.status == ModelCookStatus::Cooking) return "cooking";
    if (state.status == ModelCookStatus::Failed) return "failed";
    return "not cooked";
}

ModelAuditRow ModelAudit::row(Project& project, const std::string& assetPath, ModelFamily family, const ModelCookState* cooked,
                              ModelCookCache* cache){
    ModelCookQueue& queue = ModelCookQueue::get();
    const bool editorQueue = queue.getProject() == &project;
    if (!cache && editorQueue)
        cache = &queue.getCache();
    ModelAuditRow row;
    row.assetPath = assetPath;
    row.family = family;
    const fs::path absolute = (project.getAssetsPath() / FileUtils::pathFromUtf8(assetPath)).lexically_normal();
    row.projectPath = project.normalizeToProjectRelative(absolute).generic_string();
    row.obj = isObjModel(assetPath);
    if (row.obj){
        // read from the file alone: no settings, no cook state, no load findings to show
        row.headerRead = readObjHeader(absolute, row.header, row.headerError, cache);
        row.usage = ModelUsageIndex::get().usageOf(assetPath);
        row.issues = issues(row);
        return row;
    }
    const fs::path read = FbxImporter::isFbxFile(absolute) ? project.getImportedModelPath(absolute) : absolute;
    row.headerRead = readModelHeader(read, row.header, row.headerError);
    if (read != absolute)
        row.importWarnings = FbxImporter::getImportWarnings(read);
    std::string error;
    row.storedRead = modelSettingsOf(project, assetPath, row.stored, &error);
    if (!row.storedRead)
        row.headerError = "its import settings cannot be read: " + error;
    row.resolved = row.stored.resolve(family, project.getModelSettings());
    row.materialCreationMode = row.stored.materialCreationMode.value_or(project.getModelSettings().materialCreationMode);
    row.collapseSingleRoot = row.stored.collapseSingleRoot.value_or(project.getModelSettings().collapseSingleRoot);
    if (cooked){
        row.hasState = true;
        row.state = *cooked;
    }else{
        row.hasState = editorQueue && queue.getState(assetPath, family, row.state);
    }
    ModelUsageIndex& usage = ModelUsageIndex::get();
    row.usage = usage.usageOf(assetPath);
    const bool baked = row.hasState && row.state.status == ModelCookStatus::Cooked && row.state.record.lodPrimitives > 0;
    row.readWrite = usage.decideReadWrite(assetPath, row.resolved.readWrite, project.getModelSettings().scriptMeshData, row.header.skinned, baked);
    if (row.hasState && (row.state.status == ModelCookStatus::Cooked || row.state.status == ModelCookStatus::Failed))
        row.diagnostics = row.state.record.diagnostics;
    // the last load's, unless the cook's record has the finding: their messages name the file by
    // different paths (asset-relative, absolute), so a finding is what it is about
    for (const GltfDiagnostic& diagnostic : ModelLoadDiagnostics::get(absolute.generic_string())){
        const bool known = std::any_of(row.diagnostics.begin(), row.diagnostics.end(), [&diagnostic](const GltfDiagnostic& d){
            return d.severity == diagnostic.severity && d.extension == diagnostic.extension && d.part == diagnostic.part &&
                   d.cookFixes == diagnostic.cookFixes && (!d.extension.empty() || !d.part.empty() || d.message == diagnostic.message);
        });
        if (!known)
            row.diagnostics.push_back(diagnostic);
    }
    row.issues = issues(row);
    return row;
}

ModelCheckRun ModelAudit::check(Project& project, std::vector<std::string> assetPaths, ModelFamily family,
                                const std::function<void(const std::string&)>& say){
    ModelCheckRun run;
    ModelCookCache cache;
    cache.open(project.getProjectInternalPath() / "cache" / "models" / "v1", (uint64_t)std::max(project.getModelSettings().cacheSizeMB, 64) << 20);
    ModelUsageIndex::get().refresh(project);
    if (assetPaths.empty())
        assetPaths = projectModelSources(project, true);
    std::vector<ModelBatchItem> items;
    std::map<std::string, ModelCookState> states;
    int missing = 0;
    for (const std::string& path : assetPaths){
        if (!isModelSource(path))
            continue;
        ModelBatchItem item;
        item.assetPath = path;
        item.family = family;
        std::string error, key;
        if (!gatherModelCookRequest(project, path, family, nullptr, item.request, error)){
            states[path].status = ModelCookStatus::Failed;
            states[path].error = error;
            continue;
        }
        if (!ModelCooker::planKey(cache, item.request, key, error) || !cache.has(key))
            missing++;
        items.push_back(std::move(item));
    }
    if (missing > 0 && say)
        say(std::to_string(missing) + " of " + std::to_string(items.size()) + " model(s) are not in the cook cache: cooking them (later runs read them)");
    int cookedNow = 0;
    ModelBatchCook::run(cache, items, 0, [&](int, int, const std::string& path){
        for (const ModelBatchItem& item : items)
            if (item.assetPath == path && item.result.ok && !item.result.cacheHit && say)
                say("cooked " + project.normalizeToProjectRelative(project.getAssetsPath() / FileUtils::pathFromUtf8(path)).generic_string() + " (" +
                    std::to_string(++cookedNow) + " of " + std::to_string(missing) + ")");
    }, nullptr);
    for (const ModelBatchItem& item : items){
        ModelCookState& state = states[item.assetPath];
        state.status = item.result.ok ? ModelCookStatus::Cooked : ModelCookStatus::Failed;
        state.error = item.result.error;
        state.key = item.result.key;
        state.cacheHit = item.result.cacheHit;
        state.resolved = item.request.settings;
        state.record = item.result.record;
        if (item.result.ok && item.result.cacheHit) run.cached++;
        else if (item.result.ok) run.cooked++;
    }
    for (const std::string& path : assetPaths){
        auto state = states.find(path);
        run.rows.push_back(row(project, path, family, state == states.end() ? nullptr : &state->second, &cache));
    }
    cache.saveSources();
    return run;
}

std::vector<ModelIssue> ModelAudit::issues(const ModelAuditRow& row){
    std::vector<ModelIssue> out;
    auto add = [&](const char* code, const char* severity, std::string message){
        ModelIssue issue;
        issue.code = code;
        issue.severity = severity;
        issue.message = std::move(message);
        out.push_back(issue);
        return &out.back();
    };
    const std::string name = fs::path(row.assetPath).filename().generic_string();
    if (!row.headerRead && !row.headerError.empty()){
        ModelIssue* issue = add("model-unreadable", "error", name + ": " + row.headerError);
        // an OBJ has no importer: its file is the fix
        if (!row.obj){
            issue->fix = ModelIssue::Fix::OpenImporter;
            issue->fixLabel = "Open the importer";
        }
    }
    auto listed = [](const std::vector<std::string>& lines){
        std::string text;
        for (size_t i = 0; i < lines.size() && i < 3; i++)
            text += (i ? "; " : "") + lines[i];
        if (lines.size() > 3)
            text += "; and " + std::to_string(lines.size() - 3) + " more";
        return text;
    };
    // the surface checks of the source (a line a mesh): a hole in a closed shape is a warning (a
    // missing face shows through; fails nothing), any other open mesh information, as planes,
    // cards, leaves and open bases are open by design (MeshSurfaceStats::holed: one rule for
    // every format)
    auto openEdges = [&](const std::vector<std::string>& open, const std::vector<std::string>& holed){
        if (!holed.empty())
            add("mesh-open-edges", "warning", name + " has holes in a closed shape (" + listed(holed) +
                "): the faces missing there show through");
        std::vector<std::string> sheets;
        for (const std::string& line : open)
            if (std::find(holed.begin(), holed.end(), line) == holed.end())
                sheets.push_back(line);
        if (!sheets.empty())
            add("mesh-open-edges", "info", name + " has open edges (" + listed(sheets) +
                "): an edge of one triangle, so a closed shape shows a hole there; planes, cards, leaves and open bases are open by design");
    };
    if (row.obj){
        openEdges(row.header.openMeshes, row.header.holedMeshes);
        return out;
    }
    // the loader's findings (R5): an error fails export, a warning is shown, what the cook removes is told
    for (const GltfDiagnostic& diagnostic : row.diagnostics){
        if (diagnostic.cookFixes){
            add("gltf-cook-transcodes", "info", diagnostic.text());
        }else if (diagnostic.severity == GltfDiagnosticSeverity::Error){
            ModelIssue* issue = add(diagnostic.extension.empty() ? "gltf-load-error" : "gltf-required-extension", "error",
                                    diagnostic.text() + "; it does not cook, and exports fail, until it is fixed");
            issue->fix = ModelIssue::Fix::OpenImporter;
            issue->fixLabel = "Open the importer";
        }else if (diagnostic.severity == GltfDiagnosticSeverity::Warning){
            add("gltf-load-warning", "warning", diagnostic.text());
        }
    }
    // (a cook the loader's error stopped is that issue, once)
    const bool explained = row.hasState && std::any_of(row.diagnostics.begin(), row.diagnostics.end(), [&row](const GltfDiagnostic& d){
        return d.severity == GltfDiagnosticSeverity::Error && d.text() == row.state.error;
    });
    if (row.hasState && row.state.status == ModelCookStatus::Failed){
        if (!explained){
            ModelIssue* issue = add("mesh-cook-failed", "error", name + ": the cook failed: " + row.state.error);
            issue->fix = ModelIssue::Fix::Reimport;
            issue->fixLabel = "Reimport";
        }
    }else if (!row.hasState || row.state.status == ModelCookStatus::None){
        ModelIssue* issue = add("mesh-not-cooked", "info", name + " is not cooked for " + std::string(modelFamilyName(row.family)) + " yet");
        issue->fix = ModelIssue::Fix::Reimport;
        issue->fixLabel = "Reimport";
    }
    // the FBX import's report, a line each (the Console has one line per import)
    for (const std::string& warning : row.importWarnings)
        add("fbx-import-warning", "warning", name + ": " + warning);
    if (row.hasState && row.state.status == ModelCookStatus::Cooked && row.state.record.passThrough && !row.state.record.warnings.empty())
        add("mesh-pass-through", "warning", name + ": " + row.state.record.warnings.front());
    const long long triangles = row.triangles();
    if (triangles >= kLodWorthTriangles && row.resolved.generateLods == GenerateLods::Off){
        ModelIssue* issue = add("mesh-no-lod", "warning", name + " has " + std::to_string(triangles) + " triangles and Generate LODs is Off");
        issue->fix = ModelIssue::Fix::Settings;
        issue->fixLabel = "Generate LODs";
        issue->settings = {{"generate_lods", "automatic"}};
    }
    if (triangles >= kLodWorthTriangles && row.lodLevels() > 0){
        for (const ModelDocumentUse& use : row.usage.documents){
            if (use.scene && !use.lodEnabled && use.document.size() > 6 && use.document.compare(use.document.size() - 6, 6, ".scene") == 0){
                ModelIssue* issue = add("mesh-lod-disabled-in-scene", "warning",
                                        "Mesh LOD is off in " + use.document + ", so " + name + "'s " + std::to_string(row.lodLevels()) + " levels are never drawn");
                issue->fix = ModelIssue::Fix::SceneLod;
                issue->fixLabel = "Turn on LODs in this scene";
                issue->scene = use.document;
                break;
            }
        }
    }
    if (row.downloadBytes() >= kLargeDownload &&
            (row.resolved.meshCompression == MeshCompression::Off || row.resolved.meshCompression == MeshCompression::Lossless)){
        ModelIssue* issue = add("mesh-download-large", "info", name + " downloads " + formatBytes(row.downloadBytes()) +
                                ": Mesh Compression Medium stores it in fewer bits (dry run with inspect_models settings first)");
        issue->fix = ModelIssue::Fix::Settings;
        issue->fixLabel = "Mesh Compression Medium";
        issue->settings = {{"mesh_compression", "medium"}};
    }
    if (row.header.wideIndices && row.resolved.indexFormat == IndexFormat::Bits32){
        ModelIssue* issue = add("mesh-index-wider-than-needed", "info", name + " uses 32-bit indices where 16 bits reach every vertex");
        issue->fix = ModelIssue::Fix::Settings;
        issue->fixLabel = "Index Format Auto";
        issue->settings = {{"index_format", "auto"}};
    }
    if (row.hasState && row.state.status == ModelCookStatus::Cooked && row.state.record.duplicatePercent == 0.0 &&
            !row.resolved.weldVertices && row.resolved.optimizeMesh == OptimizeMesh::Everything){
        ModelIssue* issue = add("mesh-unwelded", "info", name + " keeps exact duplicate vertices (Weld Vertices is off)");
        issue->fix = ModelIssue::Fix::Settings;
        issue->fixLabel = "Weld Vertices";
        issue->settings = {{"weld_vertices", true}};
    }
    // the cook's surface checks; faceted normals are informational, as a flat shaded mesh can be
    // what its author meant
    const bool cooked = row.hasState && row.state.status == ModelCookStatus::Cooked && !row.state.stale;
    if (cooked)
        openEdges(row.state.record.openMeshes, row.state.record.holedMeshes);
    if (cooked && !row.state.record.facetedMeshes.empty() && row.resolved.normals == ModelNormals::Import){
        ModelIssue* issue = add("mesh-faceted", "info", name + " draws its soft edges hard (" + listed(row.state.record.facetedMeshes) +
                                "): its normals are one per triangle; Normals Calculate smooths the edges under the Smoothing Angle");
        issue->fix = ModelIssue::Fix::Settings;
        issue->fixLabel = "Normals Calculate";
        issue->settings = {{"normals", "calculate"}};
    }
    if (row.resolved.optimizeMesh == OptimizeMesh::Nothing && triangles >= kLodWorthTriangles){
        ModelIssue* issue = add("mesh-not-optimized", "info", name + " keeps its source's triangle and vertex order (Optimize Mesh is Nothing)");
        issue->fix = ModelIssue::Fix::Settings;
        issue->fixLabel = "Optimize Mesh Everything";
        issue->settings = {{"optimize_mesh", "everything"}};
    }
    return out;
}

Json ModelAudit::recordJson(const ModelCookRecord& r){
    Json lods = Json::array();
    for (const ModelLodLevelStats& level : r.lods)
        lods.push_back({{"level", level.level}, {"triangles", level.triangles}, {"share", level.share}, {"error", level.error},
                        {"deviation_percent", level.deviation * 100.0}});
    auto stats = [](const ModelGeometryStats& s){
        return Json{{"triangles", s.triangles}, {"vertices", s.vertices}, {"memory_bytes", s.memoryBytes()}, {"acmr", s.acmr}, {"overdraw", s.overdraw}};
    };
    return {{"source", stats(r.before)}, {"cooked", stats(r.after)}, {"source_bytes", r.sourceBytes}, {"download_bytes", r.diskBytes},
            {"duplicate_percent", r.duplicatePercent}, {"lods", lods}, {"visual_change", r.visualChange()},
            {"position_error", r.positionError}, {"model_size", r.modelSize}, {"required_extensions", r.requiredExtensions},
            {"kept_order", r.keptOrder}, {"warnings", r.warnings}, {"cook_ms", r.cookMs}, {"pass_through", r.passThrough},
            {"transcoded", r.transcoded}, {"authored_lod_primitives", r.authoredLodPrimitives}, {"open_meshes", r.openMeshes},
            {"faceted_meshes", r.facetedMeshes}, {"holed_meshes", r.holedMeshes}};
}

Json ModelAudit::resolvedJson(const ResolvedModelSettings& r){
    return {{"optimize_mesh", optimizeMeshName(r.optimizeMesh)}, {"mesh_compression", meshCompressionName(r.meshCompression)},
            {"weld_vertices", r.weldVertices}, {"index_format", indexFormatName(r.indexFormat)}, {"read_write", modelReadWriteName(r.readWrite)},
            {"normals", modelNormalsName(r.normals)}, {"smoothing_angle", r.smoothingAngle},
            {"normals_weighting", normalsWeightingName(r.normalsWeighting.value_or(NormalsWeighting::AreaAndAngle))},
            {"smoothness_source", smoothnessSourceName(r.smoothnessSource)}, {"tangents", modelTangentsName(r.tangents)},
            {"generate_lods", generateLodsName(r.generateLods)},
            {"lod_count", r.lodCount}, {"lod_reduction", lodReductionName(r.lodReduction)}, {"ship_source", r.shipSource},
            {"generate_lightmap_uvs", r.generateLightmapUVs},
            {"scale_factor", r.scaleFactor}};
}

Json ModelAudit::storedJson(const ModelImportSettings& settings){
    const YAML::Node node = settings.serialize();
    std::function<Json(const YAML::Node&)> convert = [&](const YAML::Node& value) -> Json {
        if (value.IsMap()){
            Json out = Json::object();
            for (const auto& entry : value)
                out[snakeOf(entry.first.as<std::string>())] = convert(entry.second);
            return out;
        }
        if (value.IsSequence()){
            Json out = Json::array();
            for (const auto& item : value) out.push_back(convert(item));
            return out;
        }
        const std::string text = value.Scalar();
        if (text == "true" || text == "false") return text == "true";
        char* end = nullptr;
        const long integer = std::strtol(text.c_str(), &end, 10);
        if (end && *end == '\0' && !text.empty()) return integer;
        const double number = std::strtod(text.c_str(), &end);
        if (end && *end == '\0' && !text.empty()) return number;
        return text;
    };
    Json out = convert(node);
    out.erase("version");
    return out;
}

Json ModelAudit::toJson(const ModelAuditRow& row, bool details){
    Json issues = Json::array();
    for (const ModelIssue& issue : row.issues){
        Json entry = {{"code", issue.code}, {"severity", issue.severity}, {"message", issue.message}};
        if (issue.fix == ModelIssue::Fix::Settings)
            entry["fix"] = Json{{"tool", "set_model_import_settings"}, {"arguments", Json{{"paths", Json::array({row.projectPath})}, {"settings", issue.settings}}}};
        else if (issue.fix == ModelIssue::Fix::Reimport)
            entry["fix"] = Json{{"tool", "reimport_models"}, {"arguments", Json{{"paths", Json::array({row.projectPath})}}}};
        else if (issue.fix == ModelIssue::Fix::SceneLod)
            entry["fix"] = Json{{"tool", "set_scene_settings"}, {"arguments", Json{{"scene", issue.scene}, {"settings", Json{{"mesh_lod_enabled", true}}}}}};
        issues.push_back(entry);
    }
    Json out = {{"path", row.projectPath}, {"platform", modelFamilyName(row.family)}, {"status", row.status()},
                {"triangles", row.triangles()}, {"vertices", row.vertices()}, {"memory_bytes", row.memoryBytes()},
                {"download_bytes", row.downloadBytes()}, {"lods", row.lodLevels()}, {"issues", issues},
                {"required_extensions", row.header.requiredExtensions},
                {"uses", {{"objects", row.usage.objects()}, {"documents", row.usage.documents.size()}}}};
    if (row.hasState && row.state.status == ModelCookStatus::Cooked){
        out["duplicate_percent"] = row.state.record.duplicatePercent;
        out["acmr"] = row.state.record.after.acmr;
        out["overdraw"] = row.state.record.after.overdraw;
    }
    if (!details)
        return out;
    if (row.obj){
        Json documents = Json::array();
        for (const ModelDocumentUse& use : row.usage.documents)
            documents.push_back({{"document", use.document}, {"objects", use.objects}, {"lod_enabled", use.lodEnabled}});
        out["uses"]["in"] = documents;
        return out;
    }
    out["settings"] = {{"resolved", resolvedJson(row.resolved)}, {"stored", storedJson(row.stored)}};
    out["settings"]["resolved"]["material_creation_mode"] = materialCreationModeName(row.materialCreationMode);
    if (FbxImporter::isFbxFile(row.projectPath))
        out["settings"]["resolved"]["collapse_single_root"] = row.collapseSingleRoot;
    out["read_write"] = {{"keep", row.readWrite.keep}, {"reasons", row.readWrite.reasons}};
    Json diagnostics = Json::array();
    for (const GltfDiagnostic& diagnostic : row.diagnostics)
        diagnostics.push_back(modelDiagnosticJson(diagnostic));
    out["load_diagnostics"] = diagnostics;
    Json documents = Json::array();
    for (const ModelDocumentUse& use : row.usage.documents)
        documents.push_back({{"document", use.document}, {"objects", use.objects}, {"lod_enabled", use.lodEnabled}});
    out["uses"]["in"] = documents;
    if (row.hasState){
        Json cook = {{"status", modelCookStatusName(row.state.status)}, {"stale", row.state.stale}, {"cache_hit", row.state.cacheHit}};
        if (!row.state.error.empty()) cook["error"] = row.state.error;
        if (row.state.status == ModelCookStatus::Cooked){
            cook["key"] = row.state.record.key;
            cook["record"] = recordJson(row.state.record);
        }
        out["cook"] = cook;
    }
    return out;
}

Json ModelAudit::cookSummaryJson(Project& project, const std::string& assetPath){
    const fs::path absolute = (project.getAssetsPath() / FileUtils::pathFromUtf8(assetPath)).lexically_normal();
    const fs::path read = FbxImporter::isFbxFile(absolute) ? project.getImportedModelPath(absolute) : absolute;
    ModelHeader header;
    std::string error;
    Json out = Json::object();
    if (readModelHeader(read, header, error)){
        out["required_extensions"] = header.requiredExtensions;
        out["source_bytes"] = header.fileBytes;
    }
    Json platforms = Json::object();
    ModelCookQueue& queue = ModelCookQueue::get();
    for (size_t f = 0; f < kModelFamilyCount; f++){
        ModelCookState state;
        if (queue.getProject() != &project || !queue.getState(assetPath, (ModelFamily)f, state))
            continue;
        Json entry = {{"status", state.stale ? "cooking" : modelCookStatusName(state.status)}};
        if (state.status == ModelCookStatus::Cooked){
            entry["download_bytes"] = state.record.diskBytes;
            entry["memory_bytes"] = state.record.after.memoryBytes();
            entry["lods"] = state.record.lods.size();
        }
        if (!state.error.empty())
            entry["error"] = state.error;
        platforms[modelFamilyName((ModelFamily)f)] = entry;
    }
    out["cooked"] = platforms;
    return out;
}

namespace {

    // a track or mask path that ends in a moved node path (an Animator above the model sees it
    // under its own path): the same path with the node's new one, else false
    bool movedPath(const std::string& path, const std::vector<std::pair<std::string, std::string>>& moves, std::string& out) {
        for (const auto& [from, to] : moves) {
            if (from.empty()) continue;
            std::string prefix;
            if (path == from) {
                prefix.clear();
            } else if (path.size() > from.size() && path.compare(path.size() - from.size(), from.size(), from) == 0 &&
                       path[path.size() - from.size() - 1] == '/') {
                prefix = path.substr(0, path.size() - from.size() - 1);
            } else {
                continue;
            }
            out = prefix.empty() ? to : (to.empty() ? prefix : prefix + "/" + to);
            return true;
        }
        return false;
    }

    std::string readAll(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    std::string numbers(const std::vector<double>& values) {
        std::string out;
        for (double value : values) {
            char text[32];
            std::snprintf(text, sizeof(text), "%g", value);
            out += (out.empty() ? "" : ", ") + std::string(text);
        }
        return "(" + out + ")";
    }

}

Json ModelAudit::relayoutJson(Project& project, const std::string& assetPath, const FbxImporter::Result::Relayout& relayout, std::string& text){
    const std::string projectPath = project.normalizeToProjectRelative(project.getAssetsPath() / FileUtils::pathFromUtf8(assetPath)).generic_string();
    Json out = {{"path", projectPath}, {"collapsed", relayout.collapsed}, {"root", relayout.rootName}};
    text = projectPath + (relayout.collapsed ? ": Collapse Single Root is on" : ": Collapse Single Root is off");

    // the model's own GameObject took (or gave back) the root node's transform
    const bool moved = !relayout.rootName.empty() && (!relayout.rootTranslation.empty() || !relayout.rootRotation.empty() || !relayout.rootScale.empty());
    if (!relayout.rootName.empty()) {
        Json own = Json::object();
        if (!relayout.rootTranslation.empty()) own["position"] = relayout.rootTranslation;
        if (!relayout.rootRotation.empty()) own["rotation"] = relayout.rootRotation;
        if (!relayout.rootScale.empty()) own["scale"] = relayout.rootScale;
        out["root_transform"] = own;
        text += relayout.collapsed ? ": '" + relayout.rootName + "' is the model's own GameObject now"
                                   : ": '" + relayout.rootName + "' is a GameObject under the model again";
    }

    Json paths = Json::array();
    for (const auto& [from, to] : relayout.paths) {
        if (paths.size() < 20) paths.push_back({{"old", from}, {"new", to}});
    }
    out["paths"] = paths;
    out["paths_moved"] = relayout.paths.size();
    if (!relayout.paths.empty()) {
        const auto& first = relayout.paths.front();
        text += "; " + std::to_string(relayout.paths.size()) + " node path(s) moved (" + (first.first.empty() ? "(model)" : first.first) +
                " -> " + (first.second.empty() ? "(model)" : first.second) + (relayout.paths.size() > 1 ? ", ..." : "") + ")";
    }

    // the GameObjects of it: their Transforms are kept, so where they draw moves by the root's own transform
    ModelUsageIndex::get().refresh(project);
    const ModelUsage usage = ModelUsageIndex::get().usageOf(assetPath);
    Json documents = Json::array();
    for (const ModelDocumentUse& use : usage.documents) {
        documents.push_back({{"document", use.document}, {"objects", use.objects}, {"prefab", !use.scene}});
    }
    Json loaded = Json::array();
    const std::string key = MeshSystem::getModelFilenameKey(assetPath);
    auto vec3Of = [](const std::vector<double>& v, const Vector3& fallback) {
        return v.size() == 3 ? Vector3((float)v[0], (float)v[1], (float)v[2]) : fallback;
    };
    const Quaternion rootRotation = relayout.rootRotation.size() == 4
        ? Quaternion((float)relayout.rootRotation[3], (float)relayout.rootRotation[0], (float)relayout.rootRotation[1], (float)relayout.rootRotation[2])
        : Quaternion::IDENTITY;
    const Matrix4 rootMatrix = Matrix4::composeTRS(vec3Of(relayout.rootTranslation, Vector3::ZERO), rootRotation,
                                                   vec3Of(relayout.rootScale, Vector3::UNIT_SCALE));
    for (const SceneProject& sceneProject : project.getScenes()) {
        if (!sceneProject.scene || !sceneProject.scene->isComponentRegistered<ModelComponent>()) continue;
        auto models = sceneProject.scene->getComponentArray<ModelComponent>();
        for (size_t i = 0; i < models->size() && loaded.size() < 50; i++) {
            const ModelComponent& model = models->getComponentFromIndex(i);
            if (model.filename.empty() || MeshSystem::getModelFilenameKey(model.filename) != key) continue;
            const Entity entity = models->getEntity(i);
            Json instance = {{"scene", sceneProject.name}, {"entity", sceneProject.scene->getEntityName(entity)}};
            // the one rule (MeshSystem::takeRootTransform): a field at its default takes the root's
            // value, one the scene set keeps its own; a field holding it already took it
            uint8_t fieldsMoved = 0;
            if (!relayout.rootName.empty() &&
                    MeshSystem::previewRootTransform(sceneProject.scene, entity, rootMatrix, relayout.collapsed, fieldsMoved)) {
                Json fields = Json::object();
                using Field = std::pair<uint8_t, const char*>;
                for (const Field& entry : {Field{MeshSystem::ROOT_POSITION, "position"}, Field{MeshSystem::ROOT_ROTATION, "rotation"},
                                           Field{MeshSystem::ROOT_SCALE, "scale"}}) {
                    const uint8_t bit = entry.first;
                    const char* field = entry.second;
                    fields[field] = (fieldsMoved & bit) ? (relayout.collapsed ? "taken from the node" : "given back to the node") : "kept (the scene's)";
                }
                instance["fields"] = fields;
            }
            loaded.push_back(instance);
        }
    }
    out["documents"] = documents;
    out["open_instances"] = loaded;
    if (moved && usage.objects() > 0) {
        text += "; " + std::to_string(usage.objects()) + " GameObject(s) of it in " + std::to_string(usage.documents.size()) +
                " scene(s)/prefab(s): " + (relayout.collapsed
                    ? "each position, rotation and scale still at its default takes '" + relayout.rootName + "''s own " +
                      (relayout.rootTranslation.empty() ? std::string() : "(position " + numbers(relayout.rootTranslation) + ") ") +
                      "and one the scene set stays (Unity's overrides)"
                    : "each position, rotation and scale holding '" + relayout.rootName + "''s value goes back to its default");
        for (const Json& instance : loaded) {
            if (!instance.contains("fields")) continue;
            std::string taken, kept;
            for (const auto& [field, what] : instance["fields"].items()) {
                std::string& list = what.get<std::string>().rfind("kept", 0) == 0 ? kept : taken;
                list += (list.empty() ? "" : ", ") + field;
            }
            text += "; '" + instance["entity"].get<std::string>() + "': " + (taken.empty() ? std::string() : taken + (relayout.collapsed ? " taken" : " given back")) +
                    (taken.empty() || kept.empty() ? "" : ", ") + (kept.empty() ? std::string() : kept + " kept");
        }
    }

    // clips and masks that address the old node paths (relative to an Animator, maybe above the model)
    Json unresolved = Json::array();
    size_t unresolvedCount = 0;
    std::error_code ec;
    const fs::path assets = project.getAssetsPath();
    for (fs::recursive_directory_iterator it(assets, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string extension = it->path().extension().string();
        const bool clip = extension == anim::ANIM_EXTENSION;
        if (!clip && extension != anim::MASK_EXTENSION) continue;
        std::vector<std::string> found;
        if (clip) {
            const anim::ClipParseResult parsed = anim::parseClip(readAll(it->path()));
            if (!parsed.ok()) continue;
            for (const ClipTrackData& track : parsed.data->tracks) found.push_back(track.path);
        } else {
            const anim::MaskParseResult parsed = anim::parseMask(readAll(it->path()));
            if (!parsed.ok) continue;
            for (const anim::MaskPathDef& entry : parsed.data.paths) found.push_back(entry.path);
        }
        std::set<std::string> seen;
        for (const std::string& path : found) {
            std::string fixed;
            if (!seen.insert(path).second || !movedPath(path, relayout.paths, fixed)) continue;
            unresolvedCount++;
            if (unresolved.size() < 30) {
                unresolved.push_back({{"file", project.normalizeToProjectRelative(it->path()).generic_string()},
                                      {"kind", clip ? "clip" : "mask"}, {"path", path}, {"new", fixed}});
            }
        }
    }
    out["unresolved"] = unresolved;
    out["unresolved_count"] = unresolvedCount;
    if (unresolvedCount > 0) {
        const Json& first = unresolved.front();
        text += "; " + std::to_string(unresolvedCount) + " clip/mask path(s) no longer resolve (" + first["file"].get<std::string>() + ": \"" +
                first["path"].get<std::string>() + "\" is now \"" + first["new"].get<std::string>() + "\"" + (unresolvedCount > 1 ? ", ..." : "") + ")";
    }
    text += ".";
    return out;
}

