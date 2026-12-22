// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Visual Effects for agents (docs/specs/VFX-visual-effects.md R90-R99): the `vfx` group. This file
// holds the library listing, the document read and the op edit, and registers the five tools;
// VfxToolsRender.cpp holds what renders (preview_vfx, bake_vfx, the sheet and edit previews).
// Every edit goes through the editor's VisualEffectDocument (one undo step of the project history,
// shared with the Visual Effect Designer and the Inspector), every op through vfxedit::applyOps.

#include "McpTools.h"
#include "mcp/tools/VfxToolsShared.h"

#include "Project.h"
#include "PostProcessingPresets.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpValues.h"
#include "titleart/library/TitleLibrary.h"
#include "titleart/library/TitleSfx.h"
#include "util/FileUtils.h"
#include "util/NearestName.h"
#include "util/Util.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxPaths.h"
#include "vfx/VfxTiming.h"
#include "vfx/VisualEffectDocument.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>

namespace jasperengine::editor::mcp::vfxtools {

namespace fs = std::filesystem;
using vfxedit::VfxLibrary;
using vfxedit::VfxLibraryEntry;
using vfxedit::VfxLibraryKind;
using vfxedit::VisualEffectDocument;
using vfxedit::VisualEffectDocuments;

// ==================================================================== shared

vfx::Json toOrdered(const Json& value) {
    return vfx::Json::parse(value.dump());
}

Json fromOrdered(const vfx::Json& value) {
    return Json::parse(value.dump());
}

bool resolveVfxPath(Project* project, const std::string& given, bool mustExist, fs::path& absolute, std::string& relative, std::string& error) {
    if (!project) {
        error = "No project is open.";
        return false;
    }
    if (given.empty()) {
        error = "`path` is required: a .vfx file (project-relative).";
        return false;
    }
    if (!Util::isVfxFile(given)) {
        error = "'" + given + "' is not a .vfx file: a Visual Effect's name ends in .vfx.";
        return false;
    }
    std::string resolveError;
    if (!McpRefs::resolveProjectPath(project, given, absolute, resolveError, false)) {
        error = resolveError;
        return false;
    }
    std::error_code ec;
    if (!fs::exists(absolute, ec)) {
        const fs::path asset = project->resolveAssetPath(FileUtils::pathFromUtf8(given));
        if (!asset.empty() && fs::exists(asset, ec)) absolute = asset.lexically_normal();
    }
    if (mustExist && !fs::is_regular_file(absolute, ec)) {
        error = "'" + given + "' does not exist (paths are project-relative); make one with edit_vfx {path, create: {from: <starter id>}}.";
        return false;
    }
    relative = project->normalizeToProjectRelative(absolute).generic_string();
    return true;
}

namespace {

    struct VfxtKept {
        std::shared_ptr<VisualEffectDocument> document;
        std::map<uint64_t, std::string> texts;     // rev -> the text it held
    };

    struct VfxtKeptState {
        std::map<std::string, VfxtKept> documents;
        Project* project = nullptr;
        fs::path root;
    };

    VfxtKeptState& vfxtKept() {
        static VfxtKeptState state;
        return state;
    }

    std::string vfxtKey(const fs::path& absolute) {
        return absolute.lexically_normal().generic_string();
    }

    double vfxtRound(double value) {
        return std::round(value * 1000.0) / 1000.0;
    }

    Json vfxtIssueJson(const vfx::Issue& issue) {
        Json out = {{"severity", issue.error ? "error" : "warning"}, {"code", issue.code}, {"path", issue.path}, {"message", issue.message}};
        if (!issue.layer.empty()) out["layer"] = issue.layer;
        return out;
    }

    Json vfxtIssuesJson(const std::vector<vfx::Issue>& issues) {
        Json out = Json::array();
        for (const vfx::Issue& issue : issues) out.push_back(vfxtIssueJson(issue));
        return out;
    }

    std::string vfxtLower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // every word of the query in one of the texts (ASCII folded), as the library's own search
    bool vfxtMatches(const std::string& query, const std::vector<std::string>& texts) {
        std::string haystack;
        for (const std::string& t : texts) haystack += vfxtLower(t) + "\n";
        std::string word;
        const std::string q = vfxtLower(query) + " ";
        for (const char c : q) {
            if (c != ' ') {
                word += c;
                continue;
            }
            if (!word.empty() && haystack.find(word) == std::string::npos) return false;
            word.clear();
        }
        return true;
    }

    bool vfxtHasTags(const std::vector<std::string>& wanted, const std::vector<std::string>& tags) {
        for (const std::string& w : wanted) {
            if (std::find(tags.begin(), tags.end(), w) == tags.end()) return false;
        }
        return true;
    }

} // namespace

std::shared_ptr<VisualEffectDocument> keptDocument(Project* project, const fs::path& absolute, std::string& error) {
    VfxtKeptState& state = vfxtKept();
    if (state.project != project || (project && state.root != project->getProjectPath())) {
        state.documents.clear();
        state.project = project;
        state.root = project ? project->getProjectPath() : fs::path();
    }
    const std::string key = vfxtKey(absolute);
    auto it = state.documents.find(key);
    // a document the registry no longer holds (closed with its project, or moved) is opened again
    if (it != state.documents.end() && VisualEffectDocuments::find(absolute) == it->second.document) {
        rememberRevision(*it->second.document);
        return it->second.document;
    }
    std::shared_ptr<VisualEffectDocument> document = VisualEffectDocuments::open(project, FileUtils::pathToUtf8(absolute), &error);
    if (!document) {
        if (it != state.documents.end()) state.documents.erase(it);
        return nullptr;
    }
    state.documents[key] = VfxtKept{document, {}};
    rememberRevision(*document);
    return document;
}

void rememberRevision(const VisualEffectDocument& document) {
    auto it = vfxtKept().documents.find(vfxtKey(document.absolutePath()));
    if (it == vfxtKept().documents.end() || !document.loadError().empty()) return;
    std::map<uint64_t, std::string>& texts = it->second.texts;
    texts[document.rev()] = document.text();
    while (texts.size() > 16) texts.erase(texts.begin());
}

bool revisionText(const VisualEffectDocument& document, uint64_t rev, std::string& text) {
    auto it = vfxtKept().documents.find(vfxtKey(document.absolutePath()));
    if (it == vfxtKept().documents.end()) return false;
    auto found = it->second.texts.find(rev);
    if (found == it->second.texts.end()) return false;
    text = found->second;
    return true;
}

std::vector<uint64_t> keptRevisions(const VisualEffectDocument& document) {
    std::vector<uint64_t> revs;
    auto it = vfxtKept().documents.find(vfxtKey(document.absolutePath()));
    if (it == vfxtKept().documents.end()) return revs;
    for (auto r = it->second.texts.rbegin(); r != it->second.texts.rend(); ++r) revs.push_back(r->first);
    return revs;
}

vfxedit::VfxOpContext opContext(Project* project, const std::string& relative) {
    VfxLibrary& library = VfxLibrary::get();
    if (project) library.setProject(project->getProjectPath());
    vfxedit::VfxOpContext context;
    context.library = &library;
    context.effectPath = relative;
    if (project) context.effectAssetPath = project->normalizeToAssetsRelative(project->getProjectPath() / FileUtils::pathFromUtf8(relative)).generic_string();
    return context;
}

std::string opErrorText(const vfxedit::VfxOpError& error) {
    return vfxedit::vfxOpErrorText(error) + " " + vfxedit::VFX_NOTHING_APPLIED;
}

Json opErrorJson(const vfxedit::VfxOpError& error) {
    Json out = {{"code", error.code}, {"op_index", error.opIndex}, {"op", error.op}, {"field", error.field}};
    if (!error.validHere.empty()) out["valid"] = error.validHere;
    if (!error.nearest.empty()) out["nearest"] = error.nearest;
    return out;
}

namespace {

// ==================================================================== list_vfx_library

    // list_vfx_library's kinds: the library's six, and four it lists from elsewhere
    const std::vector<std::string>& vfxtListKinds() {
        static const std::vector<std::string> kinds = {"starters", "kits", "layer_presets", "layer_types", "surface_styles", "color_schemes",
                                                       "gradients", "path_templates", "looks", "lettering_templates"};
        return kinds;
    }

    struct VfxtRow {
        std::string id;
        Json row;
    };

    Json vfxtEntryRow(const VfxLibraryEntry& entry) {
        Json row = {{"id", entry.id}, {"name", entry.name()}};
        if (!entry.nameJa.empty()) row["name_ja"] = entry.nameJa;
        if (!entry.family.empty()) row["family"] = entry.family;
        row["tags"] = entry.tags;
        if (entry.scope != vfxedit::VfxLibraryScope::BuiltIn) row["scope"] = vfxedit::vfxLibraryScopeName(entry.scope);
        Json use = fromOrdered(VfxLibrary::useOp(entry));
        // a Surface Style is applied to a Ribbon or Mesh layer the caller names
        if (entry.kind == VfxLibraryKind::SurfaceStyle) use["layer"] = "<a Ribbon or Mesh layer>";
        row["use"] = use;
        return row;
    }

    // the rows of a kind (query and tags applied); false with `error` for an unknown kind
    bool vfxtRows(const std::string& kind, const std::string& query, const std::vector<std::string>& tags, std::vector<VfxtRow>& rows,
                  std::string& error) {
        VfxLibraryKind libraryKind = VfxLibraryKind::LayerPreset;
        if (vfxedit::vfxLibraryKindFromName(kind, libraryKind)) {
            vfxedit::VfxLibraryQuery q;
            q.text = query;
            q.tags = tags;
            for (const VfxLibraryEntry* entry : VfxLibrary::get().list(libraryKind, q)) rows.push_back({entry->id, vfxtEntryRow(*entry)});
            return true;
        }
        if (kind == "layer_types") {
            for (int t = 0; t < static_cast<int>(vfx::LayerType::Count); t++) {
                const vfx::LayerType type = static_cast<vfx::LayerType>(t);
                const std::string key = vfx::layerTypeKey(type);
                if (!query.empty() && !vfxtMatches(query, {key, vfx::layerTypeLabel(type)})) continue;
                if (!tags.empty()) continue;
                Json row = {{"id", key}, {"name", vfx::layerTypeLabel(type)}, {"groups", vfx::groupsOf(type)},
                            {"default_duration", McpValues::number(vfx::layerDefaultDuration(type))},
                            {"placed", vfx::layerTakesPlacement(type)}, {"use", {{"op", "add_layer"}, {"type", key}}}};
                rows.push_back({key, row});
            }
            return true;
        }
        if (kind == "path_templates") {
            for (const vfx::PathTemplateDesc& t : vfx::pathTemplates()) {
                if (!query.empty() && !vfxtMatches(query, {t.key, t.label})) continue;
                if (!tags.empty()) continue;
                Json params = Json::array();
                for (const vfx::PathParamDesc& p : t.params) {
                    Json param = {{"key", p.key}, {"default", McpValues::number(p.defaultValue)}, {"min", McpValues::number(p.minValue)},
                                  {"max", McpValues::number(p.maxValue)}};
                    if (p.degrees) param["degrees"] = true;
                    if (p.whole) param["whole"] = true;
                    params.push_back(param);
                }
                Json row = {{"id", t.key}, {"name", t.label}, {"closed", t.closed}, {"params", params},
                            {"use", {{"op", "add_path"}, {"template", t.key}}}};
                rows.push_back({t.key, row});
            }
            return true;
        }
        if (kind == "looks") {
            for (const PostProcessingPreset* look : listPostProcessingPresets(PostProcessingPresetFilter::LOOKS)) {
                if (!query.empty() && !vfxtMatches(query, {look->id, look->name, look->nameJa, look->description})) continue;
                if (!vfxtHasTags(tags, look->tags)) continue;
                Json cost = Json::array();
                for (const PostProcessingCostClass c : look->cost) cost.push_back(getPostProcessingCostClassName(c));
                Json row = {{"id", look->id}, {"name", look->name}, {"tags", look->tags}, {"cost", cost},
                            {"use", {{"op", "set_preview"}, {"values", {{"look", look->id}}}}}};
                if (!look->nameJa.empty()) row["name_ja"] = look->nameJa;
                if (!look->description.empty()) row["description"] = look->description;
                rows.push_back({look->id, row});
            }
            return true;
        }
        if (kind == "lettering_templates") {
            titlelibrary::TitleLibrary& titles = titlelibrary::TitleLibrary::get();
            for (const titlelibrary::LibraryItemInfo& item : titles.items(titlelibrary::LibraryKind::Template)) {
                if (item.family != titlelibrary::SFX_FAMILY || !item.available) continue;
                if (!query.empty() && !vfxtMatches(query, {item.ref, item.name.en, item.name.ja})) continue;
                if (!vfxtHasTags(tags, item.tags)) continue;
                Json row = {{"id", item.ref}, {"name", item.name.any()}, {"tags", item.tags},
                            {"use", {{"op", "add_layer"}, {"type", "lettering"}, {"text", "BAM"}, {"template", item.ref}}}};
                if (!item.name.ja.empty()) row["name_ja"] = item.name.ja;
                rows.push_back({item.ref, row});
            }
            return true;
        }
        const std::string nearest = NearestIdentifier(kind, vfxtListKinds());
        error = "Unknown kind '" + kind + "'. Valid: starters, kits, layer_presets, layer_types, surface_styles, color_schemes, gradients, "
                "path_templates, looks, lettering_templates." + (nearest.empty() ? std::string() : " Did you mean '" + nearest + "'?");
        return false;
    }

    // a document's outline: what a Starter or Kit holds
    Json vfxtDocumentOutline(const vfx::VfxDocument& doc) {
        Json layers = Json::array();
        for (const vfx::Layer* layer : vfx::orderedLayers(doc)) {
            layers.push_back({{"id", layer->id}, {"name", layer->name}, {"type", layer->known() ? vfx::layerTypeKey(layer->type) : layer->unknownType},
                              {"start", vfxtRound(vfx::resolveStart(doc, *layer))}, {"duration", vfxtRound(vfx::layerDuration(*layer))}});
        }
        Json markers = Json::object();
        for (const auto& m : doc.markers) markers[m.id] = vfxtRound(m.value.time);
        Json roles = Json::array();
        for (const auto& g : doc.gradients) roles.push_back(g.id);
        Json paths = Json::array();
        for (const auto& p : doc.paths) paths.push_back(p.id);
        return {{"duration", vfxtRound(doc.duration)}, {"loop", doc.loop}, {"markers", markers}, {"paths", paths}, {"gradients", roles},
                {"layers", layers}};
    }

    // one item's values (id): the library entry's content, or the row of the other kinds
    bool vfxtItem(const std::string& kind, const std::string& id, Json& out, std::string& error) {
        VfxLibraryKind libraryKind = VfxLibraryKind::LayerPreset;
        if (vfxedit::vfxLibraryKindFromName(kind, libraryKind)) {
            vfxedit::VfxLookupError lookup;
            const VfxLibraryEntry* entry = VfxLibrary::get().find(libraryKind, id, &lookup);
            if (!entry) {
                error = lookup.message;
                if (!lookup.nearest.empty() && error.find(lookup.nearest) == std::string::npos) error += " Did you mean '" + lookup.nearest + "'?";
                return false;
            }
            out = vfxtEntryRow(*entry);
            if (libraryKind == VfxLibraryKind::Starter || libraryKind == VfxLibraryKind::Kit) {
                vfx::VfxDocument doc;
                std::string why;
                if (VfxLibrary::document(*entry, doc, &why)) out["values"] = vfxtDocumentOutline(doc);
                else out["problem"] = why;
                if (libraryKind == VfxLibraryKind::Starter) out["create"] = {{"from", entry->id}};
            } else {
                vfx::Json file = vfx::Json::parse(entry->text, nullptr, false);
                if (file.is_object()) {
                    for (const char* key : {"format", "version", "library"}) file.erase(std::string(key));
                    out["values"] = fromOrdered(file);
                }
            }
            return true;
        }
        std::vector<VfxtRow> rows;
        if (!vfxtRows(kind, std::string(), {}, rows, error)) return false;
        std::vector<std::string> ids;
        for (const VfxtRow& r : rows) {
            if (r.id == id) {
                out = r.row;
                return true;
            }
            ids.push_back(r.id);
        }
        const std::string nearest = NearestIdentifier(id, ids);
        error = "No " + kind + " item '" + id + "'." + (nearest.empty() ? std::string() : " Did you mean '" + nearest + "'?") +
                " list_vfx_library {kind: '" + kind + "'} lists them.";
        return false;
    }

    std::vector<std::string> vfxtStrings(const Json& value) {
        std::vector<std::string> out;
        if (!value.is_array()) return out;
        for (const Json& v : value) {
            if (v.is_string()) out.push_back(v.get<std::string>());
        }
        return out;
    }

    // list_vfx_library {sheet}: the variants to render
    bool vfxtSheetVariants(Project* project, const std::string& kind, const Json& sheet, std::vector<vfxedit::VfxVariant>& variants, Json& items,
                           std::string& error) {
        const std::vector<std::string> ids = vfxtStrings(sheet.value("ids", Json::array()));
        if (ids.empty() || ids.size() > 9) {
            error = "sheet.ids holds 1 to 9 ids of the kind (list_vfx_library {kind} lists them).";
            return false;
        }
        const bool documents = kind == "starters" || kind == "kits";
        const bool alone = kind == "layer_presets";
        const bool restyle = kind == "color_schemes" || kind == "gradients" || kind == "looks";
        if (!documents && !alone && !restyle) {
            error = "sheet renders starters, kits, layer_presets, and color_schemes, gradients or looks on sheet.path; not " + kind + ".";
            return false;
        }
        vfx::VfxDocument base;
        std::string relative;
        if (restyle) {
            const std::string given = sheet.value("path", std::string());
            if (given.empty()) {
                error = "sheet of " + kind + " restyles an effect: give sheet.path (a .vfx).";
                return false;
            }
            fs::path absolute;
            if (!resolveVfxPath(project, given, true, absolute, relative, error)) return false;
            std::shared_ptr<VisualEffectDocument> document = keptDocument(project, absolute, error);
            if (!document) return false;
            base = document->doc();
        } else if (alone) {
            base = vfxedit::makeNewVisualEffect();
        }
        int n = 0;
        for (const std::string& id : ids) {
            n++;
            Json item;
            if (!vfxtItem(kind, id, item, error)) return false;
            vfxedit::VfxVariant variant;
            variant.label = std::to_string(n) + " " + item.value("name", id);
            if (documents) {
                VfxLibraryKind libraryKind = kind == "kits" ? VfxLibraryKind::Kit : VfxLibraryKind::Starter;
                const VfxLibraryEntry* entry = VfxLibrary::get().find(libraryKind, id);
                vfx::VfxDocument doc;
                std::string why;
                if (!entry || !VfxLibrary::document(*entry, doc, &why)) {
                    error = id + ": " + why;
                    return false;
                }
                variant.document = libraryKind == VfxLibraryKind::Starter ? vfxedit::documentFromStarter(doc) : doc;
            } else if (kind == "looks") {
                variant.document = base;
                variant.document.preview.look = id;
            } else {
                Json op = item.value("use", Json::object());
                // a gradient goes into the effect's first role (its main colour)
                if (kind == "gradients" && !base.gradients.empty()) op["id"] = base.gradients.entries().front().id;
                variant.document = base;
                vfxedit::VfxOpResult applied;
                if (!vfxedit::applyOps(variant.document, toOrdered(Json::array({op})), opContext(project, relative), applied)) {
                    error = id + ": " + vfxedit::vfxOpErrorText(applied.error);
                    return false;
                }
            }
            Json entry = {{"n", n}, {"id", id}, {"name", item.value("name", id)}};
            if (item.contains("use")) entry["use"] = item["use"];
            items.push_back(entry);
            variants.push_back(std::move(variant));
        }
        return true;
    }

} // namespace

void listVfxLibraryTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    if (project) VfxLibrary::get().setProject(project->getProjectPath());
    const std::string query = args.value("query", std::string());
    const std::vector<std::string> tags = vfxtStrings(args.value("tags", Json::array()));
    std::string error;

    if (args.contains("sheet")) {
        const std::string kind = args.value("kind", std::string("starters"));
        std::vector<vfxedit::VfxVariant> variants;
        Json items = Json::array();
        if (!args["sheet"].is_object() || !vfxtSheetVariants(project, kind, args["sheet"], variants, items, error)) {
            call->fail(error.empty() ? "sheet is {ids: [...], path?}." : error);
            return;
        }
        Json structured = {{"kind", kind}, {"sheet", items}};
        structured["next"] = kind == "starters" ? "Pick by its number: edit_vfx {path: '<new>.vfx', create: {from: '<id>'}}."
                             : kind == "kits" ? "Merge the one you pick: edit_vfx {path, ops: [<its use op>]}."
                                              : "Apply the one you pick with its use op: edit_vfx {path, ops: [op]}.";
        renderLibrarySheet(call, std::move(variants), structured,
                           std::to_string(items.size()) + " " + kind + " rendered as numbered rows (row n is item n).");
        return;
    }

    if (args.contains("id")) {
        const std::string id = args.value("id", std::string());
        std::vector<std::string> kinds = args.contains("kind") ? std::vector<std::string>{args.value("kind", std::string())} : vfxtListKinds();
        for (const std::string& kind : kinds) {
            Json item;
            std::string why;
            if (vfxtItem(kind, id, item, why)) {
                item["kind"] = kind;
                call->ok(kind + " " + id + ": " + item.value("name", id) + ".", item);
                return;
            }
            if (kinds.size() == 1) {
                call->fail(why);
                return;
            }
        }
        call->fail("No library item '" + id + "' in any kind: list_vfx_library {kind, query} finds ids.");
        return;
    }

    if (!args.contains("kind")) {
        Json counts = Json::object();
        std::string text = "Visual Effects library:";
        for (const std::string& kind : vfxtListKinds()) {
            std::vector<VfxtRow> rows;
            vfxtRows(kind, query, tags, rows, error);
            counts[kind] = rows.size();
            text += " " + std::to_string(rows.size()) + " " + kind + ",";
        }
        text.back() = '.';
        call->ok(text, {{"counts", counts},
                        {"next", "list_vfx_library {kind: 'starters', query: 'slash'} lists items with their ops; sheet {ids} renders up to 9 to pick by seeing."}});
        return;
    }

    const std::string kind = args.value("kind", std::string());
    std::vector<VfxtRow> rows;
    if (!vfxtRows(kind, query, tags, rows, error)) {
        call->fail(error);
        return;
    }
    Json out = Json::array();
    for (VfxtRow& r : rows) out.push_back(std::move(r.row));
    Json structured = {{"kind", kind}, {"rows", out}};
    if (kind == "starters") structured["next"] = "sheet {ids} renders them to pick by seeing; edit_vfx {path, create: {from: <id>}} copies one.";
    call->ok(std::to_string(out.size()) + " " + kind + ".", structured);
}

// ==================================================================== get_vfx

namespace {

    const char* vfxtAssetKindName(vfx::AssetKind kind) {
        switch (kind) {
            case vfx::AssetKind::None: return "";
            case vfx::AssetKind::Texture: return "texture";
            case vfx::AssetKind::Video: return "video";
            case vfx::AssetKind::TextureOrVideo: return "texture_or_video";
            case vfx::AssetKind::TitleArt: return "titleart";
            case vfx::AssetKind::Shake: return "shake";
            case vfx::AssetKind::Particles: return "particles";
            case vfx::AssetKind::SoundEvent: return "soundevent";
        }
        return "";
    }

    Json vfxtFieldJson(const vfx::FieldDesc& field) {
        Json out = {{"key", field.key}, {"label", field.label}, {"group", field.group}, {"type", vfx::fieldTypeName(field.type)}};
        out["default"] = fromOrdered(vfx::VfxCodec::valueToJson(field, field.defaultValue));
        const bool numeric = field.type == vfx::FieldType::Number || field.type == vfx::FieldType::Int || field.type == vfx::FieldType::Vector2 ||
                             field.type == vfx::FieldType::Vector3;
        if (numeric) {
            if (field.minValue > -1.0e37f) out["min"] = McpValues::number(field.minValue);
            if (field.maxValue < 1.0e37f) out["max"] = McpValues::number(field.maxValue);
            out["soft"] = Json::array({McpValues::number(field.softMin), McpValues::number(field.softMax)});
        }
        if (!field.options.empty()) out["options"] = field.optionTokens();
        if (field.visibleWhen.active()) out["when"] = {{"field", field.visibleWhen.field}, {"any_of", field.visibleWhen.anyOf}};
        if (field.variation > 0.0f) out["variation"] = McpValues::number(field.variation);
        Json flags = Json::array();
        if (field.has(vfx::FieldFlag_AcceptsRole)) flags.push_back("role");
        if (field.has(vfx::FieldFlag_OverLength)) flags.push_back("over_length");
        if (field.has(vfx::FieldFlag_Exposable)) flags.push_back("exposable");
        if (field.has(vfx::FieldFlag_Degrees)) flags.push_back("degrees");
        if (field.has(vfx::FieldFlag_Seed)) flags.push_back("seed");
        if (field.has(vfx::FieldFlag_Geometry)) flags.push_back("geometry");
        if (!flags.empty()) out["flags"] = flags;
        if (field.assetKind != vfx::AssetKind::None) out["asset"] = vfxtAssetKindName(field.assetKind);
        if (field.tooltip && *field.tooltip) out["help"] = field.tooltip;
        return out;
    }

    // get_vfx {layer_fields: <type>}: false with `error` naming the kinds
    bool vfxtLayerFields(const std::string& key, Json& out, std::string& error) {
        vfx::LayerType type = vfx::LayerType::Count;
        if (!vfx::layerTypeFromKey(key, type) || type == vfx::LayerType::Count) {
            std::vector<std::string> keys;
            for (int t = 0; t < static_cast<int>(vfx::LayerType::Count); t++) keys.push_back(vfx::layerTypeKey(static_cast<vfx::LayerType>(t)));
            const std::string nearest = NearestIdentifier(key, keys);
            error = "layer_fields: no layer type '" + key + "'. Valid: particles, ribbon, mesh, screen, lettering, overlay, occluder, media." +
                    (nearest.empty() ? std::string() : " Did you mean '" + nearest + "'?");
            return false;
        }
        Json fields = Json::array();
        for (const vfx::FieldDesc& field : vfx::fieldsOf(type)) fields.push_back(vfxtFieldJson(field));
        out = {{"type", key}, {"label", vfx::layerTypeLabel(type)}, {"groups", vfx::groupsOf(type)}, {"fields", fields},
               {"structural", Json::array({"name", "enabled", "start", "duration", "order"})},
               {"default_duration", McpValues::number(vfx::layerDefaultDuration(type))}};
        if (vfx::layerTakesPlacement(type)) {
            Json placement = Json::array();
            for (const vfx::FieldDesc& field : vfx::placementFields()) placement.push_back(vfxtFieldJson(field));
            out["placement"] = placement;
        }
        return true;
    }

    Json vfxtLayerJson(const vfx::VfxDocument& doc, const vfx::Layer& layer, const std::string& detail) {
        Json row = {{"id", layer.id}, {"name", layer.name}, {"type", layer.known() ? vfx::layerTypeKey(layer.type) : layer.unknownType},
                    {"order", layer.order}, {"enabled", layer.enabled}, {"start", vfxtRound(vfx::resolveStart(doc, layer))}};
        if (layer.start.attached()) row["at"] = {{"marker", layer.start.marker}, {"offset", vfxtRound(layer.start.offset)}};
        // a Particles layer without one: its emitter decides when it ends (the timing table says when)
        row["duration"] = layer.hasDuration ? Json(vfxtRound(vfx::layerDuration(layer))) : Json(nullptr);
        if (detail == "overrides") {
            row["values"] = fromOrdered(vfx::VfxCodec::layerToJson(layer));
        } else if (detail == "full" && layer.known()) {
            Json fields = Json::object();
            for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)) {
                if (const vfx::Value* value = vfx::valueOf(layer, field.key)) fields[field.key] = fromOrdered(vfx::VfxCodec::valueToJson(field, *value));
            }
            row["fields"] = fields;
            if (vfx::layerTakesPlacement(layer.type)) row["placement"] = fromOrdered(vfx::VfxCodec::placementToJson(layer.placement));
            if (layer.type == vfx::LayerType::Particles) {
                if (!layer.effect.empty()) row["effect"] = layer.effect;
                if (!layer.inlineEmitter.is_null()) row["inline"] = fromOrdered(layer.inlineEmitter);
                if (!layer.overrides.is_null()) row["overrides"] = fromOrdered(layer.overrides);
            }
        }
        return row;
    }

} // namespace

void getVfxTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    Json structured = Json::object();
    std::string error;
    if (args.contains("layer_fields")) {
        Json fields;
        if (!vfxtLayerFields(args.value("layer_fields", std::string()), fields, error)) {
            call->fail(error);
            return;
        }
        structured["layer_fields"] = fields;
        if (!args.contains("path")) {
            call->ok(std::string(fields.value("label", "")) + " layers: " + std::to_string(fields["fields"].size()) + " fields.", structured);
            return;
        }
    }
    fs::path absolute;
    std::string relative;
    if (!resolveVfxPath(project, args.value("path", std::string()), true, absolute, relative, error)) {
        call->fail(error);
        return;
    }
    std::shared_ptr<VisualEffectDocument> document = keptDocument(project, absolute, error);
    if (!document) {
        call->fail(relative + ": " + error);
        return;
    }
    const std::string detail = args.value("detail", std::string("outline"));
    if (detail != "outline" && detail != "overrides" && detail != "full") {
        call->fail("detail is outline, overrides or full.");
        return;
    }
    const vfx::VfxDocument& doc = document->doc();
    const vfx::Json canonical = vfx::VfxCodec::toJson(doc);
    structured["path"] = relative;
    structured["rev"] = document->rev();
    structured["guid"] = document->guid();
    structured["duration"] = vfxtRound(doc.duration);
    structured["loop"] = doc.loop;
    structured["seed"] = doc.seed;
    if (!doc.fromStarter.empty()) structured["from_starter"] = doc.fromStarter;
    for (const char* key : {"markers", "paths", "exposed"}) {
        structured[key] = canonical.contains(key) ? fromOrdered(canonical[key]) : Json::object();
    }
    if (detail == "outline") {
        Json roles = Json::array();
        for (const auto& g : doc.gradients) roles.push_back(g.id);
        structured["gradients"] = roles;
    } else {
        structured["gradients"] = canonical.contains("gradients") ? fromOrdered(canonical["gradients"]) : Json::object();
        if (canonical.contains("preview")) structured["preview"] = fromOrdered(canonical["preview"]);
    }
    Json layers = Json::array();
    for (const vfx::Layer* layer : vfx::orderedLayers(doc)) layers.push_back(vfxtLayerJson(doc, *layer, detail));
    structured["layers"] = layers;
    structured["timing"] = fromOrdered(vfxedit::VfxTimingTable::toJson(vfxedit::VfxTimingTable::compute(doc)));
    Json problems = vfxtIssuesJson(document->issues());
    if (!document->loadError().empty()) problems.push_back({{"severity", "error"}, {"code", "load_failed"}, {"path", ""}, {"message", document->loadError()}});
    structured["problems"] = problems;
    if (!document->editable()) structured["read_only"] = document->readOnlyReason();
    structured["next"] = "edit_vfx {path, expect_rev: " + std::to_string(document->rev()) + ", ops} changes it; preview_vfx {path, frames: 0} checks it.";
    call->ok(relative + " rev " + std::to_string(document->rev()) + ": " + std::to_string(layers.size()) + " layer(s), " +
                 std::to_string(problems.size()) + " problem(s).",
             structured);
}

// ==================================================================== edit_vfx

namespace {

    // The .titleart files the Lettering layers added from text need (R17), as extra files of the
    // document's commit; false with `error`
    bool vfxtPlanTitles(Project* project, const std::vector<vfxedit::VfxTitleRequest>& requests, std::vector<vfxedit::VfxFileWrite>& files,
                        Json& titles, std::string& error) {
        for (const vfxedit::VfxTitleRequest& request : requests) {
            const titlelibrary::SfxTitleResult plan = titlelibrary::planSfxTitle(project, request.templateRef, request.text, request.path);
            if (!plan.ok) {
                error = "Lettering layer '" + request.layer + "' (" + request.templateRef + "): " + plan.code + ": " + plan.error;
                return false;
            }
            for (const WriteFilesCmd::Item& item : plan.writeItems()) files.push_back({item.path, item.content});
            titles.push_back({{"layer", request.layer}, {"path", request.path}, {"template", request.templateRef}, {"text", request.text},
                              {"animation", plan.animation}});
        }
        return true;
    }

    // what a `create` argument makes: a new effect, a whole document, or a starter's copy
    bool vfxtInitialDocument(Project* project, const Json& create, vfx::VfxDocument& out, std::string& from, std::string& error) {
        if (create.is_boolean()) {
            if (!create.get<bool>()) {
                error = "create is true, a whole document, or {from: <starter id>}.";
                return false;
            }
            out = vfxedit::makeNewVisualEffect();
            return true;
        }
        if (!create.is_object()) {
            error = "create is true, a whole document, or {from: <starter id>}.";
            return false;
        }
        if (create.contains("from")) {
            if (create.size() != 1 || !create["from"].is_string()) {
                error = "create.from takes a starter id alone ({from: 'slash/moon_arc_cut'}); list_vfx_library {kind: 'starters'} lists them.";
                return false;
            }
            from = create["from"].get<std::string>();
            VfxLibrary& library = VfxLibrary::get();
            if (project) library.setProject(project->getProjectPath());
            vfxedit::VfxLookupError lookup;
            const VfxLibraryEntry* entry = library.find(VfxLibraryKind::Starter, from, &lookup);
            if (!entry) {
                error = "create.from: " + lookup.message;
                if (!lookup.nearest.empty() && error.find(lookup.nearest) == std::string::npos) error += " Did you mean '" + lookup.nearest + "'?";
                return false;
            }
            vfx::VfxDocument starter;
            std::string why;
            if (!VfxLibrary::document(*entry, starter, &why)) {
                error = "create.from: " + from + " does not read: " + why;
                return false;
            }
            out = vfxedit::documentFromStarter(starter);
            return true;
        }
        std::vector<vfx::Issue> issues;
        vfx::Json root = toOrdered(create);
        if (!root.contains("format")) root["format"] = vfx::kVfxFormat;
        if (!root.contains("version")) root["version"] = vfx::kVfxVersion;
        if (!vfx::VfxCodec::fromJson(root, out, issues)) {
            error = "create: the document does not read:";
            for (const vfx::Issue& issue : issues) {
                if (issue.error) error += " " + (issue.path.empty() ? issue.message : issue.path + ": " + issue.message) + ";";
            }
            return false;
        }
        // a new file gets a GUID of its own (VisualEffectDocuments::create gives one when empty)
        out.guid.clear();
        return true;
    }

} // namespace

void editVfxTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    fs::path absolute;
    std::string relative, error;
    if (!resolveVfxPath(project, args.value("path", std::string()), false, absolute, relative, error)) {
        call->fail(error + " " + vfxedit::VFX_NOTHING_APPLIED);
        return;
    }
    const bool dryRun = args.value("dry_run", false);
    const bool hasOps = args.contains("ops");
    if (hasOps && !args["ops"].is_array()) {
        call->fail("ops is a list of op objects ({op: 'set', ...}; jasper://docs/vfx#ops). Nothing was applied.");
        return;
    }
    const vfx::Json ops = hasOps ? toOrdered(args["ops"]) : vfx::Json::array();
    const vfxedit::VfxOpContext context = opContext(project, relative);
    std::error_code ec;
    const bool exists = fs::exists(absolute, ec);

    vfx::VfxDocument next;
    std::shared_ptr<VisualEffectDocument> document;
    std::string from;
    if (args.contains("create")) {
        if (exists) {
            call->fail("'" + relative + "' exists already: edit it with ops (no create), or choose another name. Nothing was applied.");
            return;
        }
        if (!vfxtInitialDocument(project, args["create"], next, from, error)) {
            call->fail(error + " Nothing was applied.");
            return;
        }
    } else {
        if (!exists) {
            call->fail("'" + relative + "' does not exist: make it with create (true, a document, or {from: <starter id>}) and ops in the same call. "
                       "Nothing was applied.");
            return;
        }
        if (!hasOps) {
            call->fail("Give ops (a list of op objects) or create. Nothing was applied.");
            return;
        }
        document = keptDocument(project, absolute, error);
        if (!document) {
            call->fail(relative + ": " + error + " Nothing was applied.");
            return;
        }
        const int64_t expectRev = args.value("expect_rev", static_cast<int64_t>(-1));
        if (expectRev >= 0 && static_cast<uint64_t>(expectRev) != document->rev()) {
            call->fail("rev_mismatch: " + relative + " is at rev " + std::to_string(document->rev()) + ", not " + std::to_string(expectRev) +
                           " (it changed since you read it): read it again with get_vfx and make the edit on what it holds. Nothing was applied.",
                       {{"code", "rev_mismatch"}, {"path", relative}, {"rev", document->rev()}});
            return;
        }
        if (!document->editable()) {
            call->fail(relative + " is read-only: " + document->readOnlyReason() + " Nothing was applied.",
                       {{"code", "read_only"}, {"path", relative}, {"rev", document->rev()}});
            return;
        }
        next = document->doc();
    }

    vfxedit::VfxOpResult applied;
    if (hasOps && !vfxedit::applyOps(next, ops, context, applied)) {
        Json structured = {{"path", relative}, {"error", opErrorJson(applied.error)}};
        if (document) structured["rev"] = document->rev();
        call->fail(opErrorText(applied.error), structured);
        return;
    }
    std::vector<vfxedit::VfxFileWrite> files;
    Json titles = Json::array();
    if (!vfxtPlanTitles(project, applied.titleRequests, files, titles, error)) {
        call->fail(error + " Nothing was applied.", {{"path", relative}, {"code", "title_failed"}});
        return;
    }

    Json structured = {{"path", relative}};
    std::string text;
    std::vector<vfx::Issue> issues;
    if (!document) {
        // create: the document and its titles as one undo step
        std::vector<vfx::Issue> found;
        vfx::validate(next, found);
        for (const vfx::Issue& issue : found) {
            if (issue.error) {
                call->fail("create: the effect would have errors: " + issue.path + ": " + issue.message + " Nothing was applied.",
                           {{"path", relative}, {"issues", vfxtIssuesJson(found)}});
                return;
            }
        }
        issues = found;
        if (dryRun) {
            structured["dry_run"] = true;
            structured["created"] = false;
            text = "Would create " + relative + (from.empty() ? std::string() : " from " + from);
        } else {
            const std::string escape = McpRefs::writeEscape(project, absolute);
            if (!escape.empty()) {
                call->fail(escape + " Nothing was applied.");
                return;
            }
            const std::string stepName = from.empty() ? std::string() : "New Visual Effect From Starter " + from;
            document = VisualEffectDocuments::create(project, relative, &next, stepName, &error, files);
            if (!document) {
                call->fail(relative + ": " + error + " Nothing was applied.");
                return;
            }
            document = keptDocument(project, absolute, error);
            if (!document) {
                call->fail(relative + ": " + error);
                return;
            }
            structured["created"] = true;
            structured["rev"] = document->rev();
            text = "Created " + relative + (from.empty() ? std::string() : " from " + from) + " (one undo step)";
        }
        structured["changed"] = !dryRun;
    } else {
        vfxedit::VfxCommitOptions options;
        options.expectRev = args.value("expect_rev", static_cast<int64_t>(-1));
        options.dryRun = dryRun;
        options.origin = vfxedit::VfxChangeOrigin::Agent;
        options.files = files;
        const vfxedit::VfxCommitResult result = document->commit(next, options);
        if (!result.ok) {
            std::string message = result.message.empty() ? result.code : result.message;
            if (message.find(vfxedit::VFX_NOTHING_APPLIED) == std::string::npos) message += std::string(" ") + vfxedit::VFX_NOTHING_APPLIED;
            call->fail(result.code + ": " + message, {{"code", result.code}, {"path", relative}, {"rev", document->rev()}, {"issues", vfxtIssuesJson(result.issues)}});
            return;
        }
        rememberRevision(*document);
        issues = result.issues;
        structured["rev"] = result.rev;
        structured["changed"] = result.changed;
        if (dryRun) structured["dry_run"] = true;
        const std::string count = std::to_string(ops.size()) + " op(s)";
        text = dryRun ? "Would apply " + count + " to " + relative + (result.changed ? "" : ": no change")
               : result.changed ? "Applied " + count + " to " + relative + " (one undo step), rev " + std::to_string(result.rev)
                                : "The " + count + " changed nothing in " + relative + " (no undo step)";
    }
    if (!dryRun && !files.empty()) {
        std::vector<fs::path> written;
        for (const vfxedit::VfxFileWrite& file : files) written.push_back(file.path);
        titlelibrary::sfxTitleFilesWritten(project, written);
    }

    auto addList = [&](const char* key, const std::vector<std::string>& values) {
        if (!values.empty()) structured[key] = values;
    };
    addList("added_layers", applied.addedLayers);
    addList("removed_layers", applied.removedLayers);
    addList("added_paths", applied.addedPaths);
    addList("added_markers", applied.addedMarkers);
    addList("added_gradients", applied.addedGradients);
    addList("notes", applied.notes);
    if (!titles.empty()) {
        structured["titles"] = titles;
        text += "; " + std::to_string(titles.size()) + (dryRun ? " title(s) would be written" : " title(s) written in the same step");
    }
    if (applied.playhead) structured["playhead"] = vfxtRound(*applied.playhead);
    structured["issues"] = vfxtIssuesJson(issues);
    if (!issues.empty()) text += "; " + std::to_string(issues.size()) + " warning(s), first: " + issues.front().message;
    text += ".";
    structured["next"] = "preview_vfx {path: '" + relative + "', frames: 0} for the report and checks; frames: 6 to look.";

    if (args.contains("preview") && !(args["preview"].is_boolean() && !args["preview"].get<bool>())) {
        replyWithPreview(call, relative, dryRun || !document ? next : document->doc(), args["preview"], structured, text);
        return;
    }
    call->ok(text, structured);
}

} // namespace jasperengine::editor::mcp::vfxtools

namespace jasperengine::editor::mcp {

void registerVfxTools(McpRegistry& registry) {
    using namespace schema;
    const Json wait = withDefault(boolean(""), true);
    const Json timeout = withDefault(number("", 1, 3600), 120);
    const Json boolOrObject = Json{{"type", Json::array({"boolean", "object"})}};
    // a try batch: its ops, or {label, ops} (the handler checks them; the listed schema stays lean)
    const Json arrayOrObject = Json{{"type", Json::array({"array", "object"})}};
    {
        ToolDef tool;
        tool.name = "list_vfx_library";
        tool.title = "List Visual Effects Library";
        tool.description =
            "The Visual Effects library: starters, kits, layer presets and types, surface styles, color schemes, gradients, path "
            "templates, looks, lettering. No args: counts per kind. kind: rows with a ready op. id: one item's values. query, tags "
            "filter. sheet {ids}: up to 9 rendered as numbered filmstrips, to pick by seeing.";
        tool.inputSchema = object({
            {"kind", stringEnum("", vfxtools::vfxtListKinds())},
            {"id", string("")},
            {"query", string("")},
            {"tags", array(string(""), "")},
            {"sheet", object({{"ids", array(string(""), "")}, {"path", string("The .vfx schemes, gradients and looks restyle.")}})},
            {"wait", wait},
            {"timeout_seconds", timeout},
        });
        tool.inputSchema["properties"]["sheet"]["properties"]["ids"]["maxItems"] = 9;
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.activity = ToolActivity::Read;
        tool.group = "vfx";
        tool.handler = vfxtools::listVfxLibraryTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "get_vfx";
        tool.title = "Get Visual Effect";
        tool.description =
            "Reads a .vfx: its rev for expect_rev, the layers, markers, paths and roles, the timing table and problems. detail: "
            "overrides (each layer's set values) or full (every field). layer_fields <type>: that kind's fields, defaults, ranges "
            "and tokens, no path needed. Times are seconds; curves run over layer time 0-1.";
        tool.inputSchema = object({
            {"path", string("")},
            {"detail", withDefault(stringEnum("", {"outline", "overrides", "full"}), "outline")},
            {"layer_fields", stringEnum("", {"particles", "ribbon", "mesh", "screen", "lettering", "overlay", "occluder", "media"})},
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.activity = ToolActivity::Read;
        tool.group = "vfx";
        tool.handler = vfxtools::getVfxTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "edit_vfx";
        tool.title = "Edit Visual Effect";
        tool.description =
            "Edits a .vfx with ops, all or nothing, one undo step. Ops (jasper://docs/vfx#ops): set, add_layer, remove_layer, "
            "duplicate_layer, move_layer, retime, add/set/remove_path, set/remove_marker, set/remove_gradient, set/remove_exposed, "
            "set_preview, use, apply_style, apply_color_scheme, randomize. create: true, a document or {from: <starter id>}. "
            "Recolour with apply_color_scheme, not set per gradient. preview adds a filmstrip.";
        tool.inputSchema = object({
            {"path", string("")},
            {"ops", array(anyObject(""), "")},
            {"create", boolOrObject},
            {"expect_rev", integer("")},
            {"dry_run", boolean("")},
            {"preview", boolOrObject},
        });
        tool.writesFiles = [](const Json& args) { return !args.value("dry_run", false); };
        tool.activity = ToolActivity::Edit;
        tool.attributesUndo = true;
        tool.group = "vfx";
        tool.handler = vfxtools::editVfxTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "preview_vfx";
        tool.title = "Preview Visual Effect";
        tool.description =
            "Renders a .vfx in a private scene, changing nothing: a filmstrip (frames, default 6; 0: the report alone), the effect "
            "report and checks whose fixes are edit_vfx ops. try: up to 6 op batches as rows, nothing saved; compare: rev:<n>. "
            "entity with mode scene: its scene's camera. Cost is an estimate, never measured on a device; PASS does not judge the "
            "look. Use it, not screenshot or play.";
        tool.inputSchema = object({
            {"path", string("")},
            {"entity", entityRef()},
            {"scene", sceneRef()},
            {"mode", stringEnum("", {"asset", "scene"})},
            {"frames", withDefault(integer("", 0, 24), 6)},
            {"times", array(number(""), "")},
            {"seed", integer("")},
            {"view", withDefault(stringEnum("", {"three_quarter", "front", "side", "top"}), "three_quarter")},
            {"background", withDefault(stringEnum("", {"dark", "light", "checker", "sky", "plates"}), "dark")},
            {"look", string("")},
            {"platform", withDefault(stringEnum("", {"mobile", "web", "desktop"}), "mobile")},
            {"layers", boolean("")},
            {"try", array(arrayOrObject, "")},
            {"compare", string("")},
            {"overdraw_map", boolean("")},
            {"fail_on", stringEnum("", {"fail", "warn"})},
            {"save_path", string("")},
            {"wait", wait},
            {"timeout_seconds", timeout},
        });
        tool.inputSchema["properties"]["try"]["maxItems"] = 6;
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.writesFiles = [](const Json& args) { return args.contains("save_path"); };
        tool.activity = ToolActivity::Read;
        tool.group = "vfx";
        tool.handler = vfxtools::previewVfxTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "bake_vfx";
        tool.title = "Bake Visual Effect";
        tool.description =
            "Bakes a .vfx's world layers to files as one undo step: sprite_sheet (<name>@<W>x<H>.png), sequence, still, baked (what "
            "the Baked render mode plays) or video (MP4 through FFmpeg, opaque). Without output: the sheet image, nothing written. "
            "Sizes are checked against each platform's budget. Check it with preview_vfx first.";
        tool.inputSchema = object({
            {"path", string("")},
            {"output", stringEnum("", {"sprite_sheet", "sequence", "still", "baked", "video"})},
            {"fps", withDefault(integer("", 1, 60), 30)},
            {"frames", integer("Instead of fps.", 1, 256)},
            {"start", number("Seconds.")},
            {"end", number("Seconds.")},
            {"cell", withDefault(integer("Pixels.", 16, 1024), 256)},
            {"view", withDefault(stringEnum("", {"front", "three_quarter", "side", "top"}), "front")},
            {"include_look", boolean("")},
            {"name", string("")},
            {"folder", string("")},
            {"overwrite", boolean("")},
            {"wait", wait},
            {"timeout_seconds", timeout},
        }, {"path"});
        tool.writesFiles = [](const Json& args) { return args.contains("output"); };
        tool.allowedWhilePlaying = false;
        tool.activity = ToolActivity::Edit;
        tool.attributesUndo = true;
        tool.group = "vfx";
        tool.handler = vfxtools::bakeVfxTool;
        registry.addTool(std::move(tool));
    }
}

}
