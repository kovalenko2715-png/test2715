// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxLibrary.h"

#include "AppSettings.h"
#include "io/AtomicFile.h"
#include "math/CurveJson.h"
#include "titleart/library/DeniedTerms.h"
#include "util/FileUtils.h"
#include "util/ProjectFileWrites.h"
#include "util/NearestName.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPatterns.h"

#include "vfx_library.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace jasperengine::editor::vfxedit {

namespace {

    constexpr const char* VFX_LIB_PROJECT_DIR = "EditorSettings/VfxLibrary";
    constexpr const char* VFX_LIB_TRASH = ".trash";
    constexpr const char* VFX_LIB_DENIED_FILE = "denied_terms.txt";
    constexpr size_t VFX_LIB_MAX_SLUG = 64;
    constexpr int VFX_LIB_FORMAT_VERSION = 1;

    // ---------------------------------------------------------------- text helpers

    std::string vfxLibLower(std::string_view text){
        std::string out(text);
        for (char& c : out){
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        }
        return out;
    }

    bool vfxLibWordChar(unsigned char c){
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
    }

    // lower-case words with single spaces, a space at both ends (" a b ")
    std::string vfxLibWords(std::string_view text){
        std::string out = " ";
        for (const char ch : text){
            const unsigned char c = (unsigned char)ch;
            if (vfxLibWordChar(c)) out += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : ch;
            else if (out.back() != ' ') out += ' ';
        }
        if (out.back() != ' ') out += ' ';
        return out;
    }

    bool vfxLibAscii(std::string_view text){
        for (const char c : text){
            if ((unsigned char)c >= 0x80) return false;
        }
        return true;
    }

    bool vfxLibReadFile(const fs::path& path, std::string& out){
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    std::string vfxLibStem(const std::string& fileName){
        const size_t slash = fileName.find_last_of('/');
        std::string name = slash == std::string::npos ? fileName : fileName.substr(slash + 1);
        const size_t dot = name.find_last_of('.');
        return dot == std::string::npos ? name : name.substr(0, dot);
    }

    bool vfxLibSlugOk(const std::string& slug){
        if (slug.empty() || slug.size() > VFX_LIB_MAX_SLUG) return false;
        for (const char c : slug){
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
        }
        return true;
    }

    // ---------------------------------------------------------------- denied terms

    std::string vfxLibEmbeddedText(const std::string& path){
        for (const VfxLibraryEmbeddedFile* f = vfx_library_embedded_files; f->path; f++){
            if (path == f->path) return std::string(reinterpret_cast<const char*>(f->data), f->size);
        }
        return std::string();
    }

    const std::vector<std::string>& vfxLibDeniedTerms(){
        static const auto terms = titlelibrary::parseDeniedTerms(vfxLibEmbeddedText(VFX_LIB_DENIED_FILE));
        return terms;
    }

    // ---------------------------------------------------------------- reading entries

    void vfxLibStrings(const vfx::Json& j, std::vector<std::string>& out){
        out.clear();
        if (!j.is_array()) return;
        for (const vfx::Json& e : j){
            if (e.is_string()) out.push_back(e.get<std::string>());
        }
    }

    // the library block of a JSON kind's file; false with `error` when missing
    bool vfxLibReadInfo(const vfx::Json& root, VfxLibraryEntry& e, std::string& libraryId, std::string& error){
        const auto it = root.find("library");
        if (it == root.end() || !it->is_object()){
            error = "no \"library\" member {id, name, tags, synonyms, provenance}";
            return false;
        }
        const vfx::Json& lib = *it;
        libraryId = lib.contains("id") && lib["id"].is_string() ? lib["id"].get<std::string>() : std::string();
        if (lib.contains("name") && lib["name"].is_object()){
            const vfx::Json& name = lib["name"];
            if (name.contains("en") && name["en"].is_string()) e.nameEn = name["en"].get<std::string>();
            if (name.contains("ja") && name["ja"].is_string()) e.nameJa = name["ja"].get<std::string>();
        }
        if (lib.contains("tags")) vfxLibStrings(lib["tags"], e.tags);
        if (lib.contains("synonyms")) vfxLibStrings(lib["synonyms"], e.synonyms);
        e.provenance = lib.contains("provenance") ? lib["provenance"] : vfx::Json();
        return true;
    }

    // the root of a JSON kind's file: an object of the kind's format
    bool vfxLibJsonRoot(const VfxLibraryEntry& entry, vfx::Json& root, std::string* error){
        root = vfx::Json::parse(entry.text, nullptr, false);
        if (root.is_discarded() || !root.is_object()){
            if (error) *error = "not a JSON object";
            return false;
        }
        const char* format = vfxLibraryKindFormat(entry.kind);
        if (!root.contains("format") || !root["format"].is_string() || root["format"].get<std::string>() != format){
            if (error) *error = std::string("not a ") + vfxLibraryKindLabel(entry.kind) + " file: \"format\" is not \"" + format + "\"";
            return false;
        }
        return true;
    }

    // the first issue as an error sentence (warnings count: a library file is written by hand
    // once and must read clean)
    bool vfxLibClean(const std::vector<vfx::Issue>& issues, std::string* error){
        if (issues.empty()) return true;
        if (error) *error = (issues[0].path.empty() ? std::string() : issues[0].path + ": ") + issues[0].message;
        return false;
    }

    bool vfxLibCurveClean(const std::vector<curvejson::Issue>& issues, const std::string& path, std::string* error){
        if (issues.empty()) return true;
        if (error) *error = path + issues[0].path + ": " + issues[0].message;
        return false;
    }

    vfx::Json vfxLibInfoJson(const std::string& id, const VfxLibrarySaveRequest& r){
        vfx::Json lib = vfx::Json::object();
        lib["id"] = id;
        vfx::Json name = vfx::Json::object();
        name["en"] = r.nameEn;
        if (!r.nameJa.empty()) name["ja"] = r.nameJa;
        lib["name"] = std::move(name);
        if (!r.tags.empty()) lib["tags"] = r.tags;
        if (!r.synonyms.empty()) lib["synonyms"] = r.synonyms;
        lib["provenance"] = r.provenance.is_null() ? vfx::Json{{"source", "user"}} : r.provenance;
        return lib;
    }

    // the path ids, role names and marker names a layer refers to, in field order
    void vfxLibLayerRefs(const vfx::Layer& layer, std::vector<std::string>& paths, std::vector<std::string>& roles,
                         std::vector<std::string>& markers){
        const auto add = [](std::vector<std::string>& list, const std::string& id){
            if (!id.empty() && std::find(list.begin(), list.end(), id) == list.end()) list.push_back(id);
        };
        if (layer.start.attached()) add(markers, layer.start.marker);
        if (layer.hasPlacement) add(paths, layer.placement.path);
        if (!layer.known()) return;
        for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)){
            const auto it = layer.values.find(field.key);
            if (it == layer.values.end()) continue;
            const std::string* token = std::get_if<std::string>(&it->second);
            if (!token) continue;
            if (field.type == vfx::FieldType::PathRef) add(paths, *token);
            else if (field.type == vfx::FieldType::RoleRef || field.type == vfx::FieldType::Gradient) add(roles, *token);
        }
    }

    // a scope folder's item files, sorted: directly in it, and for Starters also one level down in
    // family folders (starters/<family>/<slug>.vfx, as the built-ins are laid out)
    std::vector<fs::path> vfxLibScopeFiles(const fs::path& dir, VfxLibraryKind kind){
        std::vector<fs::path> files;
        const char* extension = vfxLibraryKindExtension(kind);
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return files;
        for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)){
            if (e.is_regular_file(ec) && e.path().extension() == extension){
                files.push_back(e.path());
            }else if (kind == VfxLibraryKind::Starter && e.is_directory(ec) && e.path().filename().string()[0] != '.'){
                std::error_code inner;
                for (const fs::directory_entry& f : fs::directory_iterator(e.path(), inner)){
                    if (f.is_regular_file(inner) && f.path().extension() == extension) files.push_back(f.path());
                }
            }
        }
        std::sort(files.begin(), files.end());
        return files;
    }

    // the scope folder's listing (names, sizes, times): a rescan reads the files again when it changed
    std::string vfxLibSignature(const fs::path& dir, VfxLibraryKind kind){
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return std::string();
        std::string out = "\n";
        for (const fs::path& file : vfxLibScopeFiles(dir, kind)){
            const auto size = fs::file_size(file, ec);
            const auto time = fs::last_write_time(file, ec).time_since_epoch().count();
            out += file.lexically_relative(dir).generic_string() + "|" + std::to_string((unsigned long long)size) + "|" +
                   std::to_string((long long)time) + "\n";
        }
        return out;
    }

}

// ---------------------------------------------------------------- kinds

const char* vfxLibraryKindName(VfxLibraryKind kind){
    switch (kind){
        case VfxLibraryKind::LayerPreset: return "layer_presets";
        case VfxLibraryKind::SurfaceStyle: return "surface_styles";
        case VfxLibraryKind::Gradient: return "gradients";
        case VfxLibraryKind::ColorScheme: return "color_schemes";
        case VfxLibraryKind::Kit: return "kits";
        case VfxLibraryKind::Starter: return "starters";
    }
    return "layer_presets";
}

bool vfxLibraryKindFromName(std::string_view name, VfxLibraryKind& kind){
    for (const VfxLibraryKind k : VFX_LIBRARY_KINDS){
        if (name == vfxLibraryKindName(k)){
            kind = k;
            return true;
        }
    }
    return false;
}

const char* vfxLibraryKindLabel(VfxLibraryKind kind){
    switch (kind){
        case VfxLibraryKind::LayerPreset: return "Layer Preset";
        case VfxLibraryKind::SurfaceStyle: return "Surface Style";
        case VfxLibraryKind::Gradient: return "Gradient";
        case VfxLibraryKind::ColorScheme: return "Color Scheme";
        case VfxLibraryKind::Kit: return "Kit";
        case VfxLibraryKind::Starter: return "Starter";
    }
    return "Layer Preset";
}

const char* vfxLibraryKindFolder(VfxLibraryKind kind){
    switch (kind){
        case VfxLibraryKind::LayerPreset: return "layer-presets";
        case VfxLibraryKind::SurfaceStyle: return "surface-styles";
        case VfxLibraryKind::Gradient: return "gradients";
        case VfxLibraryKind::ColorScheme: return "color-schemes";
        case VfxLibraryKind::Kit: return "kits";
        case VfxLibraryKind::Starter: return "starters";
    }
    return "layer-presets";
}

const char* vfxLibraryKindExtension(VfxLibraryKind kind){
    return kind == VfxLibraryKind::Kit || kind == VfxLibraryKind::Starter ? vfx::kVfxExtension : ".json";
}

const char* vfxLibraryKindFormat(VfxLibraryKind kind){
    switch (kind){
        case VfxLibraryKind::LayerPreset: return "jasperengine.vfx.layerPreset";
        case VfxLibraryKind::SurfaceStyle: return "jasperengine.vfx.surfaceStyle";
        case VfxLibraryKind::Gradient: return "jasperengine.vfx.gradient";
        case VfxLibraryKind::ColorScheme: return "jasperengine.vfx.colorScheme";
        case VfxLibraryKind::Kit:
        case VfxLibraryKind::Starter:
            return vfx::kVfxFormat;
    }
    return vfx::kVfxFormat;
}

const char* vfxLibraryScopeName(VfxLibraryScope scope){
    switch (scope){
        case VfxLibraryScope::BuiltIn: return "builtin";
        case VfxLibraryScope::Project: return "project";
        case VfxLibraryScope::User: return "user";
    }
    return "builtin";
}

// ---------------------------------------------------------------- the store

VfxLibrary& VfxLibrary::get(){
    static VfxLibrary library = []{
        VfxLibrary l;
        l.setUserDir(AppSettings::getConfigDirectory() / "vfx-library");
        return l;
    }();
    return library;
}

VfxLibrary::VfxLibrary(){
    for (const VfxLibraryEmbeddedFile* f = vfx_library_embedded_files; f->path; f++)
        builtinFiles[f->path] = std::string(reinterpret_cast<const char*>(f->data), f->size);
}

void VfxLibrary::setProject(const fs::path& projectDir){
    if (projectDir == project) return;
    project = projectDir;
    for (auto& [kind, s] : state) s.project = ScopeState();
}

void VfxLibrary::setUserDir(const fs::path& dir){
    if (dir == user) return;
    user = dir;
    for (auto& [kind, s] : state) s.userScope = ScopeState();
}

void VfxLibrary::setBuiltinFiles(std::map<std::string, std::string> files){
    builtinFiles = std::move(files);
    invalidate();
}

void VfxLibrary::invalidate(){
    state.clear();
    loadProblems.clear();
}

fs::path VfxLibrary::scopeRoot(VfxLibraryScope scope) const{
    switch (scope){
        case VfxLibraryScope::BuiltIn: return {};
        case VfxLibraryScope::Project: return project.empty() ? fs::path() : project / VFX_LIB_PROJECT_DIR;
        case VfxLibraryScope::User: return user;
    }
    return {};
}

fs::path VfxLibrary::scopeDir(VfxLibraryScope scope, VfxLibraryKind kind) const{
    const fs::path root = scopeRoot(scope);
    return root.empty() ? root : root / vfxLibraryKindFolder(kind);
}

bool VfxLibrary::indexEntry(VfxLibraryKind kind, VfxLibraryScope scope, const std::string& text, VfxLibraryEntry& out,
                            std::string& error) const{
    out.kind = kind;
    out.scope = scope;
    out.text = text;
    std::string libraryId;
    if (kind == VfxLibraryKind::Kit || kind == VfxLibraryKind::Starter){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        if (!vfx::VfxCodec::read(text, doc, issues)){
            error = issues.empty() ? std::string("not a Visual Effect") : issues.back().message;
            return false;
        }
        // a built-in is written once and must read clean (a project or user file keeps what this
        // build does not know, as the codec does)
        if (scope == VfxLibraryScope::BuiltIn && !vfxLibClean(issues, &error)) return false;
        if (doc.hasLibrary){
            libraryId = doc.library.id;
            out.nameEn = doc.library.nameEn;
            out.nameJa = doc.library.nameJa;
            out.tags = doc.library.tags;
            out.synonyms = doc.library.synonyms;
            out.provenance = doc.library.provenance;
        }else if (scope == VfxLibraryScope::BuiltIn){
            error = "a built-in Starter or Kit needs its \"library\" member {id, name, tags, synonyms, provenance}";
            return false;
        }
    }else{
        vfx::Json root;
        if (!vfxLibJsonRoot(out, root, &error)) return false;
        if (!vfxLibReadInfo(root, out, libraryId, error)) return false;
        // the content must read as its kind
        bool ok = false;
        switch (kind){
            case VfxLibraryKind::LayerPreset: { VfxLayerPreset p; ok = layerPreset(out, p, &error); break; }
            case VfxLibraryKind::SurfaceStyle: { VfxSurfaceStyle st; ok = surfaceStyle(out, st, &error); break; }
            case VfxLibraryKind::Gradient: { Gradient g; ok = gradient(out, g, &error); break; }
            case VfxLibraryKind::ColorScheme: { VfxColorScheme cs; ok = colorScheme(out, cs, &error); break; }
            case VfxLibraryKind::Kit:
            case VfxLibraryKind::Starter:
                break;
        }
        if (!ok) return false;
    }
    if (scope == VfxLibraryScope::BuiltIn && !libraryId.empty()) out.id = libraryId;
    const size_t slash = out.id.find('/');
    out.family = slash == std::string::npos ? std::string() : out.id.substr(0, slash);
    return true;
}

void VfxLibrary::readBuiltins(VfxLibraryKind kind, KindState& s){
    s.builtins.clear();
    const std::string prefix = std::string(vfxLibraryKindFolder(kind)) + "/";
    const std::string extension = vfxLibraryKindExtension(kind);
    for (const auto& [path, text] : builtinFiles){
        if (path.compare(0, prefix.size(), prefix) != 0 || path.size() < extension.size() ||
            path.compare(path.size() - extension.size(), extension.size(), extension) != 0)
            continue;
        VfxLibraryEntry e;
        e.id = vfxLibStem(path);
        e.builtinPath = path;
        std::string error;
        if (indexEntry(kind, VfxLibraryScope::BuiltIn, text, e, error)) s.builtins.push_back(std::move(e));
        else loadProblems.push_back("editor/resources/vfx/" + path + ": " + error);
    }
    s.builtinsRead = true;
}

void VfxLibrary::scanScope(VfxLibraryKind kind, VfxLibraryScope scope, ScopeState& s){
    const fs::path dir = scopeDir(scope, kind);
    const std::string signature = dir.empty() ? std::string() : vfxLibSignature(dir, kind);
    if (s.scanned && signature == s.signature) return;
    s.entries.clear();
    s.signature = signature;
    s.scanned = true;
    if (signature.empty()) return;
    for (const fs::path& file : vfxLibScopeFiles(dir, kind)){
        std::string text;
        std::string error;
        VfxLibraryEntry e;
        // in a family folder: "<scope>/<family>/<slug>", that folder its family
        const bool inFamily = file.parent_path() != dir;
        const std::string family = inFamily ? file.parent_path().filename().string() : std::string();
        e.id = std::string(vfxLibraryScopeName(scope)) + "/" + (inFamily ? family + "/" : std::string()) + file.stem().string();
        e.file = file;
        if (!vfxLibReadFile(file, text)) error = "cannot be read";
        if (error.empty() && indexEntry(kind, scope, text, e, error)){
            if (inFamily) e.family = family;
            s.entries.push_back(std::move(e));
        }else{
            loadProblems.push_back(file.generic_string() + ": " + error);
        }
    }
}

const std::vector<VfxLibraryEntry>& VfxLibrary::entries(VfxLibraryKind kind){
    KindState& s = state[kind];
    const std::string projectSignature = s.project.signature, userSignature = s.userScope.signature;
    const bool wasScanned = s.project.scanned && s.userScope.scanned && s.builtinsRead;
    if (!s.builtinsRead) readBuiltins(kind, s);
    scanScope(kind, VfxLibraryScope::Project, s.project);
    scanScope(kind, VfxLibraryScope::User, s.userScope);
    if (!wasScanned || projectSignature != s.project.signature || userSignature != s.userScope.signature){
        s.all = s.builtins;
        s.all.insert(s.all.end(), s.project.entries.begin(), s.project.entries.end());
        s.all.insert(s.all.end(), s.userScope.entries.begin(), s.userScope.entries.end());
    }
    return s.all;
}

std::vector<const VfxLibraryEntry*> VfxLibrary::list(VfxLibraryKind kind, const VfxLibraryQuery& query){
    struct Hit {
        const VfxLibraryEntry* entry;
        int score;
    };
    std::vector<std::string> words;
    {
        std::istringstream in(vfxLibLower(query.text));
        std::string w;
        while (in >> w) words.push_back(w);
    }
    const std::string whole = vfxLibLower(query.text);
    std::vector<Hit> hits;
    for (const VfxLibraryEntry& e : entries(kind)){
        if (query.scope && e.scope != *query.scope) continue;
        if (query.favoritesOnly && std::find(query.favorites.begin(), query.favorites.end(), e.id) == query.favorites.end()) continue;
        bool tagsOk = true;
        for (const std::string& tag : query.tags){
            if (std::find(e.tags.begin(), e.tags.end(), tag) == e.tags.end()) tagsOk = false;
        }
        if (!tagsOk) continue;
        std::vector<std::string> fields = {vfxLibLower(e.id), vfxLibLower(e.nameEn), e.nameJa, vfxLibLower(e.family)};
        for (const std::string& t : e.tags) fields.push_back(vfxLibLower(t));
        for (const std::string& s : e.synonyms) fields.push_back(vfxLibLower(s));
        bool all = true;
        for (const std::string& w : words){
            bool found = false;
            for (const std::string& f : fields){
                if (f.find(w) != std::string::npos) found = true;
            }
            if (!found) all = false;
        }
        if (!all) continue;
        const std::string name = vfxLibLower(e.name());
        int score = 2;
        if (whole.empty() || name.compare(0, whole.size(), whole) == 0) score = 0;
        else if (name.find(whole) != std::string::npos || e.nameJa.find(query.text) != std::string::npos) score = 1;
        hits.push_back({&e, score});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b){
        if (a.score != b.score) return a.score < b.score;
        return vfxLibLower(a.entry->name()) < vfxLibLower(b.entry->name());
    });
    std::vector<const VfxLibraryEntry*> out;
    for (const Hit& h : hits) out.push_back(h.entry);
    return out;
}

const VfxLibraryEntry* VfxLibrary::find(VfxLibraryKind kind, std::string_view id, VfxLookupError* error){
    const std::vector<VfxLibraryEntry>& all = entries(kind);
    for (const VfxLibraryEntry& e : all){
        if (e.id == id) return &e;
    }
    if (error){
        error->valid.clear();
        for (const VfxLibraryEntry& e : all) error->valid.push_back(e.id);
        error->nearest = NearestIdentifier(id, error->valid);
        error->message = std::string("Unknown ") + vfxLibraryKindLabel(kind) + " \"" + std::string(id) + "\".";
    }
    return nullptr;
}

// ---------------------------------------------------------------- content

bool VfxLibrary::layerPreset(const VfxLibraryEntry& entry, VfxLayerPreset& out, std::string* error){
    out = VfxLayerPreset();
    vfx::Json root;
    if (!vfxLibJsonRoot(entry, root, error)) return false;
    if (!root.contains("layer") || !root["layer"].is_object()){
        if (error) *error = "no \"layer\" object (one layer as in a .vfx file)";
        return false;
    }
    std::vector<vfx::Issue> issues;
    if (!vfx::VfxCodec::layerFromJson(root["layer"], std::string(), out.layer, issues, "layer") || !vfxLibClean(issues, error))
        return false;
    if (!out.layer.known()){
        if (error) *error = "layer.type \"" + out.layer.unknownType + "\" is not a layer type";
        return false;
    }
    out.layer.name = entry.name();
    if (root.contains("gradients")){
        const vfx::Json& roles = root["gradients"];
        if (!roles.is_object()){
            if (error) *error = "gradients is an object of roles {\"main\": {colorKeys, alphaKeys}}";
            return false;
        }
        for (auto it = roles.begin(); it != roles.end(); ++it){
            Gradient g;
            std::vector<curvejson::Issue> ci;
            if (!curvejson::gradientFromJson(*it, g, ci) || !vfxLibCurveClean(ci, "gradients." + it.key(), error)) return false;
            out.gradients.set(it.key(), std::move(g));
        }
    }
    return true;
}

bool VfxLibrary::surfaceStyle(const VfxLibraryEntry& entry, VfxSurfaceStyle& out, std::string* error){
    out = VfxSurfaceStyle();
    vfx::Json root;
    if (!vfxLibJsonRoot(entry, root, error)) return false;
    if (!root.contains("values") || !root["values"].is_object()){
        if (error) *error = "no \"values\" object of Surface fields";
        return false;
    }
    const vfx::Json& values = root["values"];
    for (auto it = values.begin(); it != values.end(); ++it){
        // the Surface group is the same in Ribbon and Mesh tables
        const vfx::FieldDesc* field = vfx::findField(vfx::LayerType::Mesh, it.key());
        if (!field || std::string_view(field->group) != "Surface" || it.key() == "softIntersection" || it.key() == "patternTexture"){
            if (error) *error = "values." + it.key() + " is not a Surface field a style sets";
            return false;
        }
        vfx::Value v;
        std::vector<vfx::Issue> issues;
        if (!vfx::VfxCodec::valueFromJson(*field, *it, v, issues, "values." + it.key()) || !vfxLibClean(issues, error)) return false;
        if (it.key() == "gradient") out.keepsGradient = false;
        out.values.emplace_back(it.key(), std::move(v));
    }
    return true;
}

bool VfxLibrary::gradient(const VfxLibraryEntry& entry, Gradient& out, std::string* error){
    vfx::Json root;
    if (!vfxLibJsonRoot(entry, root, error)) return false;
    if (!root.contains("gradient")){
        if (error) *error = "no \"gradient\" {colorKeys, alphaKeys}";
        return false;
    }
    std::vector<curvejson::Issue> ci;
    out = Gradient();
    return curvejson::gradientFromJson(root["gradient"], out, ci) && vfxLibCurveClean(ci, "gradient", error);
}

bool VfxLibrary::colorScheme(const VfxLibraryEntry& entry, VfxColorScheme& out, std::string* error){
    vfx::Json root;
    if (!vfxLibJsonRoot(entry, root, error)) return false;
    if (!root.contains("hue") || !root["hue"].is_number() || !root.contains("saturation") || !root["saturation"].is_number()){
        if (error) *error = "a Color Scheme has \"hue\" (degrees) and \"saturation\" (0 to 1)";
        return false;
    }
    out = VfxColorScheme();
    out.hue = root["hue"].get<float>();
    out.saturation = root["saturation"].get<float>();
    if (!(out.saturation >= 0.0f && out.saturation <= 1.0f)){
        if (error) *error = "saturation is from 0 to 1";
        return false;
    }
    return true;
}

bool VfxLibrary::document(const VfxLibraryEntry& entry, vfx::VfxDocument& out, std::string* error){
    if (entry.kind != VfxLibraryKind::Kit && entry.kind != VfxLibraryKind::Starter){
        if (error) *error = std::string("a ") + vfxLibraryKindLabel(entry.kind) + " is not a Visual Effect";
        return false;
    }
    std::vector<vfx::Issue> issues;
    if (!vfx::VfxCodec::read(entry.text, out, issues)){
        if (error) *error = issues.empty() ? std::string("not a Visual Effect") : issues.back().message;
        return false;
    }
    return true;
}

vfx::Json VfxLibrary::useOp(const VfxLibraryEntry& entry){
    vfx::Json op = vfx::Json::object();
    switch (entry.kind){
        case VfxLibraryKind::Starter:
            op["op"] = "use";
            op["starter"] = entry.id;
            break;
        case VfxLibraryKind::Kit:
            op["op"] = "use";
            op["kit"] = entry.id;
            break;
        case VfxLibraryKind::LayerPreset:
            op["op"] = "add_layer";
            op["preset"] = entry.id;
            break;
        case VfxLibraryKind::SurfaceStyle:
            op["op"] = "apply_style";
            op["style"] = entry.id;
            break;
        case VfxLibraryKind::Gradient:
            op["op"] = "set_gradient";
            op["id"] = entry.id.substr(entry.id.find('/') == std::string::npos ? 0 : entry.id.find('/') + 1);
            op["preset"] = entry.id;
            break;
        case VfxLibraryKind::ColorScheme:
            op["op"] = "apply_color_scheme";
            op["scheme"] = entry.id;
            break;
    }
    return op;
}

// ---------------------------------------------------------------- save, delete

VfxLibraryWriteResult VfxLibrary::save(const vfx::VfxDocument& doc, const VfxLibrarySaveRequest& r){
    VfxLibraryWriteResult result;
    if (r.kind != VfxLibraryKind::Starter && r.kind != VfxLibraryKind::Kit && r.kind != VfxLibraryKind::LayerPreset){
        result.error = std::string("Save To Library saves a Starter, a Kit or a Layer Preset, not a ") + vfxLibraryKindLabel(r.kind) + ".";
        return result;
    }
    if (r.scope == VfxLibraryScope::BuiltIn){
        result.error = "Built-in items are part of the editor: save to the project or user library.";
        return result;
    }
    const fs::path dir = scopeDir(r.scope, r.kind);
    if (dir.empty()){
        result.error = r.scope == VfxLibraryScope::Project ? "No project is open: save to the user library, or open a project."
                                                           : "The user library folder is not set.";
        return result;
    }
    if (!vfxLibSlugOk(r.slug)){
        result.error = "\"" + r.slug + "\" is not an id: use 1 to 64 of a-z, 0-9, _ and -.";
        return result;
    }
    if (r.nameEn.empty()){
        result.error = "The item needs an English name.";
        return result;
    }
    const fs::path file = dir / (r.slug + vfxLibraryKindExtension(r.kind));
    std::error_code ec;
    if (!r.overwrite && fs::exists(file, ec)){
        result.error = std::string("The ") + vfxLibraryScopeName(r.scope) + " library already has \"" + r.slug +
                       "\": pick another id, or overwrite it.";
        return result;
    }
    result.id = std::string(vfxLibraryScopeName(r.scope)) + "/" + r.slug;
    const vfx::Json info = vfxLibInfoJson(result.id, r);

    std::string content;
    if (r.kind == VfxLibraryKind::Starter){
        vfx::VfxDocument copy = doc;
        copy.guid.clear();
        copy.fromStarter.clear();
        copy.hasLibrary = true;
        copy.library = vfx::LibraryInfo();
        copy.library.id = result.id;
        copy.library.nameEn = r.nameEn;
        copy.library.nameJa = r.nameJa;
        copy.library.tags = r.tags;
        copy.library.synonyms = r.synonyms;
        copy.library.provenance = info["provenance"];
        content = vfx::VfxCodec::write(copy);
    }else{
        if (r.layers.empty() || (r.kind == VfxLibraryKind::LayerPreset && r.layers.size() != 1)){
            result.error = r.kind == VfxLibraryKind::LayerPreset ? "A Layer Preset is one layer: select exactly one."
                                                                 : "A Kit needs at least one layer: select its layers.";
            return result;
        }
        std::vector<const vfx::Layer*> layers;
        for (const std::string& id : r.layers){
            const vfx::Layer* layer = doc.layers.find(id);
            if (!layer){
                result.error = "The effect has no layer \"" + id + "\".";
                return result;
            }
            if (!layer->known()){
                result.error = "The layer \"" + id + "\" is of a type this build does not know: it cannot be saved.";
                return result;
            }
            layers.push_back(layer);
        }
        std::vector<std::string> paths, roles, markers;
        for (const vfx::Layer* layer : layers) vfxLibLayerRefs(*layer, paths, roles, markers);

        if (r.kind == VfxLibraryKind::LayerPreset){
            vfx::Json layerJson = vfx::VfxCodec::layerToJson(*layers[0]);
            layerJson.erase("name");
            layerJson.erase("order");
            if (!layers[0]->start.attached()) layerJson.erase("start");
            if (layerJson.contains("placement")){
                layerJson["placement"].erase("path");
                if (layerJson["placement"].empty()) layerJson.erase("placement");
            }
            vfx::Json root = vfx::Json::object();
            root["format"] = vfxLibraryKindFormat(r.kind);
            root["version"] = VFX_LIB_FORMAT_VERSION;
            root["library"] = info;
            root["layer"] = std::move(layerJson);
            vfx::Json gradients = vfx::Json::object();
            for (const std::string& role : roles){
                if (const Gradient* g = doc.gradients.find(role)) gradients[role] = curvejson::gradientToJson(*g);
            }
            if (!gradients.empty()) root["gradients"] = std::move(gradients);
            content = vfx::VfxCodec::canonicalText(root) + "\n";
        }else{
            vfx::VfxDocument kit;
            kit.seed = doc.seed;
            float end = 0.0f;
            for (const vfx::Layer* layer : layers){
                kit.layers.set(layer->id, *layer);
                end = std::max(end, vfx::layerEnd(doc, *layer));
            }
            kit.duration = std::max(0.1f, std::min(end, doc.duration));
            for (const std::string& m : markers){
                if (const vfx::Marker* marker = doc.markers.find(m)) kit.markers.set(m, *marker);
            }
            for (const std::string& p : paths){
                if (const vfx::Path* path = doc.paths.find(p)) kit.paths.set(p, *path);
            }
            for (const std::string& role : roles){
                if (const Gradient* g = doc.gradients.find(role)) kit.gradients.set(role, *g);
            }
            for (const auto& e : doc.exposed){
                bool inside = e.value.type == vfx::ExposedType::Gradient ? kit.gradients.contains(e.value.role) : !e.value.targets.empty();
                for (const vfx::ExposedTarget& t : e.value.targets){
                    if (!kit.layers.contains(t.layer)) inside = false;
                }
                if (inside && e.value.unknownType.empty()) kit.exposed.set(e.id, e.value);
            }
            kit.hasLibrary = true;
            kit.library.id = result.id;
            kit.library.nameEn = r.nameEn;
            kit.library.nameJa = r.nameJa;
            kit.library.tags = r.tags;
            kit.library.synonyms = r.synonyms;
            kit.library.provenance = info["provenance"];
            vfx::Json slots = vfx::Json::object();
            if (!markers.empty() && kit.markers.contains(markers[0])) slots["marker"] = markers[0];
            if (!paths.empty() && kit.paths.contains(paths[0])) slots["path"] = paths[0];
            if (!roles.empty() && kit.gradients.contains(roles[0])) slots["role"] = roles[0];
            if (!slots.empty()) kit.library.unknown["slots"] = std::move(slots);
            content = vfx::VfxCodec::write(kit);
        }
    }
    result.writes.push_back({file, std::move(content), false});
    result.ok = true;
    return result;
}

VfxLibraryWriteResult VfxLibrary::deleteToTrash(VfxLibraryKind kind, std::string_view id, int64_t unixSeconds){
    VfxLibraryWriteResult result;
    VfxLookupError lookup;
    const VfxLibraryEntry* e = find(kind, id, &lookup);
    if (!e){
        result.error = lookup.message + (lookup.nearest.empty() ? std::string() : " Did you mean \"" + lookup.nearest + "\"?");
        return result;
    }
    if (e->scope == VfxLibraryScope::BuiltIn){
        result.error = "\"" + e->id + "\" is built in: built-ins cannot be deleted (save a copy to the project or user library to own one).";
        return result;
    }
    const fs::path trash = scopeRoot(e->scope) / VFX_LIB_TRASH / std::to_string((long long)unixSeconds) /
                           vfxLibraryKindFolder(kind) / e->file.lexically_relative(scopeDir(e->scope, kind));
    result.id = e->id;
    result.writes.push_back({trash, e->text, false});
    result.writes.push_back({e->file, std::string(), true});
    result.ok = true;
    return result;
}

// ---------------------------------------------------------------- free functions

vfx::VfxDocument documentFromStarter(const vfx::VfxDocument& starter){
    vfx::VfxDocument doc = starter;
    doc.fromStarter = starter.hasLibrary ? starter.library.id : std::string();
    doc.hasLibrary = false;
    doc.library = vfx::LibraryInfo();
    doc.guid.clear();
    return doc;
}

std::string vfxDeniedTerm(std::string_view text){
    std::string term;
    if (titlelibrary::containsDeniedTerm(text, &term)) return term;
    const std::string words = vfxLibWords(text);
    const std::string lower = vfxLibLower(text);
    for (const std::string& t : vfxLibDeniedTerms()){
        if (vfxLibAscii(t) ? words.find(vfxLibWords(t)) != std::string::npos : lower.find(t) != std::string::npos) return t;
    }
    return std::string();
}

std::vector<std::string> vfxEntryDeniedTerms(const VfxLibraryEntry& entry){
    std::vector<std::string> hits;
    const auto check = [&hits](const std::string& where, const std::string& text){
        const std::string term = vfxDeniedTerm(text);
        if (!term.empty()) hits.push_back(where + ": " + term);
    };
    check("id", entry.id);
    check("name.en", entry.nameEn);
    check("name.ja", entry.nameJa);
    for (size_t i = 0; i < entry.tags.size(); i++) check("tags[" + std::to_string(i) + "]", entry.tags[i]);
    for (size_t i = 0; i < entry.synonyms.size(); i++) check("synonyms[" + std::to_string(i) + "]", entry.synonyms[i]);
    return hits;
}

bool vfxBuiltinResource(std::string_view resourcePath, std::string& bytes){
    if (!vfx::isBuiltinResourcePath(resourcePath)) return false;
    // "vfx/patterns/clouds.png" is editor/resources/vfx/patterns/clouds.png, embedded as "patterns/clouds.png"
    const std::string_view embedded = resourcePath.substr(std::string_view("vfx/").size());
    for (const VfxLibraryEmbeddedFile* f = vfx_library_embedded_files; f->path; f++){
        if (embedded == f->path){
            bytes.assign(reinterpret_cast<const char*>(f->data), f->size);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- prefs

bool VfxLibraryPrefs::isFavorite(VfxLibraryKind kind, const std::string& id) const{
    const std::string key = std::string(vfxLibraryKindName(kind)) + ":" + id;
    return std::find(favorites.begin(), favorites.end(), key) != favorites.end();
}

void VfxLibraryPrefs::setFavorite(VfxLibraryKind kind, const std::string& id, bool favorite){
    const std::string key = std::string(vfxLibraryKindName(kind)) + ":" + id;
    const auto it = std::find(favorites.begin(), favorites.end(), key);
    if (favorite && it == favorites.end()) favorites.push_back(key);
    else if (!favorite && it != favorites.end()) favorites.erase(it);
}

std::vector<std::string> VfxLibraryPrefs::favoritesOf(VfxLibraryKind kind) const{
    const std::string prefix = std::string(vfxLibraryKindName(kind)) + ":";
    std::vector<std::string> ids;
    for (const std::string& f : favorites){
        if (f.compare(0, prefix.size(), prefix) == 0) ids.push_back(f.substr(prefix.size()));
    }
    return ids;
}

void VfxLibraryPrefs::recordUse(VfxLibraryKind kind, const std::string& id){
    std::vector<std::string>& list = recents[vfxLibraryKindName(kind)];
    list.erase(std::remove(list.begin(), list.end(), id), list.end());
    list.insert(list.begin(), id);
    if (list.size() > VFX_LIBRARY_RECENTS) list.resize(VFX_LIBRARY_RECENTS);
}

const std::vector<std::string>& VfxLibraryPrefs::recentsOf(VfxLibraryKind kind) const{
    static const std::vector<std::string> none;
    const auto it = recents.find(vfxLibraryKindName(kind));
    return it != recents.end() ? it->second : none;
}

vfx::Json VfxLibraryPrefs::toJson() const{
    vfx::Json j = vfx::Json::object();
    j["favorites"] = favorites;
    vfx::Json r = vfx::Json::object();
    for (const auto& [kind, ids] : recents) r[kind] = ids;
    j["recents"] = std::move(r);
    return j;
}

VfxLibraryPrefs VfxLibraryPrefs::fromJson(const vfx::Json& json){
    VfxLibraryPrefs p;
    if (!json.is_object()) return p;
    if (json.contains("favorites")) vfxLibStrings(json["favorites"], p.favorites);
    if (json.contains("recents") && json["recents"].is_object()){
        for (auto it = json["recents"].begin(); it != json["recents"].end(); ++it){
            std::vector<std::string> ids;
            vfxLibStrings(*it, ids);
            if (ids.size() > VFX_LIBRARY_RECENTS) ids.resize(VFX_LIBRARY_RECENTS);
            p.recents[it.key()] = std::move(ids);
        }
    }
    return p;
}

bool writeVfxLibraryFiles(Project* project, VfxLibraryScope scope, const std::vector<VfxLibraryWrite>& writes, const std::string& stepName,
                          std::string& error){
    const bool removes = std::any_of(writes.begin(), writes.end(), [](const VfxLibraryWrite& w){ return w.remove; });
    if (project && scope == VfxLibraryScope::Project && !removes){
        std::vector<WriteFilesCmd::Item> items;
        for (const VfxLibraryWrite& w : writes) items.push_back({w.path, w.content});
        return ProjectFileWrites::writeUndoable(project, std::move(items), error, nullptr, nullptr, {}, false, stepName);
    }
    for (const VfxLibraryWrite& w : writes){
        if (w.remove){
            std::error_code ec;
            fs::remove(w.path, ec);
            if (ec){
                error = FileUtils::pathToGenericUtf8(w.path) + ": cannot be removed: " + ec.message();
                return false;
            }
            continue;
        }
        const io::WriteResult written = io::writeFileAtomic(w.path, w.content);
        if (!written.ok()){
            error = FileUtils::pathToGenericUtf8(w.path) + ": cannot be written: " + io::describeWriteError(written);
            return false;
        }
    }
    return true;
}

}  // namespace jasperengine::editor::vfxedit
