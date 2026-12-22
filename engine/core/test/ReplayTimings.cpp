// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "test/ReplayTimings.h"

#include "input/InputScript.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

using namespace jasperengine;

namespace jasperengine::gametest {

namespace {

    double roundTimingMs(double v) {
        return std::round(v * 1000.0) / 1000.0;
    }

    // a number at a dotted path of a result ("cpuMs.p95"); false when either part is missing
    bool timingNumberAt(const Json& root, const std::string& path, double& out) {
        const Json* at = &root;
        size_t start = 0;
        while (start <= path.size()) {
            const size_t dot = path.find('.', start);
            const std::string key = path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
            if (!at->is_object() || !at->contains(key)) return false;
            at = &(*at)[key];
            if (dot == std::string::npos) break;
            start = dot + 1;
        }
        if (!at->is_number()) return false;
        out = at->get<double>();
        return true;
    }

    Json timingDelta(double previous, double current) {
        const double d = current - previous;
        return {{"previous", roundTimingMs(previous)}, {"current", roundTimingMs(current)}, {"delta", roundTimingMs(d)},
                {"percent", previous != 0.0 ? Json(std::round(d / previous * 1000.0) / 10.0) : Json(nullptr)}};
    }

    std::string timingText(const Json& value) {
        if (!value.is_number()) return "-";
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.3f", value.get<double>());
        return buffer;
    }

}

double percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const double position = std::clamp(p, 0.0, 1.0) * static_cast<double>(values.size() - 1);
    const size_t low = static_cast<size_t>(position);
    const size_t high = std::min(low + 1, values.size() - 1);
    return values[low] + (values[high] - values[low]) * (position - static_cast<double>(low));
}

TimeStats timeStats(const std::vector<FrameTime>& frames) {
    TimeStats stats;
    stats.frames = frames.size();
    if (frames.empty()) return stats;
    std::vector<double> ms;
    ms.reserve(frames.size());
    double sum = 0.0;
    for (const FrameTime& f : frames) {
        ms.push_back(f.ms);
        sum += f.ms;
        stats.max = std::max(stats.max, f.ms);
    }
    stats.mean = sum / static_cast<double>(frames.size());
    stats.p50 = percentile(ms, 0.50);
    stats.p95 = percentile(ms, 0.95);
    stats.p99 = percentile(ms, 0.99);
    return stats;
}

Json statsJson(const TimeStats& stats) {
    return {{"mean", roundTimingMs(stats.mean)}, {"p50", roundTimingMs(stats.p50)}, {"p95", roundTimingMs(stats.p95)}, {"p99", roundTimingMs(stats.p99)},
            {"max", roundTimingMs(stats.max)}};
}

std::vector<Boundary> boundariesOf(const input::ScriptHeader& header) {
    std::vector<Boundary> out;
    for (const input::Checkpoint& c : header.checkpoints) out.push_back({c.frame, "checkpoint " + std::to_string(c.frame)});
    for (const input::Marker& m : header.markers) out.push_back({m.frame, m.name});
    return out;
}

std::vector<Segment> segmentsOf(const std::vector<FrameTime>& frames, const std::vector<Boundary>& boundaries, uint32_t from, uint32_t to) {
    std::vector<Segment> out;
    if (to <= from) return out;
    // the split frames strictly inside the range; a marker names its frame before a checkpoint does
    std::map<uint32_t, std::string> splits;
    for (const Boundary& b : boundaries) {
        if (b.frame <= from || b.frame >= to) continue;
        auto it = splits.find(b.frame);
        const bool checkpoint = b.label.rfind("checkpoint ", 0) == 0;
        if (it == splits.end()) splits[b.frame] = b.label;
        else if (it->second.rfind("checkpoint ", 0) == 0 && !checkpoint) it->second = b.label;
    }
    Segment current;
    current.from = from;
    current.label = "start";
    for (const auto& [frame, label] : splits) {
        current.to = frame;
        out.push_back(current);
        current = Segment();
        current.from = frame;
        current.label = label;
    }
    current.to = to;
    out.push_back(current);
    for (Segment& segment : out) {
        std::vector<FrameTime> in;
        for (const FrameTime& f : frames)
            if (f.frame >= segment.from && f.frame < segment.to) in.push_back(f);
        segment.stats = timeStats(in);
    }
    return out;
}

std::vector<FrameTime> worstFrames(std::vector<FrameTime> frames, size_t n) {
    std::stable_sort(frames.begin(), frames.end(), [](const FrameTime& a, const FrameTime& b) {
        return a.ms != b.ms ? a.ms > b.ms : a.frame < b.frame;
    });
    if (frames.size() > n) frames.resize(n);
    return frames;
}

Json framesJson(const std::vector<FrameTime>& frames) {
    Json out = Json::array();
    for (const FrameTime& f : frames) out.push_back({{"frame", f.frame}, {"ms", roundTimingMs(f.ms)}});
    return out;
}

bool parseBudget(const Json& perf, PerfBudget& out, std::string& error) {
    out = PerfBudget();
    if (!perf.is_object()) {
        error = "perf is a table of budgets: {p95Ms = 16.6, warmupFrames = 60} (p50Ms, p95Ms, p99Ms, maxMs, meanMs, warmupFrames)";
        return false;
    }
    bool any = false;
    for (auto it = perf.begin(); it != perf.end(); ++it) {
        const std::string& key = it.key();
        const Json& v = it.value();
        double* field = key == "p50Ms" ? &out.p50Ms : key == "p95Ms" ? &out.p95Ms : key == "p99Ms" ? &out.p99Ms
                      : key == "maxMs" ? &out.maxMs : key == "meanMs" ? &out.meanMs : nullptr;
        if (field) {
            if (!v.is_number() || !(v.get<double>() > 0.0)) {
                error = "perf." + key + " must be a number of milliseconds above 0";
                return false;
            }
            *field = v.get<double>();
            any = true;
        } else if (key == "warmupFrames") {
            // a Lua table's numbers may come as doubles: a whole one counts
            const double frames = v.is_number() ? v.get<double>() : -1.0;
            if (frames < 0.0 || frames != std::floor(frames) || frames > 1e9) {
                error = "perf.warmupFrames must be a whole number of frames, 0 or more";
                return false;
            }
            out.warmupFrames = static_cast<int64_t>(frames);
        } else {
            error = "unknown perf key \"" + key + "\" (p50Ms, p95Ms, p99Ms, maxMs, meanMs, warmupFrames)";
            return false;
        }
    }
    if (!any) {
        error = "perf needs a budget: p50Ms, p95Ms, p99Ms, maxMs or meanMs";
        return false;
    }
    return true;
}

Json budgetJson(const PerfBudget& budget) {
    Json out = Json::object();
    if (budget.p50Ms > 0.0) out["p50_ms"] = budget.p50Ms;
    if (budget.p95Ms > 0.0) out["p95_ms"] = budget.p95Ms;
    if (budget.p99Ms > 0.0) out["p99_ms"] = budget.p99Ms;
    if (budget.maxMs > 0.0) out["max_ms"] = budget.maxMs;
    if (budget.meanMs > 0.0) out["mean_ms"] = budget.meanMs;
    return out;
}

std::vector<BudgetMiss> overBudget(const TimeStats& stats, const PerfBudget& budget) {
    std::vector<BudgetMiss> out;
    const struct { const char* name; double measured; double budget; } checks[] = {
        {"p50", stats.p50, budget.p50Ms}, {"p95", stats.p95, budget.p95Ms}, {"p99", stats.p99, budget.p99Ms},
        {"max", stats.max, budget.maxMs}, {"mean", stats.mean, budget.meanMs}};
    for (const auto& c : checks)
        if (c.budget > 0.0 && c.measured > c.budget) out.push_back({c.name, c.measured, c.budget});
    return out;
}

Json compareResults(const Json& previous, const Json& current, const std::string& previousFile) {
    Json out = {{"file", previousFile}, {"metrics", Json::array()}, {"segments", Json::array()}, {"notes", Json::array()}};
    static const char* const metrics[] = {"avgMs", "wallFps", "cpuMs.median", "cpuMs.p95", "renderCpuMs.median",
                                          "frameMs.p50", "frameMs.p95", "frameMs.max", "gpu.frameMs.median"};
    for (const char* name : metrics) {
        double a = 0.0, b = 0.0;
        if (!timingNumberAt(previous, name, a) || !timingNumberAt(current, name, b)) continue;
        Json item = timingDelta(a, b);
        item["name"] = name;
        out["metrics"].push_back(item);
    }
    // segments of the same range and label
    const Json empty = Json::array();
    const Json& before = previous.contains("segments") && previous["segments"].is_array() ? previous["segments"] : empty;
    const Json& after = current.contains("segments") && current["segments"].is_array() ? current["segments"] : empty;
    for (const Json& seg : after) {
        for (const Json& old : before) {
            if (old.value("label", std::string()) != seg.value("label", std::string()) || old.value("from", -1) != seg.value("from", -1) ||
                old.value("to", -1) != seg.value("to", -1))
                continue;
            double a = 0.0, b = 0.0;
            if (!timingNumberAt(old, "frameMs.p95", a) || !timingNumberAt(seg, "frameMs.p95", b)) continue;
            Json item = timingDelta(a, b);
            item["label"] = seg.value("label", std::string());
            item["from"] = seg.value("from", 0);
            item["to"] = seg.value("to", 0);
            item["metric"] = "frameMs.p95";
            out["segments"].push_back(item);
            break;
        }
    }
    // what makes the comparison weak
    auto inputOf = [](const Json& result, const char* key) -> Json {
        return result.contains("input") && result["input"].is_object() && result["input"].contains(key) ? result["input"][key] : Json(nullptr);
    };
    const Json fileA = inputOf(previous, "file"), fileB = inputOf(current, "file");
    if (fileA != fileB)
        out["notes"].push_back("another recording: " + (fileA.is_string() ? fileA.get<std::string>() : std::string("none")) + " then " +
                               (fileB.is_string() ? fileB.get<std::string>() : std::string("none")));
    else if (previous.value("scene", std::string()) != current.value("scene", std::string()))
        out["notes"].push_back("another scene: " + previous.value("scene", std::string()) + " then " + current.value("scene", std::string()));
    // a replay's length is its recording's; a scene benchmark's, its measured frames
    auto framesOf = [&inputOf](const Json& result) -> Json {
        const Json recorded = inputOf(result, "frames");
        return !recorded.is_null() ? recorded : result.contains("frames") ? result["frames"] : Json(nullptr);
    };
    const Json framesA = framesOf(previous);
    const Json framesB = framesOf(current);
    if (framesA != framesB) out["notes"].push_back("another frame count: " + framesA.dump() + " then " + framesB.dump());
    const Json divergedA = inputOf(previous, "divergedAtFrame"), divergedB = inputOf(current, "divergedAtFrame");
    if (divergedA.is_number()) out["notes"].push_back("the previous run diverged at frame " + divergedA.dump() + ": its work differed");
    if (divergedB.is_number()) out["notes"].push_back("this run diverged at frame " + divergedB.dump() + ": its work differed");
    return out;
}

std::string comparisonText(const Json& compare) {
    std::string out = "Compared with " + compare.value("file", std::string()) + ":\n";
    auto line = [&out](const std::string& name, const Json& item) {
        char percent[32] = "";
        if (item.contains("percent") && item["percent"].is_number())
            std::snprintf(percent, sizeof(percent), " (%+.1f%%)", item["percent"].get<double>());
        char buffer[256];
        std::snprintf(buffer, sizeof(buffer), "  %-28s %10s -> %10s  %+10.3f%s\n", name.c_str(), timingText(item["previous"]).c_str(),
                      timingText(item["current"]).c_str(), item.value("delta", 0.0), percent);
        out += buffer;
    };
    for (const Json& m : compare["metrics"]) line(m.value("name", std::string()), m);
    for (const Json& s : compare["segments"])
        line("[" + std::to_string(s.value("from", 0)) + "," + std::to_string(s.value("to", 0)) + ") " + s.value("label", std::string()) + " p95", s);
    for (const Json& note : compare["notes"]) out += "  note: " + note.get<std::string>() + "\n";
    return out;
}

}  // namespace jasperengine::gametest
