// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The Library panel (docs/specs/S82-title-designer.md R40-R49) over S84's data (the provider of
// TitleDesignerHooks.h). Tiles on the user's own content, hover intent (150 ms after real pointer
// movement), the preview as a transient state, and the second click of a double-click ignored,
// follow Pachislop's LibraryPanel (src/ui/library/) and its previewOverride (src/store/store.ts)
// by SafEight, used with the author's permission; its tile work ran without a frame budget and
// outlived its dialog (report p7), the provider's tiles here go through the preview queue.

#include "TitleDesignerWindow.h"
#include "Theme.h"

#include "Project.h"
#include "external/IconsFontAwesome6.h"
#include "profiler/Profile.h"
#include "titleart/TitleArtHash.h"
#include "titleart/TitleArtOps.h"
#include "titleart/TitlePreviewQueue.h"
#include "titleart/designer/TitleLayerThumbnails.h"
#include "titleart/designer/TitleSearchFold.h"
#include "window/EditorModal.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <random>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace ta = jasperengine::titleart;

namespace {

    std::string str(const ta::Json& object, const char* key) {
        auto it = object.find(key);
        return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
    }

    bool itemMatches(const titledesigner::LibraryItem& item, const std::string& foldedQuery) {
        if (foldedQuery.empty()) return true;
        if (titledesigner::foldForSearch(item.name).find(foldedQuery) != std::string::npos) return true;
        if (titledesigner::foldForSearch(item.family).find(foldedQuery) != std::string::npos) return true;
        for (const std::string& t : item.terms) {
            if (titledesigner::foldForSearch(t).find(foldedQuery) != std::string::npos) return true;
        }
        return false;
    }

}

titledesigner::LibraryApplyOptions TitleDesignerWindow::libraryOptions(titledesigner::LibraryTab tab) const {
    titledesigner::LibraryApplyOptions options;
    const titledesigner::DocumentView* v = viewOrNull();
    options.applyFont = v && v->applyFont;
    options.keepColorScheme = !v || v->keepColorScheme;
    const std::vector<std::string> layers = doc.selectedLayers();
    if (tab == titledesigner::LibraryTab::ColorSchemes) {
        // Whole Title when the selection is empty or a group, Selected Layers otherwise (R45)
        bool groupOnly = !layers.empty();
        for (const std::string& id : layers) {
            const ta::Json* layer = titledesigner::layerById(doc.committed(), id);
            groupOnly = groupOnly && layer && ta::layerTypeOf(*layer) == ta::LayerType::Group;
        }
        const std::string scope = v ? v->colorSchemeScope : std::string();
        options.wholeTitle = scope == "whole" || (scope.empty() && (layers.empty() || groupOnly));
    }
    if (!options.wholeTitle) options.layers = layers;
    if (options.layers.empty() && tab == titledesigner::LibraryTab::Looks) {
        // nothing selected: the topmost text layer; with none, the Look adds a text (R41)
        std::string top;
        ta::forEachLayer(doc.committed().root, [&](const ta::Json& l, const ta::Json*, int) {
            if (ta::layerTypeOf(l) == ta::LayerType::Text) top = str(l, "id");
            return true;
        });
        if (!top.empty()) options.layers.push_back(top);
    }
    return options;
}

std::string TitleDesignerWindow::libraryTargetKey() const {
    JE_PROFILE_SCOPE("TD libraryTargetKey");
    // the target layer's content key: moving it or editing another layer invalidates no tile (R46)
    const titledesigner::LibraryApplyOptions options = libraryOptions(titledesigner::LibraryTab::Looks);
    if (options.layers.empty()) return "sample";
    // (the committed document: a hover preview is not a new target)
    const std::pair<const void*, uint64_t> key{doc.document().get(), doc.changeCount()};
    if (key != committedHashesKey) {
        committedHashesKey = key;
        committedHashes = ta::hashTitleArt(doc.committed());
        documentPasses++;
    }
    auto it = committedHashes.layers.find(options.layers.back());
    if (it == committedHashes.layers.end()) return "sample";
    // the layer's text after a '|': S84 picks the baked first paint of its script (S84 R33)
    const ta::Json* layer = titledesigner::layerById(doc.committed(), options.layers.back());
    return std::to_string(it->second.content) + "|" + (layer ? layer->value("text", std::string()) : std::string());
}

bool TitleDesignerWindow::applyLibraryItem(titledesigner::LibraryTab tab, const titledesigner::LibraryItem& item, bool preview) {
    titledesigner::TitleLibraryProvider* library = this->library();
    if (!library || !doc.editable()) return false;
    if (!item.disabledReason.empty()) {
        reportError(item.disabledReason);
        return false;
    }
    const titledesigner::LibraryApplyOptions options = libraryOptions(tab);
    titledesigner::PreviewItem p;
    p.kind = tab == titledesigner::LibraryTab::Looks ? titledesigner::PreviewItem::Kind::Look : tab == titledesigner::LibraryTab::ColorSchemes ? titledesigner::PreviewItem::Kind::ColorScheme : titledesigner::PreviewItem::Kind::Template;
    p.id = item.id;
    p.label = item.name;
    // the same S84 function, the same arguments, the same document (R44)
    p.ops = library->applyOps(tab, item, options);
    p.stepName = library->stepName(tab, item, options);
    std::string error;
    if (preview) return doc.setPreview(p, &error);
    // templates on a document with content first ask (R43)
    if (tab == titledesigner::LibraryTab::Templates && !contentEmpty() && pendingTemplate != item.id) {
        pendingTemplate = item.id;
        return false;
    }
    pendingTemplate.clear();
    const ta::TitleArtDoc before = doc.committed();
    bool ok = false;
    if (doc.preview() && doc.preview()->id == item.id && doc.preview()->ops == p.ops) ok = doc.commitPreview(&error);
    else ok = doc.commit(p.ops, p.stepName, &error);
    if (!ok) {
        reportError(error);
        return false;
    }
    library->recordApply(tab, item.id);
    // the structure a Look adds is named in a toast; the applied layer stays selected (R75)
    const std::string note = library->structureNote(before, doc.committed());
    if (!note.empty()) {
        toasts.push_back(p.stepName + " " + note);
        toastUntil = now() + 6.0;
    }
    if (tab == titledesigner::LibraryTab::Templates) {
        // the layer of the template's `title` placeholder, so the first Look click restyles it (R5)
        std::string title = library->titleLayer(doc.committed());
        if (title.empty()) {
            ta::forEachLayer(doc.committed().root, [&](const ta::Json& l, const ta::Json*, int) {
                if (ta::layerTypeOf(l) == ta::LayerType::Text) title = str(l, "id");
                return true;
            });
        }
        if (!title.empty()) doc.selectOne({titledesigner::NodeKind::Layer, title, {}, {}});
    } else if (!options.layers.empty()) {
        std::vector<titledesigner::NodeRef> kept;
        for (const std::string& id : options.layers) {
            if (titledesigner::layerById(doc.committed(), id)) kept.push_back({titledesigner::NodeKind::Layer, id, {}, {}});
        }
        doc.select(kept);
    } else {
        // a Look with nothing to apply to added a text: select it
        for (const std::string& id : doc.newIds("layer")) {
            if (titledesigner::layerById(doc.committed(), id)) {
                doc.selectOne({titledesigner::NodeKind::Layer, id, {}, {}});
                break;
            }
        }
    }
    return true;
}

titledesigner::TitleLibraryProvider* TitleDesignerWindow::library() const {
    return titledesigner::libraryProvider();
}

titledesigner::LibraryTile TitleDesignerWindow::libraryTile(titledesigner::LibraryTab tab, const titledesigner::LibraryItem& item, float width, float height, bool visible) {
    JE_PROFILE_SCOPE("TD libraryTile");
    titledesigner::LibraryTile out;
    titledesigner::TitleLibraryProvider* library = this->library();
    if (!libraryTiles || !library || !geometry || !doc.isOpen()) return out;
    const titledesigner::LibraryApplyOptions options = libraryOptions(tab);
    std::string targets = options.wholeTitle ? std::string("*") : std::string();
    for (const std::string& id : options.layers) targets += id + ",";
    const std::string slot = std::string(libraryTabName(tab)) + ":" + item.id;
    const std::string key = std::to_string(doc.changeCount()) + "|" + targets;
    LibraryTileSource& source = libraryTileSources[slot];
    if (source.key != key) {
        // the user's own layer with the item applied: the ops a click commits (R41, R44)
        source = LibraryTileSource();
        source.key = key;
        const ta::Json ops = library->applyOps(tab, item, options);
        TitleOpsResult applied = ops.empty() ? TitleOpsResult() : TitleArtOps::apply(doc.committed(), ops);
        if (!applied.ok) {
            source.failed = ops.empty() ? std::string("Nothing it applies to") : applied.error();
        } else {
            std::string layer = options.layers.empty() ? std::string() : options.layers.back();
            if (layer.empty()) {
                // a Color Scheme on the whole title, or the text a Look adds: the topmost text
                ta::forEachLayer(applied.doc.root, [&](const ta::Json& l, const ta::Json*, int) {
                    if (ta::layerTypeOf(l) == ta::LayerType::Text) layer = str(l, "id");
                    return true;
                });
            }
            const ta::Json* target = layer.empty() ? nullptr : titledesigner::layerById(applied.doc, layer);
            if (target) {
                titledesigner::TitleRect bounds = geometry->contentBounds(*target, applied.doc);
                // the Look's reach: rims, glow and shadow around the letters
                const double pad = std::max(40.0, bounds.height * 0.35);
                bounds = {bounds.x - pad, bounds.y - pad, bounds.width + 2.0 * pad, bounds.height + 2.0 * pad};
                const ta::TitleArtHashes hashes = ta::hashTitleArt(applied.doc);
                auto hash = hashes.layers.find(layer);
                source.content = hash != hashes.layers.end() ? hash->second.content : 0;
                source.layer = layer;
                source.bounds = bounds;
                source.doc = std::make_shared<const ta::TitleArtDoc>(std::move(applied.doc));
            } else {
                source.failed = "Nothing it applies to";
            }
        }
    }
    if (!source.failed.empty() || !source.doc) {
        out.failed = source.failed;
        return out;
    }
    const int pixels = (int)std::round(std::max(width, height) * std::min(2.0f, displayScale));
    out.texture = libraryTiles->thumbnail(slot, source.doc, source.layer, source.bounds, source.content, pixels, visible, TitlePreviewPriority::Tiles);
    const ImVec2 size = libraryTiles->pictureSize(slot);
    out.width = size.x;
    out.height = size.y;
    out.live = true;
    out.pending = libraryTiles->pending(slot);
    return out;
}

void TitleDesignerWindow::drawLibrary(float width, float height) {
    JE_PROFILE_SCOPE("TD drawLibrary");
    titledesigner::TitleLibraryProvider* library = this->library();
    if (!library || !doc.isOpen() || newerVersion()) return;
    titledesigner::DocumentView& v = view();
    titledesigner::LibraryTab tab = titledesigner::LibraryTab::Looks;
    titledesigner::libraryTabFromName(v.libraryTab, tab);
    ImGui::BeginChild("##library", ImVec2(width, height), true, ImGuiWindowFlags_NoScrollbar);
    regionFocus(RegionLibrary);
    // the header names what a click does (R40)
    const titledesigner::LibraryApplyOptions options = libraryOptions(tab);
    std::string applies;
    if (tab == titledesigner::LibraryTab::Templates) applies = "Replaces the whole title";
    else if (options.wholeTitle) applies = "Applies to the whole title";
    else if (options.layers.empty()) applies = "Adds a text in this look";
    else if (options.layers.size() == 1) {
        const ta::Json* layer = titledesigner::layerById(doc.shown(), options.layers[0]);
        const ta::LayerType type = layer ? ta::layerTypeOf(*layer) : ta::LayerType::Unknown;
        const std::string name = layer ? (type == ta::LayerType::Text ? str(*layer, "text") : str(*layer, "name")) : std::string();
        applies = "Applies to \"" + name + "\" (" + ta::layerTypeLabel(type) + ")";
    } else {
        applies = "Applies to " + std::to_string(options.layers.size()) + " layers";
    }
    // R3: below 960 px the Library is its header bar; a click opens it for this session
    const bool narrow = width < 960.0f * std::max(1.0f, ImGui::GetFontSize() / 16.0f);
    const bool collapsed = settings.libraryCollapsed || (narrow && !libraryNarrowOpen);
    if (ImGui::ArrowButton("##libcollapse", collapsed ? ImGuiDir_Up : ImGuiDir_Down)) {
        if (narrow && !settings.libraryCollapsed) {
            libraryNarrowOpen = !libraryNarrowOpen;
        } else {
            settings.libraryCollapsed = !settings.libraryCollapsed;
            if (!settings.libraryCollapsed && narrow) libraryNarrowOpen = true;
            settings.save();
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(collapsed ? "Show the Library" : "Hide the Library");
    libraryShown = !collapsed;
    ImGui::SameLine();
    for (titledesigner::LibraryTab t : {titledesigner::LibraryTab::Looks, titledesigner::LibraryTab::ColorSchemes, titledesigner::LibraryTab::Templates}) {
        const char* label = t == titledesigner::LibraryTab::Looks ? "Looks" : t == titledesigner::LibraryTab::ColorSchemes ? "Color Schemes" : "Templates";
        if (t != titledesigner::LibraryTab::Looks) ImGui::SameLine(0, 10.0f * ImGui::GetFontSize() / 16.0f);
        if (ImGui::Selectable(label, tab == t, 0, ImVec2(ImGui::CalcTextSize(label).x, 0))) {
            v.libraryTab = titledesigner::libraryTabName(t);
            tab = t;
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", applies.c_str());
    if (collapsed) {
        ImGui::EndChild();
        return;
    }
    // search, families, dimension, tile size, Apply Font, Keep Color Scheme, Random Look; a control
    // that does not fit the line starts the next one
    const float rightEdge = ImGui::GetWindowContentRegionMax().x;
    auto wrap = [rightEdge](float w) {
        if (ImGui::GetCursorPosX() + w > rightEdge) ImGui::NewLine();
    };
    auto checkWidth = [](const char* label) { return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x; };
    ImGui::SameLine();
    wrap(160.0f);
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), "%s", v.libraryQuery.c_str());
    ImGui::SetNextItemWidth(Theme::dpi(160.0f));
    if (ImGui::InputTextWithHint("##libsearch", ICON_FA_MAGNIFYING_GLASS " Search", buffer, sizeof(buffer))) v.libraryQuery = buffer;
    ImGui::SameLine();
    wrap(70.0f);
    ImGui::SetNextItemWidth(Theme::dpi(70.0f));
    const char* dims[] = {"All", "2D", "3D"};
    int dim = v.libraryDimension == "2d" ? 1 : v.libraryDimension == "3d" ? 2 : 0;
    if (ImGui::Combo("##libdim", &dim, dims, 3)) v.libraryDimension = dim == 1 ? "2d" : dim == 2 ? "3d" : "all";
    ImGui::SameLine();
    wrap(checkWidth("S") + checkWidth("M") + checkWidth("L") + 2.0f * ImGui::GetStyle().ItemSpacing.x);
    for (const char* size : {"s", "m", "l"}) {
        if (ImGui::RadioButton(size == std::string("s") ? "S" : size == std::string("m") ? "M" : "L", v.tileSize == size)) v.tileSize = size;
        ImGui::SameLine();
    }
    if (tab == titledesigner::LibraryTab::Looks) {
        wrap(checkWidth("Apply Font"));
        ImGui::Checkbox("Apply Font", &v.applyFont);
        ImGui::SameLine();
        wrap(checkWidth("Keep Color Scheme"));
        ImGui::Checkbox("Keep Color Scheme", &v.keepColorScheme);
        ImGui::SameLine();
    }
    if (tab == titledesigner::LibraryTab::ColorSchemes) {
        const bool whole = options.wholeTitle;
        wrap(checkWidth("Selected Layers"));
        if (ImGui::RadioButton("Selected Layers", !whole)) v.colorSchemeScope = "selected";
        ImGui::SameLine();
        wrap(checkWidth("Whole Title"));
        if (ImGui::RadioButton("Whole Title", whole)) v.colorSchemeScope = "whole";
        ImGui::SameLine();
    }
    std::vector<titledesigner::LibraryItem> items = library->items(tab);
    // family chips with match counts
    const std::string folded = titledesigner::foldForSearch(v.libraryQuery);
    std::vector<titledesigner::LibraryItem> filtered;
    for (const titledesigner::LibraryItem& item : items) {
        if (!itemMatches(item, folded)) continue;
        if (v.libraryDimension != "all" && !item.dimension.empty() && item.dimension != v.libraryDimension) continue;
        filtered.push_back(item);
    }
    if (tab == titledesigner::LibraryTab::Looks) wrap(ImGui::CalcTextSize(ICON_FA_DICE " Random Look").x + ImGui::GetStyle().FramePadding.x * 2.0f);
    if (tab == titledesigner::LibraryTab::Looks && ImGui::Button(ICON_FA_DICE " Random Look") && !filtered.empty() && doc.editable()) {
        static std::mt19937 random(std::random_device{}());
        const titledesigner::LibraryItem& pick = filtered[random() % filtered.size()];
        applyLibraryItem(tab, pick, false);
    }
    ImGui::SameLine();
    if (library->savesItems() && ImGui::Button(ICON_FA_ELLIPSIS "###libmenu")) ImGui::OpenPopup("##libmenu");
    if (ImGui::BeginPopup("##libmenu")) {
        if (ImGui::MenuItem("Save As Look...")) {
            saveAsTab = titledesigner::LibraryTab::Looks;
            saveAsOpen = true;
        }
        if (ImGui::MenuItem("Save As Color Scheme...")) {
            saveAsTab = titledesigner::LibraryTab::ColorSchemes;
            saveAsOpen = true;
        }
        if (ImGui::MenuItem("Save As Template...")) {
            saveAsTab = titledesigner::LibraryTab::Templates;
            saveAsOpen = true;
        }
        ImGui::EndPopup();
    }
    if (saveAsOpen && library->drawSaveAs(saveAsTab, doc)) saveAsOpen = false;
    std::map<std::string, int> familyCounts;
    for (const titledesigner::LibraryItem& item : filtered) familyCounts[item.family]++;
    const std::string allChip = "All (" + std::to_string(filtered.size()) + ")";
    wrap(ImGui::CalcTextSize(allChip.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f);
    if (ImGui::SmallButton((allChip + "###famall").c_str())) v.libraryFamily.clear();
    for (const std::string& family : library->families()) {
        if (!familyCounts.count(family)) continue;
        const std::string chip = family + " (" + std::to_string(familyCounts[family]) + ")";
        ImGui::SameLine(0, 2);
        wrap(ImGui::CalcTextSize(chip.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        const bool on = v.libraryFamily == family;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(chip.c_str())) v.libraryFamily = on ? std::string() : family;
        if (on) ImGui::PopStyleColor();
    }
    if (!v.libraryFamily.empty()) {
        filtered.erase(std::remove_if(filtered.begin(), filtered.end(), [&](const titledesigner::LibraryItem& i) { return i.family != v.libraryFamily; }), filtered.end());
    }
    // Favorites and Recent first when no filter is on (R40)
    if (folded.empty() && v.libraryFamily.empty()) {
        std::vector<titledesigner::LibraryItem> first, rest;
        const std::vector<std::string> recents = library->recents(tab);
        for (const titledesigner::LibraryItem& item : filtered) {
            const bool pinned = library->isFavorite(tab, item.id) || std::find(recents.begin(), recents.end(), item.id) != recents.end();
            (pinned ? first : rest).push_back(item);
        }
        first.insert(first.end(), rest.begin(), rest.end());
        filtered = first;
    }

    // the target's key: requests wait until it has been stable 300 ms (R46)
    const std::string key = libraryTargetKey();
    if (key != targetKey) {
        targetKey = key;
        targetKeySince = now();
    }
    const bool keyStable = now() - targetKeySince >= 0.3;
    const float scale = ImGui::GetFontSize() / 16.0f;
    const ImVec2 tile = v.tileSize == "s" ? ImVec2(120, 68) : v.tileSize == "l" ? ImVec2(240, 135) : ImVec2(160, 90);
    const ImVec2 tileSize(tile.x * scale, tile.y * scale);
    ImGui::BeginChild("##tiles", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
    if (items.empty()) {
        ImGui::TextDisabled(tab == titledesigner::LibraryTab::Templates ? "No Templates in this project yet" : "Nothing here yet");
    } else if (filtered.empty()) {
        const char* noun = tab == titledesigner::LibraryTab::Looks ? "Looks" : tab == titledesigner::LibraryTab::ColorSchemes ? "Color Schemes" : "Templates";
        ImGui::TextDisabled("No %s match \"%s\"", noun, v.libraryQuery.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) {
            v.libraryQuery.clear();
            v.libraryFamily.clear();
        }
    }
    const float visibleRight = ImGui::GetWindowPos().x + ImGui::GetWindowWidth();
    const ImVec2 mouse = ImGui::GetMousePos();
    const bool mouseMoved = mouse.x != libraryHoverMouse.x || mouse.y != libraryHoverMouse.y;
    std::string hoveredNow;
    for (size_t i = 0; i < filtered.size(); i++) {
        const titledesigner::LibraryItem& item = filtered[i];
        if (i) ImGui::SameLine();
        ImGui::PushID(item.id.c_str());
        const ImVec2 p = ImGui::GetCursorScreenPos();
        // visible tiles and the next screen only
        const bool visibleTile = p.x < visibleRight && p.x + tileSize.x > ImGui::GetWindowPos().x;
        const bool nextScreen = p.x < visibleRight + ImGui::GetWindowWidth();
        const bool clicked = ImGui::InvisibleButton("##tile", tileSize);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool highlighted = (int)i == libraryHighlight;
        dl->AddRectFilled(p, ImVec2(p.x + tileSize.x, p.y + tileSize.y), IM_COL32(44, 44, 50, 255), 4.0f);
        if (keyStable && (visibleTile || nextScreen)) {
            const titledesigner::LibraryTile t = library->tile(tab, item, targetKey, tileSize.x, tileSize.y, visibleTile);
            if (t.texture) {
                const float fit = std::min(tileSize.x / std::max(1.0f, t.width), tileSize.y / std::max(1.0f, t.height));
                const ImVec2 size(t.width * fit, t.height * fit);
                const ImVec2 o(p.x + (tileSize.x - size.x) * 0.5f, p.y + (tileSize.y - size.y) * 0.5f);
                // the baked first paint shows at 50 % with a spinner, never as the user's text (R47)
                dl->AddImage(t.texture, o, ImVec2(o.x + size.x, o.y + size.y), ImVec2(0, 0), ImVec2(1, 1), t.live ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 128));
            }
            if (t.pending || !t.live) {
                const float a = (float)now() * 6.0f;
                dl->AddCircle(ImVec2(p.x + tileSize.x - 10.0f, p.y + 10.0f), 5.0f, IM_COL32(255, 255, 255, 120), 12, 2.0f);
                dl->AddLine(ImVec2(p.x + tileSize.x - 10.0f, p.y + 10.0f), ImVec2(p.x + tileSize.x - 10.0f + std::cos(a) * 5.0f, p.y + 10.0f + std::sin(a) * 5.0f),
                            IM_COL32(255, 255, 255, 220), 2.0f);
            }
            if (!t.failed.empty()) {
                dl->AddText(ImVec2(p.x + 6.0f, p.y + tileSize.y * 0.4f), IM_COL32(240, 120, 100, 255), "Render failed");
                if (hovered) ImGui::SetTooltip("%s", t.failed.c_str());
            }
        }
        dl->AddText(ImVec2(p.x + 4.0f, p.y + tileSize.y - ImGui::GetFontSize() - 2.0f), IM_COL32(230, 230, 230, 230), item.name.c_str());
        if (item.user) dl->AddText(ImVec2(p.x + 4.0f, p.y + 2.0f), IM_COL32(120, 200, 255, 255), "user");
        if (!item.convertsTo.empty()) {
            const std::string badge = item.convertsTo == "3d" ? "\xE2\x86\x92" "3D" : "\xE2\x86\x92" "2D";
            dl->AddText(ImVec2(p.x + tileSize.x - 28.0f, p.y + tileSize.y - ImGui::GetFontSize() - 2.0f), IM_COL32(255, 210, 100, 255), badge.c_str());
        }
        const bool favorite = library->isFavorite(tab, item.id);
        const ImVec2 star(p.x + tileSize.x - 18.0f, p.y + 2.0f);
        dl->AddText(star, favorite ? IM_COL32(255, 210, 60, 255) : IM_COL32(200, 200, 200, hovered ? 200 : 0), favorite ? ICON_FA_STAR : ICON_FA_STAR);
        if (highlighted || hovered) dl->AddRect(p, ImVec2(p.x + tileSize.x, p.y + tileSize.y), IM_COL32(90, 160, 255, 255), 4.0f, 0, 2.0f);
        if (!item.disabledReason.empty()) {
            dl->AddRectFilled(p, ImVec2(p.x + tileSize.x, p.y + tileSize.y), IM_COL32(0, 0, 0, 120), 4.0f);
            if (hovered) ImGui::SetTooltip("%s", item.disabledReason.c_str());
        } else if (hovered && !item.convertsTo.empty()) {
            ImGui::SetTooltip("Converts the layer to %s (undoable)", item.convertsTo == "3d" ? "3D" : "2D");
        }
        if (hovered) {
            hoveredNow = item.id;
            if (clicked && mouse.x >= star.x && mouse.y <= star.y + ImGui::GetFontSize()) {
                library->setFavorite(tab, item.id, !favorite);
            } else if (clicked) {
                // the second click of a double-click is ignored (R43)
                const bool second = lastLibraryClickId == item.id && now() - lastLibraryClick < ImGui::GetIO().MouseDoubleClickTime;
                lastLibraryClick = now();
                lastLibraryClickId = item.id;
                if (!second) applyLibraryItem(tab, item, false);
            }
            if (item.user && ImGui::BeginPopupContextItem("##usermenu")) {
                std::string error;
                if (ImGui::MenuItem("Delete")) library->deleteItem(tab, item.id, &error);
                ImGui::EndPopup();
                if (!error.empty()) reportError(error);
            }
        }
        ImGui::PopID();
    }
    if (pendingTemplate.size()) {
        ImGui::OpenPopup("Replace the whole title?###replacetitle");
    }
    if (EditorModal::begin("Replace the whole title?###replacetitle", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        EditorModal::message("Replace the whole title? Undo brings it back.");
        ImGui::TextUnformatted("Replace the whole title? Undo brings it back.");
        if (EditorModal::button("Replace", "yes")) {
            for (const titledesigner::LibraryItem& item : items) {
                if (item.id == pendingTemplate) {
                    applyLibraryItem(titledesigner::LibraryTab::Templates, item, false);
                    break;
                }
            }
            pendingTemplate.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (EditorModal::button("Cancel", "cancel")) {
            pendingTemplate.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // keys (R49): arrows move the highlight and preview at once, Enter applies, Esc restores
    const bool libraryFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
    bool arrowed = false;
    if (libraryFocused && !filtered.empty()) {
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
            libraryHighlight = std::min((int)filtered.size() - 1, libraryHighlight + 1);
            arrowed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
            libraryHighlight = std::max(0, libraryHighlight - 1);
            arrowed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) {   // shortcut-lint: allow list navigation in the focused strip, as its arrows
            libraryHighlight = 0;
            arrowed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_End)) {   // shortcut-lint: allow list navigation in the focused strip, as its arrows
            libraryHighlight = (int)filtered.size() - 1;
            arrowed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) && libraryHighlight >= 0) applyLibraryItem(tab, filtered[(size_t)libraryHighlight], false);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            doc.clearPreview();
            libraryHighlight = -1;
            ImGui::SetWindowFocus(nullptr);
        }
    }
    // hover with intent: 150 ms after the pointer moved at least 1 px over the tile; a list
    // scrolling under a still pointer or a zero-movement enter never previews (R42)
    if (hoveredNow != libraryHover) {
        libraryHover = hoveredNow;
        libraryHoverSince = now();
        libraryHoverMoved = false;
        libraryHoverMouse = mouse;
        if (hoveredNow.empty() && !arrowed && doc.preview() &&
            (doc.preview()->kind == titledesigner::PreviewItem::Kind::Look || doc.preview()->kind == titledesigner::PreviewItem::Kind::ColorScheme ||
             doc.preview()->kind == titledesigner::PreviewItem::Kind::Template)) {
            doc.clearPreview();
        }
    } else if (!hoveredNow.empty() && mouseMoved) {
        if (!libraryHoverMoved) libraryHoverSince = now();
        libraryHoverMoved = true;
        libraryHoverMouse = mouse;
    }
    if (!libraryHover.empty() && libraryHoverMoved && now() - libraryHoverSince >= 0.15) {
        for (const titledesigner::LibraryItem& item : filtered) {
            if (item.id == libraryHover && (!doc.preview() || doc.preview()->id != item.id)) applyLibraryItem(tab, item, true);
        }
    }
    if (arrowed && libraryHighlight >= 0) applyLibraryItem(tab, filtered[(size_t)libraryHighlight], true);
    ImGui::EndChild();
    ImGui::EndChild();
}
