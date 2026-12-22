// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextFit.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const char* fitEllipsis() {
        ImFont* font = ImGui::GetFont();
        return font && font->IsGlyphInFont((ImWchar)0x2026) ? "\xE2\x80\xA6" : "...";
    }

    float fitTextWidth(const char* begin, const char* end) {
        return ImGui::CalcTextSize(begin, end, false).x;
    }

}

std::string textfit::line(std::string_view text, float width, bool* cut) {
    const char* begin = text.data();
    const char* end = begin + text.size();
    // a line ends at its first break: what follows it is cut too
    const char* newline = begin;
    while (newline < end && *newline != '\n') newline++;
    if (newline == end && fitTextWidth(begin, end) <= width) {
        if (cut) *cut = false;
        return std::string(text);
    }
    if (cut) *cut = true;
    const char* ellipsis = fitEllipsis();
    const float room = width - ImGui::CalcTextSize(ellipsis).x;
    // what fits in the room left beside the ellipsis
    const char* keep = newline;
    ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), room > 0.0f ? room : 0.0f, 0.0f, begin, newline, &keep);
    // no blank before the ellipsis
    while (keep > begin && (keep[-1] == ' ' || keep[-1] == '\t')) keep--;
    return std::string(begin, keep) + ellipsis;
}

std::string textfit::wrapped(std::string_view text, float width, int maxLines, bool* cut) {
    const char* s = text.data();
    const char* end = s + text.size();
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    std::vector<std::string_view> lines;
    while (s < end) {
        const char* lineEnd = font->CalcWordWrapPosition(size, s, end, width);
        if (lineEnd == s && *s != '\n') lineEnd = s + 1;
        while (lineEnd < end && ((unsigned char)*lineEnd & 0xC0) == 0x80) lineEnd++;
        lines.emplace_back(s, (size_t)(lineEnd - s));
        s = ImTextCalcWordWrapNextLineStart(lineEnd, end);
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    const bool over = maxLines > 0 && (int)lines.size() > maxLines;
    if (cut) *cut = over;
    std::string out;
    const size_t kept = over ? (size_t)maxLines : lines.size();
    for (size_t i = 0; i < kept; i++) {
        if (i) out += '\n';
        if (over && i + 1 == kept) {
            // the rest of the text from here, cut to the last line
            const char* from = lines[i].data();
            out += line(std::string_view(from, (size_t)(end - from)), width);
        } else {
            out += lines[i];
        }
    }
    return out;
}

bool textfit::text(const char* text, float width) {
    if (width <= 0.0f) width = ImGui::GetContentRegionAvail().x;
    bool cut = false;
    const std::string shown = line(text, width, &cut);
    ImGui::TextUnformatted(shown.c_str());
    if (cut && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
    return cut;
}

void textfit::wrappedColored(const ImVec4& color, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    // a window that sizes itself to its content (a tooltip, a popup, a menu) has no edge to wrap at
    // yet: it wraps at the room it has or a readable measure, whichever is wider, and grows to it
    const ImGuiWindow* window = ImGui::GetCurrentWindowRead();
    const bool autoSized = window && (window->Flags & (ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_Tooltip)) != 0;
    if (autoSized) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 28.0f));
    } else {
        ImGui::PushTextWrapPos(0.0f);
    }
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void textfit::wrappedDisabled(const char* text) {
    wrappedColored(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), text);
}

float textfit::buttonWidth(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + 2.0f * ImGui::GetStyle().FramePadding.x;
}

bool textfit::button(const char* label, const ImVec2& size) {
    const float width = size.x > 0.0f ? size.x : (size.x < 0.0f ? ImGui::GetContentRegionAvail().x + size.x : 0.0f);
    const char* hidden = std::strstr(label, "##");
    const char* end = hidden ? hidden : label + std::strlen(label);
    const float room = width - 2.0f * ImGui::GetStyle().FramePadding.x;
    if (width <= 0.0f || ImGui::CalcTextSize(label, end).x <= room) return ImGui::Button(label, size);
    // the id stays the whole label's, whatever is shown
    const std::string shown = line(std::string_view(label, (size_t)(end - label)), room) + "###" + label;
    const bool pressed = ImGui::Button(shown.c_str(), size);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%.*s", (int)(end - label), label);
    }
    return pressed;
}

float textfit::equalButtonWidth(const char* const* labels, int count) {
    if (count <= 0) return 0.0f;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float width = (ImGui::GetContentRegionAvail().x - spacing * (float)(count - 1)) / (float)count;
    for (int i = 0; i < count; i++) {
        if (buttonWidth(labels[i]) > width) return 0.0f;
    }
    return width;
}

void textfit::flowNext(float width, float right) {
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right) ImGui::SameLine();
}

bool textfit::combo(const char* id, int* current, const char* const* names, int count) {
    const char* value = (*current >= 0 && *current < count) ? names[*current] : "";
    const ImGuiStyle& style = ImGui::GetStyle();
    const float room = ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - 2.0f * style.FramePadding.x;
    bool cut = false;
    const std::string shown = line(value, room, &cut);
    bool changed = false;
    if (ImGui::BeginCombo(id, shown.c_str())) {
        for (int i = 0; i < count; i++) {
            if (ImGui::Selectable(names[i], i == *current) && i != *current) {
                *current = i;
                changed = true;
            }
            if (i == *current) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    } else if (cut && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s", value);
    }
    return changed;
}
