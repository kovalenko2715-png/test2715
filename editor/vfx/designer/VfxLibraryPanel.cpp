// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The Visual Effect Designer's Library region (docs/specs/VFX-visual-effects.md R79-R88): tabs
// Starters, Kits, Layer Presets, Color Schemes, Looks and Paths over VfxLibrary, with search,
// Favorites and Recent, a scope filter, rendered tiles that play on hover (pre-rendered for the
// built-ins, through the thumbnail queue otherwise), hover previews that apply to a copy, the
// Variations grid and Save To Library. The decisions are in VfxLibraryPanelLogic (tested alone);
// this file is the ImGui around them. Every edit is one commit of the editor document.

#include "vfx/designer/VfxDesignerParts.h"

#include "vfx/designer/VfxDesignerPrefs.h"
#include "vfx/designer/VfxLibraryPanelLogic.h"
#include "vfx/designer/VfxPanelImage.h"

#include "EditorHost.h"
#include "PostProcessingPresets.h"
#include "Project.h"
#include "Theme.h"
#include "math/CurveJson.h"
#include "vfx/VfxColorScheme.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxLibraryVerify.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewRender.h"
#include "vfx/VfxPreviewStage.h"
#include "vfx/VfxThumbnails.h"
#include "vfx/VfxVariations.h"
#include "vfx/VisualEffectDocument.h"
#include "widget/ThumbnailGrid.h"

#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <variant>

namespace fs = std::filesystem;

namespace jasperengine::editor::vfxedit {

namespace {

    // a tile's live thumbnail side, and a Variation's still
    constexpr int VFX_LIBP_TILE_SIDE = 128;
    constexpr int VFX_LIBP_VARIANT_SIDE = 160;
    constexpr size_t VFX_LIBP_VARIANTS = 9;
    // a hover previews after the pointer rests this long on an item (a sweep across chips previews nothing)
    constexpr double VFX_LIBP_HOVER_INTENT = 0.15;
    // how often the tabs list their scope folders again (VfxLibrary rescans on each list)
    constexpr double VFX_LIBP_RELIST_SECONDS = 1.0;
    constexpr const char* VFX_LIBP_FAVORITES = "library.favorites";
    constexpr const char* VFX_LIBP_LOOKS = "looks";
    constexpr const char* VFX_LIBP_PATHS = "paths";

    // a text field over a std::string (no imgui_stdlib here)
    bool vfxLibpInput(const char* id, const char* hint, std::string& value, float width) {
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
        ImGui::SetNextItemWidth(width);
        if (ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer))) {
            value = buffer;
            return true;
        }
        return false;
    }

    void vfxLibpSubtle(const std::string& text) {
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::SubtleText);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }

    void vfxLibpError(const std::string& text) {
        if (text.empty()) return;
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::ErrorText);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }

    // ---- favourites ("<kind>:<id>", starred order) and recents (per kind, newest first)

    std::vector<std::string> vfxLibpFavorites(const std::string& kind) {
        std::vector<std::string> ids;
        const std::string prefix = kind + ":";
        for (const std::string& f : vfxDesignerPrefList(VFX_LIBP_FAVORITES)) {
            if (f.compare(0, prefix.size(), prefix) == 0) ids.push_back(f.substr(prefix.size()));
        }
        return ids;
    }

    void vfxLibpSetFavorite(const std::string& kind, const std::string& id, bool favorite) {
        std::vector<std::string> list = vfxDesignerPrefList(VFX_LIBP_FAVORITES);
        const std::string key = kind + ":" + id;
        list.erase(std::remove(list.begin(), list.end(), key), list.end());
        if (favorite) list.push_back(key);
        setVfxDesignerPrefList(VFX_LIBP_FAVORITES, list);
    }

    std::vector<std::string> vfxLibpRecents(const std::string& kind) {
        return vfxDesignerPrefList(std::string("library.recent.") + kind);
    }

    void vfxLibpRecordUse(const std::string& kind, const std::string& id) {
        std::vector<std::string> list = vfxLibpRecents(kind);
        list.erase(std::remove(list.begin(), list.end(), id), list.end());
        list.insert(list.begin(), id);
        if (list.size() > VFX_LIBRARY_RECENTS) list.resize(VFX_LIBRARY_RECENTS);
        setVfxDesignerPrefList(std::string("library.recent.") + kind, list);
    }

    std::string vfxLibpCapitalized(const std::string& text) {
        std::string out = text;
        bool start = true;
        for (char& c : out) {
            if (c == '_' || c == '-') {
                c = ' ';
                start = true;
            } else if (start && c >= 'a' && c <= 'z') {
                c = (char)(c - 'a' + 'A');
                start = false;
            } else {
                start = false;
            }
        }
        return out;
    }

    ImU32 vfxLibpColor(const Vector3& rgb, float alpha = 1.0f) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb.x, rgb.y, rgb.z, alpha));
    }

    // a gradient as a bar of `segments` stripes
    void vfxLibpGradientBar(ImDrawList* draw, ImVec2 min, ImVec2 max, const Gradient& gradient) {
        constexpr int segments = 16;
        const float width = (max.x - min.x) / (float)segments;
        for (int i = 0; i < segments; i++) {
            const ImU32 a = vfxLibpColor(gradient.evaluateEncoded((float)i / (float)segments));
            const ImU32 b = vfxLibpColor(gradient.evaluateEncoded((float)(i + 1) / (float)segments));
            draw->AddRectFilledMultiColor(ImVec2(min.x + width * (float)i, min.y), ImVec2(min.x + width * (float)(i + 1), max.y), a, b, b, a);
        }
    }

    bool vfxLibpReadFile(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    // the selected layers in draw order
    std::vector<std::string> vfxLibpSelectedLayers(const vfx::VfxDocument& doc, const VfxDesignerSelection* selection) {
        std::vector<std::string> out;
        if (!selection) return out;
        for (const vfx::Layer* layer : vfx::orderedLayers(doc)) {
            if (selection->hasLayer(layer->id)) out.push_back(layer->id);
        }
        return out;
    }

}

// ==================================================================== state

struct VfxLibraryPanel::Impl {
    enum class Tab : uint8_t { Starters, Kits, LayerPresets, ColorSchemes, Looks, Paths };

    // one library kind's tab: its tiles (relisted now and then) and its grid
    struct KindTab {
        VfxLibraryKind kind = VfxLibraryKind::Starter;
        ui::ThumbnailGrid grid;
        std::vector<ui::ThumbnailSection> sections;
        std::map<std::string, VfxLibraryEntry> entries;     // by id, as listed
        double listedAt = -1.0;
        int listedScope = -1;
        std::string selected;
    };

    // a built-in's pre-rendered still and hover strip (R79)
    struct Prerendered {
        bool tried = false;
        bool current = false;       // present and its recipe is the entry's
        VfxPanelImage still;
        VfxPanelImage strip;
    };

    // the Variations grid's stills, rendered a few per editor frame on the main thread's tasks
    struct VariantRender {
        Project* project = nullptr;
        std::vector<vfx::VfxDocument> documents;
        std::vector<PoseImage> images;
        std::vector<bool> ready;
        size_t next = 0;
        int attempts = 0;
        bool done = false;
        std::string error;
    };

    // New From Starter's in-window row
    struct NewFromStarter {
        bool open = false;
        std::string entry;
        std::string folder;         // assets-relative
        std::string name;
        std::string error;
    };

    // Add To Effect's slots (R81, R82)
    struct AddForm {
        bool open = false;
        VfxLibraryKind kind = VfxLibraryKind::Kit;
        std::string entry;
        VfxKitSlots slots;
        std::string error;
    };

    Project* project = nullptr;
    Tab tab = Tab::Starters;
    int scope = 0;                  // 0 every scope, then Built-in, Project, User
    KindTab starters, kits, presets;
    std::unique_ptr<VfxThumbnails> thumbnails;
    std::map<std::string, Prerendered> prerendered;                     // by "<kind>:<id>"
    std::map<std::string, std::pair<std::string, vfx::VfxDocument>> shown;     // by "<kind>:<id>": entry text, document

    // R83: what the pointer rests on this frame, and the preview of it
    VfxHoverPreview hover;
    std::string candidate;
    double candidateSince = 0.0;
    std::string suppressed;         // just clicked: not previewed again until the pointer leaves it
    std::string hoverError;

    float customHue = 200.0f;
    bool includeInk = false;
    std::string gradientTarget;     // "": the selected layer's gradient
    std::string chipSearch;

    NewFromStarter newFromStarter;
    AddForm addForm;

    bool variationsOpen = false;
    uint32_t variationSeed = 1;
    float variationAmount = 1.0f;
    std::vector<std::string> locked;
    std::string variationKey;
    std::vector<uint32_t> variationSeeds;
    std::shared_ptr<VariantRender> variants;
    VfxPanelImage variantImages[VFX_LIBP_VARIANTS];

    bool saveOpen = false;
    VfxSaveForm saveForm;
    std::string saveError;

    std::string message;
    std::string error;

    Impl() {
        starters.kind = VfxLibraryKind::Starter;
        kits.kind = VfxLibraryKind::Kit;
        presets.kind = VfxLibraryKind::LayerPreset;
    }

    // ---- shared

    VfxOpContext opContext(const VfxDesignerContext& c) const {
        VfxOpContext context;
        context.activePath = c.activePath;
        context.playhead = (float)c.playhead;
        context.effectPath = c.document->projectPath();
        context.effectAssetPath = c.document->assetPath();
        context.library = &VfxLibrary::get();
        return context;
    }

    // one click's edit: one commit named `step`; the new layers and paths selected
    bool apply(const VfxDesignerContext& c, const vfx::Json& ops, const std::string& step) {
        endHover(c);
        error.clear();
        if (!c.document->editable()) {
            error = c.document->readOnlyReason();
            return false;
        }
        VfxOpResult result;
        std::string why;
        const VfxApplyOutcome outcome = vfxApplyLibraryOps(c.document->doc(), ops, opContext(c), step,
                                                           [&c](const vfx::VfxDocument& next, const std::string& name, std::string& commitError) {
                                                               const VfxCommitResult r = c.document->commit(next, name);
                                                               if (!r.ok) commitError = r.message;
                                                               return r.ok;
                                                           },
                                                           why, &result);
        if (outcome == VfxApplyOutcome::Refused) {
            error = why;
            return false;
        }
        if (outcome == VfxApplyOutcome::Unchanged) {
            message = "Nothing to change: the effect already is so.";
            return true;
        }
        message = step + ".";
        if (c.selection) {
            if (!result.addedLayers.empty()) {
                c.selection->selectLayer(result.addedLayers.front());
                for (size_t i = 1; i < result.addedLayers.size(); i++) c.selection->selectLayer(result.addedLayers[i], true);
            } else if (!result.addedPaths.empty()) {
                c.selection->selectPath(result.addedPaths.front());
            }
        }
        if (result.playhead && c.stage) c.stage->seek(*result.playhead);
        return true;
    }

    // ---- R83 hover preview

    void endHover(const VfxDesignerContext& c) {
        hover.end([&c]() {
            if (c.stage) c.stage->setDocument(c.document);
        });
        candidate.clear();
    }

    // called once a frame with what the pointer rests on ("" none) and the ops a click would run
    void updateHover(const VfxDesignerContext& c, const std::string& key, const vfx::Json& ops) {
        if (key != suppressed) suppressed.clear();
        if (key.empty() || key == suppressed || !c.stage) {
            if (hover.active() || !candidate.empty()) endHover(c);
            hoverError.clear();
            return;
        }
        const double now = ImGui::GetTime();
        if (key != candidate) {
            candidate = key;
            candidateSince = now;
        }
        if (now - candidateSince < VFX_LIBP_HOVER_INTENT) return;
        std::string why;
        const bool shownNow = hover.hover(
            key, c.document->doc(), ops, opContext(c), [&c](const vfx::VfxDocument& copy) { c.stage->setDocument(copy); },
            [&c]() { c.stage->setDocument(c.document); }, why);
        hoverError = shownNow || why.empty() ? std::string() : why;
    }

    void click(const VfxDesignerContext& c, const std::string& key, const vfx::Json& ops, const std::string& step) {
        if (apply(c, ops, step)) suppressed = key;
    }

    // ---- tiles

    void ensureThumbnails(Project* p) {
        if (thumbnails && project == p) return;
        thumbnails = std::make_unique<VfxThumbnails>(p);
        project = p;
        shown.clear();
    }

    // the document a tile shows (its entry's text keeps it current)
    const vfx::VfxDocument* tileDocument(const VfxLibraryEntry& entry) {
        const std::string key = std::string(vfxLibraryKindName(entry.kind)) + ":" + entry.id;
        auto found = shown.find(key);
        if (found != shown.end() && found->second.first == entry.text) return &found->second.second;
        vfx::VfxDocument doc;
        std::string why;
        if (!vfxLibraryEntryDocument(entry, VfxLibrary::get(), doc, why)) return nullptr;
        auto& slot = shown[key];
        slot.first = entry.text;
        slot.second = std::move(doc);
        return &slot.second;
    }

    // a built-in's staged thumbnail when it is current (else the tile renders live)
    Prerendered* prerenderedOf(const VfxLibraryEntry& entry) {
        if (entry.scope != VfxLibraryScope::BuiltIn || !vfxHasPrerenderedThumbnail(entry.kind)) return nullptr;
        Prerendered& p = prerendered[std::string(vfxLibraryKindName(entry.kind)) + ":" + entry.id];
        if (!p.tried) {
            p.tried = true;
            const fs::path dir = vfxThumbnailsDir();
            std::string bytes, hoverBytes;
            if (vfxLibpReadFile(dir / vfxThumbnailFileName(entry), bytes) && vfxLibpReadFile(dir / vfxThumbnailHoverFileName(entry), hoverBytes)) {
                const std::string recipe = vfxThumbnailRecipe(entry, VfxLibrary::get());
                PoseImage still, strip;
                if (vfxPngText(bytes, VFX_THUMBNAIL_TEXT_KEY) == recipe && vfxPngText(hoverBytes, VFX_THUMBNAIL_TEXT_KEY) == recipe &&
                    PoseImage::decodePng(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), still) &&
                    PoseImage::decodePng(reinterpret_cast<const uint8_t*>(hoverBytes.data()), hoverBytes.size(), strip)) {
                    p.still.set(still);
                    p.strip.set(strip);
                    p.current = true;
                }
            }
        }
        return p.current ? &p : nullptr;
    }

    ui::ThumbnailTileImage tileImage(KindTab& t, const ui::ThumbnailTile& tile, ThumbnailPriority priority) {
        auto found = t.entries.find(tile.id);
        if (found == t.entries.end() || !thumbnails) return ui::ThumbnailTileImage();
        if (Prerendered* p = prerenderedOf(found->second)) {
            ui::ThumbnailTileImage image;
            image.texture = p->still.texture();
            image.width = (float)p->still.width();
            image.height = (float)p->still.height();
            if (image.texture) return image;
        }
        const vfx::VfxDocument* doc = tileDocument(found->second);
        if (!doc) {
            ui::ThumbnailTileImage failed;
            failed.failed = true;
            failed.error = "does not read";
            return failed;
        }
        return thumbnails->still("library:" + std::string(vfxLibraryKindName(t.kind)) + ":" + tile.id, *doc, VFX_LIBP_TILE_SIDE, priority);
    }

    ui::ThumbnailTileImage tileFrame(KindTab& t, const ui::ThumbnailTile& tile, double seconds) {
        auto found = t.entries.find(tile.id);
        if (found == t.entries.end() || !thumbnails) return ui::ThumbnailTileImage();
        if (Prerendered* p = prerenderedOf(found->second)) {
            ui::ThumbnailTileImage image;
            image.texture = p->strip.texture();
            const int cell = (int)std::floor(std::max(0.0, seconds) * VfxThumbnails::HOVER_FPS) % VFX_THUMBNAIL_HOVER_FRAMES;
            image.uv0 = ImVec2((float)cell / (float)VFX_THUMBNAIL_HOVER_FRAMES, 0.0f);
            image.uv1 = ImVec2((float)(cell + 1) / (float)VFX_THUMBNAIL_HOVER_FRAMES, 1.0f);
            image.width = (float)VFX_THUMBNAIL_WIDTH;
            image.height = (float)VFX_THUMBNAIL_HEIGHT;
            if (image.texture) return image;
        }
        const vfx::VfxDocument* doc = tileDocument(found->second);
        if (!doc) return ui::ThumbnailTileImage();
        return thumbnails->frameAt("library:" + std::string(vfxLibraryKindName(t.kind)) + ":" + tile.id, *doc, VFX_LIBP_TILE_SIDE, seconds);
    }

    // the tab's tiles, listed again once a second (and at once after a save or delete)
    void relist(KindTab& t, bool force) {
        const double now = ImGui::GetTime();
        if (!force && t.listedScope == scope && t.listedAt >= 0.0 && now - t.listedAt < VFX_LIBP_RELIST_SECONDS) return;
        t.listedAt = now;
        t.listedScope = scope;
        VfxLibraryQuery query;
        if (scope == 1) query.scope = VfxLibraryScope::BuiltIn;
        else if (scope == 2) query.scope = VfxLibraryScope::Project;
        else if (scope == 3) query.scope = VfxLibraryScope::User;
        const std::string kindName = vfxLibraryKindName(t.kind);
        const std::vector<std::string> favorites = vfxLibpFavorites(kindName);
        t.entries.clear();
        t.sections.clear();
        std::map<std::string, size_t> sectionOf;
        for (const VfxLibraryEntry* e : VfxLibrary::get().list(t.kind, query)) {
            t.entries[e->id] = *e;
            ui::ThumbnailTile tile;
            tile.id = e->id;
            tile.name = e->name();
            tile.tags = e->tags;
            tile.synonyms = e->synonyms;
            if (!e->nameJa.empty()) tile.synonyms.push_back(e->nameJa);
            tile.favorite = std::find(favorites.begin(), favorites.end(), e->id) != favorites.end();
            if (e->scope == VfxLibraryScope::Project) tile.badge = "Project";
            else if (e->scope == VfxLibraryScope::User) tile.badge = "User";
            tile.tooltip = e->name() + (e->nameJa.empty() ? std::string() : " / " + e->nameJa) + "\n" + e->id;
            // Starters by family, Layer Presets by layer kind, Kits in one section
            std::string section = t.kind == VfxLibraryKind::Starter ? e->family : std::string();
            if (t.kind == VfxLibraryKind::LayerPreset) {
                VfxLayerPreset preset;
                if (VfxLibrary::layerPreset(*e, preset)) section = vfx::layerTypeLabel(preset.layer.type);
            }
            auto at = sectionOf.find(section);
            if (at == sectionOf.end()) {
                ui::ThumbnailSection s;
                s.id = section.empty() ? std::string("all") : section;
                s.title = section.empty() ? std::string(vfxLibraryKindLabel(t.kind)) + "s" : vfxLibpCapitalized(section);
                t.sections.push_back(std::move(s));
                at = sectionOf.emplace(section, t.sections.size() - 1).first;
            }
            t.sections[at->second].tiles.push_back(std::move(tile));
        }
    }

    // ---- actions

    void openNewFromStarter(const VfxDesignerContext& c, const VfxLibraryEntry& entry) {
        newFromStarter = NewFromStarter();
        newFromStarter.open = true;
        newFromStarter.entry = entry.id;
        newFromStarter.folder = fs::path(c.document->assetPath()).parent_path().generic_string();
        newFromStarter.name = vfxLibrarySlug(entry.name());
        addForm.open = false;
    }

    void createFromStarter(const VfxDesignerContext& c) {
        NewFromStarter& f = newFromStarter;
        f.error.clear();
        auto found = starters.entries.find(f.entry);
        if (found == starters.entries.end()) {
            f.error = "That Starter is no longer in the library.";
            return;
        }
        if (!c.project) {
            f.error = "No project is open.";
            return;
        }
        std::string name = f.name;
        if (name.size() > 4 && name.compare(name.size() - 4, 4, vfx::kVfxExtension) == 0) name.resize(name.size() - 4);
        if (name.empty() || name.find_first_of("/\\:*?\"<>|") != std::string::npos) {
            f.error = "Give the new effect a file name (no folders or / \\ : * ? \" < > |).";
            return;
        }
        vfx::VfxDocument starter;
        std::string why;
        if (!VfxLibrary::document(found->second, starter, &why)) {
            f.error = "The Starter does not read: " + why;
            return;
        }
        const vfx::VfxDocument doc = documentFromStarter(starter);
        const fs::path target = c.project->getAssetsPath() / fs::path(f.folder) / (name + vfx::kVfxExtension);
        std::shared_ptr<VisualEffectDocument> created =
            VisualEffectDocuments::create(c.project, target.string(), &doc, "New Visual Effect From " + found->second.name(), &why);
        if (!created) {
            f.error = why;
            return;
        }
        vfxLibpRecordUse(vfxLibraryKindName(VfxLibraryKind::Starter), found->second.id);
        message = "Created " + created->projectPath() + " from " + found->second.name() + ".";
        f.open = false;
        getEditorHost().openVisualEffect(c.project, created->absolutePath());
    }

    void openAdd(const VfxDesignerContext& c, const VfxLibraryEntry& entry) {
        addForm = AddForm();
        addForm.open = true;
        addForm.kind = entry.kind;
        addForm.entry = entry.id;
        // R82: what the selection says
        addForm.slots = vfxKitSlotsFromSelection(c.document->doc(), c.selection ? c.selection->layers : std::vector<std::string>(), c.activePath);
        newFromStarter.open = false;
    }

    void addToEffect(const VfxDesignerContext& c) {
        KindTab& t = addForm.kind == VfxLibraryKind::Starter ? starters : kits;
        auto found = t.entries.find(addForm.entry);
        if (found == t.entries.end()) {
            addForm.error = "That item is no longer in the library.";
            return;
        }
        if (apply(c, vfx::Json::array({vfxUseOp(found->second, addForm.slots, c.playhead)}), "Add " + found->second.name())) {
            vfxLibpRecordUse(vfxLibraryKindName(addForm.kind), found->second.id);
            addForm.open = false;
        } else {
            addForm.error = error;
        }
    }

    void deleteEntry(KindTab& t, std::string id) {
        const int64_t now = (int64_t)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        auto entry = t.entries.find(id);
        const VfxLibraryScope scope = entry != t.entries.end() ? entry->second.scope : VfxLibraryScope::User;
        const VfxLibraryWriteResult r = VfxLibrary::get().deleteToTrash(t.kind, id, now);
        std::string why;
        if (!r.ok) error = r.error;
        else if (!writeVfxLibraryFiles(nullptr, scope, r.writes, std::string(), why)) error = why;
        else message = "Moved " + id + " to the library's trash.";
        relist(t, true);
    }

    // ---- drawing

    void drawForms(const VfxDesignerContext& c);
    void drawKindTab(const VfxDesignerContext& c, KindTab& t, ImVec2 size);
    void drawSurfaceStyles(const VfxDesignerContext& c, std::string& hovered, vfx::Json& hoveredOps);
    void drawColorSchemes(const VfxDesignerContext& c, std::string& hovered, vfx::Json& hoveredOps);
    void drawGradients(const VfxDesignerContext& c);
    void drawLooks(const VfxDesignerContext& c, std::string& hovered, vfx::Json& hoveredOps);
    void drawPaths(const VfxDesignerContext& c);
    void drawVariations(const VfxDesignerContext& c);
    void drawSave(const VfxDesignerContext& c);
    void stepVariants();
};

// ==================================================================== forms

void VfxLibraryPanel::Impl::drawForms(const VfxDesignerContext& c) {
    const vfx::VfxDocument& doc = c.document->doc();
    if (newFromStarter.open) {
        ImGui::PushID("newFromStarter");
        auto found = starters.entries.find(newFromStarter.entry);
        ImGui::TextUnformatted(("New From Starter: " + (found != starters.entries.end() ? found->second.name() : newFromStarter.entry)).c_str());
        ImGui::TextUnformatted("Assets/");
        ImGui::SameLine(0.0f, 0.0f);
        vfxLibpInput("##folder", "folder", newFromStarter.folder, Theme::dpi(140.0f));
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::TextUnformatted("/");
        ImGui::SameLine(0.0f, 2.0f);
        vfxLibpInput("##name", "name", newFromStarter.name, Theme::dpi(140.0f));
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::TextUnformatted(vfx::kVfxExtension);
        if (ImGui::Button("Create")) createFromStarter(c);
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) newFromStarter.open = false;
        vfxLibpError(newFromStarter.error);
        ImGui::Separator();
        ImGui::PopID();
    }
    if (addForm.open) {
        ImGui::PushID("addToEffect");
        KindTab& t = addForm.kind == VfxLibraryKind::Starter ? starters : kits;
        auto found = t.entries.find(addForm.entry);
        ImGui::TextUnformatted(("Add To Effect: " + (found != t.entries.end() ? found->second.name() : addForm.entry)).c_str());
        char playheadLabel[64];
        std::snprintf(playheadLabel, sizeof(playheadLabel), "Playhead (%.2f s)", c.playhead);
        ImGui::SetNextItemWidth(Theme::dpi(160.0f));
        if (ImGui::BeginCombo("Marker", addForm.slots.marker.empty() ? playheadLabel : addForm.slots.marker.c_str())) {
            if (ImGui::Selectable(playheadLabel, addForm.slots.marker.empty())) addForm.slots.marker.clear();
            for (const auto& m : doc.markers) {
                if (ImGui::Selectable(m.id.c_str(), addForm.slots.marker == m.id)) addForm.slots.marker = m.id;
            }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(Theme::dpi(160.0f));
        if (ImGui::BeginCombo("Path", addForm.slots.path.empty() ? "Its own" : addForm.slots.path.c_str())) {
            if (ImGui::Selectable("Its own", addForm.slots.path.empty())) addForm.slots.path.clear();
            for (const auto& p : doc.paths) {
                if (ImGui::Selectable(p.id.c_str(), addForm.slots.path == p.id)) addForm.slots.path = p.id;
            }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(Theme::dpi(160.0f));
        if (ImGui::BeginCombo("Color Role", addForm.slots.role.empty() ? "Its own" : addForm.slots.role.c_str())) {
            if (ImGui::Selectable("Its own", addForm.slots.role.empty())) addForm.slots.role.clear();
            for (const auto& g : doc.gradients) {
                if (ImGui::Selectable(g.id.c_str(), addForm.slots.role == g.id)) addForm.slots.role = g.id;
            }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(Theme::dpi(160.0f));
        ImGui::DragFloat("Scale", &addForm.slots.scale, 0.01f, 0.05f, 20.0f, "%.2f");
        addForm.slots.scale = std::clamp(addForm.slots.scale, 0.05f, 20.0f);
        ImGui::BeginDisabled(!c.document->editable());
        if (ImGui::Button("Add")) addToEffect(c);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) addForm.open = false;
        vfxLibpError(addForm.error);
        ImGui::Separator();
        ImGui::PopID();
    }
}

// ==================================================================== Starters, Kits, Layer Presets

void VfxLibraryPanel::Impl::drawKindTab(const VfxDesignerContext& c, KindTab& t, ImVec2 size) {
    relist(t, false);
    const std::string kindName = vfxLibraryKindName(t.kind);
    // the selected tile's actions, above the grid
    auto selected = t.entries.find(t.selected);
    if (selected != t.entries.end() && t.kind != VfxLibraryKind::LayerPreset) {
        ImGui::TextUnformatted(selected->second.name().c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(!c.document->editable());
        if (t.kind == VfxLibraryKind::Starter && ImGui::SmallButton("New From Starter...")) openNewFromStarter(c, selected->second);
        if (t.kind == VfxLibraryKind::Starter) ImGui::SameLine();
        if (ImGui::SmallButton("Add To Effect...")) openAdd(c, selected->second);
        ImGui::EndDisabled();
    } else if (t.kind == VfxLibraryKind::LayerPreset) {
        vfxLibpSubtle("Click a preset to add it as a layer.");
    } else {
        vfxLibpSubtle(t.kind == VfxLibraryKind::Starter ? "Pick a Starter: New From Starter makes a new effect, Add To Effect merges it into this one."
                                                         : "Pick a Kit to add it to this effect at a marker or the playhead.");
    }

    ui::ThumbnailGridModel model;
    model.sections = t.sections;
    model.favorites = vfxLibpFavorites(kindName);
    model.recent = vfxLibpRecents(kindName);
    model.aspect = (float)VFX_THUMBNAIL_HEIGHT / (float)VFX_THUMBNAIL_WIDTH;
    model.emptyText = scope == 0 ? "Nothing here yet" : "Nothing in this scope";
    ui::ThumbnailGridCallbacks callbacks;
    callbacks.image = [this, &t](const ui::ThumbnailTile& tile, ThumbnailPriority priority) { return tileImage(t, tile, priority); };
    callbacks.frameAt = [this, &t](const ui::ThumbnailTile& tile, double seconds) { return tileFrame(t, tile, seconds); };
    callbacks.click = [this, &t, &c](const ui::ThumbnailTile& tile) {
        t.selected = tile.id;
        if (t.kind != VfxLibraryKind::LayerPreset) return;
        auto found = t.entries.find(tile.id);
        if (found != t.entries.end() && apply(c, vfx::Json::array({VfxLibrary::useOp(found->second)}), "Add Layer " + found->second.name()))
            vfxLibpRecordUse(vfxLibraryKindName(t.kind), tile.id);
    };
    callbacks.activate = [this, &t, &c](const ui::ThumbnailTile& tile) {
        auto found = t.entries.find(tile.id);
        if (found == t.entries.end()) return;
        if (t.kind == VfxLibraryKind::Starter) openNewFromStarter(c, found->second);
        else if (t.kind == VfxLibraryKind::Kit) openAdd(c, found->second);
    };
    callbacks.favorite = [this, &t, kindName](const ui::ThumbnailTile& tile, bool favorite) {
        vfxLibpSetFavorite(kindName, tile.id, favorite);
        relist(t, true);
    };
    callbacks.contextMenu = [this, &t, &c](const ui::ThumbnailTile& tile) {
        auto found = t.entries.find(tile.id);
        if (found == t.entries.end()) return;
        const VfxLibraryEntry& e = found->second;
        if (t.kind == VfxLibraryKind::Starter && ImGui::MenuItem("New From Starter...")) openNewFromStarter(c, e);
        if (t.kind != VfxLibraryKind::LayerPreset && ImGui::MenuItem("Add To Effect...", nullptr, false, c.document->editable())) openAdd(c, e);
        if (t.kind == VfxLibraryKind::LayerPreset && ImGui::MenuItem("Add Layer", nullptr, false, c.document->editable()))
            apply(c, vfx::Json::array({VfxLibrary::useOp(e)}), "Add Layer " + e.name());
        if (e.scope != VfxLibraryScope::BuiltIn) {
            ImGui::Separator();
            if (ImGui::MenuItem("Delete")) deleteEntry(t, e.id);
        }
    };
    t.grid.draw(("##grid" + kindName).c_str(), model, callbacks, size);
}

// ==================================================================== Surface Styles (R22, R83)

void VfxLibraryPanel::Impl::drawSurfaceStyles(const VfxDesignerContext& c, std::string& hovered, vfx::Json& hoveredOps) {
    if (!c.selection) return;
    const vfx::Layer* layer = c.document->doc().layers.find(c.selection->primaryLayer());
    if (!layer || (layer->type != vfx::LayerType::Ribbon && layer->type != vfx::LayerType::Mesh)) return;
    ImGui::TextUnformatted(("Surface Style: " + (layer->name.empty() ? layer->id : layer->name)).c_str());
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    for (const VfxLibraryEntry& e : VfxLibrary::get().entries(VfxLibraryKind::SurfaceStyle)) {
        ImGui::PushID(e.id.c_str());
        vfx::Json op = VfxLibrary::useOp(e);
        op["layer"] = "id:" + layer->id;
        const vfx::Json ops = vfx::Json::array({op});
        ImGui::BeginDisabled(!c.document->editable());
        if (ImGui::SmallButton(e.name().c_str())) click(c, "style:" + e.id, ops, "Apply Surface Style " + e.name());
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            hovered = "style:" + e.id;
            hoveredOps = ops;
        }
        const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + Theme::dpi(90.0f);
        if (next < right) ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::NewLine();
    ImGui::Separator();
}

// ==================================================================== Color Schemes (R85) and element gradients (R86)

void VfxLibraryPanel::Impl::drawColorSchemes(const VfxDesignerContext& c, std::string& hovered, vfx::Json& hoveredOps) {
    ImGui::Checkbox("Include Ink", &includeInk);
    ImGui::SetItemTooltip("Overlay and Lettering colours turn with the rest");
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    const float chip = Theme::dpi(22.0f);
    ImGui::BeginDisabled(!c.document->editable());
    for (const VfxLibraryEntry& e : VfxLibrary::get().entries(VfxLibraryKind::ColorScheme)) {
        VfxColorScheme scheme;
        if (!VfxLibrary::colorScheme(e, scheme)) continue;
        ImGui::PushID(e.id.c_str());
        const Vector3 rgb = vfxHslToRgb(Vector3(scheme.hue, scheme.saturation, 0.55f));
        vfx::Json op = VfxLibrary::useOp(e);
        op["include_ink"] = includeInk;
        const vfx::Json ops = vfx::Json::array({op});
        const std::string key = "scheme:" + e.id + (includeInk ? ":ink" : "");
        if (ImGui::ColorButton(e.name().c_str(), ImVec4(rgb.x, rgb.y, rgb.z, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(chip, chip))) {
            if (apply(c, ops, "Apply Color Scheme " + e.name())) {
                suppressed = key;
                vfxLibpRecordUse(vfxLibraryKindName(VfxLibraryKind::ColorScheme), e.id);
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", e.name().c_str());
            hovered = key;
            hoveredOps = ops;
        }
        const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + chip;
        if (next < right) ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::NewLine();
    // a custom hue (R85: one field)
    ImGui::SetNextItemWidth(Theme::dpi(140.0f));
    ImGui::SliderFloat("##hue", &customHue, 0.0f, 360.0f, "Hue %.0f");
    ImGui::SameLine();
    const Vector3 hueRgb = vfxHslToRgb(Vector3(customHue, 0.85f, 0.55f));
    ImGui::ColorButton("##hueSwatch", ImVec4(hueRgb.x, hueRgb.y, hueRgb.z, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(chip, chip));
    ImGui::SameLine();
    vfx::Json hueOp = vfx::Json::object();
    hueOp["op"] = "apply_color_scheme";
    hueOp["hue"] = std::round(customHue);
    hueOp["include_ink"] = includeInk;
    const vfx::Json hueOps = vfx::Json::array({hueOp});
    char hueKey[48];
    std::snprintf(hueKey, sizeof(hueKey), "hue:%.0f%s", customHue, includeInk ? ":ink" : "");
    ImGui::BeginDisabled(!c.document->editable());
    if (ImGui::SmallButton("Apply Hue")) {
        if (apply(c, hueOps, "Apply Hue")) suppressed = hueKey;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        hovered = hueKey;
        hoveredOps = hueOps;
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    drawGradients(c);
}

void VfxLibraryPanel::Impl::drawGradients(const VfxDesignerContext& c) {
    const vfx::VfxDocument& doc = c.document->doc();
    const vfx::Layer* layer = c.selection ? doc.layers.find(c.selection->primaryLayer()) : nullptr;
    const bool layerHasGradient = layer && layer->known() && vfx::findField(layer->type, "gradient");
    // the target: the selected layer's gradient (its role, else inline), else a role of the effect
    std::string target = gradientTarget;
    if (!target.empty() && !doc.gradients.contains(target)) target.clear();
    if (target.empty() && !layerHasGradient) target = doc.gradients.contains("main") || doc.gradients.empty() ? "main" : doc.gradients.begin()->id;
    ImGui::TextUnformatted("Element Gradients");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Theme::dpi(170.0f));
    const std::string layerLabel = layerHasGradient ? "Layer " + (layer->name.empty() ? layer->id : layer->name) : std::string();
    const std::string current = target.empty() ? layerLabel : "Role " + target;
    if (ImGui::BeginCombo("##gradientTarget", current.c_str())) {
        if (layerHasGradient && ImGui::Selectable(layerLabel.c_str(), target.empty())) gradientTarget.clear();
        for (const auto& g : doc.gradients) {
            if (ImGui::Selectable(("Role " + g.id).c_str(), target == g.id)) gradientTarget = g.id;
        }
        ImGui::EndCombo();
    }
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    const ImVec2 swatch(Theme::dpi(64.0f), Theme::dpi(16.0f));
    ImGui::BeginDisabled(!c.document->editable());
    for (const VfxLibraryEntry& e : VfxLibrary::get().entries(VfxLibraryKind::Gradient)) {
        Gradient gradient;
        if (!VfxLibrary::gradient(e, gradient)) continue;
        ImGui::PushID(e.id.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##swatch", swatch);
        vfxLibpGradientBar(ImGui::GetWindowDrawList(), at, ImVec2(at.x + swatch.x, at.y + swatch.y), gradient);
        ImGui::SetItemTooltip("%s", e.name().c_str());
        if (pressed) {
            vfx::Json op = vfx::Json::object();
            std::string role = target;
            if (role.empty()) {
                // the layer's gradient: its role when it names one, else inline on the layer
                const vfx::Value* value = vfx::valueOf(*layer, "gradient");
                const std::string* token = value ? std::get_if<std::string>(value) : nullptr;
                if (token && doc.gradients.contains(*token)) role = *token;
            }
            if (!role.empty()) {
                op["op"] = "set_gradient";
                op["id"] = role;
                op["preset"] = e.id;
            } else {
                op["op"] = "set";
                op["layer"] = "id:" + layer->id;
                op["values"] = vfx::Json{{"gradient", curvejson::gradientToJson(gradient)}};
            }
            if (apply(c, vfx::Json::array({op}), "Set Gradient " + e.name())) vfxLibpRecordUse(vfxLibraryKindName(VfxLibraryKind::Gradient), e.id);
        }
        const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + swatch.x;
        if (next < right) ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::NewLine();
}

// ==================================================================== Looks (R39, R42, R88)

void VfxLibraryPanel::Impl::drawLooks(const VfxDesignerContext& c, std::string& hovered, vfx::Json& hoveredOps) {
    const vfx::VfxDocument& doc = c.document->doc();
    vfxLibpInput("##lookSearch", "Search Looks", chipSearch, -FLT_MIN);
    std::string query = chipSearch;
    for (char& ch : query) {
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
    }
    const PostProcessingPreset* applied = doc.preview.look.empty() ? nullptr : findPostProcessingPreset(doc.preview.look);
    ImGui::TextUnformatted(("Preview Look: " + (applied ? applied->name : doc.preview.look.empty() ? std::string("None") : doc.preview.look)).c_str());
    ImGui::SameLine();
    // R42, R88: the scene's own post-processing, one step of the scene's history
    const bool canApply = applied && c.project && c.project->getSelectedScene();
    ImGui::BeginDisabled(!canApply);
    if (ImGui::SmallButton("Apply To Scene")) {
        std::string why;
        if (applyPostProcessingPresetToScene(*c.project, c.project->getSelectedSceneId(), *applied, why)) message = "Applied " + applied->name + " to the scene.";
        else error = why;
    }
    ImGui::EndDisabled();
    if (!canApply) ImGui::SetItemTooltip("%s", applied ? "Open a scene to apply the Look to it." : "Pick a Look first.");

    std::vector<const PostProcessingPreset*> looks = listPostProcessingPresets(PostProcessingPresetFilter::LOOKS);
    // favourites first, then the recent ones, then the rest (menu order)
    const std::vector<std::string> favorites = vfxLibpFavorites(VFX_LIBP_LOOKS);
    const std::vector<std::string> recents = vfxLibpRecents(VFX_LIBP_LOOKS);
    const auto rank = [&](const PostProcessingPreset* p) {
        const auto f = std::find(favorites.begin(), favorites.end(), p->id);
        if (f != favorites.end()) return (int)(f - favorites.begin());
        const auto r = std::find(recents.begin(), recents.end(), p->id);
        if (r != recents.end()) return 1000 + (int)(r - recents.begin());
        return 2000;
    };
    std::stable_sort(looks.begin(), looks.end(), [&](const PostProcessingPreset* a, const PostProcessingPreset* b) { return rank(a) < rank(b); });

    ImGui::BeginDisabled(!c.document->editable());
    {
        vfx::Json none = vfx::Json::object();
        none["op"] = "set_preview";
        none["values"] = vfx::Json{{"look", nullptr}};
        const vfx::Json ops = vfx::Json::array({none});
        if (ImGui::Selectable("None", doc.preview.look.empty())) click(c, "look:", ops, "Clear Preview Look");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !doc.preview.look.empty()) {
            hovered = "look:";
            hoveredOps = ops;
        }
    }
    for (const PostProcessingPreset* look : looks) {
        std::string haystack = look->name + " " + look->id;
        for (const std::string& tag : look->tags) haystack += " " + tag;
        for (char& ch : haystack) {
            if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        }
        if (!query.empty() && haystack.find(query) == std::string::npos && look->nameJa.find(chipSearch) == std::string::npos) continue;
        ImGui::PushID(look->id.c_str());
        vfx::Json op = vfx::Json::object();
        op["op"] = "set_preview";
        op["values"] = vfx::Json{{"look", look->id}};
        const vfx::Json ops = vfx::Json::array({op});
        const bool favorite = std::find(favorites.begin(), favorites.end(), look->id) != favorites.end();
        const std::string label = (favorite ? "* " : "") + look->name + (look->nameJa.empty() ? std::string() : "  " + look->nameJa);
        if (ImGui::Selectable(label.c_str(), doc.preview.look == look->id)) {
            click(c, "look:" + look->id, ops, "Set Preview Look " + look->name);
            vfxLibpRecordUse(VFX_LIBP_LOOKS, look->id);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            std::string cost;
            for (size_t tier = 0; tier < look->cost.size(); tier++) cost += (tier ? ", " : "") + std::string(getPostProcessingCostClassName(look->cost[tier]));
            ImGui::SetTooltip("%s\nCost per tier (low to ultra): %s\nRight-click: favourite", look->description.c_str(), cost.c_str());
            if (doc.preview.look != look->id) {
                hovered = "look:" + look->id;
                hoveredOps = ops;
            }
        }
        if (ImGui::BeginPopupContextItem("##lookMenu")) {
            if (ImGui::MenuItem(favorite ? "Remove From Favorites" : "Add To Favorites")) vfxLibpSetFavorite(VFX_LIBP_LOOKS, look->id, !favorite);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
}

// ==================================================================== Paths (R5, R73)

void VfxLibraryPanel::Impl::drawPaths(const VfxDesignerContext& c) {
    vfxLibpSubtle("Click a template to add it as a path; Draw Path in the viewport draws your own.");
    const float side = Theme::dpi(72.0f);
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::BeginDisabled(!c.document->editable());
    for (const vfx::PathTemplateDesc& t : vfx::pathTemplates()) {
        ImGui::PushID(t.key);
        ImGui::BeginGroup();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##template", ImVec2(side, side));
        const bool hot = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(at, ImVec2(at.x + side, at.y + side), ImGui::GetColorU32(hot ? ImGuiCol_ButtonHovered : ImGuiCol_FrameBg), Theme::dpi(4.0f));
        // the template's knots seen from three quarters, fitted into the tile
        const spline::SplineData shape = vfx::buildSpline(vfx::makeTemplatePath(t.key));
        std::vector<ImVec2> points;
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (const spline::SplineKnot& k : shape.knots()) {
            const ImVec2 p(k.position.x + 0.45f * k.position.z, -(k.position.y + 0.3f * k.position.z));
            minX = std::min(minX, p.x);
            minY = std::min(minY, p.y);
            maxX = std::max(maxX, p.x);
            maxY = std::max(maxY, p.y);
            points.push_back(p);
        }
        if (t.closed && !points.empty()) points.push_back(points.front());
        const float extent = std::max({maxX - minX, maxY - minY, 1e-3f});
        const float scale = (side - Theme::dpi(14.0f)) / extent;
        for (ImVec2& p : points) {
            p.x = at.x + side * 0.5f + (p.x - (minX + maxX) * 0.5f) * scale;
            p.y = at.y + side * 0.5f + (p.y - (minY + maxY) * 0.5f) * scale;
        }
        if (points.size() >= 2) draw->AddPolyline(points.data(), (int)points.size(), IM_COL32(110, 200, 255, 255), Theme::dpi(2.0f));
        ImGui::TextUnformatted(t.label);
        ImGui::EndGroup();
        if (pressed) {
            vfx::Json op = vfx::Json::object();
            op["op"] = "add_path";
            op["template"] = t.key;
            if (apply(c, vfx::Json::array({op}), std::string("Add Path ") + t.label)) vfxLibpRecordUse(VFX_LIBP_PATHS, t.key);
        }
        const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + side;
        if (next < right) ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::NewLine();
}

// ==================================================================== Variations (R87)

void VfxLibraryPanel::Impl::stepVariants() {
    // one still per step, on the main thread's tasks (inside the editor's drawing frame)
    std::shared_ptr<VariantRender> r = variants;
    if (!r || r->done) return;
    std::weak_ptr<VariantRender> weak = r;
    getEditorHost().enqueueMainThreadTask([weak]() {
        std::shared_ptr<VariantRender> v = weak.lock();
        if (!v || v->done) return;
        VfxPreviewRequest request;
        request.hasDocument = true;
        request.document = v->documents[v->next];
        request.frames = 0;
        request.cellSize = VFX_LIBP_VARIANT_SIDE;
        request.view = "three_quarter";
        request.background = request.document.preview.background == "sky" || request.document.preview.background.empty()
                                  ? std::string("dark")
                                  : request.document.preview.background;
        PoseImage image;
        std::string why;
        if (!renderVfxStill(v->project, request, -1.0, VFX_LIBP_VARIANT_SIDE, VFX_LIBP_VARIANT_SIDE, image, why)) {
            if (why.rfind("not_ready", 0) != 0 || ++v->attempts >= VfxThumbnails::RENDER_ATTEMPTS) {
                v->error = why;
                v->done = true;
            }
            return;
        }
        v->attempts = 0;
        v->images[v->next] = std::move(image);
        v->ready[v->next] = true;
        v->next++;
        v->done = v->next >= v->documents.size();
    });
}

void VfxLibraryPanel::Impl::drawVariations(const VfxDesignerContext& c) {
    ImGui::PushID("variations");
    ImGui::TextUnformatted("Variations");
    ImGui::SameLine();
    if (ImGui::SmallButton("Close")) {
        variationsOpen = false;
        variants.reset();
        for (VfxPanelImage& image : variantImages) image.reset();
        ImGui::PopID();
        return;
    }
    const vfx::VfxDocument& doc = c.document->doc();
    int seed = (int)variationSeed;
    ImGui::SetNextItemWidth(Theme::dpi(90.0f));
    if (ImGui::InputInt("Seed", &seed)) variationSeed = (uint32_t)std::max(1, seed);
    ImGui::SameLine();
    if (ImGui::SmallButton("Shuffle")) variationSeed = variationSeed % 99999u + 1u;
    ImGui::SetNextItemWidth(Theme::dpi(150.0f));
    ImGui::SliderFloat("Amount", &variationAmount, 0.0f, 2.0f, "%.2f");
    if (ImGui::TreeNode("Locks")) {
        const std::vector<VfxVariationGroup> groups = vfxVariationFields(doc);
        if (groups.empty()) vfxLibpSubtle("Nothing in this effect varies.");
        for (const VfxVariationGroup& g : groups) {
            if (!ImGui::TreeNode(g.layer.c_str(), "%s", g.name.c_str())) continue;
            for (const VfxVariationField& f : g.fields) {
                bool on = std::find(locked.begin(), locked.end(), f.lock) != locked.end();
                if (ImGui::Checkbox(f.label.c_str(), &on)) {
                    locked.erase(std::remove(locked.begin(), locked.end(), f.lock), locked.end());
                    if (on) locked.push_back(f.lock);
                }
            }
            ImGui::TreePop();
        }
        ImGui::TreePop();
    }

    // the nine variants of the committed document, rendered again when it, the seed, the amount or a lock changes
    std::string key = c.document->text() + "|" + std::to_string(variationSeed) + "|" + std::to_string(variationAmount);
    for (const std::string& l : locked) key += "|" + l;
    if (key != variationKey) {
        variationKey = key;
        variationSeeds = variationGrid(doc, variationSeed, VFX_LIBP_VARIANTS);
        auto r = std::make_shared<VariantRender>();
        r->project = c.project;
        for (uint32_t s : variationSeeds) {
            VfxVariationOptions options;
            options.seed = s;
            options.amount = variationAmount;
            options.locked = locked;
            r->documents.push_back(randomize(doc, options));
        }
        r->images.resize(r->documents.size());
        r->ready.assign(r->documents.size(), false);
        r->done = r->documents.empty();
        variants = r;
        for (VfxPanelImage& image : variantImages) image.reset();
    }
    stepVariants();
    if (variants && !variants->error.empty()) vfxLibpError("The variants did not render: " + variants->error);

    const float cell = Theme::dpi(96.0f);
    ImGui::BeginDisabled(!c.document->editable());
    for (size_t i = 0; i < variationSeeds.size() && i < VFX_LIBP_VARIANTS; i++) {
        ImGui::PushID((int)i);
        if (variants && i < variants->ready.size() && variants->ready[i] && variantImages[i].empty()) variantImages[i].set(variants->images[i]);
        const uint64_t texture = variantImages[i].texture();
        bool pressed = false;
        if (texture) {
            pressed = ImGui::ImageButton("##variant", (ImTextureID)texture, ImVec2(cell, cell));
        } else {
            pressed = ImGui::Button("...", ImVec2(cell + ImGui::GetStyle().FramePadding.x * 2.0f, cell + ImGui::GetStyle().FramePadding.y * 2.0f));
        }
        ImGui::SetItemTooltip("Seed %u: click to adopt (one undo step)", variationSeeds[i]);
        if (pressed) {
            const vfx::Json ops = vfx::Json::array({vfxRandomizeOp(variationSeeds[i], variationAmount, locked)});
            apply(c, ops, "Adopt Variation " + std::to_string(variationSeeds[i]));
        }
        if (i % 3 != 2) ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    ImGui::PopID();
}

// ==================================================================== Save To Library (R84)

void VfxLibraryPanel::Impl::drawSave(const VfxDesignerContext& c) {
    ImGui::PushID("saveToLibrary");
    ImGui::TextUnformatted("Save To Library");
    const vfx::VfxDocument& doc = c.document->doc();
    const std::vector<std::string> layers = vfxLibpSelectedLayers(doc, c.selection);
    if (ImGui::RadioButton("Starter", saveForm.kind == VfxLibraryKind::Starter)) saveForm.kind = VfxLibraryKind::Starter;
    ImGui::SetItemTooltip("The whole effect");
    ImGui::SameLine();
    ImGui::BeginDisabled(layers.empty());
    if (ImGui::RadioButton("Kit", saveForm.kind == VfxLibraryKind::Kit)) saveForm.kind = VfxLibraryKind::Kit;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("The selected layers, with their paths, markers and roles");
    ImGui::SameLine();
    ImGui::BeginDisabled(layers.size() != 1);
    if (ImGui::RadioButton("Layer Preset", saveForm.kind == VfxLibraryKind::LayerPreset)) saveForm.kind = VfxLibraryKind::LayerPreset;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("The one selected layer");
    if ((saveForm.kind == VfxLibraryKind::Kit && layers.empty()) || (saveForm.kind == VfxLibraryKind::LayerPreset && layers.size() != 1))
        saveForm.kind = VfxLibraryKind::Starter;
    if (ImGui::RadioButton("Project", saveForm.scope == VfxLibraryScope::Project)) saveForm.scope = VfxLibraryScope::Project;
    ImGui::SameLine();
    if (ImGui::RadioButton("User", saveForm.scope == VfxLibraryScope::User)) saveForm.scope = VfxLibraryScope::User;
    vfxLibpInput("Name", "English name", saveForm.name, Theme::dpi(200.0f));
    vfxLibpInput("Japanese Name", "optional", saveForm.nameJa, Theme::dpi(200.0f));
    vfxLibpInput("Id", vfxLibrarySlug(saveForm.name).c_str(), saveForm.slug, Theme::dpi(200.0f));
    vfxLibpInput("Tags", "fire, impact", saveForm.tags, Theme::dpi(200.0f));
    ImGui::Checkbox("Overwrite", &saveForm.overwrite);
    if (ImGui::Button("Save")) {
        saveError.clear();
        VfxLibrary& library = VfxLibrary::get();
        const VfxLibraryWriteResult r = library.save(doc, vfxSaveRequest(saveForm, layers));
        std::string why;
        if (!r.ok) {
            saveError = r.error;
        } else if (!writeVfxLibraryFiles(c.project, saveForm.scope, r.writes, "Save To Library " + r.id, why)) {
            saveError = why;
        } else {
            message = "Saved " + r.id + " to the " + vfxLibraryScopeName(saveForm.scope) + " library.";
            // its tile renders through the thumbnail queue like every project and user item (R79)
            relist(saveForm.kind == VfxLibraryKind::Kit ? kits : saveForm.kind == VfxLibraryKind::LayerPreset ? presets : starters, true);
            saveOpen = false;
            saveForm = VfxSaveForm();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) saveOpen = false;
    vfxLibpError(saveError);
    ImGui::Separator();
    ImGui::PopID();
}

// ==================================================================== the panel

VfxLibraryPanel::VfxLibraryPanel() : impl(std::make_unique<Impl>()) {}

VfxLibraryPanel::~VfxLibraryPanel() = default;

bool VfxLibraryPanel::previewing() const {
    return impl->hover.active();
}

void VfxLibraryPanel::openVariations() {
    impl->variationsOpen = true;
    impl->variationKey.clear();
}

void VfxLibraryPanel::openSaveToLibrary() {
    impl->saveOpen = true;
    impl->saveError.clear();
}

void VfxLibraryPanel::release() {
    // the window is closing: its stage goes with it, nothing to restore
    impl->hover.end(nullptr);
    impl->candidate.clear();
    impl->thumbnails.reset();
    impl->project = nullptr;
    impl->prerendered.clear();
    impl->shown.clear();
    impl->variants.reset();
    impl->variationKey.clear();
    for (VfxPanelImage& image : impl->variantImages) image.reset();
}

void VfxLibraryPanel::draw(const VfxDesignerContext& context, ImVec2 size) {
    Impl& s = *impl;
    if (!context.document) return;
    if (context.project) VfxLibrary::get().setProject(context.project->getProjectPath());
    s.ensureThumbnails(context.project);

    std::string hovered;
    vfx::Json hoveredOps;
    if (ImGui::BeginChild("##vfxLibrary", size)) {
        if (ImGui::SmallButton("Variations...")) openVariations();
        ImGui::SameLine();
        if (ImGui::SmallButton("Save To Library...")) openSaveToLibrary();
        if (!s.message.empty()) {
            ImGui::SameLine();
            vfxLibpSubtle(s.message);
        }
        vfxLibpError(s.error);
        if (s.variationsOpen) s.drawVariations(context);
        if (s.saveOpen) s.drawSave(context);
        s.drawForms(context);

        if (ImGui::BeginTabBar("##vfxLibraryTabs")) {
            const struct {
                Impl::Tab tab;
                const char* label;
            } tabs[] = {{Impl::Tab::Starters, "Starters"}, {Impl::Tab::Kits, "Kits"}, {Impl::Tab::LayerPresets, "Layer Presets"},
                        {Impl::Tab::ColorSchemes, "Color Schemes"}, {Impl::Tab::Looks, "Looks"}, {Impl::Tab::Paths, "Paths"}};
            for (const auto& t : tabs) {
                if (!ImGui::BeginTabItem(t.label)) continue;
                if (s.tab != t.tab) {
                    s.tab = t.tab;
                    s.endHover(context);
                }
                const bool libraryKind = t.tab == Impl::Tab::Starters || t.tab == Impl::Tab::Kits || t.tab == Impl::Tab::LayerPresets;
                if (libraryKind) {
                    const char* scopes[] = {"All Scopes", "Built-in", "Project", "User"};
                    ImGui::SetNextItemWidth(Theme::dpi(110.0f));
                    ImGui::Combo("##scope", &s.scope, scopes, 4);
                }
                if (t.tab == Impl::Tab::LayerPresets) s.drawSurfaceStyles(context, hovered, hoveredOps);
                const ImVec2 rest = ImGui::GetContentRegionAvail();
                if (t.tab == Impl::Tab::Starters) s.drawKindTab(context, s.starters, rest);
                else if (t.tab == Impl::Tab::Kits) s.drawKindTab(context, s.kits, rest);
                else if (t.tab == Impl::Tab::LayerPresets) s.drawKindTab(context, s.presets, rest);
                else if (t.tab == Impl::Tab::ColorSchemes) s.drawColorSchemes(context, hovered, hoveredOps);
                else if (t.tab == Impl::Tab::Looks) s.drawLooks(context, hovered, hoveredOps);
                else s.drawPaths(context);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        vfxLibpError(s.hoverError);
    }
    ImGui::EndChild();
    s.updateHover(context, hovered, hoveredOps);
}

}
