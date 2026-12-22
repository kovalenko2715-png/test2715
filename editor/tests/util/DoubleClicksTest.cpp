// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A double click is counted by when the presses happened (the OS's event times), not by the
// frames ImGui took them in: ImGui's own count, from its frame clock, loses a quick double click
// across two slow frames

#include "util/DoubleClicks.h"

#include "imgui.h"

#include <gtest/gtest.h>

#include <vector>

namespace DoubleClicksTest_cpp {

using namespace jasperengine::editor;

namespace {

    struct ClickContext {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();

        ClickContext() {
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(800, 600);
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            io.AddMousePosEvent(100.0f, 100.0f);
            DoubleClicks::reset();
        }

        ~ClickContext() {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
            DoubleClicks::reset();
        }

        // one editor frame of `seconds`, as EditorFrame runs it: NewFrame, then the OS's count.
        // Returns the left button's count this frame (0: no press taken)
        int frame(float seconds) {
            ImGui::GetIO().DeltaTime = seconds;
            ImGui::NewFrame();
            DoubleClicks::apply(ImGui::GetIO());
            const int count = ImGui::GetIO().MouseClickedCount[0];
            ImGui::EndFrame();
            return count;
        }

        // a click at OS time `seconds`, reported to both as the backends do
        void click(double seconds, float x = 100.0f, float y = 100.0f, int clickCount = 0) {
            DoubleClicks::press(0, seconds, x, y, clickCount);
            ImGuiIO& io = ImGui::GetIO();
            io.AddMouseButtonEvent(0, true);
            io.AddMouseButtonEvent(0, false);
        }

        // the counts of the frames until the queue is empty
        std::vector<int> run(float frameSeconds, int frames) {
            std::vector<int> counts;
            for (int i = 0; i < frames; i++) {
                const int count = frame(frameSeconds);
                if (count > 0) counts.push_back(count);
            }
            return counts;
        }
    };

}

TEST(DoubleClicks, AQuickDoubleClickAcrossSlowFramesIsOne) {
    ClickContext c;
    c.frame(1.0f / 60.0f);
    // two presses 0.1 s apart that reach the editor while it draws frames of 0.25 s: ImGui takes
    // the press, the release and the second press in three frames, 0.5 s apart on its clock
    c.click(10.0);
    c.click(10.1);
    EXPECT_EQ(c.run(0.25f, 6), (std::vector<int>{1, 2}));
}

TEST(DoubleClicks, TwoSlowClicksOnFastFramesAreTwoClicks) {
    ClickContext c;
    c.frame(1.0f / 60.0f);
    c.click(10.0);
    EXPECT_EQ(c.run(1.0f / 60.0f, 3), (std::vector<int>{1}));
    // 0.6 s later on the OS's clock, though the editor drew only three fast frames since
    c.click(10.6);
    EXPECT_EQ(c.run(1.0f / 60.0f, 3), (std::vector<int>{1}));
}

TEST(DoubleClicks, ATripleClickCountsToThree) {
    ClickContext c;
    c.frame(1.0f / 60.0f);
    c.click(10.0);
    c.click(10.12);
    c.click(10.24);
    EXPECT_EQ(c.run(0.25f, 8), (std::vector<int>{1, 2, 3}));
}

TEST(DoubleClicks, APressFarFromTheFirstStartsAgain) {
    ClickContext c;
    c.frame(1.0f / 60.0f);
    c.click(10.0, 100.0f, 100.0f);
    c.click(10.1, 160.0f, 100.0f);
    EXPECT_EQ(c.run(0.25f, 6), (std::vector<int>{1, 1}));
}

TEST(DoubleClicks, TheSystemsIntervalDecides) {
    ClickContext c;
    ImGui::GetIO().MouseDoubleClickTime = 0.5f;   // a slower system setting
    c.frame(1.0f / 60.0f);
    c.click(10.0);
    c.click(10.4);
    EXPECT_EQ(c.run(1.0f / 60.0f, 6), (std::vector<int>{1, 2}));
}

TEST(DoubleClicks, TheOsClickCountWins) {
    // macOS gives each press its count: it is taken as it is
    ClickContext c;
    c.frame(1.0f / 60.0f);
    c.click(10.0, 100.0f, 100.0f, 1);
    // These are farther apart than the fallback interval.
    c.click(10.6, 100.0f, 100.0f, 2);
    c.click(11.2, 100.0f, 100.0f, 3);
    EXPECT_EQ(c.run(0.25f, 8), (std::vector<int>{1, 2, 3}));
}

TEST(DoubleClicks, AnInjectedPressKeepsImGuisCount) {
    // a press no backend reported (an editor test's injected click): ImGui's own count stands
    ClickContext c;
    c.frame(1.0f / 60.0f);
    ImGuiIO& io = ImGui::GetIO();
    io.AddMouseButtonEvent(0, true);
    io.AddMouseButtonEvent(0, false);
    io.AddMouseButtonEvent(0, true);
    io.AddMouseButtonEvent(0, false);
    EXPECT_EQ(c.run(1.0f / 60.0f, 6), (std::vector<int>{1, 2}));
}

TEST(DoubleClicks, APressImGuiNeverTakesIsDropped) {
    // a press in a native dialog (reported, never queued for ImGui) does not shift later counts
    ClickContext c;
    c.frame(1.0f / 60.0f);
    DoubleClicks::press(0, 9.0, 100.0f, 100.0f);
    c.frame(1.0f / 60.0f);
    c.click(10.0);
    c.click(10.1);
    EXPECT_EQ(c.run(0.25f, 6), (std::vector<int>{1, 2}));
}

TEST(DoubleClicks, MillisecondsKeepCountingPastTheWrap) {
    DoubleClicks::reset();
    const double a = DoubleClicks::fromMilliseconds(0xFFFFFF00u);
    const double b = DoubleClicks::fromMilliseconds(0x00000064u);   // 356 ms later, past 2^32
    EXPECT_NEAR(b - a, 0.356, 1e-9);
    DoubleClicks::reset();
}

}
