// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The progress a player logs while shaders are being created (render/ShaderCreationProgress.h):
// nothing for a quick run, the first line after 2 s, at most one every 5 s, one ready line at the
// end of a run that logged, and the counts of each run apart.

#include "render/ShaderCreationProgress.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ShaderCreationProgressTest_cpp {

using namespace jasperengine;

namespace {

    // a run of `count` shaders created one every `step` seconds from t0, fed every `frame`
    // seconds; the lines it logged
    std::vector<std::string> creationRunLines(ShaderCreationProgress& progress, double t0, int count, double step, double frame,
                                              uint64_t createdBefore = 0){
        std::vector<std::string> lines;
        const double end = t0 + count * step;
        for (double t = t0; ; t += frame){
            const int done = t >= end ? count : (int)((t - t0) / step);
            const std::string line = progress.update(t, (size_t)(count - done), 0, createdBefore + (uint64_t)done);
            if (!line.empty())
                lines.push_back(line);
            if (done == count)
                break;
        }
        return lines;
    }

}

TEST(ShaderCreationProgress, AQuickRunLogsNothing){
    ShaderCreationProgress progress;
    EXPECT_TRUE(progress.update(10.0, 0, 0, 0).empty()) << "idle";
    // 40 shaders in 1.6 s: under the 2 s of the first line
    EXPECT_TRUE(creationRunLines(progress, 10.0, 40, 0.04, 0.016).empty());
    EXPECT_FALSE(progress.isRunning());
    EXPECT_EQ(progress.getCreated(), 40u);
    EXPECT_EQ(progress.getTotal(), 40u);
}

TEST(ShaderCreationProgress, TheCacheReportIncludesProgramsReadyBeforeTheFirstFrame){
    ShaderCreationProgress progress;
    EXPECT_FALSE(progress.takeCacheReport(0, 0));
    // Both programs were already published when the first frame sampled the counts.
    EXPECT_TRUE(progress.update(1.0, 0, 0, 2, 2).empty());
    EXPECT_EQ(progress.getTotal(), 0u) << "the loading bar never saw work pending";
    EXPECT_TRUE(progress.takeCacheReport(2, 0));
    EXPECT_FALSE(progress.takeCacheReport(2, 0));

    ShaderCreationProgress cold;
    EXPECT_TRUE(cold.update(1.0, 1, 0, 1).empty());
    EXPECT_FALSE(cold.takeCacheReport(0, 1)) << "still creating";
    EXPECT_TRUE(cold.update(1.1, 0, 0, 2).empty());
    EXPECT_TRUE(cold.takeCacheReport(0, 2));
    EXPECT_FALSE(cold.takeCacheReport(1, 3)) << "one report per process";
}

TEST(ShaderCreationProgress, ASlowRunLogsAtMostEveryFiveSecondsAndReadyOnce){
    ShaderCreationProgress progress;
    // 553 shaders, one every 0.25 s, at 4 frames a second: 138 s
    const std::vector<std::string> lines = creationRunLines(progress, 100.0, 553, 0.25, 0.25);
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(lines.front(), "[gpu] creating shaders: 8 of 553 (2 s)");
    // 2 s, 7 s, ... 137 s: 28 progress lines, then the ready line
    ASSERT_EQ(lines.size(), 29u);
    EXPECT_EQ(lines[1], "[gpu] creating shaders: 28 of 553 (7 s)");
    EXPECT_EQ(lines.back(), "[gpu] shaders ready: 553 in 138 s");
    for (size_t i = 0; i + 1 < lines.size(); i++){
        EXPECT_EQ(lines[i].rfind("[gpu] creating shaders: ", 0), 0u) << lines[i];
    }
    // idle afterwards: nothing more
    EXPECT_TRUE(progress.update(300.0, 0, 0, 553).empty());
    EXPECT_TRUE(progress.update(400.0, 0, 0, 553).empty());
    EXPECT_EQ(progress.getCreated(), 553u);
    EXPECT_EQ(progress.getTotal(), 553u);
}

TEST(ShaderCreationProgress, TheTotalGrowsAndPipelinesAreNamed){
    ShaderCreationProgress progress;
    EXPECT_TRUE(progress.update(0.0, 10, 0, 0).empty());
    EXPECT_EQ(progress.getTotal(), 10u);
    // a scene asked for more meanwhile; its pipelines wait
    EXPECT_EQ(progress.update(3.0, 25, 4, 5), "[gpu] creating shaders: 5 of 30 (3 s); 4 pipelines pending");
    EXPECT_EQ(progress.getCreated(), 5u);
    EXPECT_EQ(progress.getTotal(), 30u);
    // only pipelines left: still the same run
    EXPECT_TRUE(progress.update(4.0, 0, 2, 30).empty());
    EXPECT_TRUE(progress.isRunning());
    EXPECT_EQ(progress.update(9.0, 0, 0, 30), "[gpu] shaders ready: 30 in 9 s");
}

TEST(ShaderCreationProgress, EachRunCountsFromItsOwnStart){
    ShaderCreationProgress progress;
    const std::vector<std::string> first = creationRunLines(progress, 0.0, 20, 0.5, 0.1);
    ASSERT_FALSE(first.empty());
    ASSERT_EQ(first.back(), "[gpu] shaders ready: 20 in 10 s");
    // a second, quick run (a scene load) after it: counted from 20, and silent
    EXPECT_TRUE(creationRunLines(progress, 50.0, 3, 0.1, 0.05, 20).empty());
    EXPECT_EQ(progress.getCreated(), 3u);
    EXPECT_EQ(progress.getTotal(), 3u);
    // the creation set up again (its running total restarts at 0)
    EXPECT_TRUE(progress.update(60.0, 4, 0, 0).empty());
    EXPECT_EQ(progress.update(63.0, 2, 0, 2), "[gpu] creating shaders: 2 of 4 (3 s)");
}

}
