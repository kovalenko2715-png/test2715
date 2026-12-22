// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// textfit: a line cut to its width with an ellipsis, wrapped text kept to a number of lines, both
// measured in the current ImGui font (a real context, no display or GPU)

#include <gtest/gtest.h>

#include "util/TextFit.h"

#include "imgui.h"

#include <string>

namespace TextFitTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    struct FitContext {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();

        FitContext() {
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(800, 600);
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            ImGui::NewFrame();
        }

        ~FitContext() {
            ImGui::EndFrame();
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    };

}

TEST(TextFit, ALineIsCutToItsWidthWithAnEllipsis) {
    FitContext ui;
    bool cut = true;
    EXPECT_EQ(textfit::line("Short", 400.0f, &cut), "Short");
    EXPECT_FALSE(cut);
    const std::string text = "A label far too long for the room it has in its box";
    const std::string fitted = textfit::line(text, 100.0f, &cut);
    EXPECT_TRUE(cut);
    EXPECT_LE(ImGui::CalcTextSize(fitted.c_str()).x, 100.0f);
    EXPECT_EQ(fitted.compare(0, 4, "A la"), 0) << fitted;
    EXPECT_TRUE(fitted.size() >= 3 && (fitted.compare(fitted.size() - 3, 3, "...") == 0 || fitted.compare(fitted.size() - 3, 3, "\xE2\x80\xA6") == 0)) << fitted;
    // a second line is cut too
    EXPECT_NE(textfit::line("first\nsecond", 400.0f, &cut), "first\nsecond");
    EXPECT_TRUE(cut);
}

TEST(TextFit, WrappedTextKeepsAtMostItsLines) {
    FitContext ui;
    const std::string text = "one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen";
    const float width = ImGui::CalcTextSize("one two three").x;
    bool cut = false;
    const std::string all = textfit::wrapped(text, width, 0, &cut);
    EXPECT_FALSE(cut);
    const float lineHeight = ImGui::GetTextLineHeight();
    const float allHeight = ImGui::CalcTextSize(all.c_str(), nullptr, false, width).y;
    EXPECT_GT(allHeight, 3.0f * lineHeight);
    const std::string two = textfit::wrapped(text, width, 2, &cut);
    EXPECT_TRUE(cut);
    EXPECT_FLOAT_EQ(ImGui::CalcTextSize(two.c_str(), nullptr, false, width).y, 2.0f * lineHeight) << two;
    // drawn at the same width it breaks where it was measured
    for (size_t start = 0, end; start < two.size(); start = end + 1) {
        end = two.find('\n', start);
        if (end == std::string::npos) end = two.size();
        EXPECT_LE(ImGui::CalcTextSize(two.c_str() + start, two.c_str() + end).x, width + 0.5f);
    }
}

TEST(TextFit, AMessageInASelfSizingWindowWrapsAtAReadableWidth) {
    FitContext ui;
    // a popup or tooltip sizes itself to its content: wrapping "at its edge" would wrap at nothing
    const std::string message = "A hint long enough to need several lines in a popup that sizes itself to what it holds, "
                                "which must still read as lines of a sensible length.";
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::Begin("Popup", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    textfit::wrappedDisabled(message.c_str());
    const ImVec2 size = ImGui::GetItemRectSize();
    ImGui::End();
    const float em = ImGui::GetFontSize();
    EXPECT_GE(size.x, 20.0f * em) << "not wrapped at the window's empty width";
    EXPECT_LE(size.x, 28.0f * em + 1.0f);
    EXPECT_GT(size.y, ImGui::GetTextLineHeight() * 1.5f) << "wrapped over lines";
}

}
