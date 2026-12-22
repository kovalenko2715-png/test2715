// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Where the Project Hub's New Project page draws its template cards. A card's text is measured in
// the current font and the card grows to hold it, each row as tall as its tallest card, so a
// description never runs out of its card or under the next row, at any UI scale, font size,
// window width or description length. A description longer than MAX_DESCRIPTION_LINES (a user
// template's) and a name wider than the card end with an ellipsis; the hub shows the whole text
// in the card's tooltip.

#include "imgui.h"

#include <string>
#include <vector>

namespace jasperengine::editor::hub {

    struct TemplateCardText {
        std::string name;
        std::string description;
    };

    struct TemplateCardRect {
        ImVec2 min, max;           // the card, from the grid's top left
        float pictureBottom = 0;   // where the picture (and its accent bar) ends
        ImVec2 namePos, descriptionPos;
        float wrapWidth = 0;       // the description's
        std::string name, description;   // as drawn: fitted to the card
        bool cut = false;          // the name or the description lost text
    };

    struct TemplateCardGrid {
        std::vector<TemplateCardRect> cards;   // in the order given
        ImVec2 size;                           // the room the grid takes
    };

    constexpr int MAX_DESCRIPTION_LINES = 8;

    // `width`: the room the grid has across
    TemplateCardGrid layoutTemplateCards(const std::vector<TemplateCardText>& cards, float width);

}
