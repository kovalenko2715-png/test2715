// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Text cut to the room it has, in the current ImGui font: a label or a description longer than its
// box ends with an ellipsis instead of running past the box (or under the next widget), and the
// caller shows the whole text in a tooltip. Measured, never estimated: it holds at every UI scale,
// font size and language.

#include "imgui.h"

#include <string>
#include <string_view>

namespace jasperengine::editor::textfit {

    // `text` on one line no wider than `width`, an ellipsis ending it when it was cut
    std::string line(std::string_view text, float width, bool* cut = nullptr);

    // `text` wrapped at `width` into at most `maxLines` lines, joined with '\n' (drawn with the
    // same wrap width it breaks where it is measured); the last line ends with an ellipsis when
    // the text goes on past it
    std::string wrapped(std::string_view text, float width, int maxLines, bool* cut = nullptr);

    // ImGui::TextUnformatted cut to `width` (0: what is left of the line in the window), with the
    // whole text in a tooltip while it is cut; returns whether it was
    bool text(const char* text, float width = 0.0f);

    // the width ImGui::Button gives this label (its text before "##" and the frame padding)
    float buttonWidth(const char* label);

    // ImGui::Button(label, size), its text cut with an ellipsis where `size` is narrower than the
    // text (the whole label in a tooltip): a label never runs out of its button
    bool button(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));

    // ImGui::Combo whose shown value ends with an ellipsis where the box is narrower than it (the
    // whole value in a tooltip), the list showing every name whole; true when the choice changed
    bool combo(const char* id, int* current, const char* const* names, int count);

    // the width of `count` equal buttons across what is left of the line, or 0 when one of the
    // labels would not fit it: the caller gives each button a line of its own then
    float equalButtonWidth(const char* const* labels, int count);

    // a row of buttons that flows onto further lines when the room ends: call before every item
    // but the first, with the item's width and the row's right edge (screen x, taken at its start)
    void flowNext(float width, float right);

    // a message wrapped at the window's edge, in `color` or the disabled text colour: a long path,
    // an error or a hint stays readable in a narrow window instead of running off its side
    void wrappedColored(const ImVec4& color, const char* text);
    void wrappedDisabled(const char* text);

}
