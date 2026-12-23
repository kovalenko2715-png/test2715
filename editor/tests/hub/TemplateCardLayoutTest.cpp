// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Project Hub's template cards (New Project): each card holds its own name and description,
// no row runs into the next, at every UI scale, font size and page width, with the built-in
// templates' texts and with a user template's long ones, on a real ImGui context without a
// display or GPU. The macOS report: the descriptions ran out of their fixed-height cards, over
// the next row and under the "My Templates" heading.

#include <gtest/gtest.h>

#include "Theme.h"
#include "hub/TemplateCardLayout.h"
#include "hub/TemplateCatalog.h"

#include "imgui.h"
#include "support/TestTempDir.h"

#include <string>
#include <vector>

namespace TemplateCardLayoutTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::hub;
using jasperengine::test::TestTempDir;

namespace {

    struct HubContext {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        float uiScale = Theme::uiScale();

        HubContext() {
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(4000, 3000);
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        }

        ~HubContext() {
            Theme::setUiScale(uiScale);
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }

        // the cards laid out inside a window, as the hub's page does, with the UI scale (cards and
        // spacing) and the font scale (text) set apart: a font larger than the scale implies is
        // what a system font, a language or a platform's DPI gives
        TemplateCardGrid layout(const std::vector<TemplateCardText>& cards, float width, float uiScale, float fontScale) {
            Theme::setUiScale(uiScale);
            ImGuiStyle& style = ImGui::GetStyle();
            style = ImGuiStyle();
            style.ScaleAllSizes(uiScale);
            style.FontScaleMain = fontScale;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(width + 2.0f * style.WindowPadding.x, 2000));
            ImGui::Begin("Hub", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
            TemplateCardGrid grid = layoutTemplateCards(cards, ImGui::GetContentRegionAvail().x);
            // what the hub draws, measured as it draws it
            measured.clear();
            for (const TemplateCardRect& card : grid.cards) {
                measured.push_back({ImGui::CalcTextSize(card.name.c_str()).x,
                                    card.description.empty() ? 0.0f : ImGui::CalcTextSize(card.description.c_str(), nullptr, false, card.wrapWidth).y,
                                    ImGui::GetTextLineHeight()});
            }
            ImGui::End();
            ImGui::EndFrame();
            return grid;
        }

        struct Measured {
            float nameWidth, descriptionHeight, lineHeight;
        };
        std::vector<Measured> measured;
    };

    std::vector<TemplateCardText> builtInTexts() {
        TestTempDir dir("template-cards");
        std::vector<TemplateCardText> texts;
        for (const ProjectTemplate& t : templates::all(templates::userDirectory(dir.path()))) {
            if (t.builtIn) texts.push_back({t.name, t.description});
        }
        return texts;
    }

    bool overlaps(const TemplateCardRect& a, const TemplateCardRect& b) {
        return a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y;
    }

    // every text inside its card, cards apart, the grid around them all
    void expectFits(const HubContext& ui, const TemplateCardGrid& grid, float width, const std::string& where) {
        for (size_t i = 0; i < grid.cards.size(); i++) {
            const TemplateCardRect& card = grid.cards[i];
            const HubContext::Measured& m = ui.measured[i];
            SCOPED_TRACE(where + ", card " + std::to_string(i) + " \"" + card.name + "\"");
            EXPECT_GE(card.namePos.y, card.pictureBottom) << "the name starts under the picture";
            EXPECT_LE(card.namePos.x + m.nameWidth, card.max.x) << "the name stays inside the card";
            EXPECT_GE(card.descriptionPos.y, card.namePos.y + m.lineHeight) << "the description starts under the name";
            EXPECT_LE(card.descriptionPos.y + m.descriptionHeight, card.max.y) << "the description ends inside the card";
            EXPECT_LE(card.max.x, width + 0.5f) << "the card stays on the page";
            EXPECT_LE(card.max.y, grid.size.y) << "the grid holds the card";
            for (size_t j = i + 1; j < grid.cards.size(); j++) EXPECT_FALSE(overlaps(card, grid.cards[j])) << "card " << j;
        }
    }

}

TEST(TemplateCardLayout, TheBuiltInTemplatesFitTheirCards) {
    HubContext ui;
    const std::vector<TemplateCardText> cards = builtInTexts();
    ASSERT_GE(cards.size(), 5u);
    for (float uiScale : {1.0f, 1.5f, 2.0f}) {
        for (float fontScale : {uiScale, uiScale * 1.25f, uiScale * 1.6f}) {
            for (float width : {260.0f, 700.0f, 1300.0f, 2600.0f}) {
                const float page = width * uiScale;
                const TemplateCardGrid grid = ui.layout(cards, page, uiScale, fontScale);
                expectFits(ui, grid, page,
                           "ui scale " + std::to_string(uiScale) + ", font scale " + std::to_string(fontScale) + ", width " + std::to_string(page));
                if (fontScale == uiScale) {
                    for (const TemplateCardRect& card : grid.cards) EXPECT_FALSE(card.cut) << card.name << ": a built-in text is shown whole";
                }
            }
        }
    }
}

TEST(TemplateCardLayout, ARowIsAsTallAsItsTallestCard) {
    HubContext ui;
    const std::vector<TemplateCardText> cards = {{"Short", "One line."},
                                                 {"Long", "A description that wraps over several lines of the card, longer than the others."},
                                                 {"Next Row", "Below both."}};
    // two cards a row
    const float cardWidth = 240.0f;
    const TemplateCardGrid grid = ui.layout(cards, 2.0f * cardWidth + 20.0f, 1.0f, 1.0f);
    ASSERT_EQ(grid.cards.size(), 3u);
    EXPECT_EQ(grid.cards[0].min.y, grid.cards[1].min.y);
    EXPECT_EQ(grid.cards[0].max.y, grid.cards[1].max.y) << "the short card is as tall as the long one beside it";
    EXPECT_GT(grid.cards[2].min.y, grid.cards[1].max.y) << "the next row starts under the tallest card";
    EXPECT_EQ(grid.size.y, grid.cards[2].max.y) << "what comes after the grid goes under its last row";
}

TEST(TemplateCardLayout, ALongUserTemplateIsCutWithItsWholeTextKept) {
    HubContext ui;
    std::string paragraph;
    for (int i = 0; i < 40; i++) paragraph += "A user template's description that goes on and on. ";
    const std::vector<TemplateCardText> cards = {{"My Very Long Template Name That Does Not Fit On One Card Line At All", paragraph},
                                                 {"Shooter", "Twin-stick."}};
    for (float scale : {1.0f, 2.0f}) {
        const float page = 1200.0f * scale;
        const TemplateCardGrid grid = ui.layout(cards, page, scale, scale);
        expectFits(ui, grid, page, "scale " + std::to_string(scale));
        const TemplateCardRect& card = grid.cards[0];
        EXPECT_TRUE(card.cut) << "the hub shows the whole text in a tooltip";
        EXPECT_LE(ui.measured[0].descriptionHeight, MAX_DESCRIPTION_LINES * ui.measured[0].lineHeight + 0.5f) << "at most MAX_DESCRIPTION_LINES lines";
        // (the ellipsis character where the font has it, three dots where it does not)
        EXPECT_TRUE(card.description.find("\xE2\x80\xA6") != std::string::npos || card.description.find("...") != std::string::npos) << card.description;
        EXPECT_FALSE(grid.cards[1].cut);
    }
}

TEST(TemplateCardLayout, CardsShrinkToANarrowPage) {
    // a portrait phone's page is narrower than one full-width card: the card
    // shrinks to the page (picture keeping 16:9) instead of running off its edge
    HubContext ui;
    const std::vector<TemplateCardText> cards = builtInTexts();
    ASSERT_GE(cards.size(), 1u);
    for (float scale : {1.0f, 2.75f}) {
        for (float pageWidth : {180.0f, 260.0f}) {
            const float page = pageWidth * scale;
            const TemplateCardGrid grid = ui.layout(cards, page, scale, scale);
            expectFits(ui, grid, page, "narrow page " + std::to_string(page));
            for (const TemplateCardRect& card : grid.cards) {
                EXPECT_LE(card.max.x - card.min.x, page + 0.5f) << "the card never exceeds the page";
                const float pictureHeight = card.pictureBottom - card.min.y;
                const float cardWidth = card.max.x - card.min.x;
                EXPECT_NEAR(pictureHeight * 240.0f, cardWidth * 135.0f, 1.0f) << "the picture keeps 16:9 when the card shrinks";
            }
        }
    }
}

}
