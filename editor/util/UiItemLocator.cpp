// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "UiItemLocator.h"
#include "UiLayoutAudit.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cstring>
#include <map>
#include <string_view>

using namespace jasperengine::editor;

namespace {

    struct LocatorState {
        bool recording = false;
        std::string label;
        std::string window;
        std::map<ImGuiID, UiItemLocator::Item> items;   // by item id: an item drawn again replaces itself
    };

    LocatorState& state() {
        static LocatorState locator;
        return locator;
    }

    // the whole label, its "##" id part ("##UndoHistoryForward" finds "<icon>##UndoHistoryForward"),
    // its text (before "##"), or that text after the icons it starts with (Font Awesome glyphs, the
    // Private Use Area U+E000-U+F8FF: UTF-8 EE xx xx, EF 80-A3 xx) and the spaces after them, or a
    // row's text after its icon ("<icon>  Name", the Hierarchy's and the Undo History's rows)
    bool labelMatches(const std::string& wanted, const char* label) {
        if (wanted == label) return true;
        const char* hidden = std::strstr(label, "##");
        if (hidden && hidden != label && wanted.size() > 2 && wanted.compare(0, 2, "##") == 0 && wanted == hidden) return true;
        const size_t visible = hidden ? (size_t)(hidden - label) : std::strlen(label);
        if (visible == 0) return false;
        const std::string_view text(label, visible);
        if (text == wanted) return true;
        const std::string tail = "  " + wanted;
        if (visible > tail.size() && text.substr(visible - tail.size()) == tail) return true;
        size_t start = 0;
        while (start + 3 <= text.size()) {
            const unsigned char lead = (unsigned char)text[start];
            if (lead != 0xEE && !(lead == 0xEF && (unsigned char)text[start + 1] <= 0xA3)) break;
            start += 3;
        }
        if (start == 0) return false;
        while (start < text.size() && text[start] == ' ') start++;
        return text.substr(start) == wanted;
    }

    bool windowMatches(const std::string& wanted, const ImGuiWindow* window) {
        if (wanted.empty()) return true;
        for (const ImGuiWindow* w = window; w; w = w->ParentWindow) {
            if (std::strstr(w->Name, wanted.c_str())) return true;
        }
        return false;
    }

}

void UiItemLocator::start(const std::string& label, const std::string& window) {
    LocatorState& locator = state();
    locator.recording = true;
    locator.label = label;
    locator.window = window;
    locator.items.clear();
    if (ImGuiContext* context = ImGui::GetCurrentContext()) context->TestEngineHookItems = true;
}

std::vector<UiItemLocator::Item> UiItemLocator::stop() {
    LocatorState& locator = state();
    locator.recording = false;
    // the layout audit reads the same hooks every frame
    if (ImGuiContext* context = ImGui::GetCurrentContext()) context->TestEngineHookItems = UiLayoutAudit::recording();
    std::vector<Item> items;
    for (auto& entry : locator.items) items.push_back(std::move(entry.second));
    locator.items.clear();
    return items;
}

namespace {

    void record(ImGuiWindow* window, ImGuiID id, const char* label, const ImRect& rect, ImGuiItemFlags flags) {
        const ImVec2 origin = ImGui::GetMainViewport()->Pos;
        UiItemLocator::Item item;
        item.label = label;
        item.window = window->Name;
        item.x = rect.Min.x - origin.x;
        item.y = rect.Min.y - origin.y;
        item.width = rect.GetWidth();
        item.height = rect.GetHeight();
        item.visible = !window->Hidden && window->ClipRect.Contains(rect.GetCenter());
        item.enabled = (flags & ImGuiItemFlags_Disabled) == 0;
        item.windowX = window->Pos.x - origin.x;
        item.windowY = window->Pos.y - origin.y;
        item.windowWidth = window->Size.x;
        item.windowHeight = window->Size.y;
        state().items[id] = std::move(item);
    }

}

// ImGui's test-engine hooks: ImGui calls them only while TestEngineHookItems is set (a lookup
// records, or the layout audit runs: ItemInfo hands it each label). ItemAdd registers every item, by id: the label's id in the current window (its ID
// stack, as the widget hashed it) finds the widgets that report no label, combos among them.
// ItemInfo adds the label of the item ItemAdd registered last, for a match on its visible text.

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* context, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* itemData) {
    LocatorState& locator = state();
    ImGuiWindow* window = context->CurrentWindow;
    if (!locator.recording || !window || id == 0 || !windowMatches(locator.window, window)) return;
    // ImGui registers a window itself (its title bar) with its ID stack emptied for the call: no
    // label id hashes there (GetID would read the empty stack), and ItemInfo matches it by name
    if (window->IDStack.Size == 0 || id != window->GetID(locator.label.c_str())) return;
    record(window, id, locator.label.c_str(), itemData ? itemData->Rect : bb,
           itemData ? itemData->ItemFlags : context->CurrentItemFlags);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext* context, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (UiLayoutAudit::recording()) UiLayoutAudit::itemInfo(*context, id, label);
    LocatorState& locator = state();
    ImGuiWindow* window = context->CurrentWindow;
    if (!locator.recording || !label || !window || context->LastItemData.ID != id) return;
    if (!labelMatches(locator.label, label) || !windowMatches(locator.window, window)) return;
    record(window, id, label, context->LastItemData.Rect, context->LastItemData.ItemFlags);
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) {
    return nullptr;
}
