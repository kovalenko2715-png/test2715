// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Game view's Stats box (#105): paused, it shows the rate the game last ran at, not the
// editor's redraws of the frozen frame.

#include "window/GameWindow.h"

#include <gtest/gtest.h>

namespace GameWindowStatsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(GameWindowStats, PausedShowsTheLastPlayedFrameRate) {
    float played = 0.0f;
    EXPECT_FLOAT_EQ(GameWindow::statsFrameRate(false, false, 60.0f, played), 60.0f) << "nothing plays: the editor's";
    EXPECT_FLOAT_EQ(GameWindow::statsFrameRate(true, false, 3.4f, played), 3.4f) << "playing: the game's frames";
    EXPECT_FLOAT_EQ(GameWindow::statsFrameRate(true, true, 55.9f, played), 3.4f) << "paused: the last played rate";
    EXPECT_FLOAT_EQ(GameWindow::statsFrameRate(true, true, 58.0f, played), 3.4f);
    EXPECT_FLOAT_EQ(GameWindow::statsFrameRate(true, false, 4.0f, played), 4.0f) << "resumed";
    EXPECT_FLOAT_EQ(GameWindow::statsFrameRate(false, false, 61.0f, played), 61.0f) << "stopped";
}

}  // namespace GameWindowStatsTest_cpp
