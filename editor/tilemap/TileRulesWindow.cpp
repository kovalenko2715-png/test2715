// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRulesWindow.h"

#include "Backend.h"
#include "Out.h"
#include "Project.h"
#include "Theme.h"
#include "external/IconsFontAwesome6.h"
#include "shortcuts/CommandCatalog.h"
#include "texture/TextureData.h"
#include "tilemap/TilePageTextures.h"
#include "tilemap/TileRuleTemplates.h"
#include "tilemap/TileRulesEdit.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TileRulesSceneLink.h"
#include "util/UIProbe.h"
#include "widget/ColorField.h"
#include "window/EditorModal.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;

// file-local helpers in a namespace of their own: unity builds merge the editor's sources
namespace jasperengine::editor::tileruleswindow {

using namespace jasperengine::editor::tilemap;
namespace fs = std::filesystem;

    constexpr float kSheetZoom = 2.0f;

    std::string readText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    }

    ImU32 colorOf(const std::string& hex, int alpha = 255) {
        uint8_t rgb[3] = {200, 200, 200};
        ruleswindow::parseHexColor(hex, rgb);
        return IM_COL32(rgb[0], rgb[1], rgb[2], alpha);
    }

    void rgbOf(const std::string& hex, float out[3]) {
        uint8_t rgb[3] = {255, 255, 255};
        ruleswindow::parseHexColor(hex, rgb);
        for (int c = 0; c < 3; c++) out[c] = (float)rgb[c] / 255.0f;
    }

    std::string hexOf(const float rgb[3]) {
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", (int)std::lround(std::clamp(rgb[0], 0.0f, 1.0f) * 255.0f),
                      (int)std::lround(std::clamp(rgb[1], 0.0f, 1.0f) * 255.0f), (int)std::lround(std::clamp(rgb[2], 0.0f, 1.0f) * 255.0f));
        return buffer;
    }

    std::string idOf(const char* label, const char* prefix, long long n) {
        return std::string(label) + "##" + prefix + std::to_string(n);
    }

    bool comboOf(const char* label, int* index, const std::vector<std::string>& items) {
        bool changed = false;
        const int shown = std::clamp(*index, 0, std::max(0, (int)items.size() - 1));
        if (ImGui::BeginCombo(label, items.empty() ? "" : items[(size_t)shown].c_str())) {
            for (size_t i = 0; i < items.size(); i++) {
                if (ImGui::Selectable(items[i].c_str(), (int)i == shown)) {
                    *index = (int)i;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        return changed;
    }

    // the copied rules or group, shared by every Tile Rules asset the window opens
    ruleswindow::RulesClipboard& clipboard() {
        static ruleswindow::RulesClipboard instance;
        return instance;
    }

    // the outside choices: [Inherit (rules only),] Extend, Empty, Fail, then the values
    std::vector<std::string> outsideLabels(const TileRulesData& data, bool rule) {
        std::vector<std::string> labels;
        if (rule) labels.push_back("Rule Layer's");
        labels.insert(labels.end(), {"Extend", "Empty", "Fail"});
        for (const TileValueDef& def : data.values) labels.push_back(def.name);
        return labels;
    }

    int outsideIndex(const TileRulesData& data, const TileOutside& outside, bool rule) {
        const int base = rule ? 1 : 0;
        switch (outside.mode) {
            case TileOutside::Mode::Inherit: return 0;
            case TileOutside::Mode::Extend: return base;
            case TileOutside::Mode::Empty: return base + 1;
            case TileOutside::Mode::Fail: return base + 2;
            case TileOutside::Mode::Value:
                for (size_t i = 0; i < data.values.size(); i++) {
                    if (data.values[i].value == outside.value) return base + 3 + (int)i;
                }
                return base;
        }
        return 0;
    }

    TileOutside outsideAt(const TileRulesData& data, int index, bool rule) {
        const int base = rule ? 1 : 0;
        if (rule && index == 0) return TileOutside{};
        if (index == base) return TileOutside{TileOutside::Mode::Extend, 0};
        if (index == base + 1) return TileOutside{TileOutside::Mode::Empty, 0};
        if (index == base + 2) return TileOutside{TileOutside::Mode::Fail, 0};
        const int value = index - base - 3;
        if (value >= 0 && (size_t)value < data.values.size()) return TileOutside{TileOutside::Mode::Value, data.values[(size_t)value].value};
        return TileOutside{TileOutside::Mode::Extend, 0};
    }

    // the distinct group names of the value table, in table order
    std::vector<std::string> valueGroups(const TileRulesData& data) {
        std::vector<std::string> groups;
        for (const TileValueDef& def : data.values) {
            if (!def.group.empty() && std::find(groups.begin(), groups.end(), def.group) == groups.end()) groups.push_back(def.group);
        }
        return groups;
    }

    // the tileset a rule layer draws with (null without one)
    std::shared_ptr<const TilesetRuntime> tilesetOf(const TileRuleLayer& layer) {
        if (layer.tileset.path.empty() && layer.tileset.guid.isNull()) return nullptr;
        return TilesetPool::get(TileRulesPool::pathOf(layer.tileset));
    }

    // tilerules::validate against each rule layer's tileset
    std::vector<TilesetProblem> validated(const TileRulesData& data) {
        std::vector<std::shared_ptr<const TilesetRuntime>> tilesets;
        std::vector<const TilesetData*> tilesetData;
        for (const TileRuleLayer& layer : data.layers) {
            tilesets.push_back(tilesetOf(layer));
            tilesetData.push_back(tilesets.back() && tilesets.back()->data ? tilesets.back()->data.get() : nullptr);
        }
        std::vector<TilesetProblem> problems;
        tilerules::validate(data, problems, &tilesetData);
        return problems;
    }

    // the pattern cells and the rule's tile, drawn into a box `height` high at `min`
    void drawThumbnail(ImDrawList* list, ImVec2 min, float height, const TileRulesData& data, const TileRule& rule, const TilesetRuntime* tileset) {
        const std::vector<ruleswindow::ThumbnailCell> cells = ruleswindow::patternThumbnail(data, rule.pattern);
        const int side = std::max(rule.pattern.side, 1);
        const float cell = std::floor(height / (float)std::max(side, 3));
        const float size = cell * (float)side;
        const ImVec2 origin(min.x, min.y + (height - size) * 0.5f);
        list->AddRectFilled(min, ImVec2(min.x + height, min.y + height), IM_COL32(36, 38, 44, 255));
        for (int row = 0; row < side; row++) {
            for (int column = 0; column < side; column++) {
                const size_t at = (size_t)(row * side + column);
                if (at >= cells.size()) continue;
                const ImVec2 a(origin.x + (float)column * cell, origin.y + (float)row * cell);
                const ImVec2 b(a.x + cell, a.y + cell);
                const ruleswindow::ThumbnailCell& c = cells[at];
                if (c.rgba[3] > 0) list->AddRectFilled(a, b, IM_COL32(c.rgba[0], c.rgba[1], c.rgba[2], c.rgba[3]));
                if (c.negated) list->AddLine(a, b, IM_COL32(230, 60, 60, 255), 1.5f);
            }
        }
        if (!tileset) return;
        const int32_t tile = ruleswindow::thumbnailTile(rule);
        const TileRenderInfo* info = tileset->tile(tile);
        if (!info) return;
        const float zoom = height / (float)std::max({info->width, info->height, 1});
        drawTileImage(list, ImVec2(min.x + height + Theme::dpi(4.0f), min.y), zoom, *tileset, tile);
    }

}


namespace jasperengine::editor::tilemap {

namespace fs = std::filesystem;
namespace trw = jasperengine::editor::tileruleswindow;

TileRulesWindow::TileRulesWindow(Project* project): project(project) {
}

void TileRulesWindow::setOpen(bool open) {
    if (open && !windowOpen) focusRequested = true;
    windowOpen = open;
}

bool TileRulesWindow::takesKeys() const {
    return windowOpen && focused && !ImGui::GetIO().WantTextInput;
}

void TileRulesWindow::resetForProjectSwitch() {
    windowOpen = false;
    file.clear();
    assetPath.clear();
    loaded = false;
    document = TileRulesData();
    pending.reset();
    documentText.clear();
    notice.clear();
    problems.clear();
    selectedLayer = 0;
    selectedGroup = -1;
    selectedRuleId = -1;
    layerAfterEdit = -1;
    hasCoverage = false;
    coverage = TileRulesCoverageView();
    preview.key.clear();
    dialogPreview.key.clear();
}

void TileRulesWindow::open(const fs::path& target) {
    fs::path absolute = target;
    if (absolute.is_relative()) absolute = project->getAssetsPath() / absolute;
    const bool same = absolute == file;
    file = absolute;
    assetPath = project->normalizeToAssetsRelative(absolute).generic_string();
    if (!same) {
        selectedLayer = 0;
        selectedGroup = -1;
        selectedRuleId = -1;
        notice.clear();
    }
    reload();
    setOpen(true);
    focusRequested = true;
}

void TileRulesWindow::editRules(const fs::path& target, const std::string& ruleLayer) {
    open(target);
    const int layer = document.findLayer(ruleLayer);
    if (layer >= 0 && layer != selectedLayer) {
        selectedLayer = layer;
        selectedGroup = -1;
        selectedRuleId = -1;
    }
}

TileRulesSelection TileRulesWindow::selectedRule() const {
    TileRulesSelection out;
    if (!loaded) return out;
    out.assetPath = assetPath;
    if (selectedLayer >= 0 && (size_t)selectedLayer < document.layers.size()) out.ruleLayer = document.layers[(size_t)selectedLayer].name;
    out.ruleId = selectedRuleId;
    return out;
}

void TileRulesWindow::selectRule(int ruleId) {
    int layer = -1, group = -1;
    if (!document.findRule(ruleId, &layer, &group)) return;
    selectedLayer = layer;
    selectedGroup = group;
    selectedRuleId = ruleId;
}

void TileRulesWindow::showCoverage(TileRulesCoverageView view) {
    coverage = std::move(view);
    hasCoverage = true;
}

void TileRulesWindow::clearCoverage() {
    hasCoverage = false;
    coverage = TileRulesCoverageView();
}

void TileRulesWindow::setNotice(const std::string& text, bool error) {
    notice = text;
    noticeIsError = error;
    if (error) Out::warning("Tile Rules: %s", text.c_str());
}

std::shared_ptr<const TilesetRuntime> TileRulesWindow::layerTileset(int layer) const {
    const TileRulesData& data = latest();
    if (layer < 0 || (size_t)layer >= data.layers.size()) return nullptr;
    return trw::tilesetOf(data.layers[(size_t)layer]);
}

int TileRulesWindow::shownGroup() const {
    // a group an edit made this frame is selected before the document drawn has it
    if (selectedGroup < 0 || selectedLayer < 0 || (size_t)selectedLayer >= document.layers.size()) return -1;
    return (size_t)selectedGroup < document.layers[(size_t)selectedLayer].groups.size() ? selectedGroup : -1;
}

const TileRule* TileRulesWindow::selectedRulePtr() const {
    if (selectedRuleId < 0) return nullptr;
    int layer = -1;
    const TileRule* rule = document.findRule(selectedRuleId, &layer);
    return layer == selectedLayer ? rule : nullptr;
}

void TileRulesWindow::clampSelection() {
    if (document.layers.empty()) {
        selectedLayer = 0;
        selectedGroup = -1;
        selectedRuleId = -1;
        return;
    }
    selectedLayer = std::clamp(selectedLayer, 0, (int)document.layers.size() - 1);
    if (selectedRuleId >= 0) {
        int layer = -1, group = -1;
        if (document.findRule(selectedRuleId, &layer, &group) && layer == selectedLayer) selectedGroup = group;
        else selectedRuleId = -1;
    }
    if (selectedGroup >= (int)document.layers[(size_t)selectedLayer].groups.size()) selectedGroup = -1;
    if (paletteChoice.kind == ruleswindow::PaletteChoice::Kind::Value && !document.findValue(paletteChoice.value)) {
        if (!document.values.empty()) paletteChoice = ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Value, document.values.front().value, {}};
        else paletteChoice = ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Any, 0, {}};
    }
    if (paletteChoice.kind == ruleswindow::PaletteChoice::Kind::Group && !document.hasGroup(paletteChoice.group)) paletteChoice = ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Any, 0, {}};
}

void TileRulesWindow::setDocument(TileRulesData data, std::string text) {
    pending.reset();
    // names written by hand become the ids the rule layer's tileset gives them (R20)
    for (size_t l = 0; l < data.layers.size(); l++) {
        const std::shared_ptr<const TilesetRuntime> tileset = trw::tilesetOf(data.layers[l]);
        std::vector<TilesetProblem> unresolved;
        if (tileset && tileset->data && tilerules::hasTileNames(data, (int)l)) tilerules::resolveTileNames(data, (int)l, *tileset->data, unresolved);
    }
    document = std::move(data);
    documentText = std::move(text);
    documentGeneration++;
    problems = trw::validated(document);
    clampSelection();
}

void TileRulesWindow::applyPending() {
    if (!pending) return;
    std::unique_ptr<PendingDocument> next = std::move(pending);
    if (layerAfterEdit >= 0) {
        selectedLayer = layerAfterEdit;
        selectedGroup = -1;
        selectedRuleId = -1;
        layerAfterEdit = -1;
    }
    setDocument(std::move(next->data), std::move(next->text));
}

void TileRulesWindow::reload() {
    loadError.clear();
    loaded = false;
    std::error_code error;
    if (file.empty() || !fs::exists(file, error)) {
        loadError = "The file does not exist";
        return;
    }
    std::string text = trw::readText(file);
    std::vector<TilesetProblem> parseProblems;
    TileRulesData parsed;
    if (!tilerules::parse(text, parsed, parseProblems)) {
        loadError = parseProblems.empty() ? std::string("The file does not parse") : parseProblems.front().field + ": " + parseProblems.front().message;
        return;
    }
    loaded = true;
    poolRevision = TileRulesPool::revision();
    setDocument(std::move(parsed), std::move(text));
}

void TileRulesWindow::pollDisk() {
    applyPending();
    if (!windowOpen || file.empty()) return;
    // an undo or redo of a write drops the pool's copy: read the file again at once
    const uint64_t revision = TileRulesPool::revision();
    const double now = ImGui::GetTime();
    if (revision == poolRevision && now - lastDiskCheck < 0.5) return;
    lastDiskCheck = now;
    poolRevision = revision;
    std::error_code error;
    if (!fs::exists(file, error)) return;
    std::string text = trw::readText(file);
    if (loaded && text == documentText) return;
    std::vector<TilesetProblem> parseProblems;
    TileRulesData parsed;
    if (!tilerules::parse(text, parsed, parseProblems)) {
        setNotice("The file changed and no longer parses: " + (parseProblems.empty() ? std::string() : parseProblems.front().message), true);
        documentText = text;
        return;
    }
    loaded = true;
    loadError.clear();
    setDocument(std::move(parsed), std::move(text));
}

bool TileRulesWindow::edit(const std::string& name, const std::function<void(TileRulesData&)>& change) {
    if (!loaded) return false;
    // the document drawn this frame stays as it is (the lists hold references into it): the edit
    // starts from the newest one and is shown from the next frame
    const TileRulesData& base = latest();
    TileRulesData next = base;
    change(next);
    if (next == base) return true;
    const std::vector<TilesetProblem> nextProblems = trw::validated(next);
    if (const TilesetProblem* added = ruleswindow::newBlockingProblem(pending ? trw::validated(base) : problems, nextProblems)) {
        // a broken file is not written
        setNotice(added->message + (added->fix.empty() ? std::string() : " (" + added->fix + ")"), true);
        return false;
    }
    std::string error;
    if (!writeTileRulesFile(project, file, next, error, name)) {
        setNotice(error, true);
        return false;
    }
    setNotice(name, false);
    // what the file holds now (the rule layers' tileset GUIDs stamped)
    auto written = std::make_unique<PendingDocument>();
    written->text = trw::readText(file);
    std::vector<TilesetProblem> parseProblems;
    if (!tilerules::parse(written->text, written->data, parseProblems)) written->data = std::move(next);
    pending = std::move(written);
    poolRevision = TileRulesPool::revision();
    return true;
}

bool TileRulesWindow::editRule(const std::string& name, int ruleId, const std::function<void(TileRule&)>& change) {
    return edit(name, [&](TileRulesData& data) {
        if (TileRule* rule = data.findRule(ruleId)) change(*rule);
    });
}

SaltSource TileRulesWindow::dialogSaltSource() {
    auto used = std::make_shared<size_t>(0);
    return [this, used]() {
        if (*used >= dialogSalts.size()) dialogSalts.push_back(tilerules::randomSalt());
        return dialogSalts[(*used)++];
    };
}

template <typename T>
bool TileRulesWindow::heldField(const char* label, T* values, int count, const std::function<void()>& draw) {
    const ImGuiID id = ImGui::GetID(label);
    const int frame = ImGui::GetFrameCount();
    // a hold the field was not drawn for (another rule selected) is over: the document is what it shows
    if (held.id == id && held.frame < frame - 1) held.id = 0;
    if (held.id == id) {
        for (int i = 0; i < count; i++) values[i] = static_cast<T>(held.values[i]);
    }
    draw();
    if (UIProbe::enabled()) UIProbe::item(std::string("tileRules.") + label);
    if (ImGui::IsItemActive()) {
        if (held.id != id) {
            held.id = id;
            held.ruleId = selectedRuleId;
        }
        held.frame = frame;
        for (int i = 0; i < count; i++) held.values[i] = static_cast<double>(values[i]);
        return false;
    }
    if (held.id != id) return false;
    held.id = 0;
    return ImGui::IsItemDeactivatedAfterEdit();
}

bool TileRulesWindow::heldColor(const char* id, float* values, const char* label, float width) {
    const ImGuiID key = ImGui::GetID(id);
    const int frame = ImGui::GetFrameCount();
    if (held.id == key && held.frame < frame - 1) held.id = 0;
    if (held.id == key) {
        for (int i = 0; i < 3; i++) values[i] = static_cast<float>(held.values[i]);
    }
    ui::ColorFieldOptions options;
    options.alpha = false;
    // the document's hex is the colour as shown
    options.linearStorage = false;
    options.label = label;
    options.width = width;
    Vector4 color(values[0], values[1], values[2], 1.0f);
    const ui::EditPhase phase = ui::colorField(id, color, options);
    if (UIProbe::enabled()) UIProbe::item(std::string("tileRules.") + id);
    const float edited[3] = {color.x, color.y, color.z};
    switch (phase) {
        case ui::EditPhase::Changing:
            if (held.id != key) {
                held.id = key;
                held.ruleId = selectedRuleId;
            }
            held.frame = frame;
            for (int i = 0; i < 3; i++) held.values[i] = static_cast<double>(edited[i]);
            return false;
        case ui::EditPhase::Committed: {
            const bool changed = held.id == key;
            if (changed) {
                for (int i = 0; i < 3; i++) values[i] = static_cast<float>(held.values[i]);
            }
            held.id = 0;
            return changed;
        }
        case ui::EditPhase::Cancelled:
            if (held.id == key) held.id = 0;
            return false;
        case ui::EditPhase::Applied:
            for (int i = 0; i < 3; i++) values[i] = edited[i];
            held.id = 0;
            return true;
        case ui::EditPhase::Begin:
        case ui::EditPhase::None:
            if (held.id == key) held.frame = frame;
            return false;
    }
    return false;
}

// ---- deletes, the clipboard and the keys

void TileRulesWindow::requestDelete(const TileRulesUse& use) {
    const TileRulesUseCount count = tileRulesUseCount(project, assetPath, document, use);
    if (!count.inUse()) {
        deleteNow(use);
        return;
    }
    std::string name;
    switch (use.kind) {
        case TileRulesUse::Kind::Value:
            if (const TileValueDef* def = document.findValue(use.value)) name = def->name;
            break;
        case TileRulesUse::Kind::Group: name = use.group; break;
        case TileRulesUse::Kind::RuleLayer: name = use.layer; break;
    }
    pendingUse = use;
    pendingMessage = ruleswindow::deleteMessage(use.kind, name, count);
    deleteOpenRequested = true;
}

void TileRulesWindow::deleteNow(const TileRulesUse& use) {
    static const char* const names[] = {"Delete Value", "Delete Group", "Delete Rule Layer"};
    edit(names[(int)use.kind], [&](TileRulesData& data) { removeTileRulesItem(data, use); });
}

void TileRulesWindow::copySelection() {
    if (const TileRule* rule = selectedRulePtr()) {
        trw::clipboard() = ruleswindow::copyRules(document, {rule->id});
        setNotice("Copied rule " + std::to_string(rule->id), false);
    } else if (shownGroup() >= 0) {
        trw::clipboard() = ruleswindow::copyGroup(document, selectedLayer, shownGroup());
        setNotice("Copied group " + trw::clipboard().group.name, false);
    }
}

void TileRulesWindow::pasteClipboard() {
    const ruleswindow::RulesClipboard& source = trw::clipboard();
    if (source.empty()) return;
    int group = selectedGroup, after = -1;
    if (const TileRule* rule = selectedRulePtr()) {
        int index = -1;
        document.findRule(rule->id, nullptr, &group, &index);
        after = index;
    }
    if (source.isGroup && group < 0 && selectedLayer < (int)document.layers.size()) group = (int)document.layers[(size_t)selectedLayer].groups.size() - 1;
    std::vector<int> pasted;
    std::string error;
    const bool done = edit(source.isGroup ? "Paste Group" : "Paste Rules", [&](TileRulesData& data) {
        ruleswindow::pasteClipboard(data, source, selectedLayer, group, after, tilerules::randomSalt, pasted, error);
    });
    if (!error.empty()) setNotice(error, true);
    else if (done && !pasted.empty()) {
        selectedRuleId = source.isGroup ? -1 : pasted.front();
        if (source.isGroup) selectedGroup = std::clamp(group + 1, 0, (int)latest().layers[(size_t)selectedLayer].groups.size() - 1);
    }
}

void TileRulesWindow::duplicateSelection() {
    // through a clipboard of its own: Duplicate does not replace what was copied
    ruleswindow::RulesClipboard saved = trw::clipboard();
    copySelection();
    pasteClipboard();
    trw::clipboard() = std::move(saved);
}

void TileRulesWindow::deleteSelection() {
    if (const TileRule* rule = selectedRulePtr()) {
        const int id = rule->id;
        if (edit("Delete Rule", [&](TileRulesData& data) { data.removeRule(id); })) selectedRuleId = -1;
    } else if (shownGroup() >= 0) {
        const TileRuleLayer& layer = document.layers[(size_t)selectedLayer];
        requestDelete(TileRulesUse{TileRulesUse::Kind::Group, 0, layer.name, layer.groups[(size_t)shownGroup()].name});
    }
}

void TileRulesWindow::bindCommands(CommandCatalog& catalog) {
    auto bind = [&catalog](const std::string& id, std::function<void()> action, std::function<bool()> enabled, std::function<bool()> gate) {
        const CommandDef* existing = catalog.find(id);
        if (!existing) return;
        CommandDef def = *existing;
        def.run = [action](const CommandArgs&) { action(); };
        def.enabled = std::move(enabled);
        def.keyGate = std::move(gate);
        catalog.add(std::move(def));
    };
    const auto gate = [this]() { return !ImGui::IsAnyItemActive() && takesKeys(); };
    const auto hasSelection = [this]() { return loaded && (selectedRuleId >= 0 || selectedGroup >= 0); };
    bind("tileRules.copy", [this]() { copySelection(); }, hasSelection, gate);
    bind("tileRules.paste", [this]() { pasteClipboard(); }, [this]() { return loaded && !trw::clipboard().empty(); }, gate);
    bind("tileRules.duplicate", [this]() { duplicateSelection(); }, hasSelection, gate);
    bind("tileRules.delete", [this]() { deleteSelection(); }, hasSelection, gate);
}

// ---- the toolbar and the validation strip

void TileRulesWindow::drawToolbar() {
    ImGui::SetNextItemWidth(Theme::dpi(180.0f));
    char nameBuffer[128];
    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", document.name.c_str());
    if (ImGui::InputText("Name##tileRulesName", nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string newName = nameBuffer;
        edit("Rename Tile Rules", [&](TileRulesData& data) { data.name = newName; });
    }
    // what the window edits, for the UI tests (on its first item, never clipped): "<asset>|<rule layer>"
    if (UIProbe::enabled() && selectedLayer >= 0 && (size_t)selectedLayer < document.layers.size())
        UIProbe::item("tileRules.editing." + assetPath + "|" + document.layers[(size_t)selectedLayer].name);
    ImGui::SameLine();
    // R110: the coverage of the active Rule layer of this asset (the Tile Palette's, else the selection)
    uint32_t sceneId = 0;
    Entity layer = NULL_ENTITY;
    const bool hasLayer = activeRuleLayer(project, assetPath, sceneId, layer);
    ImGui::BeginDisabled(!hasLayer);
    if (ImGui::Button("Coverage of the Active Rule Layer##coverageActive")) {
        TileRulesCoverageView view;
        std::string error;
        if (ruleLayerCoverage(project, sceneId, layer, view, error)) showCoverage(std::move(view));
        else setNotice(error, true);
    }
    ImGui::EndDisabled();
    if (!hasLayer) ImGui::SetItemTooltip("Select a Rule layer drawing with this asset, or make it the Tile Palette's active layer");
    ImGui::SameLine();
    ImGui::TextDisabled("%s", assetPath.c_str());
    // the line is always there: a first notice must not move the lists under the pointer
    if (noticeIsError) ImGui::TextColored(Theme::Colors::WarningText, "%s", notice.c_str());
    else ImGui::TextDisabled("%s", notice.empty() ? " " : notice.c_str());
}

void TileRulesWindow::drawProblems() {
    if (problems.empty()) {
        ImGui::TextDisabled(ICON_FA_CHECK " No problems");
        ImGui::Separator();
        return;
    }
    const std::string header = std::string(ICON_FA_TRIANGLE_EXCLAMATION " ") + std::to_string(problems.size()) + " problem(s)###tileRulesProblems";
    if (ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const float rows = std::min((float)problems.size(), 4.0f);
        ImGui::BeginChild("##problemStrip", ImVec2(0.0f, rows * ImGui::GetTextLineHeightWithSpacing() + Theme::dpi(6.0f)), ImGuiChildFlags_Borders);
        for (size_t i = 0; i < problems.size(); i++) {
            const TilesetProblem& problem = problems[i];
            const std::string label = problem.message + (problem.fix.empty() ? std::string() : " (" + problem.fix + ")") + "##problem" + std::to_string(i);
            ImGui::PushStyleColor(ImGuiCol_Text, ruleswindow::blocksWrite(problem) ? Theme::Colors::WarningText : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            if (ImGui::Selectable(label.c_str())) {
                const ruleswindow::ProblemPlace place = ruleswindow::problemPlace(document, problem.field);
                if (place.layer >= 0) {
                    selectedLayer = place.layer;
                    selectedGroup = place.group;
                    selectedRuleId = place.ruleId;
                    clampSelection();
                } else if (place.value != 0) {
                    paletteChoice = ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Value, place.value, {}};
                }
            }
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("%s: %s", problem.kind.c_str(), problem.field.c_str());
        }
        ImGui::EndChild();
    }
    ImGui::Separator();
}

// ---- the value table (R105, R108)

void TileRulesWindow::drawValues() {
    if (!ImGui::CollapsingHeader("Values###tileRulesValues", ImGuiTreeNodeFlags_DefaultOpen)) return;
    static const std::vector<std::string> collisionNames = {"None", "Solid", "One Way", "Sensor"};
    static const std::vector<std::string> directionNames = {"Up", "Down", "Left", "Right"};
    int moveFrom = -1, moveTo = -1;
    TileRulesUse doomed;
    bool remove = false;
    if (ImGui::BeginTable("##valueTable", 7, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Color");
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Collision");
        ImGui::TableSetupColumn("Nav Area");
        ImGui::TableSetupColumn("##actions");
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < document.values.size(); i++) {
            const TileValueDef def = document.values[i];
            const int number = def.value;
            ImGui::PushID(number);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            // the row's handle: a click makes the value the pattern palette's choice, a drag reorders
            const bool chosen = paletteChoice.kind == ruleswindow::PaletteChoice::Kind::Value && paletteChoice.value == number;
            if (ImGui::Selectable(trw::idOf(std::to_string(number).c_str(), "valueRow", number).c_str(), chosen, 0, ImVec2(Theme::dpi(22.0f), 0.0f)))
                paletteChoice = ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Value, number, {}};
            ImGui::SetItemTooltip("Click: draw this value in patterns. Drag: reorder the table");
            if (ImGui::BeginDragDropSource()) {
                const int index = (int)i;
                ImGui::SetDragDropPayload("TILE_RULES_VALUE", &index, sizeof(index));
                ImGui::Text("%s", def.name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("TILE_RULES_VALUE")) {
                    moveFrom = *(const int*)payload->Data;
                    moveTo = (int)i;
                }
                ImGui::EndDragDropTarget();
            }

            ImGui::TableNextColumn();
            float rgb[3];
            trw::rgbOf(def.color, rgb);
            if (heldColor(trw::idOf("", "valueColor", number).c_str(), rgb, "Value Color", ImGui::GetFrameHeight())) {
                const std::string hex = trw::hexOf(rgb);
                edit("Set Value Color", [&](TileRulesData& data) {
                    for (TileValueDef& v : data.values) if (v.value == number) v.color = hex;
                });
            }

            ImGui::TableNextColumn();
            char nameBuffer[64];
            std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", def.name.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText(trw::idOf("", "valueName", number).c_str(), nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
                const std::string renamed = nameBuffer, old = def.name;
                edit("Rename Value", [&](TileRulesData& data) {
                    for (TileValueDef& v : data.values) if (v.value == number) v.name = renamed;
                    // patterns hold the number; a template remembers the name
                    for (TileRuleLayer& layer : data.layers) {
                        for (TileRuleGroup& group : layer.groups) {
                            if (group.templateRef.value == old) group.templateRef.value = renamed;
                            if (group.templateRef.outer == old) group.templateRef.outer = renamed;
                        }
                    }
                });
            }

            ImGui::TableNextColumn();
            char groupBuffer[64];
            std::snprintf(groupBuffer, sizeof(groupBuffer), "%s", def.group.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputTextWithHint(trw::idOf("", "valueGroup", number).c_str(), "(none)", groupBuffer, sizeof(groupBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
                const std::string group = groupBuffer;
                edit("Set Value Group", [&](TileRulesData& data) {
                    for (TileValueDef& v : data.values) if (v.value == number) v.group = group;
                });
            }

            ImGui::TableNextColumn();
            int collision = (int)def.collision;
            ImGui::SetNextItemWidth(Theme::dpi(90.0f));
            if (trw::comboOf(trw::idOf("", "valueCollision", number).c_str(), &collision, collisionNames)) {
                const auto chosenKind = (TileValueCollision)collision;
                edit("Set Value Collision", [&](TileRulesData& data) {
                    for (TileValueDef& v : data.values) if (v.value == number) v.collision = chosenKind;
                });
            }
            if (def.collision == TileValueCollision::OneWay) {
                ImGui::SameLine();
                int direction = (int)def.oneWay;
                ImGui::SetNextItemWidth(Theme::dpi(70.0f));
                if (trw::comboOf(trw::idOf("", "valueOneWay", number).c_str(), &direction, directionNames)) {
                    const auto chosenDirection = (TileOneWayDirection)direction;
                    edit("Set One-Way Direction", [&](TileRulesData& data) {
                        for (TileValueDef& v : data.values) if (v.value == number) v.oneWay = chosenDirection;
                    });
                }
            }

            ImGui::TableNextColumn();
            int navArea = def.navArea;
            ImGui::SetNextItemWidth(Theme::dpi(70.0f));
            const std::string navLabel = trw::idOf("", "valueNav", number);
            if (heldField(navLabel.c_str(), &navArea, 1, [&]() { ImGui::InputInt(navLabel.c_str(), &navArea, 0); })) {
                const int area = std::max(navArea, -1);
                edit("Set Navigation Area", [&](TileRulesData& data) {
                    for (TileValueDef& v : data.values) if (v.value == number) v.navArea = area;
                });
            }
            ImGui::SetItemTooltip("The NavGrid area of cells holding this value (-1: none; a solid value without one is unwalkable)");

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(i == 0);
            if (ImGui::SmallButton(trw::idOf(ICON_FA_ARROW_UP, "valueUp", number).c_str())) { moveFrom = (int)i; moveTo = (int)i - 1; }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(i + 1 >= document.values.size());
            if (ImGui::SmallButton(trw::idOf(ICON_FA_ARROW_DOWN, "valueDown", number).c_str())) { moveFrom = (int)i; moveTo = (int)i + 1; }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton(trw::idOf(ICON_FA_XMARK, "deleteValue", number).c_str())) {
                doomed = TileRulesUse{TileRulesUse::Kind::Value, number, {}, {}};
                remove = true;
            }
            ImGui::SetItemTooltip("Delete the value (its number is never given to another)");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (moveFrom >= 0 && moveTo >= 0 && moveFrom != moveTo) {
        edit("Reorder Values", [&](TileRulesData& data) { ruleswindow::moveValue(data, (size_t)moveFrom, (size_t)moveTo); });
    }
    if (remove) requestDelete(doomed);
    if (ImGui::Button("Add Value##addValue")) {
        int made = 0;
        edit("Add Value", [&](TileRulesData& data) {
            const std::string name = ruleswindow::uniqueName("Value", [&](const std::string& n) { return data.findValueByName(n) != 0; });
            const std::string color = newValueColor(data);
            if (TileValueDef* def = data.addValue(name)) {
                def->color = color;
                made = def->value;
            }
        });
        if (made == 0 && !noticeIsError) setNotice("Every value number from 1 to 254 has been used", true);
        else if (made != 0) paletteChoice = ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Value, made, {}};
    }
    ImGui::SameLine();
    ImGui::TextDisabled("next number %d", document.nextValue);
}

// ---- the rule layers (R105)

void TileRulesWindow::drawLayers() {
    if (!ImGui::CollapsingHeader("Rule Layers###tileRulesLayers", ImGuiTreeNodeFlags_DefaultOpen)) return;
    for (size_t l = 0; l < document.layers.size(); l++) {
        if (l > 0) ImGui::SameLine();
        if (ImGui::Selectable(trw::idOf(document.layers[l].name.c_str(), "layer", (long long)l).c_str(), (int)l == selectedLayer, 0,
                              ImVec2(ImGui::CalcTextSize(document.layers[l].name.c_str()).x + Theme::dpi(8.0f), 0.0f))) {
            if ((int)l != selectedLayer) {
                selectedLayer = (int)l;
                selectedGroup = -1;
                selectedRuleId = -1;
            }
        }
    }
    if (!document.layers.empty()) ImGui::SameLine();
    if (ImGui::SmallButton(ICON_FA_PLUS " Add Rule Layer##addLayer")) {
        int made = -1;
        edit("Add Rule Layer", [&](TileRulesData& data) {
            TileRuleLayer layer;
            layer.name = ruleswindow::uniqueName("Layer", [&](const std::string& n) { return data.findLayer(n) >= 0; });
            if (!data.layers.empty()) layer.tileset = data.layers[(size_t)std::clamp(selectedLayer, 0, (int)data.layers.size() - 1)].tileset;
            data.layers.push_back(layer);
            made = (int)data.layers.size() - 1;
        });
        // selected once the document drawn has it (the next frame)
        if (made >= 0) layerAfterEdit = made;
    }
    if (document.layers.empty()) {
        ImGui::TextDisabled("Add a rule layer: Rule layers in a scene draw one of them.");
        return;
    }
    const int layerIndex = selectedLayer;
    const TileRuleLayer& layer = document.layers[(size_t)layerIndex];

    char nameBuffer[64];
    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", layer.name.c_str());
    ImGui::SetNextItemWidth(Theme::dpi(160.0f));
    if (ImGui::InputText("Layer Name##layerName", nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string renamed = nameBuffer;
        edit("Rename Rule Layer", [&](TileRulesData& data) { data.layers[(size_t)layerIndex].name = renamed; });
    }
    ImGui::SetItemTooltip("Rule layers in scenes name it: rename them too");

    // the default tileset: a path, or a .tileset dragged from the Project window
    if (layerTilesetFor != layerIndex) {
        std::snprintf(layerTilesetPath, sizeof(layerTilesetPath), "%s", layer.tileset.path.c_str());
        layerTilesetFor = layerIndex;
    }
    ImGui::SetNextItemWidth(Theme::dpi(220.0f));
    bool setTileset = ImGui::InputTextWithHint("Tileset##layerTileset", "a .tileset (drop one here)", layerTilesetPath, sizeof(layerTilesetPath),
                                               ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
            std::snprintf(layerTilesetPath, sizeof(layerTilesetPath), "%s", (const char*)payload->Data);
            setTileset = true;
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SetItemTooltip("The tileset new Rule layers of this rule layer draw with (R25)");
    if (setTileset) {
        const std::string relative = layerTilesetPath[0] ? project->normalizeToAssetsRelative(fs::path(layerTilesetPath)).generic_string() : std::string();
        if (!relative.empty() && fs::path(relative).extension().generic_string() != ".tileset") {
            setNotice("A rule layer draws with a .tileset", true);
        } else {
            const AssetRef ref = relative.empty() ? AssetRef() : project->makeAssetRef(relative, AssetPathBase::Assets);
            edit("Set Rule Layer Tileset", [&](TileRulesData& data) { data.layers[(size_t)layerIndex].tileset = ref; });
            layerTilesetFor = -1;
        }
    }

    int outside = trw::outsideIndex(document, layer.outside, false);
    ImGui::SetNextItemWidth(Theme::dpi(140.0f));
    if (trw::comboOf("Outside##layerOutside", &outside, trw::outsideLabels(document, false))) {
        const TileOutside chosen = trw::outsideAt(document, outside, false);
        edit("Set Rule Layer Outside", [&](TileRulesData& data) { data.layers[(size_t)layerIndex].outside = chosen; });
    }
    ImGui::SetItemTooltip("How a pattern reads cells outside a Level's bounds (R15)");
    ImGui::SameLine();
    if (ImGui::Button("Delete Rule Layer##deleteLayer")) requestDelete(TileRulesUse{TileRulesUse::Kind::RuleLayer, 0, layer.name, {}});
}

// ---- groups and rules (R105, R109)

void TileRulesWindow::drawRuleRow(int group, size_t index, const TileRule& rule, const TilesetRuntime* tileset) {
    const int id = rule.id;
    ImGui::PushID(id);
    bool enabled = rule.enabled;
    if (ImGui::Checkbox(trw::idOf("", "ruleEnabled", id).c_str(), &enabled)) {
        const bool value = enabled;
        editRule(value ? "Enable Rule" : "Disable Rule", id, [&](TileRule& r) { r.enabled = value; });
    }
    ImGui::SameLine();
    const float thumb = ImGui::GetFrameHeight() * 1.6f;
    const ImVec2 rowMin = ImGui::GetCursorScreenPos();
    if (ImGui::Selectable(trw::idOf("", "rule", id).c_str(), selectedRuleId == id, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, thumb))) {
        selectedRuleId = id;
        selectedGroup = group;
    }
    if (UIProbe::enabled()) UIProbe::item("tileRules.rule." + std::to_string(id));
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("TILE_RULE", &id, sizeof(id));
        ImGui::Text("Rule %d", id);
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("TILE_RULE")) {
            // dropped on a row: the rule goes before it
            const int moved = *(const int*)payload->Data;
            int fromGroup = -1, fromIndex = -1;
            document.findRule(moved, nullptr, &fromGroup, &fromIndex);
            size_t target = index;
            if (fromGroup == group && fromIndex >= 0 && (size_t)fromIndex < index) target--;
            if (moved != id) edit("Move Rule", [&](TileRulesData& data) { ruleswindow::moveRule(data, moved, group, target); });
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem(trw::idOf("", "ruleMenu", id).c_str())) {
        selectedRuleId = id;
        selectedGroup = group;
        const CommandCatalog& catalog = CommandCatalog::editor();
        if (ImGui::MenuItem("Copy", catalog.menuShortcutText("tileRules.copy").c_str())) copySelection();
        if (ImGui::MenuItem("Paste", catalog.menuShortcutText("tileRules.paste").c_str(), false, !trw::clipboard().empty())) pasteClipboard();
        if (ImGui::MenuItem("Duplicate", catalog.menuShortcutText("tileRules.duplicate").c_str())) duplicateSelection();
        if (ImGui::MenuItem("Delete", catalog.menuShortcutText("tileRules.delete").c_str())) deleteSelection();
        ImGui::EndPopup();
    }
    ImDrawList* list = ImGui::GetWindowDrawList();
    trw::drawThumbnail(list, rowMin, thumb, document, rule, tileset);
    std::string label = rule.name.empty() ? "Rule " + std::to_string(id) : rule.name;
    if (!rule.piece.empty()) label += "  [" + rule.piece + "]";
    if (!rule.stop) label += "  (no stop)";
    const float textX = rowMin.x + thumb * 2.0f + Theme::dpi(10.0f);
    list->AddText(ImVec2(textX, rowMin.y + (thumb - ImGui::GetTextLineHeight()) * 0.5f),
                  ImGui::GetColorU32(rule.enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled), label.c_str());
    ImGui::PopID();
}

void TileRulesWindow::drawRuleList() {
    if (document.layers.empty()) return;
    if (!ImGui::CollapsingHeader("Groups and Rules###tileRulesGroups", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const int layerIndex = selectedLayer;
    const TileRuleLayer& layer = document.layers[(size_t)layerIndex];
    const std::shared_ptr<const TilesetRuntime> tileset = layerTileset(layerIndex);

    if (ImGui::SmallButton(ICON_FA_PLUS " Add Group##addGroup")) {
        int made = -1;
        edit("Add Group", [&](TileRulesData& data) {
            std::vector<TileRuleGroup>& groups = data.layers[(size_t)layerIndex].groups;
            TileRuleGroup group;
            group.name = ruleswindow::uniqueName("Group", [&](const std::string& n) { return data.findGroup(layerIndex, n) >= 0; });
            const int at = selectedGroup >= 0 ? std::min(selectedGroup + 1, (int)groups.size()) : (int)groups.size();
            groups.insert(groups.begin() + at, group);
            made = at;
        });
        if (made >= 0) {
            selectedGroup = made;
            selectedRuleId = -1;
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(layer.groups.empty());
    if (ImGui::SmallButton(ICON_FA_PLUS " Add Rule##addRule")) {
        const int group = selectedGroup >= 0 ? selectedGroup : (int)layer.groups.size() - 1;
        int afterIndex = -1;
        if (const TileRule* rule = selectedRulePtr()) document.findRule(rule->id, nullptr, nullptr, &afterIndex);
        // a new rule requires the palette's choice at its centre, so it means something at once
        const TilePatternCell centre = ruleswindow::requirementOf(paletteChoice);
        int made = -1;
        edit("Add Rule", [&](TileRulesData& data) {
            TileRule* rule = data.addRule(layerIndex, group, tilerules::randomSalt());
            if (!rule) return;
            rule->pattern.cells[0] = centre;
            made = rule->id;
            if (afterIndex >= 0) ruleswindow::moveRule(data, made, group, (size_t)afterIndex + 1);
        });
        if (made >= 0) {
            selectedRuleId = made;
            selectedGroup = group;
        }
    }
    ImGui::EndDisabled();
    // R109's dialogs: a button goes on the next line when it would pass the visible edge (the list
    // keeps its width when the window is docked narrower), so none is cut off
    const auto sameLineIfFits = [](const char* label) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float width = ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= ImGui::GetWindowDrawList()->GetClipRectMax().x) ImGui::SameLine();
    };
    static constexpr const char* kFromTemplate = "New Group from Template...##fromTemplate";
    static constexpr const char* kFromTerrain = "New Group from Terrain Set...##fromTerrain";
    static constexpr const char* kRemap = "Duplicate and Remap...##remap";
    sameLineIfFits(kFromTemplate);
    ImGui::BeginDisabled(!tileset);
    if (ImGui::SmallButton(kFromTemplate)) templateOpenRequested = true;
    sameLineIfFits(kFromTerrain);
    if (ImGui::SmallButton(kFromTerrain)) terrainOpenRequested = true;
    sameLineIfFits(kRemap);
    if (ImGui::SmallButton(kRemap)) remapOpenRequested = true;
    ImGui::EndDisabled();
    if (!tileset) ImGui::SetItemTooltip("Set the rule layer's tileset first");

    int moveGroupFrom = -1, moveGroupTo = -1;
    for (size_t g = 0; g < layer.groups.size(); g++) {
        const TileRuleGroup& group = layer.groups[g];
        ImGui::PushID((int)g);
        bool enabled = group.enabled;
        if (ImGui::Checkbox(trw::idOf("", "groupEnabled", (long long)g).c_str(), &enabled)) {
            const bool value = enabled;
            const size_t at = g;
            edit(value ? "Enable Group" : "Disable Group", [&](TileRulesData& data) { data.layers[(size_t)layerIndex].groups[at].enabled = value; });
        }
        ImGui::SameLine();
        if (!group.color.empty()) {
            const ImVec2 chip = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetFrameHeight();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(chip.x, chip.y + h * 0.25f), ImVec2(chip.x + h * 0.5f, chip.y + h * 0.75f), trw::colorOf(group.color));
            ImGui::Dummy(ImVec2(h * 0.5f, h));
            ImGui::SameLine();
        }
        std::string title = group.name + " (" + std::to_string(group.rules.size()) + ")";
        if (group.optional) title += "  optional";
        if (!group.templateRef.name.empty()) title += "  " + group.templateRef.name;
        if (ImGui::Selectable(trw::idOf(title.c_str(), "group", (long long)g).c_str(), selectedGroup == (int)g && selectedRuleId < 0)) {
            selectedGroup = (int)g;
            selectedRuleId = -1;
        }
        if (ImGui::BeginDragDropSource()) {
            const int index = (int)g;
            ImGui::SetDragDropPayload("TILE_RULE_GROUP", &index, sizeof(index));
            ImGui::Text("%s", group.name.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("TILE_RULE_GROUP")) {
                moveGroupFrom = *(const int*)payload->Data;
                moveGroupTo = (int)g;
            }
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("TILE_RULE")) {
                // dropped on a group's row: the rule goes to the group's end
                const int moved = *(const int*)payload->Data;
                const int target = (int)g;
                edit("Move Rule", [&](TileRulesData& data) { ruleswindow::moveRule(data, moved, target, SIZE_MAX); });
            }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::BeginPopupContextItem("##groupMenu")) {
            selectedGroup = (int)g;
            selectedRuleId = -1;
            const CommandCatalog& catalog = CommandCatalog::editor();
            if (ImGui::MenuItem("Copy", catalog.menuShortcutText("tileRules.copy").c_str())) copySelection();
            if (ImGui::MenuItem("Paste", catalog.menuShortcutText("tileRules.paste").c_str(), false, !trw::clipboard().empty())) pasteClipboard();
            if (ImGui::MenuItem("Duplicate", catalog.menuShortcutText("tileRules.duplicate").c_str())) duplicateSelection();
            if (ImGui::MenuItem("Delete", catalog.menuShortcutText("tileRules.delete").c_str())) deleteSelection();
            ImGui::EndPopup();
        }
        ImGui::Indent();
        for (size_t r = 0; r < group.rules.size(); r++) drawRuleRow((int)g, r, group.rules[r], tileset.get());
        ImGui::Unindent();
        ImGui::PopID();
    }
    if (moveGroupFrom >= 0 && moveGroupTo >= 0 && moveGroupFrom != moveGroupTo) {
        edit("Reorder Groups", [&](TileRulesData& data) { ruleswindow::moveGroup(data, layerIndex, (size_t)moveGroupFrom, (size_t)moveGroupTo); });
        if (selectedGroup == moveGroupFrom) selectedGroup = moveGroupTo;
    }
    if (layer.groups.empty()) ImGui::TextDisabled("Add a group, or make one from a template or a terrain set.");
}

void TileRulesWindow::drawGroupEditor() {
    if (shownGroup() < 0) {
        ImGui::TextDisabled("Select a rule to edit its pattern and tiles, or a group.");
        return;
    }
    const int layerIndex = selectedLayer, groupIndex = shownGroup();
    const TileRuleGroup& group = document.layers[(size_t)layerIndex].groups[(size_t)groupIndex];
    const auto change = [&](const std::string& name, const std::function<void(TileRuleGroup&)>& apply) {
        edit(name, [&](TileRulesData& data) { apply(data.layers[(size_t)layerIndex].groups[(size_t)groupIndex]); });
    };
    ImGui::Text("Group: %s", group.name.c_str());
    char nameBuffer[64];
    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", group.name.c_str());
    if (ImGui::InputText("Name##groupName", nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string renamed = nameBuffer;
        change("Rename Group", [&](TileRuleGroup& g) { g.name = renamed; });
    }
    bool enabled = group.enabled;
    if (ImGui::Checkbox("Enabled##groupEnabledField", &enabled)) {
        const bool value = enabled;
        change(value ? "Enable Group" : "Disable Group", [&](TileRuleGroup& g) { g.enabled = value; });
    }
    bool optional = group.optional;
    if (ImGui::Checkbox("Optional##groupOptional", &optional)) {
        const bool value = optional;
        change("Set Group Optional", [&](TileRuleGroup& g) { g.optional = value; });
    }
    ImGui::SetItemTooltip("An optional group draws only on Rule layers that list it in Enabled Groups (R24)");
    bool hasColor = !group.color.empty();
    if (ImGui::Checkbox("Color##groupHasColor", &hasColor)) {
        const std::string value = hasColor ? newValueColor(document) : std::string();
        change("Set Group Color", [&](TileRuleGroup& g) { g.color = value; });
    }
    if (hasColor && !group.color.empty()) {
        ImGui::SameLine();
        float rgb[3];
        trw::rgbOf(group.color, rgb);
        if (heldColor("##groupColor", rgb, "Group Color", ImGui::GetFrameHeight())) {
            const std::string hex = trw::hexOf(rgb);
            change("Set Group Color", [&](TileRuleGroup& g) { g.color = hex; });
        }
    }
    if (!group.templateRef.name.empty()) {
        ImGui::TextDisabled("Made by %s at (%d, %d) for %s%s%s", group.templateRef.name.c_str(), group.templateRef.originX, group.templateRef.originY,
                            group.templateRef.value.c_str(), group.templateRef.outer.empty() ? "" : " over ", group.templateRef.outer.c_str());
    }
    if (ImGui::Button("Delete Group##deleteGroup")) deleteSelection();
}

// ---- the selected rule (R105)

void TileRulesWindow::drawPalette() {
    ImGui::TextDisabled("Click: require. Again: not. Right: clear.");
    const auto entry = [&](const std::string& label, const ruleswindow::PaletteChoice& choice, ImU32 color) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + 1.0f), ImVec2(at.x + h, at.y + h - 1.0f), color);
        ImGui::SetCursorScreenPos(ImVec2(at.x + h + Theme::dpi(4.0f), at.y));
        if (ImGui::Selectable(label.c_str(), paletteChoice == choice)) paletteChoice = choice;
    };
    for (const TileValueDef& def : document.values) {
        entry(trw::idOf(def.name.c_str(), "choiceValue", def.value), ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Value, def.value, {}}, trw::colorOf(def.color));
    }
    for (const std::string& group : trw::valueGroups(document)) {
        std::string color = "#ff00ff";
        for (const TileValueDef& def : document.values) {
            if (def.group == group) {
                color = def.color;
                break;
            }
        }
        entry("#" + group + "##choiceGroup" + group, ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Group, 0, group}, trw::colorOf(color));
    }
    entry("Any (*)##choiceAny", ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Any, 0, {}}, IM_COL32(200, 200, 200, 255));
    entry("Empty (_)##choiceEmpty", ruleswindow::PaletteChoice{ruleswindow::PaletteChoice::Kind::Empty, 0, {}}, IM_COL32(24, 24, 28, 255));
}

void TileRulesWindow::drawPatternGrid(const TileRule& rule) {
    const int id = rule.id;
    const int gridSide = ruleswindow::patternGridSide(rule.pattern);
    const float cell = Theme::dpi(26.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(cell * (float)gridSide, cell * (float)gridSide);
    ImGui::InvisibleButton("##patternGrid", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const bool leftClick = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const bool rightClick = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(32, 34, 40, 255));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hoverRow = -1, hoverColumn = -1;
    const int ring = (gridSide - rule.pattern.side) / 2;
    const std::vector<ruleswindow::ThumbnailCell> colours = ruleswindow::patternThumbnail(document, rule.pattern);
    for (int row = 0; row < gridSide; row++) {
        for (int column = 0; column < gridSide; column++) {
            const ImVec2 a(origin.x + (float)column * cell, origin.y + (float)row * cell);
            const ImVec2 b(a.x + cell, a.y + cell);
            // the ring a pattern can grow into is drawn fainter than the pattern's own cells
            const bool inPattern = row >= ring && column >= ring && row < gridSide - ring && column < gridSide - ring;
            const TilePatternCell cellHere = ruleswindow::patternGridCell(rule.pattern, gridSide, row, column);
            ruleswindow::ThumbnailCell c;
            const size_t index = (size_t)((row - ring) * rule.pattern.side + (column - ring));
            if (inPattern && index < colours.size()) c = colours[index];
            const ImVec2 inset(a.x + 2.0f, a.y + 2.0f), outset(b.x - 2.0f, b.y - 2.0f);
            if (c.rgba[3] > 0) list->AddRectFilled(inset, outset, IM_COL32(c.rgba[0], c.rgba[1], c.rgba[2], 255));
            if (c.negated) {
                list->AddLine(inset, outset, IM_COL32(235, 60, 60, 255), 2.5f);
                list->AddLine(ImVec2(inset.x, outset.y), ImVec2(outset.x, inset.y), IM_COL32(235, 60, 60, 255), 2.5f);
            }
            if (cellHere.kind == TilePatternKind::Any) list->AddText(ImVec2(a.x + cell * 0.35f, a.y + cell * 0.2f), IM_COL32(40, 40, 40, 255), "*");
            list->AddRect(a, b, inPattern ? IM_COL32(255, 255, 255, 70) : IM_COL32(255, 255, 255, 25));
            if (row == gridSide / 2 && column == gridSide / 2) list->AddRect(a, b, IM_COL32(255, 210, 60, 255), 0.0f, 0, 2.0f);
            if (mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
                hoverRow = row;
                hoverColumn = column;
            }
            if (UIProbe::enabled()) UIProbe::rect("tileRules.pattern." + std::to_string(row) + "." + std::to_string(column), a.x, a.y, b.x, b.y);
        }
    }
    if (hovered && hoverRow >= 0) {
        const TilePatternCell cellHere = ruleswindow::patternGridCell(rule.pattern, gridSide, hoverRow, hoverColumn);
        ImGui::SetTooltip("(%d, %d): %s", hoverColumn - gridSide / 2, gridSide / 2 - hoverRow, tilerules::patternToken(document, cellHere).c_str());
    }
    if ((leftClick || rightClick) && hoverRow >= 0) {
        const TilePatternCell current = ruleswindow::patternGridCell(rule.pattern, gridSide, hoverRow, hoverColumn);
        const TilePatternCell next = ruleswindow::clickedPatternCell(current, paletteChoice, rightClick);
        const int row = hoverRow, column = hoverColumn;
        editRule(rightClick ? "Clear Pattern Cell" : "Edit Pattern", id, [&](TileRule& r) { ruleswindow::setPatternGridCell(r.pattern, gridSide, row, column, next); });
    }
}

void TileRulesWindow::drawTilePicker(const TileRule& rule) {
    const int id = rule.id;
    const std::shared_ptr<const TilesetRuntime> tileset = layerTileset(selectedLayer);
    if (!tileset || !tileset->data) {
        ImGui::TextColored(Theme::Colors::WarningText, "The rule layer has no tileset: set one under Rule Layers.");
        return;
    }
    const bool usesStamps = !rule.stamps.empty() || (rule.tiles.empty() && stampMode);
    if (ImGui::RadioButton("Tiles##modeTiles", !usesStamps)) {
        stampMode = false;
        if (!rule.stamps.empty()) editRule("Use Tiles", id, [](TileRule& r) { r.stamps.clear(); });
    }
    ImGui::SetItemTooltip("Weighted alternatives: one is picked per match");
    ImGui::SameLine();
    if (ImGui::RadioButton("Stamps##modeStamps", usesStamps)) {
        stampMode = true;
        if (!rule.tiles.empty()) editRule("Use Stamps", id, [](TileRule& r) { r.tiles.clear(); });
    }
    ImGui::SetItemTooltip("Rectangles of tiles drawn with their anchor on the matched cell: drag a rectangle on the sheet");

    const float zoom = trw::kSheetZoom;
    if (!usesStamps) {
        int remove = -1;
        for (size_t i = 0; i < rule.tiles.size(); i++) {
            const TileRuleTile& alternative = rule.tiles[i];
            ImGui::PushID((int)i);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            drawTileImage(ImGui::GetWindowDrawList(), at, 1.0f, *tileset, alternative.tile.id);
            ImGui::Dummy(ImVec2((float)tileset->data->tileWidth, (float)tileset->data->tileHeight));
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            if (alternative.tile.id >= 0) ImGui::Text("#%d", alternative.tile.id);
            else ImGui::Text("%s", alternative.tile.name.c_str());
            ImGui::SameLine();
            float weight = alternative.weight;
            ImGui::SetNextItemWidth(Theme::dpi(80.0f));
            const std::string label = trw::idOf("Weight", "tileWeight", (long long)i);
            if (heldField(label.c_str(), &weight, 1, [&]() { ImGui::DragFloat(label.c_str(), &weight, 0.01f, 0.01f, 100.0f, "%.2f"); })) {
                const float value = std::max(weight, 0.01f);
                const size_t index = i;
                editRule("Set Tile Weight", held.ruleId >= 0 ? held.ruleId : id, [&](TileRule& r) {
                    if (index < r.tiles.size()) r.tiles[index].weight = value;
                });
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(trw::idOf(ICON_FA_XMARK, "removeTile", (long long)i).c_str())) remove = (int)i;
            ImGui::PopID();
        }
        if (remove >= 0) editRule("Remove Tile", id, [&](TileRule& r) { r.tiles.erase(r.tiles.begin() + remove); });
        if (rule.tiles.empty()) ImGui::TextDisabled("Click tiles below to add them as alternatives.");
    } else {
        int remove = -1;
        for (size_t s = 0; s < rule.stamps.size(); s++) {
            const TileRuleStamp& stamp = rule.stamps[s];
            ImGui::PushID((int)s + 1000);
            // the stamp's tiles top row first; a click on one makes it the anchor
            const float tw = (float)tileset->data->tileWidth, th = (float)tileset->data->tileHeight;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const ImVec2 size(tw * (float)stamp.width, th * (float)stamp.height);
            ImGui::InvisibleButton("##stampAnchor", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)));
            const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            ImDrawList* list = ImGui::GetWindowDrawList();
            list->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), IM_COL32(40, 42, 48, 255));
            for (int row = 0; row < stamp.height; row++) {
                for (int column = 0; column < stamp.width; column++) {
                    const ImVec2 a(at.x + (float)column * tw, at.y + (float)(stamp.height - 1 - row) * th);
                    if ((size_t)(row * stamp.width + column) < stamp.tiles.size()) drawTileImage(list, a, 1.0f, *tileset, stamp.at(column, row).id);
                    if (column == stamp.anchorX && row == stamp.anchorY) list->AddRect(a, ImVec2(a.x + tw, a.y + th), IM_COL32(255, 210, 60, 255), 0.0f, 0, 2.0f);
                }
            }
            if (clicked) {
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const int column = std::clamp((int)((mouse.x - at.x) / tw), 0, stamp.width - 1);
                const int row = stamp.height - 1 - std::clamp((int)((mouse.y - at.y) / th), 0, stamp.height - 1);
                const size_t index = s;
                editRule("Set Stamp Anchor", id, [&](TileRule& r) {
                    if (index < r.stamps.size()) {
                        r.stamps[index].anchorX = column;
                        r.stamps[index].anchorY = row;
                    }
                });
            }
            ImGui::SetItemTooltip("Click a tile: the anchor drawn on the matched cell");
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::Text("%d x %d, anchor (%d, %d)", stamp.width, stamp.height, stamp.anchorX, stamp.anchorY);
            float weight = stamp.weight;
            ImGui::SetNextItemWidth(Theme::dpi(80.0f));
            const std::string label = trw::idOf("Weight", "stampWeight", (long long)s);
            if (heldField(label.c_str(), &weight, 1, [&]() { ImGui::DragFloat(label.c_str(), &weight, 0.01f, 0.01f, 100.0f, "%.2f"); })) {
                const float value = std::max(weight, 0.01f);
                const size_t index = s;
                editRule("Set Stamp Weight", held.ruleId >= 0 ? held.ruleId : id, [&](TileRule& r) {
                    if (index < r.stamps.size()) r.stamps[index].weight = value;
                });
            }
            if (ImGui::SmallButton(trw::idOf(ICON_FA_XMARK " Remove", "removeStamp", (long long)s).c_str())) remove = (int)s;
            ImGui::EndGroup();
            ImGui::PopID();
        }
        if (remove >= 0) editRule("Remove Stamp", id, [&](TileRule& r) { r.stamps.erase(r.stamps.begin() + remove); });
        if (rule.stamps.empty()) ImGui::TextDisabled("Drag a rectangle on the sheet below to add a stamp.");
    }

    // the sheet, as the Tileset Editor and the Tile Palette draw it
    const float cellW = (float)std::max(tileset->data->tileWidth, 1) * zoom;
    const float cellH = (float)std::max(tileset->data->tileHeight, 1) * zoom;
    const float gap = 1.0f;
    std::set<int32_t> used;
    for (const TileRuleTile& alternative : rule.tiles) used.insert(alternative.tile.id);
    const ImGuiIO& io = ImGui::GetIO();
    for (const TilesetSource& source : tileset->data->sources) {
        ImGui::PushID(source.id + 2000);
        std::vector<TileGridCell> cells;
        int columns = 0, rows = 0;
        tileSourceGrid(*tileset, source.id, cells, columns, rows);
        std::map<std::pair<int, int>, int32_t> at;
        for (const TileGridCell& c : cells) at[{c.col, c.row}] = c.id;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 size((float)columns * (cellW + gap), (float)rows * (cellH + gap));
        ImGui::InvisibleButton("##tileSheet", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)));
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(40, 42, 48, 255));
        for (const TileGridCell& c : cells) {
            const ImVec2 min(origin.x + (float)c.col * (cellW + gap), origin.y + (float)c.row * (cellH + gap));
            drawTileImage(list, min, zoom, *tileset, c.id);
            if (used.count(c.id)) list->AddRect(min, ImVec2(min.x + cellW, min.y + cellH), IM_COL32(255, 196, 48, 255), 0.0f, 0, Theme::dpi(2.0f));
            if (UIProbe::enabled()) UIProbe::rect("tileRules.tile." + std::to_string(c.id), min.x, min.y, min.x + cellW, min.y + cellH);
        }
        const int col = std::clamp((int)((io.MousePos.x - origin.x) / (cellW + gap)), 0, std::max(columns - 1, 0));
        const int row = std::clamp((int)((io.MousePos.y - origin.y) / (cellH + gap)), 0, std::max(rows - 1, 0));
        const auto found = at.find({col, row});
        if (hovered && found != at.end()) showTileTooltip(*tileset, found->second);
        if (!usesStamps) {
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && found != at.end()) {
                const int32_t tile = found->second;
                pickedTile = tile;
                if (!used.count(tile)) {
                    editRule("Add Tile", id, [&](TileRule& r) {
                        TileRuleTile alternative;
                        alternative.tile.id = tile;
                        r.tiles.push_back(alternative);
                    });
                }
            }
        } else {
            if (ImGui::IsItemActivated()) {
                stampDragging = true;
                stampSource = source.id;
                stampCol0 = stampCol1 = col;
                stampRow0 = stampRow1 = row;
            }
            if (stampDragging && stampSource == source.id) {
                if (ImGui::IsItemActive()) {
                    stampCol1 = col;
                    stampRow1 = row;
                }
                const ImVec2 a(origin.x + (float)std::min(stampCol0, stampCol1) * (cellW + gap), origin.y + (float)std::min(stampRow0, stampRow1) * (cellH + gap));
                const ImVec2 b(origin.x + (float)(std::max(stampCol0, stampCol1) + 1) * (cellW + gap), origin.y + (float)(std::max(stampRow0, stampRow1) + 1) * (cellH + gap));
                list->AddRect(a, b, IM_COL32(255, 210, 60, 255), 0.0f, 0, Theme::dpi(2.0f));
                if (ImGui::IsItemDeactivated()) {
                    stampDragging = false;
                    const TileRuleStamp stamp = ruleswindow::stampFromSheet([&](int c, int r) {
                        const auto hit = at.find({c, r});
                        return hit == at.end() ? NO_TILE : hit->second;
                    }, stampCol0, stampRow0, stampCol1, stampRow1);
                    editRule("Add Stamp", id, [&](TileRule& r) {
                        r.tiles.clear();
                        r.stamps.push_back(stamp);
                    });
                }
            }
        }
        ImGui::PopID();
    }
}

void TileRulesWindow::drawRuleFilters(const TileRule& rule) {
    const int id = rule.id;
    const auto target = [&]() { return held.ruleId >= 0 ? held.ruleId : id; };
    if (ImGui::CollapsingHeader("Matching###ruleMatching", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool stop = rule.stop;
        if (ImGui::Checkbox("Stop##ruleStop", &stop)) {
            const bool value = stop;
            editRule("Set Rule Stop", id, [&](TileRule& r) { r.stop = value; });
        }
        ImGui::SetItemTooltip("When it matches, no later rule adds tiles to the cell (R16)");
        ImGui::SameLine();
        static const std::vector<std::string> mirrors = {"None", "X", "Y", "X and Y"};
        int mirror = (int)rule.mirror;
        ImGui::SetNextItemWidth(Theme::dpi(90.0f));
        if (trw::comboOf("Mirror##ruleMirror", &mirror, mirrors)) {
            const auto value = (TileRuleMirror)mirror;
            editRule("Set Rule Mirror", id, [&](TileRule& r) { r.mirror = value; });
        }
        ImGui::SameLine();
        bool rotate = rule.rotate;
        if (ImGui::Checkbox("Rotate##ruleRotate", &rotate)) {
            const bool value = rotate;
            editRule("Set Rule Rotate", id, [&](TileRule& r) { r.rotate = value; });
        }
        float chance = rule.chance;
        if (heldField("Chance##ruleChance", &chance, 1, [&]() { ImGui::SliderFloat("Chance##ruleChance", &chance, 0.0f, 1.0f, "%.3f"); })) {
            const float value = std::clamp(chance, 0.0f, 1.0f);
            editRule("Set Rule Chance", target(), [&](TileRule& r) { r.chance = value; });
        }
        int every[2] = {rule.every.x, rule.every.y};
        if (heldField("Every##ruleEvery", every, 2, [&]() { ImGui::InputInt2("Every##ruleEvery", every); })) {
            const int x = std::max(every[0], 1), y = std::max(every[1], 1);
            editRule("Set Rule Every", target(), [&](TileRule& r) { r.every.x = x; r.every.y = y; });
        }
        ImGui::SetItemTooltip("Only cells whose coordinates (minus the offset) are multiples of x and y");
        int everyOffset[2] = {rule.every.offsetX, rule.every.offsetY};
        if (heldField("Every Offset##ruleEveryOffset", everyOffset, 2, [&]() { ImGui::InputInt2("Every Offset##ruleEveryOffset", everyOffset); })) {
            const int x = everyOffset[0], y = everyOffset[1];
            editRule("Set Rule Every", target(), [&](TileRule& r) { r.every.offsetX = x; r.every.offsetY = y; });
        }
        static const std::vector<std::string> checkers = {"None", "Rows", "Columns"};
        int checker = (int)rule.checker;
        if (trw::comboOf("Checker##ruleChecker", &checker, checkers)) {
            const auto value = (TileRuleChecker)checker;
            editRule("Set Rule Checker", id, [&](TileRule& r) { r.checker = value; });
        }
        ImGui::SetItemTooltip("Shifts the Every test by one on alternate rows or columns");
        bool noise = rule.noise.enabled;
        if (ImGui::Checkbox("Noise##ruleNoise", &noise)) {
            const bool value = noise;
            editRule("Set Rule Noise", id, [&](TileRule& r) { r.noise.enabled = value; });
        }
        if (rule.noise.enabled) {
            ImGui::Indent();
            int scale = rule.noise.scale;
            if (heldField("Scale##ruleNoiseScale", &scale, 1, [&]() { ImGui::InputInt("Scale##ruleNoiseScale", &scale); })) {
                const int value = std::max(scale, 1);
                editRule("Set Rule Noise", target(), [&](TileRule& r) { r.noise.scale = value; });
            }
            int octaves = rule.noise.octaves;
            if (heldField("Octaves##ruleNoiseOctaves", &octaves, 1, [&]() { ImGui::SliderInt("Octaves##ruleNoiseOctaves", &octaves, 1, 4); })) {
                const int value = std::clamp(octaves, 1, 4);
                editRule("Set Rule Noise", target(), [&](TileRule& r) { r.noise.octaves = value; });
            }
            int seed = (int)rule.noise.seed;
            if (heldField("Seed##ruleNoiseSeed", &seed, 1, [&]() { ImGui::InputInt("Seed##ruleNoiseSeed", &seed); })) {
                const uint32_t value = (uint32_t)std::max(seed, 0);
                editRule("Set Rule Noise", target(), [&](TileRule& r) { r.noise.seed = value; });
            }
            float coverageValue = rule.noise.coverage;
            if (heldField("Coverage##ruleNoiseCoverage", &coverageValue, 1, [&]() { ImGui::SliderFloat("Coverage##ruleNoiseCoverage", &coverageValue, 0.0f, 1.0f); })) {
                const float value = std::clamp(coverageValue, 0.0f, 1.0f);
                editRule("Set Rule Noise", target(), [&](TileRule& r) { r.noise.coverage = value; });
            }
            ImGui::Unindent();
        }
    }
    if (ImGui::CollapsingHeader("Output###ruleOutput", ImGuiTreeNodeFlags_DefaultOpen)) {
        int offset[2] = {rule.offsetX, rule.offsetY};
        if (heldField("Offset##ruleOffset", offset, 2, [&]() { ImGui::InputInt2("Offset##ruleOffset", offset); })) {
            const int x = offset[0], y = offset[1];
            editRule("Set Rule Offset", target(), [&](TileRule& r) { r.offsetX = x; r.offsetY = y; });
        }
        ImGui::SetItemTooltip("Whole pixels, y up");
        int jitterX[2] = {rule.jitterMinX, rule.jitterMaxX};
        if (heldField("Jitter X##ruleJitterX", jitterX, 2, [&]() { ImGui::InputInt2("Jitter X##ruleJitterX", jitterX); })) {
            const int lo = std::min(jitterX[0], jitterX[1]), hi = std::max(jitterX[0], jitterX[1]);
            editRule("Set Rule Jitter", target(), [&](TileRule& r) { r.jitterMinX = lo; r.jitterMaxX = hi; });
        }
        ImGui::SetItemTooltip("A random whole-pixel shift from the inclusive range, per match");
        int jitterY[2] = {rule.jitterMinY, rule.jitterMaxY};
        if (heldField("Jitter Y##ruleJitterY", jitterY, 2, [&]() { ImGui::InputInt2("Jitter Y##ruleJitterY", jitterY); })) {
            const int lo = std::min(jitterY[0], jitterY[1]), hi = std::max(jitterY[0], jitterY[1]);
            editRule("Set Rule Jitter", target(), [&](TileRule& r) { r.jitterMinY = lo; r.jitterMaxY = hi; });
        }
        float alpha = rule.alpha;
        if (heldField("Alpha##ruleAlpha", &alpha, 1, [&]() { ImGui::SliderFloat("Alpha##ruleAlpha", &alpha, 0.0f, 1.0f); })) {
            const float value = std::clamp(alpha, 0.0f, 1.0f);
            editRule("Set Rule Alpha", target(), [&](TileRule& r) { r.alpha = value; });
        }
        int outside = trw::outsideIndex(document, rule.outside, true);
        if (trw::comboOf("Outside##ruleOutside", &outside, trw::outsideLabels(document, true))) {
            const TileOutside value = trw::outsideAt(document, outside, true);
            editRule("Set Rule Outside", id, [&](TileRule& r) { r.outside = value; });
        }
        ImGui::SetItemTooltip("How the pattern reads cells outside a Level's bounds (R15); Rule Layer's: the rule layer's setting");
    }
}

void TileRulesWindow::drawRuleEditor(const TileRule& rule) {
    const int id = rule.id;
    ImGui::Text("Rule %d", id);
    // the UI tests read which rule the editor shows
    if (UIProbe::enabled()) UIProbe::item("tileRules.selected." + std::to_string(id));
    ImGui::SameLine();
    ImGui::TextDisabled("salt %u", rule.salt);
    char nameBuffer[64];
    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", rule.name.c_str());
    ImGui::SetNextItemWidth(Theme::dpi(180.0f));
    if (ImGui::InputTextWithHint("Name##ruleName", "(optional)", nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string name = nameBuffer;
        editRule("Rename Rule", id, [&](TileRule& r) { r.name = name; });
    }
    ImGui::SameLine();
    bool enabled = rule.enabled;
    if (ImGui::Checkbox("Enabled##ruleEnabledField", &enabled)) {
        const bool value = enabled;
        editRule(value ? "Enable Rule" : "Disable Rule", id, [&](TileRule& r) { r.enabled = value; });
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete Rule##deleteRule")) {
        deleteSelection();
        return;
    }

    if (ImGui::CollapsingHeader("Pattern###rulePattern", ImGuiTreeNodeFlags_DefaultOpen)) {
        drawPatternGrid(rule);
        ImGui::SameLine();
        ImGui::BeginGroup();
        drawPalette();
        ImGui::EndGroup();
        ImGui::TextDisabled("Side %d (stored trimmed); the centre is the cell being tiled", rule.pattern.side);
    }
    if (ImGui::CollapsingHeader("Tiles###ruleTiles", ImGuiTreeNodeFlags_DefaultOpen)) drawTilePicker(rule);
    drawRuleFilters(rule);
}

// ---- previews (R105, R109)

void TileRulesWindow::uploadPreview(PreviewImage& image, const PixelImage& pixels) {
    if (!image.texture.empty()) {
        retired.push_back(image.texture);
        image.texture = Texture();
    }
    image.width = pixels.width();
    image.height = pixels.height();
    if (pixels.empty()) return;
    const size_t bytes = pixels.pixels().size();
    // TextureData frees what it is given (malloc'd)
    void* copy = std::malloc(bytes);
    if (!copy) return;
    std::memcpy(copy, pixels.pixels().data(), bytes);
    TextureData data(pixels.width(), pixels.height(), static_cast<unsigned int>(bytes), ColorFormat::RGBA, 4, copy);
    image.texture.setData("editor:tile-rules-preview:" + std::to_string(++uploads), data);
    image.texture.setMinFilter(TextureFilter::NEAREST);
    image.texture.setMagFilter(TextureFilter::NEAREST);
    image.texture.getRender();
    image.texture.releaseData();
}

void TileRulesWindow::drawPreviewImage(PreviewImage& image, const TileRulesData& data, int layer, int value, int outer, const std::string& key, float maxWidth) {
    if (image.key != key) {
        image.key = key;
        image.note.clear();
        PixelImage pixels;
        std::shared_ptr<const TilesetRuntime> tileset;
        if (layer >= 0 && (size_t)layer < data.layers.size()) tileset = trw::tilesetOf(data.layers[(size_t)layer]);
        if (!tileset || !tileset->data) {
            image.note = "The rule layer has no tileset to draw with.";
        } else if (value == 0) {
            image.note = "Add a value to see the sample.";
        } else {
            TilesetPagePixels pages;
            size_t missing = 0;
            if (!tileRulesPreviewImage(data, layer, *tileset, tileRulesSampleValues(value, outer), tileRulesSampleRegion(), pages, pixels, missing))
                image.note = "The rule layer cannot be solved.";
            else if (missing > 0)
                image.note = std::to_string(missing) + " tile(s) have no image.";
        }
        uploadPreview(image, pixels);
    }
    if (!image.note.empty()) ImGui::TextDisabled("%s", image.note.c_str());
    TextureRender* render = image.texture.empty() ? nullptr : image.texture.getRender();
    if (!render || !render->isCreated() || image.width <= 0) return;
    const float scale = std::min(1.0f, maxWidth / (float)image.width);
    ImGui::Image(Backend::getImGuiTexture(render), ImVec2((float)image.width * scale, (float)image.height * scale));
}

void TileRulesWindow::drawPreview() {
    if (document.layers.empty() || !ImGui::CollapsingHeader("Preview###tileRulesPreview", ImGuiTreeNodeFlags_DefaultOpen)) return;
    int preferred = 0;
    if (const TileRule* rule = selectedRulePtr()) {
        const TilePatternCell& centre = rule->pattern.at(rule->pattern.side / 2, rule->pattern.side / 2);
        if (centre.kind == TilePatternKind::Value) preferred = centre.value;
    }
    const int value = ruleswindow::previewSampleValue(document, selectedLayer, preferred);
    const std::shared_ptr<const TilesetRuntime> tileset = layerTileset(selectedLayer);
    const std::string key = std::to_string(documentGeneration) + ":" + std::to_string(selectedLayer) + ":" + std::to_string(value) + ":" +
                            std::to_string(tileset ? tileset->generation : 0);
    if (const TileValueDef* def = document.findValue(value)) ImGui::TextDisabled("The built-in sample in %s, solved by %s", def->name.c_str(), document.layers[(size_t)selectedLayer].name.c_str());
    drawPreviewImage(preview, document, selectedLayer, value, 0, key, ImGui::GetContentRegionAvail().x);
    if (UIProbe::enabled()) UIProbe::item("tileRules.preview");
}

void TileRulesWindow::drawCoverage() {
    if (!hasCoverage) return;
    const std::string header = "Coverage: " + coverage.title + "###tileRulesCoverage";
    if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (ImGui::SmallButton("Close##closeCoverage")) {
        clearCoverage();
        return;
    }
    ImGui::Text("%llu cell(s) hold a value", (unsigned long long)coverage.coverage.valueCells);
    if (coverage.coverage.noTileForValue.empty()) ImGui::TextDisabled("Every value cell has a tile.");
    for (const tilerules::CoverageValue& value : coverage.coverage.noTileForValue) {
        const std::string title = value.name + ": " + std::to_string(value.count) + " cell(s) without a tile##coverageValue" + std::to_string(value.value);
        if (!ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;
        for (size_t i = 0; i < value.cells.size(); i++) {
            const CellCoord cell = value.cells[i];
            const std::string label = "(" + std::to_string(cell.x) + ", " + std::to_string(cell.y) + ")##coverageCell" + std::to_string(value.value) + "_" + std::to_string(i);
            if (ImGui::Selectable(label.c_str()) && coverage.frameCell) coverage.frameCell(cell);
        }
        if (value.count > value.cells.size()) ImGui::TextDisabled("and %llu more", (unsigned long long)(value.count - value.cells.size()));
        ImGui::TreePop();
    }
    if (!coverage.coverage.missingTiles.empty()) {
        std::string ids;
        for (int32_t id : coverage.coverage.missingTiles) ids += (ids.empty() ? "" : ", ") + std::to_string(id);
        ImGui::TextColored(Theme::Colors::WarningText, "Tiles the tileset lacks: %s", ids.c_str());
    }
}

// ---- the modals (R107, R109)

void TileRulesWindow::drawDeleteModal() {
    if (deleteOpenRequested) {
        ImGui::OpenPopup("Delete?###TileRulesDelete");
        deleteOpenRequested = false;
    }
    if (!EditorModal::begin("Delete?###TileRulesDelete", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    EditorModal::message(pendingMessage);
    ImGui::PushTextWrapPos(Theme::dpi(420.0f));
    ImGui::TextUnformatted(pendingMessage.c_str());
    ImGui::PopTextWrapPos();
    if (EditorModal::button("Delete", "yes")) {
        deleteNow(pendingUse);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void TileRulesWindow::drawTemplateModal() {
    const std::shared_ptr<const TilesetRuntime> tileset = layerTileset(selectedLayer);
    if (templateOpenRequested) {
        ImGui::OpenPopup("New Group from Template###TileRulesTemplate");
        templateOpenRequested = false;
        templateError.clear();
        dialogSalts.clear();
        dialogPreview.key.clear();
        if (pickedTile != NO_TILE) templateOrigin = pickedTile;
        if (paletteChoice.kind == ruleswindow::PaletteChoice::Kind::Value) {
            for (size_t i = 0; i < document.values.size(); i++) {
                if (document.values[i].value == paletteChoice.value) templateValue = (int)i;
            }
        }
    }
    if (!EditorModal::begin("New Group from Template###TileRulesTemplate", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    static const std::vector<std::string> kinds = {"Blob 47 (cr31 7x7)", "Blob 47 (Godot 12x4)", "Sides 16 (4x4)", "Block 3x3"};
    static const RuleTemplate kindOf[] = {RuleTemplate::Blob47, RuleTemplate::Blob47Godot, RuleTemplate::Sides16, RuleTemplate::Block3x3};
    EditorModal::message("Writes one group of rules from a block of tiles whose top-left tile is the origin, for a value and an optional outer value.");
    ImGui::TextUnformatted("One group of rules from a block of tiles whose top-left tile is the origin.");
    std::vector<std::string> values;
    for (const TileValueDef& def : document.values) values.push_back(def.name);
    std::vector<std::string> outers = {"(not the value)"};
    outers.insert(outers.end(), values.begin(), values.end());
    EditorModal::combo("Template", "template", &templateKind, kinds);
    EditorModal::inputInt("Origin Tile", "origin", &templateOrigin);
    if (!values.empty()) EditorModal::combo("Value", "value", &templateValue, values);
    EditorModal::combo("Outer Value", "outer", &templateOuter, outers);
    EditorModal::inputText("Group Name", "name", templateGroup, sizeof(templateGroup));
    templateKind = std::clamp(templateKind, 0, 3);
    templateValue = std::clamp(templateValue, 0, std::max(0, (int)values.size() - 1));
    templateOuter = std::clamp(templateOuter, 0, (int)values.size());

    RuleTemplateOptions options;
    options.kind = kindOf[templateKind];
    options.originTile = templateOrigin;
    options.value = values.empty() ? 0 : document.values[(size_t)templateValue].value;
    options.outer = templateOuter > 0 ? document.values[(size_t)templateOuter - 1].value : 0;
    const std::string groupName = templateGroup;
    TileRulesData trial = document;
    std::vector<TilesetProblem> trialProblems;
    bool ok = tileset && tileset->data && !values.empty();
    if (ok) ok = applyRuleTemplate(trial, selectedLayer, groupName, *tileset->data, options, dialogSaltSource(), trialProblems);
    std::string problem = !tileset ? "The rule layer has no tileset" : values.empty() ? "Add a value first" : (!ok && !trialProblems.empty() ? trialProblems.front().message : std::string());
    if (!problem.empty()) EditorModal::error(problem);

    if (ok) {
        const int group = trial.findGroup(selectedLayer, groupName);
        const TileRuleGroup& made = trial.layers[(size_t)selectedLayer].groups[(size_t)group];
        ImGui::Text("%d rule(s):", (int)made.rules.size());
        ImGui::BeginChild("##templateRules", ImVec2(Theme::dpi(420.0f), Theme::dpi(96.0f)), ImGuiChildFlags_Borders);
        const float thumb = ImGui::GetTextLineHeight() * 1.6f;
        for (const TileRule& rule : made.rules) {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            trw::drawThumbnail(ImGui::GetWindowDrawList(), at, thumb, trial, rule, tileset.get());
            ImGui::Dummy(ImVec2(thumb * 2.0f + Theme::dpi(6.0f), thumb));
            ImGui::SameLine();
            ImGui::TextUnformatted(rule.piece.c_str());
        }
        ImGui::EndChild();
        const std::string key = std::to_string(documentGeneration) + ":" + std::to_string(templateKind) + ":" + std::to_string(templateOrigin) + ":" +
                                std::to_string(options.value) + ":" + std::to_string(options.outer) + ":" + groupName;
        drawPreviewImage(dialogPreview, trial, selectedLayer, options.value, options.outer, key, Theme::dpi(420.0f));
        if (UIProbe::enabled()) UIProbe::item("tileRules.templatePreview");
    }
    if (!problem.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", problem.c_str());
    if (!templateError.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", templateError.c_str());
    ImGui::BeginDisabled(!ok);
    if (EditorModal::button("Write", "ok")) {
        std::vector<TilesetProblem> writeProblems;
        const SaltSource salt = dialogSaltSource();
        const bool written = edit("New Group from Template", [&](TileRulesData& data) {
            applyRuleTemplate(data, selectedLayer, groupName, *tileset->data, options, salt, writeProblems);
        });
        if (written && writeProblems.empty()) {
            selectedGroup = latest().findGroup(selectedLayer, groupName);
            selectedRuleId = -1;
            ImGui::CloseCurrentPopup();
        } else {
            templateError = !writeProblems.empty() ? writeProblems.front().message : notice;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void TileRulesWindow::drawTerrainModal() {
    const std::shared_ptr<const TilesetRuntime> tileset = layerTileset(selectedLayer);
    if (terrainOpenRequested) {
        ImGui::OpenPopup("New Group from Terrain Set###TileRulesTerrain");
        terrainOpenRequested = false;
        terrainError.clear();
        terrainValues.clear();
        dialogSalts.clear();
        dialogPreview.key.clear();
    }
    if (!EditorModal::begin("New Group from Terrain Set###TileRulesTerrain", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    EditorModal::message("Converts a blob or sides terrain set of the rule layer's tileset into one group: a rule per tile with peering data, each terrain drawn by a value.");
    ImGui::TextUnformatted("A rule per tile with peering data; each terrain becomes a value.");
    std::vector<std::string> sets;
    if (tileset && tileset->data) {
        for (const TerrainSetDef& set : tileset->data->terrainSets) sets.push_back(set.name);
    }
    std::string problem;
    bool ok = false;
    TileRulesData trial = document;
    std::vector<int> valueOfTerrain;
    const std::string groupName = terrainGroup;
    if (sets.empty()) {
        problem = "The rule layer's tileset has no terrain sets";
    } else {
        EditorModal::combo("Terrain Set", "set", &terrainSet, sets);
        terrainSet = std::clamp(terrainSet, 0, (int)sets.size() - 1);
        const TerrainSetDef& set = tileset->data->terrainSets[(size_t)terrainSet];
        terrainValues.resize(set.terrains.size(), -1);
        for (size_t t = 0; t < set.terrains.size(); t++) {
            const std::string own = ruleswindow::identifierFrom(set.terrains[t].name);
            std::vector<std::string> choices = {"New value " + own};
            int same = 0;
            for (size_t v = 0; v < document.values.size(); v++) {
                choices.push_back(document.values[v].name);
                if (document.values[v].name == own) same = (int)v + 1;
            }
            if (terrainValues[t] < 0) terrainValues[t] = same;
            const std::string field = "value_" + std::to_string(t);
            const std::string label = set.terrains[t].name + "##" + field;
            EditorModal::combo(label.c_str(), field.c_str(), &terrainValues[t], choices);
            terrainValues[t] = std::clamp(terrainValues[t], 0, (int)document.values.size());
            if (terrainValues[t] == 0) {
                const std::string name = ruleswindow::uniqueName(own, [&](const std::string& n) { return trial.findValueByName(n) != 0; });
                const std::string color = set.terrains[t].color.size() == 7 ? set.terrains[t].color : newValueColor(trial);
                TileValueDef* made = trial.addValue(name);
                if (made) made->color = color;
                valueOfTerrain.push_back(made ? made->value : 0);
            } else {
                valueOfTerrain.push_back(document.values[(size_t)terrainValues[t] - 1].value);
            }
        }
        EditorModal::inputText("Group Name", "name", terrainGroup, sizeof(terrainGroup));
        std::vector<TilesetProblem> trialProblems;
        ok = groupFromTerrainSet(trial, selectedLayer, terrainGroup, *tileset->data, terrainSet, valueOfTerrain, dialogSaltSource(), trialProblems);
        if (!ok) problem = trialProblems.empty() ? std::string("The terrain set cannot be converted") : trialProblems.front().message;
    }
    if (!problem.empty()) EditorModal::error(problem);
    if (ok) {
        const int group = trial.findGroup(selectedLayer, terrainGroup);
        ImGui::Text("%d rule(s)", group >= 0 ? (int)trial.layers[(size_t)selectedLayer].groups[(size_t)group].rules.size() : 0);
        std::string key = std::to_string(documentGeneration) + ":" + std::to_string(terrainSet) + ":" + terrainGroup;
        for (int v : terrainValues) key += ":" + std::to_string(v);
        drawPreviewImage(dialogPreview, trial, selectedLayer, valueOfTerrain.empty() ? 0 : valueOfTerrain.front(), 0, key, Theme::dpi(420.0f));
    }
    if (!problem.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", problem.c_str());
    if (!terrainError.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", terrainError.c_str());
    ImGui::BeginDisabled(!ok);
    if (EditorModal::button("Write", "ok")) {
        // the trial holds the new values and the group, made with the salts the preview showed
        const TileRulesData result = trial;
        if (edit("New Group from Terrain Set", [&](TileRulesData& data) { data = result; })) {
            selectedGroup = latest().findGroup(selectedLayer, groupName);
            selectedRuleId = -1;
            ImGui::CloseCurrentPopup();
        } else {
            terrainError = notice;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void TileRulesWindow::drawRemapModal() {
    const std::shared_ptr<const TilesetRuntime> tileset = layerTileset(selectedLayer);
    if (remapOpenRequested) {
        ImGui::OpenPopup("Duplicate and Remap###TileRulesRemap");
        remapOpenRequested = false;
        remapError.clear();
        dialogSalts.clear();
        dialogPreview.key.clear();
        remapValues.clear();
        remapWholeLayer = shownGroup() < 0;
        const std::string base = shownGroup() >= 0 ? document.layers[(size_t)selectedLayer].groups[(size_t)shownGroup()].name
                                                    : (document.layers.empty() ? std::string("Layer") : document.layers[(size_t)selectedLayer].name);
        std::snprintf(remapName, sizeof(remapName), "%s_2", base.c_str());
    }
    if (!EditorModal::begin("Duplicate and Remap###TileRulesRemap", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    EditorModal::message("Duplicates the selected group (or the whole rule layer) with each value mapped to another and every tile shifted by columns and rows of its sheet.");
    ImGui::TextUnformatted("A copy with values mapped and tiles shifted in their sheet (a second material laid out the same way).");
    if (shownGroup() >= 0) EditorModal::checkbox("Whole Rule Layer", "whole_layer", &remapWholeLayer);
    EditorModal::inputText("Name", "name", remapName, sizeof(remapName));
    EditorModal::inputInt("Shift Columns", "shift_x", &remapShiftX);
    EditorModal::inputInt("Shift Rows", "shift_y", &remapShiftY);
    std::vector<std::string> values;
    for (const TileValueDef& def : document.values) values.push_back(def.name);
    remapValues.resize(document.values.size(), -1);
    RuleRemapOptions options;
    options.layer = selectedLayer;
    options.group = remapWholeLayer || shownGroup() < 0 ? std::string() : document.layers[(size_t)selectedLayer].groups[(size_t)shownGroup()].name;
    options.name = remapName;
    options.shiftX = remapShiftX;
    options.shiftY = remapShiftY;
    for (size_t v = 0; v < document.values.size(); v++) {
        if (remapValues[v] < 0) remapValues[v] = (int)v;
        const std::string field = "map_" + document.values[v].name;
        const std::string label = document.values[v].name + " becomes##" + field;
        EditorModal::combo(label.c_str(), field.c_str(), &remapValues[v], values);
        remapValues[v] = std::clamp(remapValues[v], 0, (int)values.size() - 1);
        if (remapValues[v] != (int)v) options.values[document.values[v].value] = document.values[(size_t)remapValues[v]].value;
    }
    TileRulesData trial = document;
    std::vector<TilesetProblem> trialProblems;
    bool ok = tileset && tileset->data && !document.layers.empty();
    if (ok) ok = duplicateAndRemap(trial, *tileset->data, options, dialogSaltSource(), trialProblems);
    const std::string problem = !tileset ? "The rule layer has no tileset" : (!ok && !trialProblems.empty() ? trialProblems.front().message : std::string());
    if (!problem.empty()) EditorModal::error(problem);
    if (ok) {
        size_t before = 0, after = 0;
        for (const TileRuleLayer& layer : document.layers) for (const TileRuleGroup& group : layer.groups) before += group.rules.size();
        for (const TileRuleLayer& layer : trial.layers) for (const TileRuleGroup& group : layer.groups) after += group.rules.size();
        ImGui::Text("%d rule(s) copied", (int)(after - before));
        const int previewLayer = options.group.empty() ? (int)trial.layers.size() - 1 : selectedLayer;
        std::string key = std::to_string(documentGeneration) + ":" + options.name + ":" + std::to_string(remapShiftX) + ":" + std::to_string(remapShiftY) + ":" +
                          (remapWholeLayer ? "L" : "G");
        for (int v : remapValues) key += ":" + std::to_string(v);
        drawPreviewImage(dialogPreview, trial, previewLayer, ruleswindow::previewSampleValue(trial, previewLayer, 0), 0, key, Theme::dpi(420.0f));
    }
    if (!problem.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", problem.c_str());
    if (!remapError.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", remapError.c_str());
    ImGui::BeginDisabled(!ok);
    if (EditorModal::button("Write", "ok")) {
        const TileRulesData result = trial;
        if (edit("Duplicate and Remap", [&](TileRulesData& data) { data = result; })) {
            if (options.group.empty()) {
                layerAfterEdit = latest().findLayer(options.name);
            } else {
                selectedGroup = latest().findGroup(selectedLayer, options.name);
            }
            selectedRuleId = -1;
            ImGui::CloseCurrentPopup();
        } else {
            remapError = notice;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ---- the window

void TileRulesWindow::show() {
    // textures replaced last frame are no longer drawn
    for (Texture& texture : retired) texture.destroy();
    retired.clear();
    if (!windowOpen) {
        focused = false;
        return;
    }
    pollDisk();
    if (focusRequested) {
        ImGui::SetNextWindowFocus();
        focusRequested = false;
    }
    ImGui::SetNextWindowSize(ImVec2(Theme::dpi(1000.0f), Theme::dpi(680.0f)), ImGuiCond_FirstUseEver);
    bool keepOpen = true;
    if (ImGui::Begin(WINDOW_NAME, &keepOpen)) {
        focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if (!loaded) {
            if (!loadError.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", loadError.c_str());
            else ImGui::TextDisabled("Open a .tilerules from the Project window.");
        } else {
            drawToolbar();
            drawProblems();
            ImGui::BeginChild("##TileRulesLeft", ImVec2(ImGui::GetContentRegionAvail().x * 0.48f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
            drawValues();
            drawLayers();
            drawRuleList();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("##TileRulesRight", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
            // asked for by its button: on top, where its cells are in view
            drawCoverage();
            if (const TileRule* rule = selectedRulePtr()) {
                const TileRule shown = *rule;
                drawRuleEditor(shown);
            } else {
                drawGroupEditor();
            }
            drawPreview();
            ImGui::EndChild();
            drawDeleteModal();
            drawTemplateModal();
            drawTerrainModal();
            drawRemapModal();
        }
    } else {
        focused = false;
    }
    ImGui::End();
    if (!keepOpen) windowOpen = false;
}

}  // namespace jasperengine::editor::tilemap
