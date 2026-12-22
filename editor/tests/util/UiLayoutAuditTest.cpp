// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// UiLayoutAudit: text drawn over text, text cut by its box and labels wider than their widget are
// found in a frame's draw data and ImGui's label hooks, and a clean layout gives nothing, on a real
// ImGui context without a display or GPU. The UI sweep of the editor reads the same findings.

#include <gtest/gtest.h>

#include "util/TextFit.h"
#include "util/UiLayoutAudit.h"

#include "imgui.h"

#include <functional>
#include <string>
#include <vector>

namespace UiLayoutAuditTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    struct AuditContext {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();

        AuditContext() {
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(1200, 800);
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        }

        ~AuditContext() {
            UiLayoutAudit::setRecording(false);
            UiLayoutAudit::takeLabelFindings();
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }

        // a 600x400 window drawn by `draw`, and what the audit finds in it: its second frame, as a
        // window knows how far it scrolls from the frame before
        std::vector<UiLayoutAudit::Finding> frame(const std::function<void()>& draw) {
            for (int i = 0; i < 2; i++) {
                UiLayoutAudit::takeLabelFindings();
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(10, 10));
                ImGui::SetNextWindowSize(ImVec2(600, 400));
                ImGui::Begin("Audit", nullptr, ImGuiWindowFlags_NoSavedSettings);
                draw();
                ImGui::End();
                ImGui::Render();
            }
            std::vector<UiLayoutAudit::Finding> found = UiLayoutAudit::analyze(*ImGui::GetDrawData());
            std::vector<UiLayoutAudit::Finding> labels = UiLayoutAudit::takeLabelFindings();
            found.insert(found.end(), labels.begin(), labels.end());
            return found;
        }
    };

    std::vector<UiLayoutAudit::Finding> ofKind(const std::vector<UiLayoutAudit::Finding>& found, const std::string& kind) {
        std::vector<UiLayoutAudit::Finding> out;
        for (const UiLayoutAudit::Finding& f : found) {
            if (f.kind == kind) out.push_back(f);
        }
        return out;
    }

    std::string describe(const std::vector<UiLayoutAudit::Finding>& found) {
        std::string out;
        for (const UiLayoutAudit::Finding& f : found) {
            out += f.kind + " in " + f.window + " \"" + f.text + "\" at " + std::to_string(f.x0) + "," + std::to_string(f.y0) + "; ";
        }
        return out;
    }

}

TEST(UiLayoutAudit, ACleanLayoutHasNoFindings) {
    AuditContext ui;
    UiLayoutAudit::setRecording(true);
    const auto found = ui.frame([] {
        ImGui::TextUnformatted("A heading");
        ImGui::SeparatorText("Section");
        ImGui::TextWrapped("A paragraph long enough to wrap over several lines of the window, every line under the one before it, "
                           "none of them over another text and none past the window's edge.");
        // the settings pages' bold title: the same text twice, a pixel apart
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + 1.0f, at.y), ImGui::GetColorU32(ImGuiCol_Text), "Bold Title");
        ImGui::TextUnformatted("Bold Title");
        ImGui::Button("Apply");
        ImGui::SameLine();
        ImGui::Button("Revert");
        static bool on = true;
        ImGui::Checkbox("Enabled", &on);
        textfit::text("A text fitted to a narrow box keeps out of the next widget", 120.0f);
        // an InvisibleButton's id is no drawn label: a splitter, a colour picker's bar
        ImGui::InvisibleButton("splitter", ImVec2(4, 100));
        ImGui::SameLine();
        ImGui::InvisibleButton("alpha", ImVec2(20, 200));
    });
    EXPECT_TRUE(found.empty()) << describe(found);
}

TEST(UiLayoutAudit, TextOverOtherTextIsFound) {
    AuditContext ui;
    const auto found = ui.frame([] {
        // the hub's report: a card's description drawn on past its card, over the heading below
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(at.x, at.y + 2.0f), ImGui::GetColorU32(ImGuiCol_Text), "whole-number scales, a Pixel Perfect");
        ImGui::SeparatorText("My Templates");
    });
    const auto overlaps = ofKind(found, "overlap");
    ASSERT_EQ(overlaps.size(), 1u) << describe(found);
    EXPECT_EQ(overlaps[0].window, "Audit");
    EXPECT_LT(overlaps[0].x0, overlaps[0].x1);
}

TEST(UiLayoutAudit, TextCutByItsBoxIsFound) {
    AuditContext ui;
    const auto found = ui.frame([] {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushClipRect(at, ImVec2(at.x + 60.0f, at.y + 100.0f), true);
        // (wide letters: a cut that falls in the gap between two words leaves no glyph across the
        // edge, which the audit cannot see; its header says so)
        ImGui::TextUnformatted("WWWWWWWWWWWWWWWWWWWWWWWW");
        ImGui::PopClipRect();
    });
    const auto clipped = ofKind(found, "clipped");
    ASSERT_EQ(clipped.size(), 1u) << describe(found);
    EXPECT_LE(clipped[0].x1, 10.0f + 600.0f);
}

TEST(UiLayoutAudit, AScrolledListIsNotCut) {
    AuditContext ui;
    const auto found = ui.frame([] {
        // the window's own scrolling hides the rest: reachable, so not a finding
        ImGui::BeginChild("##list", ImVec2(200, 100), ImGuiChildFlags_Borders);
        for (int i = 0; i < 40; i++) ImGui::Text("Row %d", i);
        ImGui::EndChild();
    });
    EXPECT_TRUE(ofKind(found, "clipped").empty()) << describe(found);
}

TEST(UiLayoutAudit, ALabelWiderThanItsButtonIsFound) {
    AuditContext ui;
    UiLayoutAudit::setRecording(true);
    const auto found = ui.frame([] {
        ImGui::Button("Reimport All Textures", ImVec2(60, 0));
        ImGui::Button("OK", ImVec2(60, 0));
        ImGui::Button("##hidden", ImVec2(10, 0));
    });
    const auto labels = ofKind(found, "label");
    ASSERT_EQ(labels.size(), 1u) << describe(found);
    EXPECT_EQ(labels[0].text, "Reimport All Textures");
    EXPECT_EQ(labels[0].window, "Audit");
}

}
