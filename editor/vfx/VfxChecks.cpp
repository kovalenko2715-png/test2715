// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxChecks.h"

#include "VfxSheetWriter.h"
#include "media/VideoFormats.h"
#include "players/ModuleUsage.h"
#include "titleart/anim/TitleFlipbookBaker.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    using VfxcJson = qa::Json;

    // a frame at the clip's end or start: within one frame at 60 fps
    constexpr double kVfxcFrame = 1.0 / 60.0;

    double vfxcRound3(double value) {
        return std::round(value * 1000.0) / 1000.0;
    }

    double vfxcRound2(double value) {
        return std::round(value * 100.0) / 100.0;
    }

    std::string vfxcFixed(double value, int digits) {
        char text[48];
        std::snprintf(text, sizeof(text), "%.*f", digits, value);
        return text;
    }

    // "Blade (b1)"
    std::string vfxcName(const std::string& name, const std::string& id) {
        return name.empty() || name == id ? id : name + " (" + id + ")";
    }

    std::string vfxcList(const std::vector<std::string>& items) {
        std::string text;
        for (size_t i = 0; i < items.size(); i++) text += (i == 0 ? "" : i + 1 == items.size() ? " and " : ", ") + items[i];
        return text;
    }

    void vfxcFix(VfxcJson& fixes, const char* check, const vfxedit::VfxRunInputs& in, VfxcJson op) {
        fixes.push_back({{"check", check}, {"path", in.path}, {"op", std::move(op)}});
    }

    // the composite's covered share of a frame, %
    double vfxcCoverage(const vfxedit::VfxFrameStats& f) {
        const double pixels = std::max(1.0, (double)f.width * (double)f.height);
        return 100.0 * (double)f.composite.coveragePixels / pixels;
    }

    // the frames by time
    std::vector<const vfxedit::VfxFrameStats*> vfxcFrames(const vfxedit::VfxRunInputs& in) {
        std::vector<const vfxedit::VfxFrameStats*> frames;
        for (const vfxedit::VfxFrameStats& f : in.stats) frames.push_back(&f);
        std::stable_sort(frames.begin(), frames.end(), [](const vfxedit::VfxFrameStats* a, const vfxedit::VfxFrameStats* b) { return a->time < b->time; });
        return frames;
    }

    const char* const kVfxcNeedsPixels = "needs pixels: frames 0 (or an editor without the preview renderer) measures none; preview_vfx with frames above 0";

    float vfxcOverdrawWarn(const vfxedit::VfxQaSettings& qa, const std::string& platform) {
        if (platform == "desktop") return qa.overdrawDesktop;
        if (platform == "web") return qa.overdrawWeb;
        return qa.overdrawMobile;
    }

    int vfxcDrawsWarn(const vfxedit::VfxQaSettings& qa, const std::string& platform) {
        if (platform == "desktop") return qa.drawCallsDesktop;
        if (platform == "web") return qa.drawCallsWeb;
        return qa.drawCallsMobile;
    }

    float vfxcCpuWarn(const vfxedit::VfxQaSettings& qa, const std::string& platform) {
        if (platform == "desktop") return qa.cpuMsDesktop;
        if (platform == "web") return qa.cpuMsWeb;
        return qa.cpuMsMobile;
    }

    float vfxcBakeWarn(const vfxedit::VfxQaSettings& qa, const std::string& platform) {
        if (platform == "desktop") return qa.bakeMibDesktop;
        if (platform == "web") return qa.bakeMibWeb;
        return qa.bakeMibMobile;
    }

    // ---------------------------------------------------------------- pixel checks

    VfxcJson vfxcInvisible(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("invisible", "content");
        const double t = in.qa.invisiblePercent;
        row["threshold"] = t;
        row["threshold_source"] = "vfx.qa.invisible_percent";
        int drawing = 0;
        for (const vfxedit::VfxLayerEstimate& e : est.layers) {
            if (e.enabled && e.type != vfx::LayerType::Occluder) drawing++;
        }
        if (drawing == 0) {
            row["method"] = "analytic: the enabled layers that draw (an Occluder draws no colour)";
            row["measured"] = {{"drawing_layers", 0}};
            row["status"] = "FAIL";
            row["limited_by"] = "The effect has no enabled layer that draws.";
            row["fix_hint"] = "Add a layer (edit_vfx add_layer {type or preset}; list_vfx_library {kind: \"layer_presets\"} lists the presets), or enable one.";
            return row;
        }
        if (in.stats.empty()) {
            row["method"] = kVfxcNeedsPixels;
            return row;
        }
        row["method"] = "the composite's covered pixels at each sampled time, % of the frame; per layer when the request asked for layers";
        double best = 0.0;
        for (const vfxedit::VfxFrameStats& f : in.stats) best = std::max(best, vfxcCoverage(f));
        row["measured"] = {{"max_coverage", vfxcRound3(best)}};
        if (best < t) {
            row["status"] = "FAIL";
            row["limited_by"] = "No sampled frame covers " + vfxcFixed(t, 2) + "% of the view (the best covers " + vfxcFixed(best, 3) + "%).";
            row["fix_hint"] = "Check the layers' Visibility Curve, Opacity and Intensity, and that their bars fall inside the clip (get_vfx's timing).";
            for (const vfxedit::VfxFrameStats& f : in.stats) qa::addAt(row, f.time);
            return row;
        }
        // a layer the evaluator says is live but that never drew a pixel
        std::vector<std::string> silent;
        for (const vfxedit::VfxLayerEstimate& e : est.layers) {
            if (!e.enabled || e.type == vfx::LayerType::Occluder) continue;
            bool live = false, drew = false;
            for (const vfxedit::VfxFrameStats& f : in.stats) {
                for (const vfxedit::VfxLayerStats& l : f.layers) {
                    if (l.layer != e.id) continue;
                    live = live || l.live;
                    drew = drew || l.coveragePixels > 0;
                }
            }
            if (live && !drew) silent.push_back(vfxcName(e.name, e.id));
        }
        if (silent.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["measured"]["silent_layers"] = silent;
        row["limited_by"] = vfxcList(silent) + (silent.size() == 1 ? " is" : " are") + " live in the sampled frames but drew no pixel.";
        row["fix_hint"] = "Check that layer's Visibility Curve, Opacity, Intensity and Cutoff, and its placement (it may be off-camera).";
        return row;
    }

    VfxcJson vfxcEmptyWindow(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("empty_window", "content");
        const double t = in.qa.invisiblePercent;
        row["threshold"] = t;
        row["threshold_source"] = "vfx.qa.invisible_percent";
        if (in.stats.empty()) {
            row["method"] = kVfxcNeedsPixels;
            return row;
        }
        row["method"] = "sampled frames covering less than the threshold between frames that show the effect";
        const std::vector<const vfxedit::VfxFrameStats*> frames = vfxcFrames(in);
        int first = -1, last = -1;
        for (size_t k = 0; k < frames.size(); k++) {
            if (vfxcCoverage(*frames[k]) < t) continue;
            if (first < 0) first = (int)k;
            last = (int)k;
        }
        if (first < 0) {
            row["limited_by"] = "No sampled frame shows the effect: invisible reports it.";
            return row;
        }
        VfxcJson blank = VfxcJson::array();
        for (int k = first + 1; k < last; k++) {
            if (vfxcCoverage(*frames[(size_t)k]) >= t) continue;
            blank.push_back(vfxcRound3(frames[(size_t)k]->time));
            qa::addAt(row, frames[(size_t)k]->time);
        }
        row["measured"] = {{"blank", blank}};
        if (blank.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = "Nothing shows at " + std::to_string(blank.size()) + " sampled time(s) between frames that do: the effect blinks off.";
        row["fix_hint"] = "Close the gap: move the later layer earlier (edit_vfx retime {layer, start}) or lengthen the one before it (retime {layer, duration}).";
        return row;
    }

    VfxcJson vfxcBlownOut(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("blown_out", "content");
        row["threshold"] = in.qa.blownOutPercent;
        row["threshold_source"] = "vfx.qa.blown_out_percent";
        if (in.stats.empty()) {
            row["method"] = kVfxcNeedsPixels;
            return row;
        }
        row["method"] = "covered pixels of the composite at display white (red, green and blue all 250 or more), % of the covered pixels";
        double worst = 0.0, worstAt = -1.0;
        for (const vfxedit::VfxFrameStats& f : in.stats) {
            if (f.composite.coveragePixels == 0) continue;
            const double clipped = 100.0 * (double)f.composite.clippedPixels / (double)f.composite.coveragePixels;
            if (clipped > worst) {
                worst = clipped;
                worstAt = f.time;
            }
        }
        row["measured"] = vfxcRound2(worst);
        row["status"] = worst > in.qa.blownOutPercent ? "WARN" : "PASS";
        if (row["status"] == "WARN") {
            row["limited_by"] = vfxcFixed(worst, 0) + "% of the covered pixels are at display white: additive layers saturate (8-bit targets, D6).";
            row["fix_hint"] = "Lower Intensity or Core of the brightest additive layers, darken their gradient's top, or bring Additive toward 0.";
            if (worstAt >= 0.0) qa::addAt(row, worstAt);
        }
        return row;
    }

    VfxcJson vfxcOneShotEnd(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est, VfxcJson& fixes) {
        VfxcJson row = qa::row("one_shot_end", "content");
        const double duration = in.document.duration;
        row["threshold"] = vfxcRound3(duration);
        row["threshold_source"] = "the effect's duration";
        if (in.document.loop) {
            row["method"] = "skipped: the effect loops by design";
            return row;
        }
        // R96, AC29: a LAYER that outlives the duration fails. A Particles layer lives until its
        // last particle dies (R10), and a one-shot plays that tail out (finished() waits for it),
        // so it outlives the clip only while it still emits: its particles' tail is not judged
        std::string method = "analytic: each layer's last drawn time (a Particles layer's last emission; its particles' tail plays out) "
                             "against the duration";
        VfxcJson outlive = VfxcJson::array();
        std::vector<std::string> names;
        std::vector<std::string> tailOnly;
        double latest = duration;
        const vfxedit::VfxTimingRow* forever = nullptr;
        for (const vfxedit::VfxTimingRow& r : est.timing.rows) {
            const float layerEnd = r.particles ? r.emitEnd : r.activeEnd;
            if (r.particles && layerEnd <= duration + 1e-3) tailOnly.push_back(r.id);
            if (!r.enabled || layerEnd <= duration + 1e-3) continue;
            outlive.push_back({{"layer", r.id}, {"end", std::isinf(layerEnd) ? VfxcJson(nullptr) : VfxcJson(vfxcRound3(layerEnd))}});
            names.push_back(vfxcName(r.name, r.id));
            if (std::isinf(layerEnd)) {
                if (!forever) forever = &r;
            } else {
                latest = std::max(latest, (double)layerEnd);
            }
        }
        // the pixel half: the frame at the duration still shows something
        bool stillDraws = false;
        double endCoverage = -1.0;
        if (in.stats.empty()) {
            method += "; the last frame needs pixels (preview_vfx with a time equal to the duration)";
        } else {
            const vfxedit::VfxFrameStats* end = vfxcFrames(in).back();
            if (end->time >= duration - kVfxcFrame) {
                endCoverage = vfxcCoverage(*end);
                stillDraws = endCoverage >= in.qa.invisiblePercent;
                // with the layers measured, a particle tail left on the last frame is not a cut
                if (stillDraws && !end->layers.empty()) {
                    const double pixels = std::max(1.0, (double)end->width * (double)end->height);
                    stillDraws = false;
                    for (const vfxedit::VfxLayerStats& layer : end->layers) {
                        if (std::find(tailOnly.begin(), tailOnly.end(), layer.layer) != tailOnly.end()) continue;
                        stillDraws = stillDraws || 100.0 * (double)layer.coveragePixels / pixels >= in.qa.invisiblePercent;
                    }
                }
                method += "; the frame at the duration's covered %";
            } else {
                method += "; no frame at the end: add a time equal to the duration to judge the last frame";
            }
        }
        row["method"] = method;
        row["measured"] = {{"outlive", outlive}};
        if (endCoverage >= 0.0) row["measured"]["end_coverage"] = vfxcRound3(endCoverage);
        if (outlive.empty() && !stillDraws) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        if (!outlive.empty()) {
            row["limited_by"] = vfxcList(names) + (names.size() == 1 ? " outlives" : " outlive") + " the clip's " + vfxcFixed(duration, 2) +
                                " s: a one-shot cuts it off.";
            if (forever) {
                // a stream that never ends: stop its emission so that its tail ends with the clip
                const double stop = std::max(0.05, duration - (double)forever->start - (double)forever->tail);
                row["fix_hint"] = "Give " + vfxcName(forever->name, forever->id) + " a duration so its emission stops: edit_vfx retime {layer: \"" +
                                  forever->id + "\", duration: " + vfxcFixed(stop, 2) + "}.";
                vfxcFix(fixes, "one_shot_end", in, {{"op", "retime"}, {"layer", forever->id}, {"duration", vfxcRound2(stop)}});
            } else {
                const double target = std::ceil(latest * 100.0 - 1e-6) / 100.0;
                row["fix_hint"] = "Lengthen the clip to " + vfxcFixed(target, 2) + " s: edit_vfx set {values: {duration: " + vfxcFixed(target, 2) +
                                  "}}, or end those layers earlier (retime).";
                vfxcFix(fixes, "one_shot_end", in, {{"op", "set"}, {"values", {{"duration", target}}}});
            }
        } else {
            row["limited_by"] = "The frame at " + vfxcFixed(duration, 2) + " s still covers " + vfxcFixed(endCoverage, 2) + "% of the view: the clip ends on a visible frame.";
            row["fix_hint"] = "Fade the last layers out by the end (their Visibility Curve to 0 at u = 1), or lengthen the clip.";
        }
        qa::addAt(row, duration);
        return row;
    }

    VfxcJson vfxcLoopSeam(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("loop_seam", "content");
        row["threshold"] = in.qa.loopSeamPercent;
        row["threshold_source"] = "vfx.qa.loop_seam_percent";
        if (!in.document.loop) {
            row["method"] = "skipped: the effect does not loop";
            return row;
        }
        if (in.stats.empty()) {
            row["method"] = kVfxcNeedsPixels;
            return row;
        }
        const std::vector<const vfxedit::VfxFrameStats*> frames = vfxcFrames(in);
        const double duration = in.document.duration;
        const vfxedit::VfxFrameStats* first = frames.front();
        const vfxedit::VfxFrameStats* last = frames.back();
        if (first->time > duration * 0.05 || last->time < duration * 0.95) {
            row["method"] = "needs frames near both ends of the clip: add times near 0 and near the duration";
            return row;
        }
        row["method"] = "the change of the covered % between the last sampled frame and the first, across the wrap";
        const double jump = std::fabs(vfxcCoverage(*last) - vfxcCoverage(*first));
        row["measured"] = vfxcRound3(jump);
        row["status"] = jump > in.qa.loopSeamPercent ? "WARN" : "PASS";
        if (row["status"] == "WARN") {
            row["limited_by"] = "The covered share jumps by " + vfxcFixed(jump, 1) + "% across the wrap: the loop shows a seam.";
            row["fix_hint"] = "Make the end match the start: layers that run across the wrap fade in and out, or a Looping emitter carries the stream.";
            qa::addAt(row, duration);
        }
        return row;
    }

    // ---------------------------------------------------------------- analytic checks

    VfxcJson vfxcOutOfRange(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est, VfxcJson& fixes) {
        VfxcJson row = qa::row("layer_out_of_range", "content");
        const double duration = in.document.duration;
        row["method"] = "analytic: each enabled layer's active window against [0, duration]";
        row["threshold"] = {0.0, vfxcRound3(duration)};
        row["threshold_source"] = "the effect's duration";
        VfxcJson outside = VfxcJson::array();
        std::vector<std::string> names;
        for (const vfxedit::VfxTimingRow& r : est.timing.rows) {
            if (!r.enabled || (r.activeStart < duration && r.activeEnd > 0.0f)) continue;
            outside.push_back(r.id);
            names.push_back(vfxcName(r.name, r.id));
            const double length = std::max(0.0, (double)r.end - (double)r.start);
            const double start = std::max(0.0, duration - length);
            if (fixes.size() < 16) vfxcFix(fixes, "layer_out_of_range", in, {{"op", "retime"}, {"layer", r.id}, {"start", vfxcRound3(start)}});
            qa::addAt(row, r.start);
        }
        row["measured"] = {{"outside", outside}};
        if (outside.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        row["limited_by"] = vfxcList(names) + " never play" + (names.size() == 1 ? "s" : "") + " inside the clip's 0 to " + vfxcFixed(duration, 2) + " s.";
        row["fix_hint"] = "Move " + (names.size() == 1 ? std::string("it") : std::string("each")) + " inside the clip: edit_vfx retime {layer, start} (fixes has the op), or lengthen the clip.";
        return row;
    }

    bool vfxcPathUsed(const vfx::VfxDocument& doc, const std::string& path) {
        for (const auto& entry : doc.layers) {
            const vfx::Layer& layer = entry.value;
            if (!layer.known() || !layer.enabled) continue;
            if (layer.hasPlacement && layer.placement.path == path) return true;
            if (layer.type == vfx::LayerType::Particles && vfx::tokenOf(layer, "path") == path) return true;
        }
        return false;
    }

    VfxcJson vfxcDegeneratePath(const vfxedit::VfxRunInputs& in, VfxcJson& fixes) {
        VfxcJson row = qa::row("degenerate_path", "content");
        row["method"] = "analytic: each path's expanded length, and knots paths of fewer than 2 knots";
        row["threshold"] = "a length above 0";
        row["threshold_source"] = "default";
        std::set<std::string> bad;
        for (const vfx::Issue& issue : in.issues) {
            if (issue.code != "degenerate_path") continue;
            // "paths.<id>..." names the path
            const std::string prefix = "paths.";
            if (issue.path.rfind(prefix, 0) != 0) continue;
            const std::string rest = issue.path.substr(prefix.size());
            bad.insert(rest.substr(0, rest.find_first_of(".[")));
        }
        for (const vfx::CompiledPath& path : in.compiled.paths) {
            if (path.length <= 1e-4f) bad.insert(path.id);
        }
        VfxcJson used = VfxcJson::array(), unused = VfxcJson::array();
        std::string first;
        for (const std::string& id : bad) {
            if (vfxcPathUsed(in.document, id)) {
                used.push_back(id);
                if (first.empty()) first = id;
            } else {
                unused.push_back(id);
            }
        }
        row["measured"] = {{"used", used}, {"unused", unused}};
        if (bad.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = used.empty() ? "WARN" : "FAIL";
        if (first.empty()) first = *bad.begin();
        row["limited_by"] = "Path " + first + " has no length: " + (used.empty() ? std::string("no layer uses it yet.") : std::string("the layers on it draw at one point or nothing."));
        row["fix_hint"] = "Give it a shape: edit_vfx set_path {id: \"" + first + "\", template: \"line\"} (or draw it again).";
        vfxcFix(fixes, "degenerate_path", in, {{"op", "set_path"}, {"id", first}, {"template", "line"}});
        return row;
    }

    VfxcJson vfxcMissingMarker(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est, VfxcJson& fixes) {
        VfxcJson row = qa::row("missing_marker", "content");
        row["method"] = "analytic: the markers layer starts are attached to";
        row["threshold"] = 0;
        row["threshold_source"] = "default";
        std::set<std::string> markers;
        VfxcJson missing = VfxcJson::array();
        for (const vfxedit::VfxTimingRow& r : est.timing.rows) {
            if (!r.markerMissing) continue;
            missing.push_back({{"layer", r.id}, {"marker", r.marker}});
            markers.insert(r.marker);
        }
        row["measured"] = {{"missing", missing}};
        if (markers.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        std::vector<std::string> names(markers.begin(), markers.end());
        row["limited_by"] = "Marker " + vfxcList(names) + (names.size() == 1 ? " does" : " do") + " not exist: the layers attached to it start at 0 s.";
        row["fix_hint"] = "Add it: edit_vfx set_marker {id: \"" + names.front() + "\", time} (fixes has it at 0 s, where those layers play now), or attach the layers to an existing marker.";
        vfxcFix(fixes, "missing_marker", in, {{"op", "set_marker"}, {"id", names.front()}, {"time", 0}});
        return row;
    }

    VfxcJson vfxcMissingAsset(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("missing_asset", "content");
        row["method"] = "the files the layers and markers name, looked up in the project; each Particles layer's emitter read";
        row["threshold"] = 0;
        row["threshold_source"] = "default";
        VfxcJson missing = VfxcJson::array();
        std::set<std::string> reported;
        std::string first;
        for (const vfxedit::VfxMissingAsset& m : in.missingAssets) {
            VfxcJson item = {{"layer", m.layer}, {"field", m.field}, {"path", m.path}};
            if (!m.marker.empty()) item["marker"] = m.marker;
            missing.push_back(item);
            reported.insert(m.layer + "|" + m.field);
            if (first.empty()) {
                first = m.marker.empty() ? "Layer " + m.layer + "'s " + m.field + " names " + m.path + ", which is not in the project."
                                         : "Marker " + m.marker + "'s sound " + m.path + " is not in the project.";
            }
        }
        for (const vfxedit::VfxLayerEstimate& e : est.layers) {
            if (!e.particles || e.emitterRead || reported.count(e.id + "|effect")) continue;
            missing.push_back({{"layer", e.id}, {"field", "effect"}, {"error", e.emitterError}});
            if (first.empty()) first = "Layer " + vfxcName(e.name, e.id) + "'s emitter: " + e.emitterError + ".";
        }
        row["measured"] = {{"missing", missing}};
        if (missing.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        row["limited_by"] = first;
        row["fix_hint"] = "Point the field at a file that exists (edit_vfx set {layer, values: {<field>: <path>}}), or restore the file.";
        return row;
    }

    VfxcJson vfxcSimulated(const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("simulated_layer", "content");
        row["method"] = "analytic: each Particles layer's emitter Simulation Mode";
        row["threshold"] = "analytic";
        row["threshold_source"] = "default";
        std::vector<std::string> simulated;
        for (const vfxedit::VfxLayerEstimate& e : est.layers) {
            if (e.enabled && e.particles && e.emitterRead && e.simulated) simulated.push_back(vfxcName(e.name, e.id));
        }
        row["measured"] = {{"simulated", simulated}};
        if (simulated.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = vfxcList(simulated) + (simulated.size() == 1 ? " runs" : " run") +
                            " Simulated: a seek back re-simulates from 0 s, and a scrub is not exact (D3).";
        row["fix_hint"] = "Set the emitter's Simulation Mode to Analytic (Open in Particle Effect) when its modules allow it.";
        return row;
    }

    VfxcJson vfxcCapacity(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("capacity_hit", "content");
        row["method"] = "analytic: each emitter's expected live count (rate, bursts and lifetimes; sub-emitters not counted) against its Max Particles; "
                        "with pixels, the counts the renderer measured";
        row["threshold"] = "each emitter's Max Particles";
        row["threshold_source"] = "the emitters' Max Particles";
        VfxcJson hits = VfxcJson::array();
        std::string first, hint;
        for (const vfxedit::VfxLayerEstimate& e : est.layers) {
            if (!e.enabled || !e.particles || !e.emitterRead || e.maxParticles == 0) continue;
            // the analytic need, or what the renderer counted when it reached the cap
            double needed = e.uncappedPeak;
            double at = e.peakParticlesAt;
            bool measuredHit = false;
            for (const vfxedit::VfxFrameStats& f : in.stats) {
                for (const vfxedit::VfxLayerStats& l : f.layers) {
                    if (l.layer != e.id || l.particles < (int64_t)e.maxParticles) continue;
                    if (!measuredHit) at = f.time;
                    measuredHit = true;
                }
            }
            if (!measuredHit && needed <= (double)e.maxParticles + 0.5) continue;
            hits.push_back({{"layer", e.id}, {"max_particles", e.maxParticles}, {"needed", (uint64_t)std::ceil(needed)}});
            qa::addAt(row, at);
            if (first.empty()) {
                const uint64_t raise = std::max<uint64_t>((uint64_t)std::ceil(needed * 1.1), (uint64_t)e.maxParticles + 1u);
                first = vfxcName(e.name, e.id) + " needs about " + std::to_string((uint64_t)std::ceil(needed)) + " particles at once; Max Particles " +
                        std::to_string(e.maxParticles) + " silently drops the rest.";
                hint = "Raise " + vfxcName(e.name, e.id) + "'s emitter Max Particles to " + std::to_string(raise) +
                       " (Open in Particle Effect), or emit fewer (a lower rate or burst count, shorter lifetimes).";
            }
        }
        row["measured"] = {{"hits", hits}};
        if (hits.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        row["limited_by"] = first;
        row["fix_hint"] = hint;
        return row;
    }

    VfxcJson vfxcOverdraw(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("overdraw_budget", "platform");
        const double warn = vfxcOverdrawWarn(in.qa, in.platform);
        row["method"] = "analytic: each live layer's evaluated bounds (Particles: their billboards over their reach) on a 64 x 64 grid over the run's framing";
        row["threshold"] = {{"warn", warn}, {"fail", warn * 2.0}};
        row["threshold_source"] = "vfx.qa.overdraw_" + in.platform;
        row["measured"] = {{"peak_layers", vfxcRound2(est.peakLayers)}, {"avg_layers", vfxcRound2(est.avgLayers)}};
        row["status"] = est.peakLayers > warn * 2.0 ? "FAIL" : est.peakLayers > warn ? "WARN" : "PASS";
        if (row["status"] != "PASS") {
            const vfxedit::VfxLayerEstimate* worst = nullptr;
            for (const vfxedit::VfxLayerEstimate& e : est.layers) {
                if (e.id == est.overdrawLayer) worst = &e;
            }
            const std::string name = worst ? vfxcName(worst->name, worst->id) : std::string("the layers");
            row["limited_by"] = vfxcFixed(est.peakLayers, 1) + " layers stack at the densest point, most from " + name + " (" + in.platform + " warns over " +
                                vfxcFixed(warn, 0) + "; estimate).";
            row["fix_hint"] = worst && worst->particles ? "Fewer or smaller particles in " + name + " (its emitter's rate, bursts, Start Size)."
                                                        : "Fewer overlapping layers at that time, or smaller ones (Size, Width, Strands).";
            qa::addAt(row, est.overdrawAt);
        }
        return row;
    }

    VfxcJson vfxcDrawCalls(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("draw_call_budget", "platform");
        const int warn = vfxcDrawsWarn(in.qa, in.platform);
        row["method"] = "analytic: R50's draws of the live layers at each timeline sample (one per Mesh, Ribbon, Particles emitter, Lettering, Media "
                        "and Occluder layer; the screen pass once while a flash or overlay is live, and a frame copy for an Impact Frame)";
        row["threshold"] = {{"warn", warn}, {"fail", warn * 2}};
        row["threshold_source"] = "vfx.qa.draw_calls_" + in.platform;
        row["measured"] = {{"peak", est.drawCallsPeak}};
        row["status"] = (int)est.drawCallsPeak > warn * 2 ? "FAIL" : (int)est.drawCallsPeak > warn ? "WARN" : "PASS";
        if (row["status"] != "PASS") {
            row["limited_by"] = std::to_string(est.drawCallsPeak) + " draws at " + vfxcFixed(est.drawCallsAt, 2) + " s (" + in.platform + " warns over " +
                                std::to_string(warn) + ").";
            row["fix_hint"] = "Fewer layers live at once: retime some apart, merge Ribbons into one with Strands, or remove one.";
            qa::addAt(row, est.drawCallsAt);
        }
        return row;
    }

    VfxcJson vfxcPlatform(const vfxedit::VfxRunInputs& in, const vfxedit::VfxEstimates& est) {
        VfxcJson row = qa::row("platform_budget", "platform");
        const double warn = vfxcCpuWarn(in.qa, in.platform);
        row["method"] = "estimate from the bench table at the busiest sample, not measured on a device";
        row["threshold"] = {{"warn", warn}, {"fail", warn * 2.0}};
        row["threshold_source"] = "vfx.qa.cpu_ms_" + in.platform;
        row["measured"] = {{"cpu_ms", vfxcRound3(est.cpuMs)}, {"estimate", true}};
        row["status"] = est.cpuMs > warn * 2.0 ? "FAIL" : est.cpuMs > warn ? "WARN" : "PASS";
        if (row["status"] != "PASS") {
            row["limited_by"] = "One instance is estimated at " + vfxcFixed(est.cpuMs, 3) + " ms a frame on " + in.platform + " (estimate, not measured on a device).";
            row["fix_hint"] = est.particlesMs > est.cpuMs * 0.5 ? "Fewer particles: its Particles layers are most of the cost."
                                                                 : "Fewer layers, or fewer Ribbon Strands and Segments.";
            qa::addAt(row, est.drawCallsAt);
        }
        return row;
    }

    VfxcJson vfxcOverlayBudget(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("overlay_budget", "content");
        row["method"] = "analytic: the Overlay layers live at once, from their windows";
        row["threshold"] = {{"lines", 4}, {"screentones", 1}, {"impact_frames", 1}};
        row["threshold_source"] = "R18: at most four line overlays, one Screentone and one Impact Frame draw in a frame";
        struct VfxcWindow {
            float start, end;
            vfx::OverlayKind kind;
        };
        std::vector<VfxcWindow> windows;
        for (const vfx::CompiledLayer& c : in.compiled.layers) {
            if (c.type != vfx::LayerType::Overlay || !c.enabled || c.overlay.params.opacity <= 0.0f) continue;
            windows.push_back({c.start, c.start + c.duration, c.overlay.params.kind});
        }
        int worstLines = 0, worstTones = 0, worstImpact = 0;
        bool over = false;
        for (const VfxcWindow& probe : windows) {
            const float t = probe.start;
            int lines = 0, tones = 0, impact = 0;
            for (const VfxcWindow& w : windows) {
                if (t < w.start || t >= w.end) continue;
                if (w.kind == vfx::OverlayKind::Screentone) tones++;
                else if (w.kind == vfx::OverlayKind::ImpactFrame) impact++;
                else lines++;
            }
            if (lines > 4 || tones > 1 || impact > 1) {
                if (!over || lines + tones + impact > worstLines + worstTones + worstImpact) {
                    worstLines = lines;
                    worstTones = tones;
                    worstImpact = impact;
                }
                over = true;
                qa::addAt(row, t);
            } else if (!over && lines + tones + impact > worstLines + worstTones + worstImpact) {
                worstLines = lines;
                worstTones = tones;
                worstImpact = impact;
            }
        }
        row["measured"] = {{"lines", worstLines}, {"screentones", worstTones}, {"impact_frames", worstImpact}};
        if (!over) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = std::to_string(worstLines) + " line overlays, " + std::to_string(worstTones) + " Screentones and " + std::to_string(worstImpact) +
                            " Impact Frames are live at once: only the strongest draw, the rest are dropped.";
        row["fix_hint"] = "Retime the extra overlays apart (edit_vfx retime {layer, start}), or remove them.";
        return row;
    }

    VfxcJson vfxcFlashRate(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("flash_rate", "content");
        row["method"] = "analytic: each Screen layer's flash and each Impact Frame counts once at its start (repeated every loop); the most in any one second";
        row["threshold"] = in.qa.flashRate;
        row["threshold_source"] = "vfx.qa.flash_rate";
        std::vector<double> starts;
        for (const vfx::CompiledLayer& c : in.compiled.layers) {
            if (!c.enabled) continue;
            const bool flash = c.type == vfx::LayerType::Screen && c.screen.params.flashAmount > 0.0f;
            const bool impact = c.type == vfx::LayerType::Overlay && c.overlay.params.kind == vfx::OverlayKind::ImpactFrame && c.overlay.params.opacity > 0.0f;
            if (flash || impact) starts.push_back(c.start);
        }
        std::vector<double> events = starts;
        const double duration = std::max(1e-3, (double)in.document.duration);
        if (in.document.loop && !starts.empty()) {
            const int repeats = (int)std::ceil(1.0 / duration) + 1;
            for (int k = 1; k <= repeats && k < 1000; k++) {
                for (double s : starts) events.push_back(s + duration * k);
            }
        }
        std::sort(events.begin(), events.end());
        size_t most = 0;
        double mostAt = 0.0;
        for (size_t i = 0; i < events.size(); i++) {
            size_t n = 0;
            for (size_t j = i; j < events.size() && events[j] < events[i] + 1.0; j++) n++;
            if (n > most) {
                most = n;
                mostAt = events[i];
            }
        }
        row["measured"] = {{"per_second", most}, {"flashes", starts.size()}};
        if ((double)most <= in.qa.flashRate) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = std::to_string(most) + " flashes in one second" + (in.document.loop ? " (the loop repeats them)" : std::string()) +
                            ": a photosensitivity risk. This is a guard, not a compliance claim.";
        row["fix_hint"] = "Fewer flashes: space Screen flashes and Impact Frames apart, or lower their amount; players can also set VisualEffect.reduceFlashing.";
        qa::addAt(row, std::fmod(mostAt, duration));
        return row;
    }

    VfxcJson vfxcShake(const vfxedit::VfxRunInputs& in, VfxcJson& fixes) {
        VfxcJson row = qa::row("shake_amplitude", "content");
        row["method"] = "analytic: each Screen layer's Shake Amplitude times its Shake Curve's largest value (a .shake preset is not read)";
        row["threshold"] = in.qa.shakeAmplitude;
        row["threshold_source"] = "vfx.qa.shake_amplitude";
        double worst = 0.0;
        const vfx::CompiledLayer* worstLayer = nullptr;
        for (const vfx::CompiledLayer& c : in.compiled.layers) {
            if (c.type != vfx::LayerType::Screen || !c.enabled || c.screen.shakePresetIndex >= 0) continue;
            double envelope = c.screen.shakeCurve.empty() ? 1.0 : 0.0;
            for (int k = 0; k <= 16 && !c.screen.shakeCurve.empty(); k++)
                envelope = std::max(envelope, (double)std::clamp(c.screen.shakeCurve.evaluate((float)k / 16.0f), 0.0f, 1.0f));
            const double amplitude = (double)c.screen.params.shakeAmplitude * envelope;
            if (amplitude > worst) {
                worst = amplitude;
                worstLayer = &c;
            }
        }
        row["measured"] = vfxcRound3(worst);
        if (worst <= in.qa.shakeAmplitude || !worstLayer) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        const std::string name = vfxcName(worstLayer->name, worstLayer->id);
        row["limited_by"] = name + " shakes the camera by " + vfxcFixed(worst, 2) + " units, more than " + vfxcFixed(in.qa.shakeAmplitude, 2) + ".";
        row["fix_hint"] = "Lower it: edit_vfx set {layer: \"" + worstLayer->id + "\", values: {shakeAmplitude: " + vfxcFixed(in.qa.shakeAmplitude, 2) + "}}.";
        vfxcFix(fixes, "shake_amplitude", in, {{"op", "set"}, {"layer", worstLayer->id}, {"values", {{"shakeAmplitude", vfxcRound3(in.qa.shakeAmplitude)}}}});
        qa::addAt(row, worstLayer->start);
        return row;
    }

    VfxcJson vfxcVideo(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("video_not_exact", "platform");
        row["method"] = "analytic: Media layers whose Source is a video, on the request's platform (R49)";
        row["threshold"] = "frame-exact video";
        row["threshold_source"] = "R49: the web's video source is not frame-exact";
        std::vector<std::string> videos;
        for (const vfx::Layer* layer : vfx::orderedLayers(in.document)) {
            if (layer->known() && layer->enabled && layer->type == vfx::LayerType::Media && VideoFormats::isVideoPath(vfx::tokenOf(*layer, "source")))
                videos.push_back(vfxcName(layer->name, layer->id));
        }
        row["measured"] = {{"videos", videos}, {"platform", in.platform}};
        if (videos.empty() || in.platform != "web") {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = vfxcList(videos) + " play" + (videos.size() == 1 ? "s" : "") + " a video, which is not frame-exact on the web: it can drift from the other layers.";
        row["fix_hint"] = "Bake the effect for the web (bake_vfx), or use an image or a sprite sheet instead of the video.";
        return row;
    }

    VfxcJson vfxcModules(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("module_off", "platform");
        row["method"] = "analytic: the player modules the layers need (Lettering: titleart, a video Media layer: htmlui and video, a marker's sound: soundlayer)";
        row["threshold"] = "every module the effect needs";
        row["threshold_source"] = "R38";
        // the rule the export's module detection applies to every .vfx (ModuleUsage)
        std::vector<std::string> needs;
        for (const ModuleEvidence& need : ModuleUsageDetector::visualEffectNeeds(in.document, in.path)) needs.push_back(need.module);
        row["measured"] = {{"needs", needs}};
        if (needs.empty()) {
            row["status"] = "PASS";
            return row;
        }
        // No setting leaves these out of an export: its module detection keeps every module a .vfx of
        // the project needs, in a prebuilt variant and a Compile build alike
        if (!in.modulesKnown) {
            row["status"] = "PASS";
            row["limited_by"] = "An export of the project keeps " + vfxcList(needs) + " (its module detection counts every .vfx); a player built another way skips what needs " +
                                (needs.size() == 1 ? "it." : "them.");
            return row;
        }
        std::vector<std::string> off;
        for (const std::string& module : needs) {
            if (std::find(in.modulesAvailable.begin(), in.modulesAvailable.end(), module) == in.modulesAvailable.end()) off.push_back(module);
        }
        row["measured"]["off"] = off;
        if (off.empty()) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        row["limited_by"] = "The player is built without " + vfxcList(off) + ": the layers or sounds that need " + (off.size() == 1 ? "it" : "them") +
                            " are skipped in the game.";
        row["fix_hint"] = "Save the effect as a .vfx in the project, whose export then keeps the module, or remove what needs it.";
        return row;
    }

    VfxcJson vfxcSceneReader(const vfxedit::VfxRunInputs& in, VfxcJson& fixes) {
        VfxcJson row = qa::row("scene_reader_off", "platform");
        row["method"] = "analytic: Ribbon and Mesh layers with Soft Intersection, which reads scene depth (R47)";
        row["threshold"] = "scene depth where Soft Intersection is on";
        row["threshold_source"] = "R47";
        std::vector<std::string> readers;
        const vfx::CompiledLayer* first = nullptr;
        for (const vfx::CompiledLayer& c : in.compiled.layers) {
            if (!c.enabled || !c.hasSurface() || c.surface.params.softIntersection <= 0.0f) continue;
            readers.push_back(vfxcName(c.name, c.id));
            if (!first) first = &c;
        }
        row["measured"] = {{"readers", readers}, {"scene_depth", in.sceneDepth}};
        if (readers.empty() || in.sceneDepth) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = vfxcList(readers) + " fade" + (readers.size() == 1 ? "s" : "") +
                            " where it meets the scene, but this target has no scene depth: it draws without Soft Intersection.";
        row["fix_hint"] = "Turn the scene's depth on, or set Soft Intersection to 0: edit_vfx set {layer: \"" + first->id + "\", values: {softIntersection: 0}}.";
        vfxcFix(fixes, "scene_reader_off", in, {{"op", "set"}, {"layer", first->id}, {"values", {{"softIntersection", 0}}}});
        return row;
    }

    VfxcJson vfxcStaleBake(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("stale_bake", "content");
        row["method"] = "the Baked index beside the effect: its recipe against the document's, and its time against the document's";
        row["threshold"] = "a bake as new as its document";
        row["threshold_source"] = "R44";
        const vfxedit::VfxBakeInfo& bake = in.bake;
        if (!bake.exists) {
            row["measured"] = {{"bake", nullptr}};
            row["status"] = "PASS";
            return row;
        }
        row["measured"] = {{"bake", bake.path}};
        if (!bake.readable) {
            row["status"] = "WARN";
            row["limited_by"] = bake.path + " does not read: " + bake.error;
            row["fix_hint"] = "Bake again: bake_vfx {path, output}.";
            return row;
        }
        // the engine's rule (VfxEffectAsset: a recipe other than bakeRecipeHash plays Live); the file
        // times decide only when the caller could not hash the document
        const bool recipeChanged = !bake.currentRecipe.empty() && bake.recipe != bake.currentRecipe;
        row["measured"]["recipe_changed"] = recipeChanged;
        row["measured"]["older_than_document"] = bake.olderThanDocument;
        if (!recipeChanged && (!bake.currentRecipe.empty() || !bake.olderThanDocument)) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "WARN";
        row["limited_by"] = "The bake " + bake.path + " is older than the effect: Baked and Auto render modes show the old look.";
        row["fix_hint"] = "Bake again: bake_vfx {path, output}.";
        return row;
    }

    VfxcJson vfxcBakeSize(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("bake_size", "platform");
        const double warn = vfxcBakeWarn(in.qa, in.platform);
        row["method"] = "the Baked sheet's cook size on the platform's texture formats (the title flipbook's estimate)";
        row["threshold"] = {{"warn_mib", warn}, {"fail_mib", warn * 2.0}, {"max_side", vfxedit::VfxSheetWriter::MAX_SIDE}};
        row["threshold_source"] = "vfx.qa.bake_mib_" + in.platform;
        const vfxedit::VfxBakeInfo& bake = in.bake;
        if (!bake.exists) {
            row["method"] = "no bake beside the effect";
            row["status"] = "PASS";
            return row;
        }
        if (!bake.readable || bake.width <= 0 || bake.height <= 0) {
            row["limited_by"] = "The bake's index does not read: stale_bake reports it.";
            return row;
        }
        TitleFlipbookBudget budget;
        budget.desktop = in.qa.bakeMibDesktop;
        budget.mobile = in.qa.bakeMibMobile;
        budget.androidEtc2 = in.qa.bakeMibMobile;
        budget.web = in.qa.bakeMibWeb;
        double mib = 0.0;
        for (const vfxedit::VfxBakeSizeRow& size : vfxedit::VfxSheetWriter::sizeReport(bake.width, bake.height, budget)) {
            const bool mine = size.family == in.platform || (in.platform == "mobile" && size.family == "android_etc2");
            if (mine) mib = std::max(mib, size.mib);
        }
        row["measured"] = {{"mib", vfxcRound2(mib)}, {"width", bake.width}, {"height", bake.height}};
        const bool tooBig = bake.width > vfxedit::VfxSheetWriter::MAX_SIDE || bake.height > vfxedit::VfxSheetWriter::MAX_SIDE;
        row["status"] = tooBig || mib > warn * 2.0 ? "FAIL" : mib > warn ? "WARN" : "PASS";
        if (row["status"] != "PASS") {
            row["limited_by"] = tooBig ? "The sheet is " + std::to_string(bake.width) + " x " + std::to_string(bake.height) + " px, over the 4,096 px a side every target takes."
                                       : "The sheet cooks to " + vfxcFixed(mib, 1) + " MiB on " + in.platform + " (warns over " + vfxcFixed(warn, 1) + ").";
            row["fix_hint"] = "Bake again with fewer frames, a lower fps or a smaller cell (bake_vfx).";
        }
        return row;
    }

    VfxcJson vfxcDeterminism(const vfxedit::VfxRunInputs& in) {
        VfxcJson row = qa::row("determinism", "content");
        row["threshold"] = "equal hashes";
        row["threshold_source"] = "R23";
        if (in.firstRunHash.empty() || in.secondRunHash.empty()) {
            row["method"] = "a second run of the same request was not made: compare two runs' state_hash";
            return row;
        }
        row["method"] = "two runs of the same request, their state hashes";
        row["measured"] = {{"first", in.firstRunHash}, {"second", in.secondRunHash}};
        if (in.firstRunHash == in.secondRunHash) {
            row["status"] = "PASS";
            return row;
        }
        row["status"] = "FAIL";
        row["limited_by"] = "Two runs of the same document, seed and times gave different states.";
        row["fix_hint"] = "A Simulated emitter or a video layer is the usual cause (simulated_layer, video_not_exact); report it if neither is in the effect.";
        return row;
    }

}

const std::vector<std::string>& vfxedit::VfxChecks::checkIds() {
    static const std::vector<std::string> ids = {"invisible", "empty_window", "layer_out_of_range", "one_shot_end", "loop_seam", "degenerate_path",
                                                 "missing_marker", "missing_asset", "simulated_layer", "capacity_hit", "blown_out", "overdraw_budget",
                                                 "draw_call_budget", "platform_budget", "overlay_budget", "flash_rate", "shake_amplitude",
                                                 "video_not_exact", "module_off", "scene_reader_off", "stale_bake", "bake_size", "determinism"};
    return ids;
}

qa::Json vfxedit::VfxChecks::rows(const VfxRunInputs& inputs, const VfxEstimates& estimates, qa::Json& fixes) {
    if (!fixes.is_array()) fixes = qa::Json::array();
    qa::Json out = qa::Json::array();
    out.push_back(vfxcInvisible(inputs, estimates));
    out.push_back(vfxcEmptyWindow(inputs));
    out.push_back(vfxcOutOfRange(inputs, estimates, fixes));
    out.push_back(vfxcOneShotEnd(inputs, estimates, fixes));
    out.push_back(vfxcLoopSeam(inputs));
    out.push_back(vfxcDegeneratePath(inputs, fixes));
    out.push_back(vfxcMissingMarker(inputs, estimates, fixes));
    out.push_back(vfxcMissingAsset(inputs, estimates));
    out.push_back(vfxcSimulated(estimates));
    out.push_back(vfxcCapacity(inputs, estimates));
    out.push_back(vfxcBlownOut(inputs));
    out.push_back(vfxcOverdraw(inputs, estimates));
    out.push_back(vfxcDrawCalls(inputs, estimates));
    out.push_back(vfxcPlatform(inputs, estimates));
    out.push_back(vfxcOverlayBudget(inputs));
    out.push_back(vfxcFlashRate(inputs));
    out.push_back(vfxcShake(inputs, fixes));
    out.push_back(vfxcVideo(inputs));
    out.push_back(vfxcModules(inputs));
    out.push_back(vfxcSceneReader(inputs, fixes));
    out.push_back(vfxcStaleBake(inputs));
    out.push_back(vfxcBakeSize(inputs));
    out.push_back(vfxcDeterminism(inputs));
    return out;
}

qa::Json vfxedit::VfxChecks::thresholds(const VfxQaSettings& settings) {
    const VfxQaSettings defaults;
    qa::ThresholdAudit audit;
    for (const VfxQaField& field : vfxQaFields()) {
        if (field.real) audit.add(field.key, settings.*field.real, defaults.*field.real);
        else audit.add(field.key, settings.*field.whole, defaults.*field.whole);
    }
    return audit.json();
}
