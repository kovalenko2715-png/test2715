// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TitleSfx.h"

#include "TitleLibrary.h"
#include "TitleLibraryApply.h"
#include "TitleLibraryImports.h"
#include "Project.h"
#include "titleart/TitleArtDocument.h"
#include "titleart/TitleArtIO.h"
#include "titleart/anim/TitleAnimIO.h"
#include "titleart/fonts/FontTables.h"
#include "util/FileUtils.h"
#include "util/Util.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::titlelibrary;
namespace fs = std::filesystem;

namespace {

    // The per-letter scatter's ranges at chaos 1: a tilt of 0.35 rad, a scale of 1 +- 0.25 and a
    // rise of 0.175 em (ported from VFX.LAB js/engine.js, TextFX.draw, MIT, (c) 2026 Spellbound
    // Labs); the draw order there (all outlines, then all fills) is what Title Art's rims already do
    constexpr double SFX_TILT_DEG = 0.35 * 180.0 / 3.14159265358979323846;
    constexpr double SFX_SCALE_RANGE = 0.25;
    constexpr double SFX_RISE_PERCENT = 17.5;

    uint64_t sfxMix(uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    }

    // -1..1 from (seed, letter, channel): a hash per value, so letters never share a stream
    double sfxSigned(uint32_t seed, size_t index, uint32_t channel) {
        const uint64_t h = sfxMix(sfxMix(sfxMix(seed) ^ (uint64_t)index) ^ channel);
        return (double)(h >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0;
    }

    // two decimals: the document stays readable and every platform writes the same text
    double sfxRound(double v) {
        return std::round(v * 100.0) / 100.0;
    }

    std::string sfxStr(const Json& object, const char* key, const std::string& fallback = {}) {
        auto it = object.find(key);
        return it != object.end() && it->is_string() ? it->get<std::string>() : fallback;
    }

    bool sfxReadBytes(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    SfxTitleResult sfxFail(SfxTitleResult r, const std::string& code, const std::string& error) {
        r.ok = false;
        r.code = code;
        r.error = error;
        return r;
    }

    // the file a font reference of a document names: a pack face (TitleArt/Fonts/<pack id>/<file>)
    // in the staged pack, else the project's asset
    fs::path sfxFontFile(const std::string& assetPath) {
        const std::string prefix = std::string(TITLE_FONTS_ASSET_DIR) + "/";
        if (assetPath.rfind(prefix, 0) == 0) {
            const std::string rest = assetPath.substr(prefix.size());
            const size_t slash = rest.find('/');
            if (slash != std::string::npos && findPackFont(rest.substr(0, slash))) {
                return TitleLibrary::packDir() / "fonts" / FileUtils::pathFromUtf8(rest);
            }
        }
        const fs::path assets = TitleLibrary::get().assetsDir();
        return assets.empty() ? fs::path() : assets / FileUtils::pathFromUtf8(assetPath);
    }

    bool sfxLoadMap(const std::string& assetPath, int faceIndex, titlefonts::CharMap& out) {
        if (assetPath.empty()) return false;
        std::string bytes;
        const fs::path file = sfxFontFile(assetPath);
        if (file.empty() || !sfxReadBytes(file, bytes)) return false;
        return out.load(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), faceIndex) && !out.empty();
    }

    // the characters of `text` no face of `layer` renders; `judged` false when none of its faces could be read
    std::vector<uint32_t> sfxUncovered(const Json& layer, const std::string& text, bool& judged) {
        std::vector<titlefonts::CharMap> maps;
        titlefonts::CharMap primary;
        const Json font = layer.contains("font") && layer["font"].is_object() ? layer["font"] : Json::object();
        if (sfxLoadMap(sfxStr(font, "path"), layer.value("face_index", 0), primary)) maps.push_back(primary);
        if (layer.contains("fallback_fonts") && layer["fallback_fonts"].is_array()) {
            for (const Json& f : layer["fallback_fonts"]) {
                titlefonts::CharMap map;
                if (f.is_object() && sfxLoadMap(sfxStr(f, "path"), 0, map)) maps.push_back(map);
            }
        }
        judged = !maps.empty();
        std::vector<uint32_t> missing;
        if (!judged) return missing;
        for (uint32_t c : titlefonts::utf8CodePoints(text)) {
            if (titlefonts::isIgnorableForCoverage(c)) continue;
            bool covered = false;
            for (const titlefonts::CharMap& m : maps) covered = covered || m.covers(c);
            if (!covered && std::find(missing.begin(), missing.end(), c) == missing.end()) missing.push_back(c);
        }
        return missing;
    }

    std::string sfxJoin(const std::vector<uint32_t>& codepoints) {
        std::string out;
        for (uint32_t c : codepoints) titlefonts::appendUtf8(out, c);
        return out;
    }

}

bool titlelibrary::sfxStyleOf(const TitleTemplate& tmpl, SfxStyle& out) {
    auto it = tmpl.meta.find("sfx");
    if (it == tmpl.meta.end() || !it->is_object()) return false;
    const Json& m = *it;
    out = SfxStyle();
    if (m.contains("chaos") && m["chaos"].is_number()) out.chaos = std::clamp(m["chaos"].get<double>(), 0.0, 1.0);
    if (m.contains("seed") && m["seed"].is_number_integer() && m["seed"].get<int64_t>() >= 0) out.seed = (uint32_t)m["seed"].get<int64_t>();
    out.fallbackFont = sfxStr(m, "fallback_font");
    return true;
}

Json titlelibrary::sfxChaosChars(const SfxStyle& style, size_t count) {
    Json chars = Json::object();
    if (style.chaos <= 0.0) return chars;
    for (size_t i = 0; i < count; i++) {
        const double tilt = sfxRound(sfxSigned(style.seed, i, 0) * style.chaos * SFX_TILT_DEG);
        const double scale = sfxRound(1.0 + sfxSigned(style.seed, i, 1) * style.chaos * SFX_SCALE_RANGE);
        const double rise = sfxRound(sfxSigned(style.seed, i, 2) * style.chaos * SFX_RISE_PERCENT);
        chars[std::to_string(i)] = Json{{"offset", Json::array({0, rise})}, {"scale", scale}, {"rotation", tilt}};
    }
    return chars;
}

Json* titlelibrary::sfxTextLayer(titleart::TitleArtDoc& doc) {
    if (!doc.root.contains("exposed") || !doc.root["exposed"].is_array()) return nullptr;
    for (const Json& e : doc.root["exposed"]) {
        if (sfxStr(e, "name") != "text" || !e.contains("targets") || !e["targets"].is_array() || e["targets"].empty()) continue;
        Json* layer = titleart::findLayer(doc.root, sfxStr(e["targets"][0], "layer"));
        if (layer && titleart::layerTypeOf(*layer) == titleart::LayerType::Text) return layer;
    }
    return nullptr;
}

std::vector<WriteFilesCmd::Item> SfxTitleResult::writeItems() const {
    std::vector<WriteFilesCmd::Item> items;
    // the imports first, so a reload of the document finds its fonts (TitleArtDocument::create's order)
    for (const TitleOpFile& f : files) {
        if (f.undoable && !f.remove) items.push_back({f.path, f.content});
    }
    if (ok) items.push_back({path, documentText});
    return items;
}

SfxTitleResult titlelibrary::planSfxTitle(Project* project, const std::string& templateRef, const std::string& text, const std::string& path) {
    SfxTitleResult r;
    if (!project || project->getProjectPath().empty()) return sfxFail(std::move(r), "no_project", "no project is open: open one, then make the title");
    if (!Util::isTitleArtFile(path)) return sfxFail(std::move(r), "bad_path", "'" + path + "' does not end in .titleart: name the new title <name>.titleart");
    const fs::path root = project->getProjectPath().lexically_normal();
    const fs::path given = FileUtils::pathFromUtf8(path);
    r.path = given.is_absolute() ? given.lexically_normal() : (root / given).lexically_normal();
    const fs::path inside = r.path.lexically_relative(root);
    if (inside.empty() || *inside.begin() == "..") return sfxFail(std::move(r), "bad_path", "'" + path + "' is outside the project: give a path under its assets folder");
    std::error_code ec;
    if (fs::exists(r.path, ec)) return sfxFail(std::move(r), "exists", "'" + path + "' exists already: give a new file name");

    registerTitleLibraryOps();
    TitleLibrary& lib = TitleLibrary::get();
    lib.setProject(project->getProjectPath(), project->getAssetsPath());
    LibraryError libraryError;
    const LibraryItemInfo* info = lib.info(LibraryKind::Template, templateRef, &libraryError);
    if (!info) {
        std::string error = libraryError.message.empty() ? "no template '" + templateRef + "'" : libraryError.message;
        if (!libraryError.suggestions.empty()) error += " (closest: " + libraryError.suggestions.front() + ")";
        return sfxFail(std::move(r), "library_item_not_found", error + "; list them with list_title_library {kind: \"templates\", family: \"sfx\"}");
    }
    const std::string ref = info->ref;
    const std::string templateName = info->name.any().empty() ? ref : info->name.any();
    std::shared_ptr<const TitleTemplate> tmpl = lib.templateDoc(ref, &libraryError);
    SfxStyle style;
    if (!tmpl || !sfxStyleOf(*tmpl, style)) {
        return sfxFail(std::move(r), "not_sfx", "'" + ref + "' is not a comic sound-effect template: pick one of list_title_library {kind: \"templates\", family: \"sfx\"}");
    }

    // the template's own text when none is given: its language decides the sample apply_template keeps
    std::string stored;
    {
        titleart::TitleArtDoc copy = tmpl->doc;
        if (const Json* layer = sfxTextLayer(copy)) stored = sfxStr(*layer, "text");
    }
    titleart::NewTitleArtOptions options;
    options.text = text.empty() ? std::string("Title") : text;
    const titleart::TitleArtDoc start = titleart::makeNewTitleArt(options);
    const std::string language = hasJapaneseScript(text.empty() ? stored : text) ? "ja" : "en";
    const Json ops = Json::array({Json{{"op", "apply_template"}, {"template", ref}, {"keep_text", !text.empty()}, {"language", language}}});
    TitleOpsResult applied = TitleArtOps::apply(start, ops);
    if (!applied.ok) return sfxFail(std::move(r), "apply_failed", applied.error());
    r.doc = std::move(applied.doc);
    for (TitleOpFile& f : applied.files) {
        if (f.undoable && !f.remove) r.files.push_back(std::move(f));
    }
    if (applied.details.contains("0") && applied.details["0"].contains("warnings")) {
        for (const Json& w : applied.details["0"]["warnings"]) r.warnings.push_back(w);
    }

    Json* layer = sfxTextLayer(r.doc);
    if (!layer) return sfxFail(std::move(r), "not_sfx", "'" + ref + "' exposes no text layer as `text`: it cannot take a text");
    // apply_template scattered the letters of this text (sfxChaosChars); the faces are what is left
    const std::string finalText = sfxStr(*layer, "text");

    // characters no face of the template renders: the family's Japanese-capable face goes first
    bool judged = false;
    const std::vector<uint32_t> missing = sfxUncovered(*layer, finalText, judged);
    if (judged && !missing.empty() && !style.fallbackFont.empty()) {
        ImportPlan plan;
        plan.projectDir = lib.projectDir();
        plan.assetsDir = lib.assetsDir();
        const std::string fontPath = plan.font(style.fallbackFont);
        for (const Json& w : plan.warnings) r.warnings.push_back(w);
        if (!fontPath.empty()) {
            const Json fallbackRef = Json{{"path", fontPath}, {"guid", ""}};
            Json fallbacks = Json::array({fallbackRef});
            if (layer->contains("fallback_fonts") && (*layer)["fallback_fonts"].is_array()) {
                for (const Json& f : (*layer)["fallback_fonts"]) {
                    if (sfxStr(f, "path") != fontPath) fallbacks.push_back(f);
                }
            }
            (*layer)["fallback_fonts"] = fallbacks;
            for (TitleOpFile& f : plan.files) {
                bool already = false;
                for (const TitleOpFile& g : r.files) already = already || g.path == f.path;
                if (!already) r.files.push_back(std::move(f));
            }
            bool stillJudged = false;
            const std::vector<uint32_t> still = sfxUncovered(*layer, finalText, stillJudged);
            r.fallback = Json{{"font", style.fallbackFont}, {"chars", sfxJoin(missing)}, {"missing", sfxJoin(still)}};
        }
    }

    if (!titleart::isTitleArtGuid(r.doc.guid())) r.doc.root["guid"] = titleart::generateTitleArtGuid();
    titleart::normalizeTitleArt(r.doc, nullptr);
    const titleanim::TitleAnimationSet set = titleart::readAnimationSet(r.doc);
    r.animation = !set.defaultName.empty() ? set.defaultName : (set.animations.empty() ? std::string() : set.animations.front().name);
    r.documentText = titleart::writeTitleArt(r.doc);
    r.undoName = "Create Title Art from Template " + templateName;
    r.ok = true;
    return r;
}

SfxTitleResult titlelibrary::createSfxTitle(Project* project, const std::string& templateRef, const std::string& text, const std::string& path) {
    SfxTitleResult r = planSfxTitle(project, templateRef, text, path);
    if (!r.ok) return r;
    std::string error;
    std::shared_ptr<TitleArtDocument> document = TitleArtDocument::create(project, FileUtils::pathToUtf8(r.path), &r.doc, r.undoName, &error, r.files);
    if (!document) return sfxFail(std::move(r), "write_failed", error.empty() ? std::string("writing the title failed") : error);
    // what the file holds now (create normalizes again; the GUID is the plan's)
    r.doc = document->doc();
    r.documentText = document->text();
    return r;
}

void titlelibrary::sfxTitleFilesWritten(Project* project, const std::vector<fs::path>& paths) {
    bool assets = false;
    for (const fs::path& p : paths) assets = assets || !Util::isTitleArtFile(FileUtils::pathToUtf8(p));
    if (assets && project) project->refreshAssetDatabase(true);
    TitleArtDocument::filesChanged(paths);
    TitleArtDocument::notifyChanged(paths);
}
