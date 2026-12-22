// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "UIProbe.h"
#include "io/AtomicFile.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <array>

using namespace jasperengine;

namespace {

    using Rect = std::array<float, 4>;

    const std::string& probePath() {
        static const std::string path = [] {
            const char* value = std::getenv("JASPER_UI_PROBE");
            return std::string(value ? value : "");
        }();
        return path;
    }

    std::map<std::string, Rect>& current() {
        static std::map<std::string, Rect> items;
        return items;
    }

    std::map<std::string, Rect>& written() {
        static std::map<std::string, Rect> items;
        return items;
    }

    // an item drawn but cut by its window's visible area: its rect, then that area's
    using Clipped = std::array<float, 8>;

    std::map<std::string, Clipped>& currentClipped() {
        static std::map<std::string, Clipped> items;
        return items;
    }

    std::map<std::string, Clipped>& writtenClipped() {
        static std::map<std::string, Clipped> items;
        return items;
    }

    using Scroll = std::array<float, 2>;

    std::map<std::string, Scroll>& currentScroll() {
        static std::map<std::string, Scroll> scrolls;
        return scrolls;
    }

    std::map<std::string, Scroll>& writtenScroll() {
        static std::map<std::string, Scroll> scrolls;
        return scrolls;
    }

    std::map<std::string, unsigned long>& probeCounts() {
        static std::map<std::string, unsigned long> totals;
        return totals;
    }

    std::map<std::string, unsigned long>& writtenProbeCounts() {
        static std::map<std::string, unsigned long> totals;
        return totals;
    }

    std::map<std::string, int>& writtenBegins() {
        static std::map<std::string, int> begins;
        return begins;
    }

    // ImGuiWindow::BeginCount holds its last active frame's count until the next first Begin, so
    // it is whole here however late in the frame the window draws
    std::map<std::string, int> multipleBegins() {
        std::map<std::string, int> begins;
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        for (const ImGuiWindow* window : g.Windows) {
            // (a docked panel carries the child flag too, and is what this is for)
            if (((window->Flags & ImGuiWindowFlags_ChildWindow) && !window->DockIsActive) || window->BeginCount < 2) continue;
            if (window->LastFrameActive < g.FrameCount - 1) continue;
            begins[window->Name] = window->BeginCount;
        }
        return begins;
    }

    bool visibleInWindow(const ImVec2& min, const ImVec2& max) {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (!window || window->SkipItems) return false;
        const ImRect clip = window->ClipRect;
        return clip.Contains(ImRect(min, max)) && max.x > min.x && max.y > min.y;
    }

    // whole, listed in items; drawn in a shown window but cut at (or past) its visible area's edge,
    // listed in clipped with that area, so a test scrolls to it instead of waiting for it in vain
    void note(const std::string& name, const ImVec2& min, const ImVec2& max) {
        if (visibleInWindow(min, max)) {
            current()[name] = {min.x, min.y, max.x, max.y};
            return;
        }
        const ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (!window || window->SkipItems || max.x <= min.x || max.y <= min.y) return;
        const ImRect clip = window->ClipRect;
        currentClipped()[name] = {min.x, min.y, max.x, max.y, clip.Min.x, clip.Min.y, clip.Max.x, clip.Max.y};
    }

    std::string jsonString(const std::string& text) {
        std::string out = "\"";
        for (char c : text) {
            if (c == '"' || c == '\\') out += '\\';
            if ((unsigned char)c < 0x20) continue;
            out += c;
        }
        return out + "\"";
    }

}

bool editor::UIProbe::enabled() {
    return !probePath().empty();
}

void editor::UIProbe::item(const std::string& name) {
    if (!enabled()) return;
    note(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
}

void editor::UIProbe::rect(const std::string& name, float x0, float y0, float x1, float y1) {
    if (!enabled()) return;
    note(name, ImVec2(x0, y0), ImVec2(x1, y1));
}

void editor::UIProbe::scroll(const std::string& name) {
    if (!enabled()) return;
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (!window) return;
    currentScroll()[name] = {window->Scroll.y, window->ScrollMax.y};
}

void editor::UIProbe::count(const std::string& name) {
    if (!enabled()) return;
    probeCounts()[name]++;
}

void editor::UIProbe::flush() {
    if (!enabled()) return;
    static unsigned long frame = 0;
    frame++;
    const std::map<std::string, int> begins = multipleBegins();
    // a text field taking the keys (a drag field's double click turns it into one): a test waits
    // for it before it types, instead of typing into the field's drag (tools/mcp/ui_input.py)
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) current()["imgui.text_input"] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (current() != written() || currentClipped() != writtenClipped() || currentScroll() != writtenScroll() || begins != writtenBegins() ||
        probeCounts() != writtenProbeCounts()) {
        std::ostringstream json;
        json << "{\"frame\": " << frame << ", \"items\": {";
        bool first = true;
        for (const auto& [name, r] : current()) {
            json << (first ? "" : ", ") << jsonString(name) << ": [" << r[0] << ", " << r[1] << ", " << r[2] << ", " << r[3] << "]";
            first = false;
        }
        json << "}, \"clipped\": {";
        first = true;
        for (const auto& [name, c] : currentClipped()) {
            json << (first ? "" : ", ") << jsonString(name) << ": [" << c[0] << ", " << c[1] << ", " << c[2] << ", " << c[3] << ", " << c[4] << ", "
                 << c[5] << ", " << c[6] << ", " << c[7] << "]";
            first = false;
        }
        json << "}, \"scroll\": {";
        first = true;
        for (const auto& [name, s] : currentScroll()) {
            json << (first ? "" : ", ") << jsonString(name) << ": [" << s[0] << ", " << s[1] << "]";
            first = false;
        }
        json << "}, \"begins\": {";
        first = true;
        for (const auto& [name, beginCount] : begins) {
            json << (first ? "" : ", ") << jsonString(name) << ": " << beginCount;
            first = false;
        }
        json << "}, \"counts\": {";
        first = true;
        for (const auto& [name, total] : probeCounts()) {
            json << (first ? "" : ", ") << jsonString(name) << ": " << total;
            first = false;
        }
        json << "}}\n";
        // whole files only (a reader never sees half of one): an atomic Cache write
        io::AtomicWriteOptions options;
        options.durability = io::Durability::Cache;
        io::writeFileAtomic(probePath(), json.str(), options);
        written() = current();
        writtenClipped() = currentClipped();
        writtenScroll() = currentScroll();
        writtenBegins() = begins;
        writtenProbeCounts() = probeCounts();
    }
    current().clear();
    currentClipped().clear();
    currentScroll().clear();
}
