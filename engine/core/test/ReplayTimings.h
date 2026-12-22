// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The numbers of a timed replay (docs/specs/replay-transport-and-benchmark.md §6.5): per-frame
// times by recording frame, their percentiles, segments split at a recording's checkpoints and
// markers, the worst frames, fixed budgets and their verdict, and the comparison of two benchmark
// results. Pure functions: the test runner's perf budgets and `benchmark --input` share them, and
// their tests feed made-up numbers. Compiled with the test runner (JASPERENGINE_TEST_RUNNER).

#include "Export.h"
#include "test/TestTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::input {
    struct ScriptHeader;
}

namespace jasperengine::gametest {

    // one replayed frame: its recording frame (0 is the frame the first events land on) and its time
    struct FrameTime {
        uint32_t frame = 0;
        double ms = 0.0;
    };

    struct TimeStats {
        size_t frames = 0;
        double mean = 0.0;
        double p50 = 0.0;
        double p95 = 0.0;
        double p99 = 0.0;
        double max = 0.0;
    };

    // the value at fraction p (0..1) of the sorted values, linear between ranks (0 when empty)
    JASPERENGINE_API double percentile(std::vector<double> values, double p);
    JASPERENGINE_API TimeStats timeStats(const std::vector<FrameTime>& frames);
    // {mean, p50, p95, p99, max}, rounded to 0.001 ms
    JASPERENGINE_API Json statsJson(const TimeStats& stats);

    // where a recording's numbers split: a checkpoint ("checkpoint N") or a marker (its name) at a
    // frame count (frames run, as the file stores them)
    struct Boundary {
        uint32_t frame = 0;
        std::string label;
    };
    JASPERENGINE_API std::vector<Boundary> boundariesOf(const input::ScriptHeader& header);

    // frames [from, to) of a run: from the first boundary label ("start" before any)
    struct Segment {
        uint32_t from = 0;
        uint32_t to = 0;
        std::string label;
        TimeStats stats;
    };
    // the segments of [from, to) split at every boundary strictly inside it (a marker's label wins
    // over a checkpoint's at the same frame); each holds the frames of `frames` in its range
    JASPERENGINE_API std::vector<Segment> segmentsOf(const std::vector<FrameTime>& frames, const std::vector<Boundary>& boundaries,
                                                     uint32_t from, uint32_t to);
    // the `n` slowest frames, slowest first (ties: the earlier frame first)
    JASPERENGINE_API std::vector<FrameTime> worstFrames(std::vector<FrameTime> frames, size_t n);
    // [{frame, ms}]
    JASPERENGINE_API Json framesJson(const std::vector<FrameTime>& frames);

    // A replay case's fixed budgets (R15): 0 = no budget on that number
    struct PerfBudget {
        double p50Ms = 0.0;
        double p95Ms = 0.0;
        double p99Ms = 0.0;
        double maxMs = 0.0;
        double meanMs = 0.0;
        int64_t warmupFrames = 0;
    };
    // Test.case's `perf` table; false + error naming the fix
    JASPERENGINE_API bool parseBudget(const Json& perf, PerfBudget& out, std::string& error);
    // {p50_ms, ...} of the budgets given
    JASPERENGINE_API Json budgetJson(const PerfBudget& budget);

    struct BudgetMiss {
        std::string name;        // "p95", "max", "mean"...
        double measured = 0.0;
        double budget = 0.0;
    };
    // every budget the numbers exceed, in the order p50, p95, p99, max, mean
    JASPERENGINE_API std::vector<BudgetMiss> overBudget(const TimeStats& stats, const PerfBudget& budget);

    // `benchmark --compare` (R14): the deltas of `current` against `previous` (two result.json
    // objects): {file, metrics [{name, previous, current, delta, percent}], segments [...], notes []}
    JASPERENGINE_API Json compareResults(const Json& previous, const Json& current, const std::string& previousFile);
    // the comparison as lines for a terminal
    JASPERENGINE_API std::string comparisonText(const Json& compare);

}
