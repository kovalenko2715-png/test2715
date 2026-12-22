// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// App::reportLoadingProgress: the loading UI a long project load pumps between its steps.

#include "App.h"
#include "Backend.h"
#include "support/ManualClock.h"

#include <gtest/gtest.h>

#include <chrono>

namespace AppLoadingTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(AppLoading, ASlowProgressFrameLeavesTheLoadWorkTime) {
    App& app = Backend::getApp();
    // the test binary's App never finishes a startup load
    ASSERT_TRUE(app.isProjectLoading());
    using std::chrono::milliseconds;
    // The test App and its last progress frame survive --gtest_repeat.
    static std::chrono::nanoseconds now = std::chrono::seconds(1);
    int frames = 0;
    struct PumpReset {
        App& app;
        ~PumpReset() {
            app.setLoadingPump(nullptr);
            loadtiming::setClockForTest(nullptr);
        }
    } reset{app};
    loadtiming::setClockForTest([] { return now.count(); });
    app.setLoadingPump([&](bool) {
        ++frames;
        now += milliseconds(50);  // software rendering took longer than the interval
    });
    // The load gets the entire 33 ms after a frame finishes, even when it reports continuously.
    for (int frame = 1; frame <= 4; ++frame) {
        app.reportLoadingProgress();
        ASSERT_EQ(frames, frame);
        app.reportLoadingProgress();
        EXPECT_EQ(frames, frame);
        now += milliseconds(32);
        app.reportLoadingProgress();
        EXPECT_EQ(frames, frame);
        now += milliseconds(1);
    }
}

}  // namespace AppLoadingTest_cpp
