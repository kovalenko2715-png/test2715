// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The numbers of a timed replay (docs/specs/replay-transport-and-benchmark.md AC8): percentiles,
// segments at checkpoints and markers, the worst frames, budgets and `benchmark --compare`, all on
// made-up frame times, so nothing here depends on how fast the machine is.

#include <gtest/gtest.h>

#include "input/InputScript.h"
#include "test/ReplayTimings.h"

#include <string>
#include <tuple>
#include <vector>

namespace ReplayTimingsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::gametest;

namespace {

    // frames 0..n-1 at 10 ms, with the given frames slower
    std::vector<FrameTime> run(uint32_t n, std::vector<std::pair<uint32_t, double>> slow = {}) {
        std::vector<FrameTime> out;
        for (uint32_t i = 0; i < n; i++) {
            double ms = 10.0;
            for (const auto& [frame, value] : slow)
                if (frame == i) ms = value;
            out.push_back({i, ms});
        }
        return out;
    }

}

TEST(ReplayTimings, PercentilesInterpolateBetweenRanks) {
    EXPECT_DOUBLE_EQ(percentile({}, 0.5), 0.0);
    EXPECT_DOUBLE_EQ(percentile({4.0}, 0.95), 4.0);
    // 1..5: p50 the middle, p95 between the 4th and 5th rank, p100 the largest
    EXPECT_DOUBLE_EQ(percentile({5, 1, 4, 2, 3}, 0.5), 3.0);
    EXPECT_DOUBLE_EQ(percentile({5, 1, 4, 2, 3}, 0.95), 4.8);
    EXPECT_DOUBLE_EQ(percentile({5, 1, 4, 2, 3}, 1.0), 5.0);
    const TimeStats stats = timeStats(run(100, {{7, 50.0}}));
    EXPECT_EQ(stats.frames, 100u);
    EXPECT_DOUBLE_EQ(stats.max, 50.0);
    EXPECT_DOUBLE_EQ(stats.p50, 10.0);
    EXPECT_DOUBLE_EQ(stats.p95, 10.0);
    EXPECT_NEAR(stats.mean, 10.4, 1e-9);
    EXPECT_EQ(statsJson(stats)["max"], 50.0);
}

TEST(ReplayTimings, SegmentsSplitAtCheckpointsAndMarkers) {
    input::ScriptHeader header;
    header.checkpoints.resize(3);
    header.checkpoints[0].frame = 60;
    header.checkpoints[1].frame = 80;     // a marker at the same frame names it
    header.checkpoints[2].frame = 200;    // past the run: not a split
    header.markers = {{40, "door"}, {80, "boss"}, {10, "intro"}};
    const std::vector<Boundary> boundaries = boundariesOf(header);
    // measured from frame 20 (a warm-up of 20) to 120: the marker at 10 is before it
    const std::vector<Segment> segments = segmentsOf(run(120, {{70, 90.0}}), boundaries, 20, 120);
    ASSERT_EQ(segments.size(), 4u);
    const std::vector<std::tuple<uint32_t, uint32_t, std::string, size_t>> expected = {
        {20, 40, "start", 20}, {40, 60, "door", 20}, {60, 80, "checkpoint 60", 20}, {80, 120, "boss", 40}};
    for (size_t i = 0; i < segments.size(); i++) {
        EXPECT_EQ(segments[i].from, std::get<0>(expected[i])) << i;
        EXPECT_EQ(segments[i].to, std::get<1>(expected[i])) << i;
        EXPECT_EQ(segments[i].label, std::get<2>(expected[i])) << i;
        EXPECT_EQ(segments[i].stats.frames, std::get<3>(expected[i])) << i;
    }
    EXPECT_DOUBLE_EQ(segments[2].stats.max, 90.0) << "frame 70 belongs to [60, 80)";
    EXPECT_DOUBLE_EQ(segments[3].stats.max, 10.0);
    EXPECT_TRUE(segmentsOf(run(5), boundaries, 5, 5).empty());
    EXPECT_EQ(segmentsOf(run(5), {}, 0, 5).size(), 1u);
}

TEST(ReplayTimings, WorstFramesComeSlowestFirstWithTheirFrames) {
    const std::vector<FrameTime> worst = worstFrames(run(50, {{30, 40.0}, {12, 25.0}, {44, 25.0}, {3, 11.0}}), 4);
    ASSERT_EQ(worst.size(), 4u);
    EXPECT_EQ(worst[0].frame, 30u);
    EXPECT_EQ(worst[1].frame, 12u) << "a tie: the earlier frame first";
    EXPECT_EQ(worst[2].frame, 44u);
    EXPECT_EQ(worst[3].frame, 3u);
    EXPECT_EQ(framesJson(worst)[0], (Json{{"frame", 30}, {"ms", 40.0}}));
    EXPECT_EQ(worstFrames(run(2), 10).size(), 2u);
}

TEST(ReplayTimings, BudgetsParseAndEachExceededOneIsAMiss) {
    PerfBudget budget;
    std::string error;
    ASSERT_TRUE(parseBudget(Json{{"p95Ms", 16.6}, {"maxMs", 30}, {"warmupFrames", 60}}, budget, error)) << error;
    EXPECT_DOUBLE_EQ(budget.p95Ms, 16.6);
    EXPECT_EQ(budget.warmupFrames, 60);
    ASSERT_TRUE(parseBudget(Json{{"maxMs", 20}, {"warmupFrames", 2.0}}, budget, error)) << "a Lua table's whole double: " << error;
    EXPECT_EQ(budget.warmupFrames, 2);
    ASSERT_TRUE(parseBudget(Json{{"p95Ms", 16.6}, {"maxMs", 30}, {"warmupFrames", 60}}, budget, error)) << error;
    EXPECT_EQ(budgetJson(budget), (Json{{"p95_ms", 16.6}, {"max_ms", 30.0}}));
    const TimeStats stats = timeStats(run(100, {{7, 50.0}}));
    const std::vector<BudgetMiss> misses = overBudget(stats, budget);
    ASSERT_EQ(misses.size(), 1u) << "p95 10 ms is within 16.6; max 50 ms is over 30";
    EXPECT_EQ(misses[0].name, "max");
    EXPECT_DOUBLE_EQ(misses[0].measured, 50.0);
    PerfBudget impossible;
    ASSERT_TRUE(parseBudget(Json{{"p50Ms", 0.001}, {"meanMs", 0.001}}, impossible, error));
    EXPECT_EQ(overBudget(stats, impossible).size(), 2u);
    PerfBudget generous;
    ASSERT_TRUE(parseBudget(Json{{"p99Ms", 100000}}, generous, error));
    EXPECT_TRUE(overBudget(stats, generous).empty());

    const std::vector<std::pair<Json, std::string>> refused = {
        {Json(16.6), "perf is a table of budgets"},
        {Json::object(), "perf needs a budget"},
        {Json{{"p95Ms", 0}}, "perf.p95Ms must be a number of milliseconds above 0"},
        {Json{{"p95Ms", "fast"}}, "perf.p95Ms must be a number"},
        {Json{{"p95Ms", 16}, {"warmupFrames", -1}}, "perf.warmupFrames must be a whole number"},
        {Json{{"p95Ms", 16}, {"warmupFrames", 2.5}}, "perf.warmupFrames must be a whole number"},
        {Json{{"p90Ms", 16}}, "unknown perf key \"p90Ms\""}};
    for (const auto& [perf, text] : refused) {
        EXPECT_FALSE(parseBudget(perf, budget, error)) << perf.dump();
        EXPECT_NE(error.find(text), std::string::npos) << error;
    }
}

TEST(ReplayTimings, CompareGivesDeltasAndNamesWeakComparisons) {
    const Json before = {{"scene", "Level"}, {"frames", 120}, {"avgMs", 10.0}, {"cpuMs", {{"median", 8.0}, {"p95", 9.0}}},
                         {"frameMs", {{"p50", 10.0}, {"p95", 12.0}, {"max", 20.0}}},
                         {"input", {{"file", "Tests/Input/a.input.json"}, {"divergedAtFrame", nullptr}}},
                         {"segments", Json::array({{{"from", 0}, {"to", 40}, {"label", "start"}, {"frameMs", {{"p95", 10.0}}}}})}};
    Json after = before;
    after["avgMs"] = 12.5;
    after["frameMs"]["p95"] = 15.0;
    after["segments"][0]["frameMs"]["p95"] = 11.0;
    const Json same = compareResults(before, after, "old.json");
    EXPECT_EQ(same["file"], "old.json");
    bool sawAvg = false, sawP95 = false;
    for (const Json& m : same["metrics"]) {
        const std::string name = m["name"].get<std::string>();
        if (name == "avgMs") {
            sawAvg = true;
            EXPECT_DOUBLE_EQ(m["delta"].get<double>(), 2.5);
            EXPECT_DOUBLE_EQ(m["percent"].get<double>(), 25.0);
        }
        if (name == "frameMs.p95") sawP95 = true;
        EXPECT_NE(name, "gpu.frameMs.median") << "a metric neither file has is left out";
    }
    EXPECT_TRUE(sawAvg && sawP95) << same.dump();
    ASSERT_EQ(same["segments"].size(), 1u);
    EXPECT_DOUBLE_EQ(same["segments"][0]["delta"].get<double>(), 1.0);
    EXPECT_TRUE(same["notes"].empty()) << same["notes"].dump();
    EXPECT_NE(comparisonText(same).find("frameMs.p95"), std::string::npos) << comparisonText(same);

    // another recording, another length, a divergence: each named
    after["input"]["file"] = "Tests/Input/b.input.json";
    after["frames"] = 90;
    after["input"]["divergedAtFrame"] = 60;
    const Json weak = compareResults(before, after, "old.json");
    const std::string notes = weak["notes"].dump();
    EXPECT_NE(notes.find("another recording"), std::string::npos) << notes;
    EXPECT_NE(notes.find("another frame count: 120 then 90"), std::string::npos) << notes;
    EXPECT_NE(notes.find("this run diverged at frame 60"), std::string::npos) << notes;
}

}  // namespace ReplayTimingsTest_cpp
