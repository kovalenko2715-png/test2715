// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TimelineBarsOps.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::timelinebars {

namespace {

    bool tbContains(const std::vector<std::string>& ids, const std::string& id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    }

    float tbEnd(const Bar& bar) {
        return bar.start + bar.duration;
    }

    // the values an Edit carries, without its phase and labels
    bool tbSameValues(const Edit& a, const Edit& b) {
        return a.bars == b.bars && a.markers == b.markers && a.order == b.order;
    }

    // the adjustment of `delta` that lands the nearest of `edges` (each moved by delta) on a target
    float tbSnapAdjust(const std::vector<float>& edges, const std::vector<SnapTarget>& targets, const Model& model, const View& view,
                       SnapResult& snapped) {
        float best = std::numeric_limits<float>::max();
        float adjust = 0.0f;
        snapped = SnapResult();
        for (float edge : edges) {
            const SnapResult r = snapTime(targets, model, view, edge);
            if (r.kind == SnapKind::None) continue;
            const float d = std::fabs(r.time - edge);
            if (d < best) {
                best = d;
                adjust = r.time - edge;
                snapped = r;
            }
        }
        return adjust;
    }

}

int Model::rowIndex(const std::string& id) const {
    for (size_t i = 0; i < rows.size(); i++) {
        if (rows[i].id == id) return (int)i;
    }
    return -1;
}

Row* Model::findRow(const std::string& id) {
    const int i = rowIndex(id);
    return i >= 0 ? &rows[(size_t)i] : nullptr;
}

const Row* Model::findRow(const std::string& id) const {
    const int i = rowIndex(id);
    return i >= 0 ? &rows[(size_t)i] : nullptr;
}

int Model::markerIndex(const std::string& id) const {
    for (size_t i = 0; i < markers.size(); i++) {
        if (markers[i].id == id) return (int)i;
    }
    return -1;
}

Marker* Model::findMarker(const std::string& id) {
    const int i = markerIndex(id);
    return i >= 0 ? &markers[(size_t)i] : nullptr;
}

const Marker* Model::findMarker(const std::string& id) const {
    const int i = markerIndex(id);
    return i >= 0 ? &markers[(size_t)i] : nullptr;
}

int Layout::rowAt(float y, int count) const {
    if (y < rowsY0() || y > y1 || rowHeight <= 0.0f) return -1;
    const int index = (int)std::floor((y - rowsY0() + scrollY) / rowHeight);
    return index >= 0 && index < count ? index : -1;
}

int Layout::gapAt(float y, int count) const {
    if (rowHeight <= 0.0f) return 0;
    const int gap = (int)std::lround((y - rowsY0() + scrollY) / rowHeight);
    return std::clamp(gap, 0, std::max(0, count));
}

float Layout::maxScroll(int count) const {
    return std::max(0.0f, (float)count * rowHeight - (y1 - rowsY0()));
}

BarPart hitBar(const Bar& bar, const View& view, float x, float edgePx) {
    const float a = view.toX(bar.start);
    const float b = view.toX(tbEnd(bar));
    const float width = b - a;
    if (width >= 3.0f * edgePx) {
        if (x < a || x > b) return BarPart::None;
        if (x < a + edgePx) return BarPart::Start;
        if (x > b - edgePx) return BarPart::End;
        return BarPart::Body;
    }
    // narrow: all of it moves; its edges are grabbed just outside it
    const float mid = (a + b) * 0.5f;
    const float half = std::max(width, edgePx) * 0.5f;
    const float bodyA = mid - half;
    const float bodyB = mid + half;
    if (x >= bodyA && x <= bodyB) return BarPart::Body;
    if (x >= bodyA - edgePx && x < bodyA) return BarPart::Start;
    if (x > bodyB && x <= bodyB + edgePx) return BarPart::End;
    return BarPart::None;
}

Hit hitTest(const Model& model, const View& view, const Layout& layout, float x, float y, float edgePx, float markerPx) {
    Hit hit;
    hit.time = view.toTime(x);
    if (x < layout.x0 || x > layout.x1 || y < layout.y0 || y > layout.y1) return hit;
    const bool inTrack = x >= layout.trackX0();
    const float rulerY1 = layout.y0 + layout.rulerHeight;
    if (y < rulerY1) {
        hit.part = inTrack ? Part::Ruler : Part::None;
        return hit;
    }
    if (y < rulerY1 + layout.markerHeight) {
        if (!inTrack) return hit;
        // the nearest flag; on a tie the later one, drawn on top
        float best = markerPx;
        for (size_t i = 0; i < model.markers.size(); i++) {
            const float d = std::fabs(view.toX(model.markers[i].time) - x);
            if (d <= best) {
                best = d;
                hit.marker = (int)i;
            }
        }
        hit.part = hit.marker >= 0 ? Part::Marker : Part::MarkerLane;
        return hit;
    }
    const int row = layout.rowAt(y, (int)model.rows.size());
    hit.row = row;
    if (row < 0) {
        hit.part = inTrack ? Part::Track : Part::None;
        return hit;
    }
    if (!inTrack) {
        const float local = x - layout.x0;
        hit.part = local < layout.iconWidth ? Part::Eye : (local < 2.0f * layout.iconWidth ? Part::Solo : Part::Name);
        return hit;
    }
    const Row& r = model.rows[(size_t)row];
    hit.part = Part::Track;
    if (r.hasBar) {
        switch (hitBar(r.bar, view, x, edgePx)) {
            case BarPart::Body: hit.part = Part::BarBody; break;
            case BarPart::Start: hit.part = Part::BarStart; break;
            case BarPart::End: hit.part = Part::BarEnd; break;
            case BarPart::None: break;
        }
    }
    return hit;
}

std::vector<std::string> selectedRows(const Model& model) {
    std::vector<std::string> out;
    for (const Row& r : model.rows) {
        if (r.selected) out.push_back(r.id);
    }
    return out;
}

void clickSelect(Model& model, int row, bool range, bool toggle, int& anchor) {
    if (row < 0 || (size_t)row >= model.rows.size()) return;
    if (toggle) {
        model.rows[(size_t)row].selected = !model.rows[(size_t)row].selected;
        anchor = row;
        return;
    }
    if (range && anchor >= 0 && (size_t)anchor < model.rows.size()) {
        const int lo = std::min(anchor, row);
        const int hi = std::max(anchor, row);
        for (size_t i = 0; i < model.rows.size(); i++) model.rows[i].selected = (int)i >= lo && (int)i <= hi;
        return;
    }
    for (size_t i = 0; i < model.rows.size(); i++) model.rows[i].selected = (int)i == row;
    anchor = row;
}

void selectAll(Model& model) {
    for (Row& r : model.rows) r.selected = true;
}

void clearSelection(Model& model) {
    for (Row& r : model.rows) r.selected = false;
}

void marqueeSelect(Model& model, const std::vector<bool>& before, float t0, float t1, int row0, int row1, MarqueeMode mode) {
    const float lo = std::min(t0, t1);
    const float hi = std::max(t0, t1);
    const int r0 = std::min(row0, row1);
    const int r1 = std::max(row0, row1);
    for (size_t i = 0; i < model.rows.size(); i++) {
        Row& r = model.rows[i];
        const bool inBox = (int)i >= r0 && (int)i <= r1 && r.hasBar && r.bar.start <= hi && tbEnd(r.bar) >= lo;
        const bool base = i < before.size() && before[i];
        switch (mode) {
            case MarqueeMode::Replace: r.selected = inBox; break;
            case MarqueeMode::Add: r.selected = base || inBox; break;
            case MarqueeMode::Toggle: r.selected = inBox ? !base : base; break;
        }
    }
}

std::vector<SnapTarget> snapTargets(const Model& model, const std::vector<std::string>& excludeRows, const std::string& excludeMarker) {
    std::vector<SnapTarget> out;
    const Snapping& s = model.snap;
    if (s.playhead) out.push_back({model.playhead, SnapKind::Playhead});
    if (s.markers) {
        for (const Marker& m : model.markers) {
            if (m.id != excludeMarker) out.push_back({m.time, SnapKind::Marker});
        }
    }
    if (s.edges) {
        for (const Row& r : model.rows) {
            if (!r.hasBar || tbContains(excludeRows, r.id)) continue;
            out.push_back({r.bar.start, SnapKind::Edge});
            out.push_back({tbEnd(r.bar), SnapKind::Edge});
        }
    }
    if (s.zero) out.push_back({0.0f, SnapKind::Zero});
    if (s.duration) out.push_back({model.duration, SnapKind::Duration});
    return out;
}

SnapResult snapTime(const std::vector<SnapTarget>& targets, const Model& model, const View& view, float t) {
    SnapResult result;
    result.time = t;
    if (view.scale <= 0.0f) return result;
    float best = model.snap.thresholdPx / view.scale;
    for (const SnapTarget& target : targets) {
        const float d = std::fabs(target.time - t);
        // the first listed wins a tie
        if (d < best || (result.kind == SnapKind::None && d <= best)) {
            best = d;
            result.time = target.time;
            result.kind = target.kind;
        }
    }
    if (model.snap.ticks) {
        const float step = tickSpacing(view.scale, view.majorTickPx).minor;
        if (step > 0.0f) {
            const float nearest = (float)(std::round((double)t / step) * step);
            const float d = std::fabs(nearest - t);
            if (d < best || (result.kind == SnapKind::None && d <= best)) {
                result.time = nearest;
                result.kind = SnapKind::Tick;
            }
        }
    }
    return result;
}

TickSpacing tickSpacing(float scale, float minMajorPx) {
    struct Step {
        float major;
        int divisions;
    };
    static const Step steps[] = {{0.01f, 5}, {0.02f, 4}, {0.05f, 5}, {0.1f, 5}, {0.2f, 4}, {0.5f, 5}, {1.0f, 5}, {2.0f, 4},
                                 {5.0f, 5}, {10.0f, 5}, {15.0f, 3}, {30.0f, 6}, {60.0f, 6}, {120.0f, 4}, {300.0f, 5}, {600.0f, 5}};
    for (const Step& s : steps) {
        if (s.major * scale >= minMajorPx) return {s.major, s.major / (float)s.divisions};
    }
    const Step& last = steps[sizeof(steps) / sizeof(steps[0]) - 1];
    return {last.major, last.major / (float)last.divisions};
}

std::vector<float> ticks(float t0, float t1, float step) {
    std::vector<float> out;
    if (!(step > 0.0f) || t1 < t0) return out;
    const double s = step;
    const long long first = (long long)std::ceil((double)t0 / s - 1e-4);
    const long long last = (long long)std::floor((double)t1 / s + 1e-4);
    // a runaway range (a step far below a pixel) is cut, not drawn
    if (last - first > 10000) return out;
    for (long long i = first; i <= last; i++) out.push_back((float)((double)i * s));
    return out;
}

View zoomAbout(const View& view, float x, float factor) {
    View out = view;
    const float t = view.toTime(x);
    out.scale = std::clamp(view.scale * factor, kMinScale, kMaxScale);
    out.t0 = t - (x - view.x0) / out.scale;
    return out;
}

View pan(const View& view, float dx) {
    View out = view;
    out.t0 = view.t0 - dx / view.scale;
    return out;
}

View zoomToFit(const View& view, float duration, float marginPx) {
    View out = view;
    const float width = std::max(1.0f, view.x1 - view.x0 - 2.0f * marginPx);
    out.scale = std::clamp(width / std::max(duration, 1e-3f), kMinScale, kMaxScale);
    out.t0 = -marginPx / out.scale;
    return out;
}

View clampView(const View& view, float duration) {
    View out = view;
    const float span = (view.x1 - view.x0) / view.scale;
    const float lo = -span * 0.5f;
    const float hi = std::max(lo, duration - span * 0.5f);
    out.t0 = std::clamp(view.t0, lo, hi);
    return out;
}

float moveBars(Model& model, const Model& original, const std::vector<std::string>& ids, float delta) {
    float minStart = std::numeric_limits<float>::max();
    float maxEnd = -std::numeric_limits<float>::max();
    bool any = false;
    for (const std::string& id : ids) {
        const Row* o = original.findRow(id);
        if (!o || !o->hasBar) continue;
        any = true;
        minStart = std::min(minStart, o->bar.start);
        maxEnd = std::max(maxEnd, tbEnd(o->bar));
    }
    if (!any) return 0.0f;
    const float lo = std::min(0.0f, -minStart);
    const float hi = std::max(0.0f, model.duration - maxEnd);
    delta = std::clamp(delta, lo, hi);
    for (const std::string& id : ids) {
        const Row* o = original.findRow(id);
        Row* r = model.findRow(id);
        if (!o || !r || !o->hasBar) continue;
        r->bar.start = o->bar.start + delta;
    }
    return delta;
}

float retimeBars(Model& model, const Model& original, const std::vector<std::string>& ids, Edge edge, float delta) {
    const float minDuration = std::max(model.minDuration, 1e-4f);
    float lo = -std::numeric_limits<float>::max();
    float hi = std::numeric_limits<float>::max();
    bool any = false;
    for (const std::string& id : ids) {
        const Row* o = original.findRow(id);
        if (!o || !o->hasBar) continue;
        any = true;
        // each bar's range holds 0, so a bar already out of bounds never jumps
        if (edge == Edge::Start) {
            lo = std::max(lo, std::min(0.0f, -o->bar.start));
            hi = std::min(hi, std::max(0.0f, o->bar.duration - minDuration));
        } else {
            lo = std::max(lo, std::min(0.0f, minDuration - o->bar.duration));
            hi = std::min(hi, std::max(0.0f, model.duration - tbEnd(o->bar)));
        }
    }
    if (!any) return 0.0f;
    delta = std::clamp(delta, lo, hi);
    for (const std::string& id : ids) {
        const Row* o = original.findRow(id);
        Row* r = model.findRow(id);
        if (!o || !r || !o->hasBar) continue;
        if (edge == Edge::Start) {
            r->bar.start = o->bar.start + delta;
            r->bar.duration = o->bar.duration - delta;
        } else {
            r->bar.start = o->bar.start;
            r->bar.duration = o->bar.duration + delta;
        }
    }
    return delta;
}

float moveMarker(Model& model, const Model& original, const std::string& marker, float delta) {
    const Marker* om = original.findMarker(marker);
    Marker* m = model.findMarker(marker);
    if (!om || !m) return 0.0f;
    float lo = std::min(0.0f, -om->time);
    float hi = std::max(0.0f, model.duration - om->time);
    for (const Row& o : original.rows) {
        if (!o.hasBar || o.bar.marker != marker) continue;
        lo = std::max(lo, std::min(0.0f, -o.bar.start));
        hi = std::min(hi, std::max(0.0f, model.duration - tbEnd(o.bar)));
    }
    delta = std::clamp(delta, lo, hi);
    m->time = om->time + delta;
    for (const Row& o : original.rows) {
        if (!o.hasBar || o.bar.marker != marker) continue;
        if (Row* r = model.findRow(o.id)) r->bar.start = o.bar.start + delta;
    }
    return delta;
}

std::vector<std::string> reorder(const std::vector<std::string>& order, const std::vector<std::string>& moving, int gap) {
    std::vector<std::string> kept;
    std::vector<std::string> moved;
    int insert = gap;
    for (size_t i = 0; i < order.size(); i++) {
        if (tbContains(moving, order[i])) {
            moved.push_back(order[i]);
            if ((int)i < gap) insert--;
        } else {
            kept.push_back(order[i]);
        }
    }
    insert = std::clamp(insert, 0, (int)kept.size());
    kept.insert(kept.begin() + insert, moved.begin(), moved.end());
    return kept;
}

std::vector<std::string> rowOrder(const Model& model) {
    std::vector<std::string> out;
    for (const Row& r : model.rows) out.push_back(r.id);
    return out;
}

void applyOrder(Model& model, const std::vector<std::string>& order) {
    std::vector<Row> rows;
    std::vector<bool> taken(model.rows.size(), false);
    for (const std::string& id : order) {
        const int i = model.rowIndex(id);
        if (i < 0 || taken[(size_t)i]) continue;
        taken[(size_t)i] = true;
        rows.push_back(model.rows[(size_t)i]);
    }
    for (size_t i = 0; i < model.rows.size(); i++) {
        if (!taken[i]) rows.push_back(model.rows[i]);
    }
    model.rows = std::move(rows);
}

std::string uniqueMarkerId(const Model& model) {
    for (int n = 1;; n++) {
        const std::string id = "marker" + std::to_string(n);
        if (model.markerIndex(id) < 0) return id;
    }
}

std::string addMarker(Model& model, float time, const std::string& name) {
    Marker marker;
    marker.id = uniqueMarkerId(model);
    marker.time = std::clamp(time, 0.0f, std::max(0.0f, model.duration));
    marker.name = name;
    for (int n = 1; marker.name.empty(); n++) {
        const std::string candidate = "Marker " + std::to_string(n);
        const bool used = std::any_of(model.markers.begin(), model.markers.end(), [&](const Marker& m) { return m.name == candidate; });
        if (!used) marker.name = candidate;
    }
    model.markers.push_back(marker);
    return marker.id;
}

bool renameMarker(Model& model, const std::string& id, const std::string& name) {
    Marker* m = model.findMarker(id);
    if (!m || name.empty() || m->name == name) return false;
    m->name = name;
    return true;
}

std::vector<std::string> deleteMarkers(Model& model, const std::vector<std::string>& ids) {
    std::vector<std::string> detached;
    for (Row& r : model.rows) {
        if (!r.bar.marker.empty() && tbContains(ids, r.bar.marker)) {
            r.bar.marker.clear();
            detached.push_back(r.id);
        }
    }
    model.markers.erase(std::remove_if(model.markers.begin(), model.markers.end(), [&](const Marker& m) { return tbContains(ids, m.id); }),
                        model.markers.end());
    return detached;
}

std::vector<std::string> clampToDuration(Model& model, float duration) {
    duration = std::max(0.0f, duration);
    model.duration = duration;
    const float minDuration = std::min(std::max(model.minDuration, 0.0f), duration);
    std::vector<std::string> changed;
    for (Row& r : model.rows) {
        if (!r.hasBar) continue;
        const Bar before = r.bar;
        r.bar.start = std::clamp(r.bar.start, 0.0f, std::max(0.0f, duration - minDuration));
        r.bar.duration = std::clamp(r.bar.duration, minDuration, std::max(minDuration, duration - r.bar.start));
        if (!(r.bar == before)) changed.push_back(r.id);
    }
    for (Marker& m : model.markers) m.time = std::min(m.time, duration);
    model.loopEnd = std::min(model.loopEnd, duration);
    model.loopStart = std::min(model.loopStart, model.loopEnd);
    model.playhead = std::min(model.playhead, duration);
    return changed;
}

float snapToFrame(float t, float fps) {
    if (!(fps > 0.0f)) return t;
    return (float)(std::round((double)t * fps) / fps);
}

float stepFrames(float t, int frames, float fps, float duration) {
    if (!(fps > 0.0f)) fps = 60.0f;
    const double at = (double)t * fps;
    // from the frame at or before t going forward, at or after it going back: one step from an
    // off-grid time lands on the next frame in that direction
    const double frame = frames >= 0 ? std::floor(at + 1e-3) + frames : std::ceil(at - 1e-3) + frames;
    return std::clamp((float)(frame / fps), 0.0f, std::max(0.0f, duration));
}

float scrubTime(const Model& model, const View& view, float x) {
    const float t = std::clamp(view.toTime(x), 0.0f, std::max(0.0f, model.duration));
    return std::min(snapToFrame(t, model.fps), std::max(0.0f, model.duration));
}

BarValue barValue(const Model& model, const Row& row) {
    BarValue v;
    v.row = row.id;
    v.start = row.bar.start;
    v.duration = row.bar.duration;
    v.marker = row.bar.marker;
    if (const Marker* m = row.bar.marker.empty() ? nullptr : model.findMarker(row.bar.marker)) v.offset = row.bar.start - m->time;
    return v;
}

Edit clampEdit(Model& model, float duration, uint32_t gesture) {
    Edit edit;
    edit.phase = ui::EditPhase::Applied;
    edit.kind = EditKind::ClampBars;
    edit.gesture = gesture;
    edit.label = "Clamp Bars";
    const std::vector<Marker> markersBefore = model.markers;
    for (const std::string& id : clampToDuration(model, duration)) {
        if (const Row* r = model.findRow(id)) edit.bars.push_back(barValue(model, *r));
    }
    for (size_t i = 0; i < model.markers.size() && i < markersBefore.size(); i++) {
        if (!(model.markers[i] == markersBefore[i])) edit.markers.push_back(model.markers[i]);
    }
    return edit;
}

// ---- Gesture ----

void Gesture::reset() {
    gestureKind = GestureKind::None;
    gestureId = 0;
    original = Model();
    moving.clear();
    markerId.clear();
    began = false;
    lastSnap = SnapResult();
    lastReported = Edit();
}

void Gesture::start(const Model& model, GestureKind kind, uint32_t id) {
    reset();
    gestureKind = kind;
    gestureId = id;
    original = model;
}

void Gesture::beginMove(const Model& model, const std::string& row, float time, uint32_t id) {
    const Row* anchor = model.findRow(row);
    if (!anchor || !anchor->hasBar) return;
    start(model, GestureKind::Move, id);
    anchorTime = time;
    if (anchor->selected) {
        for (const Row& r : model.rows) {
            if (r.selected && r.hasBar) moving.push_back(r.id);
        }
    } else {
        moving.push_back(row);
    }
}

void Gesture::beginRetime(const Model& model, const std::string& row, Edge which, float time, uint32_t id) {
    beginMove(model, row, time, id);
    if (gestureKind == GestureKind::None) return;
    gestureKind = GestureKind::Retime;
    edge = which;
    // the anchor's edge is the one snapped: first in the list
    moving.erase(std::remove(moving.begin(), moving.end(), row), moving.end());
    moving.insert(moving.begin(), row);
}

void Gesture::beginMarker(const Model& model, const std::string& marker, float time, uint32_t id) {
    if (!model.findMarker(marker)) return;
    start(model, GestureKind::Marker, id);
    markerId = marker;
    anchorTime = time;
    for (const Row& r : model.rows) {
        if (r.hasBar && r.bar.marker == marker) moving.push_back(r.id);
    }
}

void Gesture::beginReorder(const Model& model, const std::string& row, uint32_t id) {
    const Row* anchor = model.findRow(row);
    if (!anchor) return;
    start(model, GestureKind::Reorder, id);
    if (anchor->selected) {
        for (const Row& r : model.rows) {
            if (r.selected) moving.push_back(r.id);
        }
    } else {
        moving.push_back(row);
    }
}

Edit Gesture::makeEdit(const Model& model, ui::EditPhase phase) const {
    Edit edit;
    edit.phase = phase;
    edit.gesture = gestureId;
    switch (gestureKind) {
        case GestureKind::Move:
        case GestureKind::Retime:
            edit.kind = EditKind::Bars;
            edit.label = gestureKind == GestureKind::Move ? (moving.size() > 1 ? "Move Bars" : "Move Bar")
                                                          : (moving.size() > 1 ? "Retime Bars" : "Retime Bar");
            break;
        case GestureKind::Marker:
            edit.kind = EditKind::Markers;
            edit.label = "Move Marker";
            if (const Marker* m = model.findMarker(markerId)) edit.markers.push_back(*m);
            break;
        case GestureKind::Reorder:
            edit.kind = EditKind::Order;
            edit.label = "Reorder Rows";
            edit.order = rowOrder(model);
            return edit;
        case GestureKind::None:
            return edit;
    }
    for (const std::string& id : moving) {
        if (const Row* r = model.findRow(id)) edit.bars.push_back(barValue(model, *r));
    }
    return edit;
}

void Gesture::report(const Model& model, std::vector<Edit>& out) {
    Edit now = makeEdit(model, ui::EditPhase::Changing);
    if (!began) {
        Edit before = makeEdit(original, ui::EditPhase::Begin);
        if (tbSameValues(now, before)) return;
        began = true;
        out.push_back(std::move(before));
    } else if (tbSameValues(now, lastReported)) {
        return;
    }
    lastReported = now;
    out.push_back(std::move(now));
}

void Gesture::update(Model& model, const View& view, float time, const Modifiers& modifiers, std::vector<Edit>& out) {
    if (gestureKind != GestureKind::Move && gestureKind != GestureKind::Retime && gestureKind != GestureKind::Marker) return;
    float delta = time - anchorTime;
    const bool snapping = model.snap.enabled && !modifiers.noSnap;
    // what moves is left out of the targets; the targets are as the gesture began
    const std::vector<SnapTarget> targets =
        snapping ? snapTargets(original, moving, gestureKind == GestureKind::Marker ? markerId : std::string()) : std::vector<SnapTarget>();
    std::vector<float> edges;
    if (gestureKind == GestureKind::Marker) {
        if (const Marker* m = original.findMarker(markerId)) edges.push_back(m->time + delta);
    } else if (gestureKind == GestureKind::Retime) {
        if (const Row* o = moving.empty() ? nullptr : original.findRow(moving.front())) {
            edges.push_back((edge == Edge::Start ? o->bar.start : tbEnd(o->bar)) + delta);
        }
    } else {
        for (const std::string& id : moving) {
            if (const Row* o = original.findRow(id)) {
                edges.push_back(o->bar.start + delta);
                edges.push_back(tbEnd(o->bar) + delta);
            }
        }
    }
    lastSnap = SnapResult();
    if (snapping) delta += tbSnapAdjust(edges, targets, model, view, lastSnap);

    switch (gestureKind) {
        case GestureKind::Move:
            moveBars(model, original, moving, delta);
            break;
        case GestureKind::Retime:
            retimeBars(model, original, moving, edge, delta);
            break;
        case GestureKind::Marker:
            moveMarker(model, original, markerId, delta);
            break;
        case GestureKind::Reorder:
        case GestureKind::None:
            break;
    }
    if (gestureKind != GestureKind::Marker) {
        // Alt lets go of the marker for as long as it is held
        for (const std::string& id : moving) {
            const Row* o = original.findRow(id);
            Row* r = model.findRow(id);
            if (o && r) r->bar.marker = modifiers.detach ? std::string() : o->bar.marker;
        }
    }
    report(model, out);
}

void Gesture::updateReorder(Model& model, int gap, std::vector<Edit>& out) {
    if (gestureKind != GestureKind::Reorder) return;
    model.rows = original.rows;
    applyOrder(model, reorder(rowOrder(original), moving, gap));
    report(model, out);
}

void Gesture::commit(Model& model, std::vector<Edit>& out) {
    if (began) {
        Edit last = makeEdit(model, ui::EditPhase::Committed);
        if (tbSameValues(last, makeEdit(original, ui::EditPhase::Begin))) {
            // dragged back to where it began: no step
            last = makeEdit(original, ui::EditPhase::Cancelled);
        }
        out.push_back(std::move(last));
    }
    reset();
}

void Gesture::cancel(Model& model, std::vector<Edit>& out) {
    if (gestureKind == GestureKind::None) return;
    model.rows = original.rows;
    model.markers = original.markers;
    if (began) out.push_back(makeEdit(original, ui::EditPhase::Cancelled));
    reset();
}

}
