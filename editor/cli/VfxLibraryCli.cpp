// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxLibraryCli.h"

#include "CallCommand.h"
#include "asset/AssetTypes.h"
#include "io/AtomicFile.h"
#include "pose/PoseImage.h"
#include "titleart/library/TitleLibraryCliTools.h"
#include "util/FileUtils.h"
#include "vfx/VfxBuiltinResources.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxLibraryVerify.h"
#include "vfx/VfxPreviewMath.h"
#include "vfx/VfxReport.h"
#include "vfx/VfxTiming.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    constexpr int VFX_CLI_OK = 0;
    constexpr int VFX_CLI_FINDINGS = 1;
    constexpr int VFX_CLI_USAGE = 2;

    struct VfxCliArgs {
        std::map<std::string, std::string> values;
        std::set<std::string> flags;
        std::string error;
    };

    VfxCliArgs vfxCliParse(int argc, char** argv, const std::set<std::string>& withValue, const std::set<std::string>& flags) {
        VfxCliArgs out;
        for (int i = 0; i < argc; i++) {
            const std::string a = argv[i];
            if (withValue.count(a)) {
                if (i + 1 >= argc) {
                    out.error = a + " takes a value";
                    return out;
                }
                out.values[a] = argv[++i];
            } else if (flags.count(a)) {
                out.flags.insert(a);
            } else {
                out.error = "unknown argument " + a;
                return out;
            }
        }
        return out;
    }

    bool vfxCliGlob(const std::string& glob, const std::string& text) {
        std::string re;
        for (const char c : glob) {
            if (c == '*') re += ".*";
            else if (c == '?') re += '.';
            else if (std::string("\\^$.|+()[]{}").find(c) != std::string::npos) re += std::string("\\") + c;
            else re += c;
        }
        return std::regex_match(text, std::regex(re));
    }

    // a comma-separated list of globs over the id and the thumbnail stem; empty: everything
    bool vfxCliWanted(const std::string& only, const vfxedit::VfxLibraryEntry& entry) {
        if (only.empty()) return true;
        const std::string stem = vfxedit::vfxThumbnailStem(entry);
        for (size_t from = 0; from < only.size();) {
            const size_t comma = only.find(',', from);
            const std::string glob = only.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
            if (!glob.empty() && (vfxCliGlob(glob, entry.id) || vfxCliGlob(glob, stem))) return true;
            from = comma == std::string::npos ? only.size() : comma + 1;
        }
        return false;
    }

    bool vfxCliWrite(const fs::path& path, const std::string& bytes, std::string& error) {
        const io::WriteResult written = io::writeFileAtomic(path, bytes);
        if (written.ok()) return true;
        error = path.string() + ": cannot be written: " + io::describeWriteError(written);
        return false;
    }

    // a project the one-shot headless editor opens, holding the documents to render
    bool vfxCliScratch(const fs::path& dir, std::string& error) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir / "assets" / "items", ec);
        fs::create_directories(dir / "scripts", ec);
        return vfxCliWrite(dir / "project.yaml", "name: Visual Effects Library Scratch\nassetsDir: assets\nluaDir: scripts\nscenes: []\n", error);
    }

    // the headless editor `runCalls` starts inherits it: shaders compiled once survive the run
    void vfxCliShaderCache() {
#if !defined(_WIN32)
        const std::string mesaCache =
            titlelibrary::mesaShaderCacheDir(std::getenv("MESA_SHADER_CACHE_DIR"), std::getenv("XDG_CACHE_HOME"), std::getenv("HOME"));
        if (!mesaCache.empty()) setenv("MESA_SHADER_CACHE_DIR", mesaCache.c_str(), 0);
#endif
    }

    using VfxCliCall = std::pair<std::string, nlohmann::json>;

    struct VfxCliItem {
        const vfxedit::VfxLibraryEntry* entry = nullptr;
        std::string document;       // assets-relative .vfx in the scratch project
        std::string name;           // the rendered filmstrip's name
        std::string recipe;
        std::string background;     // the preview's background (the document's, sky and plates: dark)
        double busiest = 0.0;       // the still's time (renderVfxStill's busiest)
        std::vector<double> hover;  // the strip's times: the middle of each eighth of the run
        std::vector<VfxCliCall> titles;     // edit_title calls that make its Lettering's titles first
    };

    // the built-in entries with pre-rendered thumbnails that `only` selects
    std::vector<const vfxedit::VfxLibraryEntry*> vfxCliThumbnailEntries(vfxedit::VfxLibrary& library, const std::string& only) {
        std::vector<const vfxedit::VfxLibraryEntry*> out;
        for (const vfxedit::VfxLibraryKind kind : vfxedit::VFX_LIBRARY_KINDS) {
            if (!vfxedit::vfxHasPrerenderedThumbnail(kind)) continue;
            for (const vfxedit::VfxLibraryEntry& entry : library.entries(kind)) {
                if (entry.scope == vfxedit::VfxLibraryScope::BuiltIn && vfxCliWanted(only, entry)) out.push_back(&entry);
            }
        }
        return out;
    }

    // the built-in images (patterns, sprites) `doc` names, with their .meta, into the scratch
    // project, as a committed edit writes them into a real one (missingBuiltinWriteItems): the
    // documents here are written as files, so nothing else puts them there, and an effect's
    // pattern the project lacks never loads
    bool vfxCliWriteBuiltins(const fs::path& scratch, const vfx::VfxDocument& doc, std::string& error) {
        for (const std::string& path : vfxedit::collectBuiltinResources(doc)) {
            const fs::path target = scratch / "assets" / FileUtils::pathFromUtf8(path);
            std::error_code ec;
            if (fs::exists(target, ec)) continue;
            std::string bytes;
            if (!vfxedit::vfxBuiltinResource(path, bytes)) continue;
            if (!vfxCliWrite(target, bytes, error) || !vfxCliWrite(AssetTypes::metaPathFor(target), vfxedit::builtinResourceMeta(path), error))
                return false;
        }
        return true;
    }

    // R17: a Lettering layer a library entry holds as text and a template, without its title yet,
    // gets a title made from them in the scratch project first (the Designer makes it when the entry
    // is used); without it the layer draws nothing
    void vfxCliTitles(vfx::VfxDocument& doc, const std::string& name, std::vector<VfxCliCall>& calls) {
        for (auto& e : doc.layers) {
            vfx::Layer& layer = e.value;
            if (!layer.known() || layer.type != vfx::LayerType::Lettering || !vfx::tokenOf(layer, "title").empty()) continue;
            const std::string text = vfx::tokenOf(layer, "text");
            std::string templateRef = vfx::tokenOf(layer, "template");
            if (text.empty() || templateRef.empty()) continue;
            if (templateRef.find('/') == std::string::npos) templateRef = "sfx/" + templateRef;
            const std::string title = "items/" + name + "." + e.id + ".titleart";
            vfx::setValue(layer, "title", vfx::tokenValue(title));
            if (vfx::tokenOf(layer, "animation").empty()) vfx::setValue(layer, "animation", vfx::tokenValue("SFX"));
            const bool ascii = std::all_of(text.begin(), text.end(), [](char c) { return (unsigned char)c < 0x80; });
            calls.push_back({"edit_title", nlohmann::json{{"path", "assets/" + title},
                                                          {"create", nlohmann::json{{"template", templateRef}, {"text", text},
                                                                                    {"language", ascii ? "en" : "ja"}, {"overwrite", true}}}}});
        }
    }

    // the still's time and the strip's, as the editor's own thumbnails take them (VfxThumbnails)
    bool vfxCliTimes(const vfx::VfxDocument& doc, VfxCliItem& item, std::string& error) {
        vfxedit::VfxPreviewRequest request;
        request.hasDocument = true;
        request.document = doc;
        request.frames = 0;
        vfxedit::VfxRunInputs inputs;
        if (!vfxedit::buildVfxRunInputs(nullptr, request, inputs, error)) return false;
        const double run = vfxedit::vfxRunEnd(vfxedit::VfxTimingTable::compute(inputs.document, inputs.resolve));
        inputs.sampleEnd = run;
        const vfxedit::VfxEstimates estimates = vfxedit::estimateVfx(inputs);
        std::vector<vfxedit::VfxBusySample> samples;
        for (const vfxedit::VfxSample& sample : estimates.samples) samples.push_back({sample.t, sample.liveLayers, sample.particles});
        item.busiest = vfxedit::vfxBusiestTime(samples);
        item.hover.clear();
        for (int k = 0; k < vfxedit::VFX_THUMBNAIL_HOVER_FRAMES; k++)
            item.hover.push_back(std::max(0.0, run) * ((double)k + 0.5) / (double)vfxedit::VFX_THUMBNAIL_HOVER_FRAMES);
        return true;
    }

    // an effect of screen layers alone (a flash, lines, a shake) has nothing in the world to look at:
    // the preview's dummy stands in it, so a flash lights something and a shake visibly moves
    bool vfxCliWorldless(const vfx::VfxDocument& doc) {
        for (const auto& e : doc.layers) {
            const vfx::Layer& layer = e.value;
            if (!layer.known() || !layer.enabled) continue;
            if (layer.type != vfx::LayerType::Screen && layer.type != vfx::LayerType::Overlay && layer.type != vfx::LayerType::Lettering) return false;
        }
        return true;
    }

    // an effect that draws only overlays in a dark ink (manga lines, screentone) vanishes on the dark
    // background: it shows on the light one, as the manga Starters choose
    bool vfxCliInkOnly(const vfx::VfxDocument& doc) {
        bool ink = false;
        for (const auto& e : doc.layers) {
            const vfx::Layer& layer = e.value;
            if (!layer.known() || !layer.enabled || layer.type == vfx::LayerType::Screen) continue;
            if (layer.type != vfx::LayerType::Overlay) return false;
            const Vector4 c = vfx::colorOf(layer, "color");
            if (0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z > 0.3f) return false;
            ink = true;
        }
        return ink;
    }

    // How a library entry is shown, the same for its thumbnail and for verify's render of it: the
    // document's background (sky and plates: dark), the light one for dark ink alone, and the
    // preview's dummy in front of screen layers alone
    void vfxCliShowAs(vfx::VfxDocument& doc, VfxCliItem& item) {
        const std::string& background = doc.preview.background;
        item.background = background == "light" || background == "checker" ? background : std::string("dark");
        if (item.background == "dark" && vfxCliInkOnly(doc)) item.background = "light";
        if (vfxCliWorldless(doc)) doc.preview.figure = true;
    }

    // Writes each entry's document into the scratch project, shown as vfxCliShowAs sets it, its
    // titles made first; the items that wrote. `thumbnails`: with the times of the still and the strip
    std::vector<VfxCliItem> vfxCliPlan(vfxedit::VfxLibrary& library, const std::vector<const vfxedit::VfxLibraryEntry*>& entries,
                                       const fs::path& scratch, bool thumbnails, std::vector<std::string>& failures) {
        std::vector<VfxCliItem> items;
        for (const vfxedit::VfxLibraryEntry* entry : entries) {
            vfx::VfxDocument doc;
            std::string error;
            if (!vfxedit::vfxLibraryEntryDocument(*entry, library, doc, error)) {
                failures.push_back(entry->id + ": " + error);
                continue;
            }
            VfxCliItem item;
            item.entry = entry;
            item.name = "t" + std::to_string(items.size());
            item.document = "items/" + item.name + vfx::kVfxExtension;
            item.recipe = vfxedit::vfxThumbnailRecipe(*entry, library);
            vfxCliShowAs(doc, item);
            vfxCliTitles(doc, item.name, item.titles);
            if (thumbnails && !vfxCliTimes(doc, item, error)) {
                failures.push_back(entry->id + ": " + error);
                continue;
            }
            if (!vfxCliWrite(scratch / "assets" / item.document, vfx::VfxCodec::write(doc), error) ||
                    !vfxCliWriteBuiltins(scratch, doc, error)) {
                failures.push_back(entry->id + ": " + error);
                continue;
            }
            items.push_back(std::move(item));
        }
        return items;
    }

    // The cells of a one-row filmstrip preview_vfx saved, left to right: `count` cells side by side
    // over their label strips (PoseSheetLayout); false when the image is not such a strip
    bool vfxCliCells(const PoseImage& sheet, int count, std::vector<PoseImage>& cells) {
        cells.clear();
        const int height = sheet.getHeight() - PoseSheetLayout::LABEL_HEIGHT;
        const int width = (sheet.getWidth() - (count - 1) * PoseSheetLayout::SEPARATOR) / std::max(1, count);
        if (count <= 0 || width <= 0 || height <= 0 || width * count + (count - 1) * PoseSheetLayout::SEPARATOR != sheet.getWidth()) return false;
        PoseSheetLayout layout;
        layout.columns = count;
        layout.cellWidth = width;
        layout.cellHeight = height;
        for (int c = 0; c < count; c++) cells.push_back(sheet.crop(layout.cellX(c), layout.cellY(0), width, height));
        return true;
    }

    // the calls of each item (its titles, then `render`), and where each item's render call is
    std::vector<VfxCliCall> vfxCliCalls(const std::vector<VfxCliItem>& items, const std::function<nlohmann::json(const VfxCliItem&)>& render,
                                        std::vector<size_t>& at) {
        std::vector<VfxCliCall> calls;
        at.clear();
        for (const VfxCliItem& item : items) {
            calls.insert(calls.end(), item.titles.begin(), item.titles.end());
            at.push_back(calls.size());
            calls.push_back({"preview_vfx", render(item)});
        }
        return calls;
    }

    int vfxCliBakeThumbnails(int argc, char** argv, const char* executable) {
        const VfxCliArgs a = vfxCliParse(argc, argv, {"--only", "--out", "--scratch"}, {"--check"});
        if (!a.error.empty()) {
            std::cerr << "vfx-library bake-thumbnails: " << a.error << "\n";
            return VFX_CLI_USAGE;
        }
        const fs::path out = a.values.count("--out") ? fs::path(a.values.at("--out")) : fs::path(vfxedit::VFX_THUMBNAILS_SOURCE_DIR);
        const std::string only = a.values.count("--only") ? a.values.at("--only") : std::string();
        vfxedit::VfxLibrary library;
        const std::vector<const vfxedit::VfxLibraryEntry*> entries = vfxCliThumbnailEntries(library, only);
        if (entries.empty()) {
            std::cerr << "vfx-library bake-thumbnails: no built-in Starter, Kit or Layer Preset matches \"" << only << "\"\n";
            return VFX_CLI_USAGE;
        }
        if (a.flags.count("--check")) {
            int stale = 0;
            for (const vfxedit::VfxLibraryEntry* entry : entries) {
                const std::string recipe = vfxedit::vfxThumbnailRecipe(*entry, library);
                for (const std::string& file : {vfxedit::vfxThumbnailFileName(*entry), vfxedit::vfxThumbnailHoverFileName(*entry)}) {
                    const std::string have = vfxedit::vfxReadThumbnailRecipe(out / file);
                    if (have.empty()) std::cout << "missing " << entry->id << ": " << (out / file).string() << "\n";
                    else if (have != recipe) std::cout << "stale " << entry->id << ": " << (out / file).string() << "\n";
                    if (have != recipe) stale++;
                }
            }
            std::cout << "vfx-library bake-thumbnails --check: " << entries.size() * 2 << " thumbnails, " << stale << " stale or missing\n";
            return stale ? VFX_CLI_FINDINGS : VFX_CLI_OK;
        }

        const fs::path scratch = a.values.count("--scratch") ? fs::path(a.values.at("--scratch")) : fs::temp_directory_path() / "vfx-thumbnails";
        std::string error;
        if (!vfxCliScratch(scratch, error)) {
            std::cerr << "vfx-library bake-thumbnails: " << error << "\n";
            return VFX_CLI_USAGE;
        }
        std::vector<std::string> failures;
        const std::vector<VfxCliItem> items = vfxCliPlan(library, entries, scratch, true, failures);
        // R59: a thumbnail is a preview (renderVfxStill's renderer, screen layers on), not a bake: the
        // busiest time, then the strip's eight, in one filmstrip
        std::vector<size_t> at;
        const std::vector<VfxCliCall> calls = vfxCliCalls(items, [](const VfxCliItem& item) {
            nlohmann::json times = nlohmann::json::array({item.busiest});
            for (double t : item.hover) times.push_back(t);
            return nlohmann::json{{"path", "assets/" + item.document}, {"times", times}, {"background", item.background}, {"platform", "desktop"},
                                  {"save_path", "assets/renders/" + item.name + ".png"}, {"timeout_seconds", 600}};
        }, at);
        vfxCliShaderCache();
        const auto start = std::chrono::steady_clock::now();
        std::vector<cli::CallResult> results;
        if (!calls.empty()) cli::CallCommand::runCalls(scratch.string(), calls, true, results, executable);
        int written = 0;
        size_t bytes = 0;
        for (size_t i = 0; i < items.size(); i++) {
            const VfxCliItem& item = items[i];
            const std::string answer = at[i] < results.size() ? results[at[i]].text : std::string("nothing");
            PoseImage sheet;
            std::vector<PoseImage> cells;
            std::string why;
            // a FAIL verdict is the checks' business (vfx-library verify); the filmstrip is saved before it
            if (!PoseImage::readPng((scratch / "assets" / "renders" / (item.name + ".png")).string(), sheet))
                why = "no render (the headless editor answered: " + answer + ")";
            else if (!vfxCliCells(sheet, (int)item.hover.size() + 1, cells))
                why = "the filmstrip is not one row of " + std::to_string(item.hover.size() + 1) + " cells";
            PoseImage still, strip;
            if (why.empty()) {
                const PoseImage busiest = cells.front();
                cells.erase(cells.begin());
                // where the effect drew, measured on black and white without the Look (the shown cells
                // have its vignette and grain): the union over the frames
                int drawn[4] = {1 << 30, 1 << 30, -1, -1};
                const nlohmann::json& report = at[i] < results.size() ? results[at[i]].structured : nlohmann::json();
                if (report.is_object() && report.contains("frame_stats")) {
                    for (const nlohmann::json& frame : report["frame_stats"]) {
                        const nlohmann::json& box = frame.contains("drawn_box") ? frame["drawn_box"] : nlohmann::json();
                        if (!box.is_array() || box.size() != 4) continue;
                        drawn[0] = std::min(drawn[0], box[0].get<int>());
                        drawn[1] = std::min(drawn[1], box[1].get<int>());
                        drawn[2] = std::max(drawn[2], box[2].get<int>());
                        drawn[3] = std::max(drawn[3], box[3].get<int>());
                    }
                }
                // a 16:9 cell: the effect has screen layers (vfxCellSize), whose whole view is the effect
                vfxedit::vfxThumbnailImages(busiest, cells, busiest.getWidth() != busiest.getHeight(), still, strip, why, drawn[2] >= 0 ? drawn : nullptr);
            }
            std::string stillPng, stripPng;
            if (why.empty() && (!vfxedit::vfxEncodePngWithText(still, vfxedit::VFX_THUMBNAIL_TEXT_KEY, item.recipe, stillPng) ||
                                !vfxedit::vfxEncodePngWithText(strip, vfxedit::VFX_THUMBNAIL_TEXT_KEY, item.recipe, stripPng)))
                why = "the thumbnail does not encode";
            if (why.empty() && (!vfxCliWrite(out / vfxedit::vfxThumbnailFileName(*item.entry), stillPng, why) ||
                                !vfxCliWrite(out / vfxedit::vfxThumbnailHoverFileName(*item.entry), stripPng, why)))
                why = "cannot write: " + why;
            if (!why.empty()) {
                failures.push_back(item.entry->id + ": " + why);
                continue;
            }
            bytes += stillPng.size() + stripPng.size();
            written++;
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        for (const std::string& f : failures) std::cout << "failed " << f << "\n";
        std::cout << "vfx-library bake-thumbnails: " << written << " written (" << bytes << " bytes, " << seconds << " s), " << failures.size()
                  << " failed, into " << out.string() << "\n";
        return failures.empty() ? VFX_CLI_OK : VFX_CLI_FINDINGS;
    }

    int vfxCliVerify(int argc, char** argv, const char* executable) {
        const VfxCliArgs a = vfxCliParse(argc, argv, {"--thumbnails", "--platform", "--scratch"}, {"--no-thumbnails", "--pixels"});
        if (!a.error.empty() || (a.flags.count("--no-thumbnails") && a.values.count("--thumbnails"))) {
            std::cerr << "vfx-library verify: " << (a.error.empty() ? std::string("--thumbnails and --no-thumbnails exclude each other") : a.error) << "\n";
            return VFX_CLI_USAGE;
        }
        vfxedit::VfxLibraryVerifyOptions options;
        options.platform = a.values.count("--platform") ? a.values.at("--platform") : std::string("desktop");
        options.thumbnails = !a.flags.count("--no-thumbnails");
        options.thumbnailsDir = a.values.count("--thumbnails") ? fs::path(a.values.at("--thumbnails")) : fs::path(vfxedit::VFX_THUMBNAILS_SOURCE_DIR);
        vfxedit::VfxLibrary library;
        std::vector<vfxedit::VfxLibraryFinding> findings = vfxedit::verifyVfxLibrary(library, options);

        size_t rendered = 0;
        if (a.flags.count("--pixels")) {
            // AC33's pixel half: each entry's filmstrip and its pixel checks at default thresholds
            const fs::path scratch = a.values.count("--scratch") ? fs::path(a.values.at("--scratch")) : fs::temp_directory_path() / "vfx-verify";
            std::string error;
            if (!vfxCliScratch(scratch, error)) {
                std::cerr << "vfx-library verify: " << error << "\n";
                return VFX_CLI_USAGE;
            }
            std::vector<const vfxedit::VfxLibraryEntry*> entries;
            for (const vfxedit::VfxLibraryKind kind : vfxedit::VFX_LIBRARY_KINDS) {
                if (kind == vfxedit::VfxLibraryKind::ColorScheme) continue;
                for (const vfxedit::VfxLibraryEntry& entry : library.entries(kind)) {
                    if (entry.scope == vfxedit::VfxLibraryScope::BuiltIn) entries.push_back(&entry);
                }
            }
            std::vector<std::string> failures;
            const std::vector<VfxCliItem> items = vfxCliPlan(library, entries, scratch, false, failures);
            for (const std::string& f : failures) findings.push_back({f.substr(0, f.find(": ")), "invalid", f});
            std::vector<size_t> at;
            const std::string platform = options.platform;
            const std::vector<VfxCliCall> calls = vfxCliCalls(items, [&platform](const VfxCliItem& item) {
                return nlohmann::json{{"path", "assets/" + item.document}, {"frames", 6}, {"background", item.background}, {"platform", platform},
                                      {"timeout_seconds", 600}};
            }, at);
            vfxCliShaderCache();
            std::vector<cli::CallResult> results;
            if (!calls.empty()) cli::CallCommand::runCalls(scratch.string(), calls, true, results, executable);
            for (size_t i = 0; i < items.size(); i++) {
                const std::string item = std::string(vfxedit::vfxLibraryKindName(items[i].entry->kind)) + ":" + items[i].entry->id;
                if (at[i] >= results.size()) {
                    findings.push_back({item, "render_failed", "the headless editor did not render it"});
                    continue;
                }
                const nlohmann::json& report = results[at[i]].structured;
                if (!report.is_object() || !report.contains("checks")) {
                    findings.push_back({item, "render_failed", results[at[i]].text});
                    continue;
                }
                rendered++;
                for (const nlohmann::json& check : report["checks"]) {
                    if (check.value("status", "") == "FAIL")
                        findings.push_back({item, "check_failed", check.value("id", "") + " (rendered): " +
                                                                      (check.contains("measured") ? check["measured"].dump() : std::string("FAIL"))});
                }
            }
        }
        for (const vfxedit::VfxLibraryFinding& f : findings) std::cout << f.code << " " << f.item << ": " << f.message << "\n";
        size_t entries = 0;
        for (const vfxedit::VfxLibraryKind kind : vfxedit::VFX_LIBRARY_KINDS) entries += library.entries(kind).size();
        std::cout << "vfx-library verify: " << entries << " entries, " << rendered << " rendered, " << findings.size() << " finding(s)\n";
        return findings.empty() ? VFX_CLI_OK : VFX_CLI_FINDINGS;
    }

    struct VfxCliSubcommand {
        const char* name;
        const char* usage;
        const char* summary;
        int (*run)(int argc, char** argv, const char* exe);
    };

    const VfxCliSubcommand VFX_CLI_SUBCOMMANDS[] = {
        {"bake-thumbnails", "bake-thumbnails [--only <glob>] [--check] [--out <dir>] [--scratch <dir>]",
         "Render every built-in Starter, Kit and Layer Preset's thumbnail and hover strip in a headless editor (GPU); --check compares recipes only",
         vfxCliBakeThumbnails},
        {"verify", "verify [--thumbnails <dir> | --no-thumbnails] [--pixels] [--platform <p>] [--scratch <dir>]",
         "Every built-in entry: clean read, name, provenance, denied terms, the checks at default thresholds, current thumbnails; --pixels "
         "renders them too (GPU)",
         vfxCliVerify},
    };

    void vfxCliHelp(std::ostream& out, const char* exe) {
        out << "usage: " << exe << " vfx-library <subcommand> [options]\n\nSubcommands:\n";
        for (const VfxCliSubcommand& s : VFX_CLI_SUBCOMMANDS) out << "  " << s.usage << "\n      " << s.summary << "\n";
        out << "\nExit codes: 0 ok, 1 findings, 2 usage or I/O error.\n";
    }

}

int VfxLibraryCli::run(int argc, char** argv, const char* executableName) {
    if (argc < 2 || std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0 || std::strcmp(argv[1], "help") == 0) {
        vfxCliHelp(argc < 2 ? std::cerr : std::cout, executableName);
        return argc < 2 ? VFX_CLI_USAGE : VFX_CLI_OK;
    }
    for (const VfxCliSubcommand& s : VFX_CLI_SUBCOMMANDS) {
        if (std::strcmp(argv[1], s.name) == 0) return s.run(argc - 2, argv + 2, executableName);
    }
    std::cerr << "vfx-library: unknown subcommand `" << argv[1] << "`\n";
    vfxCliHelp(std::cerr, executableName);
    return VFX_CLI_USAGE;
}
