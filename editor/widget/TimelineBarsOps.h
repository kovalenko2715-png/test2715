// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The bar timeline's model and every edit it makes, without ImGui (docs/specs/VFX-visual-effects.md
// R64-R67, D13): one bar per row on a time axis, markers bars can follow, the view transform, hit
// testing, snapping, selection, row reorder, zoom and pan, ruler ticks, frame steps and the drag
// gestures that report the FieldEdit phases. TimelineBars.h draws it and turns input into these
// calls. Nothing here knows what a row stands for: the host fills a Model each frame from its own
// document and applies the Edits it gets back.

#include "widget/FieldEdit.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor::timelinebars {

    struct Bar {
        float start = 0.0f;                 // seconds; absolute, also when it follows a marker
        float duration = 1.0f;
        float tail = 0.0f;                  // a thin line after the bar (how long its output outlives it)
        std::string marker;                 // the marker it follows ("" none): it moves with it
        bool operator==(const Bar&) const = default;
    };

    struct Row {
        std::string id;                     // stable across frames (the host's id)
        std::string name;
        uint32_t color = 0;                 // the type colour chip and the bar (IM_COL32 packing), 0: the theme's
        std::string tooltip;
        bool enabled = true;                // false: the row is drawn dimmed
        bool visible = true;                // the preview-only eye
        bool solo = false;
        bool selected = false;
        bool hasBar = true;
        Bar bar;
        bool operator==(const Row&) const = default;
    };

    struct Marker {
        std::string id;
        std::string name;
        float time = 0.0f;
        bool operator==(const Marker&) const = default;
    };

    struct Snapping {
        bool enabled = true;                // the switch; holding Ctrl during a drag turns it off too
        bool playhead = true;
        bool markers = true;
        bool edges = true;                  // the other bars' starts and ends
        bool zero = true;
        bool duration = true;
        bool ticks = true;                  // the ruler's minor ticks at the current zoom
        float thresholdPx = 8.0f;           // pixels, turned into seconds through the view
        bool operator==(const Snapping&) const = default;
    };

    // What the host fills each frame. The widget edits it in place during a gesture (live values)
    // and reports every change as an Edit; the selection, eye, solo and playhead flags it flips are
    // reported in the widget's result.
    struct Model {
        float duration = 1.0f;
        float playhead = 0.0f;
        bool loop = false;                  // the loop range is shown
        float loopStart = 0.0f;
        float loopEnd = 0.0f;
        float fps = 60.0f;                  // frame steps and scrub snap to it (0: free)
        float minDuration = 1.0f / 60.0f;   // the shortest bar a retime leaves
        std::vector<Row> rows;              // front first
        std::vector<Marker> markers;
        Snapping snap;
        bool operator==(const Model&) const = default;

        int rowIndex(const std::string& id) const;
        Row* findRow(const std::string& id);
        const Row* findRow(const std::string& id) const;
        int markerIndex(const std::string& id) const;
        Marker* findMarker(const std::string& id);
        const Marker* findMarker(const std::string& id) const;
    };

    // the time axis: seconds onto the track's pixels [x0, x1]
    struct View {
        float t0 = 0.0f;                    // the time at x0
        float scale = 100.0f;               // pixels per second
        float x0 = 0.0f;
        float x1 = 1.0f;
        float majorTickPx = 70.0f;          // the least room a labelled tick takes

        float toX(float t) const { return x0 + (t - t0) * scale; }
        float toTime(float x) const { return t0 + (x - x0) / scale; }
        float endTime() const { return toTime(x1); }
    };

    constexpr float kMinScale = 2.0f;
    constexpr float kMaxScale = 20000.0f;

    // Where things are on screen: the ruler, the markers lane, then the rows; a header column
    // (eye, solo, colour chip, name) left of the track
    struct Layout {
        float x0 = 0.0f, y0 = 0.0f, x1 = 1.0f, y1 = 1.0f;
        float headerWidth = 180.0f;
        float rulerHeight = 22.0f;
        float markerHeight = 18.0f;
        float rowHeight = 22.0f;
        float iconWidth = 20.0f;            // the eye's and the solo's columns
        float scrollY = 0.0f;               // the rows scrolled up by

        float trackX0() const { return x0 + headerWidth; }
        float rowsY0() const { return y0 + rulerHeight + markerHeight; }
        float rowTop(int index) const { return rowsY0() + (float)index * rowHeight - scrollY; }
        // the row under y (-1: none)
        int rowAt(float y, int count) const;
        // the gap between rows nearest y, 0 (before the first) to count (after the last)
        int gapAt(float y, int count) const;
        // the most scrollY can be
        float maxScroll(int count) const;
    };

    enum class BarPart : uint8_t { None, Body, Start, End };

    // A bar's part under x. Each edge takes edgePx inside the bar; a bar under 3 * edgePx wide is
    // all body (at least edgePx wide about its middle, so a tiny bar can still be moved) with its
    // edges just outside it.
    BarPart hitBar(const Bar& bar, const View& view, float x, float edgePx);

    enum class Part : uint8_t { None, Ruler, MarkerLane, Marker, Eye, Solo, Name, Track, BarBody, BarStart, BarEnd };

    struct Hit {
        Part part = Part::None;
        int row = -1;                       // Eye, Solo, Name, Track (-1: below the rows), Bar*
        int marker = -1;                    // Marker
        float time = 0.0f;                  // the time under x
    };

    // what is under (x, y); a marker within markerPx of x in its lane
    Hit hitTest(const Model& model, const View& view, const Layout& layout, float x, float y, float edgePx, float markerPx);

    // ---- selection (rows' `selected`) ----

    std::vector<std::string> selectedRows(const Model& model);
    // a click on a row: alone; `toggle` (Ctrl) flips it; `range` (Shift) selects from `anchor` to it.
    // `anchor` is the last row clicked without Shift.
    void clickSelect(Model& model, int row, bool range, bool toggle, int& anchor);
    void selectAll(Model& model);
    void clearSelection(Model& model);

    enum class MarqueeMode : uint8_t { Replace, Add, Toggle };
    // the bars crossing [t0, t1] on rows row0..row1, against the selection the marquee began with
    void marqueeSelect(Model& model, const std::vector<bool>& before, float t0, float t1, int row0, int row1, MarqueeMode mode);

    // ---- snapping ----

    enum class SnapKind : uint8_t { None, Playhead, Marker, Edge, Zero, Duration, Tick };

    struct SnapTarget {
        float time = 0.0f;
        SnapKind kind = SnapKind::None;
    };

    struct SnapResult {
        float time = 0.0f;
        SnapKind kind = SnapKind::None;
    };

    // the times a dragged edge snaps to, as the model's Snapping allows, leaving out the edges of
    // `excludeRows` and the marker `excludeMarker` (what is being dragged)
    std::vector<SnapTarget> snapTargets(const Model& model, const std::vector<std::string>& excludeRows, const std::string& excludeMarker);
    // `t` onto the nearest target within the threshold (model.snap.thresholdPx through the view),
    // else onto the nearest minor ruler tick when that is on and closer; kind None: unchanged
    SnapResult snapTime(const std::vector<SnapTarget>& targets, const Model& model, const View& view, float t);

    // ---- ruler ----

    struct TickSpacing {
        float major = 1.0f;                 // labelled
        float minor = 0.2f;
    };
    // the finest 1-2-5 step (and its subdivisions) whose labelled ticks are at least minMajorPx apart
    TickSpacing tickSpacing(float scale, float minMajorPx);
    // the multiples of `step` in [t0, t1]
    std::vector<float> ticks(float t0, float t1, float step);

    // ---- view ----

    // zoomed by `factor` (above 1 closer) about the pixel x, which keeps the same time under it
    View zoomAbout(const View& view, float x, float factor);
    // the axis dragged by dx pixels: the bars follow the pointer
    View pan(const View& view, float dx);
    // [0, duration] across the track with marginPx on each side
    View zoomToFit(const View& view, float duration, float marginPx);
    // t0 kept where some of [0, duration] shows
    View clampView(const View& view, float duration);

    // ---- edits; each starts from `original` (the model as the gesture found it) ----

    enum class Edge : uint8_t { Start, End };

    // The bars of `ids` moved by delta, as a group: the group stays within [0, duration] (a group
    // already past the end may stay where it is). Returns the delta applied.
    float moveBars(Model& model, const Model& original, const std::vector<std::string>& ids, float delta);
    // One edge of each bar of `ids` moved by delta, the other edge kept: starts stay at or after 0,
    // ends at or before the duration, every bar at least minDuration long. Returns the delta applied.
    float retimeBars(Model& model, const Model& original, const std::vector<std::string>& ids, Edge edge, float delta);
    // A marker moved by delta with the bars that follow it (their offsets kept), clamped so the
    // marker and those bars stay within [0, duration]. Returns the delta applied.
    float moveMarker(Model& model, const Model& original, const std::string& marker, float delta);
    // `order` with `moving` (in their order) taken out and put in at the gap `gap` of `order`
    std::vector<std::string> reorder(const std::vector<std::string>& order, const std::vector<std::string>& moving, int gap);
    std::vector<std::string> rowOrder(const Model& model);
    // the rows rearranged to `order` (rows it does not name keep their order after it)
    void applyOrder(Model& model, const std::vector<std::string>& order);

    // a new marker at `time` (clamped to the duration), "Marker N" when `name` is empty; its id
    std::string addMarker(Model& model, float time, const std::string& name);
    bool renameMarker(Model& model, const std::string& id, const std::string& name);
    // the markers removed; the rows whose bars followed one (their bars stay where they are)
    std::vector<std::string> deleteMarkers(Model& model, const std::vector<std::string>& ids);
    std::string uniqueMarkerId(const Model& model);

    // A shorter (or longer) duration: bars end by it (each at least minDuration long, starting by
    // duration - minDuration), markers, the loop range and the playhead within it. The rows whose
    // bars changed.
    std::vector<std::string> clampToDuration(Model& model, float duration);

    // ---- time ----

    // `t` on the frame grid (fps 0: unchanged)
    float snapToFrame(float t, float fps);
    // `frames` frames on from t (negative: back), from the grid's frame at or past t, in [0, duration]
    float stepFrames(float t, int frames, float fps, float duration);
    // the playhead for the pointer at x: in [0, duration], on the frame grid
    float scrubTime(const Model& model, const View& view, float x);

    // ---- what the widget reports ----

    struct BarValue {
        std::string row;
        float start = 0.0f;
        float duration = 0.0f;
        std::string marker;                 // the marker it follows after the edit ("" none)
        float offset = 0.0f;                // start - the marker's time (0 when it follows none)
        bool operator==(const BarValue&) const = default;
    };

    BarValue barValue(const Model& model, const Row& row);

    enum class EditKind : uint8_t {
        Bars,           // bars moved or retimed: `bars`
        Markers,        // a marker moved: `markers` (one) and the bars following it: `bars`
        Order,          // the rows reordered: `order`, every row id front first
        RenameRow,      // `ids` (one) renamed to `name`
        AddMarker,      // `markers` (one, its new id)
        RenameMarker,   // `markers` (one, its new name)
        DeleteMarkers,  // `ids`; the bars that followed them, now following none: `bars`
        DeleteRows,     // `ids`: the host removes them (the widget does not)
        ClampBars       // the duration changed (Model::duration): `bars` and `markers` it clamped
    };

    // One edit, with the phases of FieldEdit.h: a gesture is Begin (the values as they were),
    // Changing (live values), then Committed (final values) or Cancelled (the values as they were,
    // already back in the model: Esc, or a drag that ended where it began). A one-shot edit is
    // Applied. The host makes one undo step per gesture, merging by mergeKey().
    struct Edit {
        ui::EditPhase phase = ui::EditPhase::None;
        EditKind kind = EditKind::Bars;
        uint32_t gesture = 0;
        std::string label;                  // a step name: "Move Bars", "Move Marker", ...
        std::vector<BarValue> bars;
        std::vector<Marker> markers;
        std::vector<std::string> order;
        std::vector<std::string> ids;
        std::string name;

        std::string mergeKey() const { return "timelinebars." + std::to_string(gesture); }
    };

    // the duration change of clampToDuration as an Applied edit (the host commits it with its
    // own duration change, one undo step)
    Edit clampEdit(Model& model, float duration, uint32_t gesture);

    struct Modifiers {
        bool noSnap = false;                // Ctrl
        bool detach = false;                // Alt: the dragged bars stop following their marker
    };

    enum class GestureKind : uint8_t { None, Move, Retime, Marker, Reorder };

    // A drag in flight: the model as it began, what moves, and the phases reported. Begin is reported
    // with the first update that changes anything, so a click without a move records nothing.
    class Gesture {
    public:
        GestureKind kind() const { return gestureKind; }
        bool active() const { return gestureKind != GestureKind::None; }
        bool reported() const { return began; }
        uint32_t id() const { return gestureId; }
        // the target the last update snapped to (kind None: none)
        const SnapResult& snap() const { return lastSnap; }
        // the rows moving (Move, Retime, Reorder) or following the marker (Marker)
        const std::vector<std::string>& rows() const { return moving; }
        const std::string& marker() const { return markerId; }
        const Model& startModel() const { return original; }

        // a bar's body: the selection moves when `row` is selected, else `row` alone
        void beginMove(const Model& model, const std::string& row, float time, uint32_t id);
        // an edge: of every selected bar when `row` is selected, else of `row`
        void beginRetime(const Model& model, const std::string& row, Edge edge, float time, uint32_t id);
        void beginMarker(const Model& model, const std::string& marker, float time, uint32_t id);
        // a row's header: the selected rows when `row` is selected, else `row`
        void beginReorder(const Model& model, const std::string& row, uint32_t id);

        // the pointer at `time` (Move, Retime, Marker)
        void update(Model& model, const View& view, float time, const Modifiers& modifiers, std::vector<Edit>& out);
        // the pointer over the gap `gap` (Reorder)
        void updateReorder(Model& model, int gap, std::vector<Edit>& out);
        void commit(Model& model, std::vector<Edit>& out);
        // Esc: the model exactly as the gesture found it
        void cancel(Model& model, std::vector<Edit>& out);

    private:
        GestureKind gestureKind = GestureKind::None;
        uint32_t gestureId = 0;
        Model original;
        std::vector<std::string> moving;
        std::string markerId;
        Edge edge = Edge::Start;
        float anchorTime = 0.0f;
        bool began = false;
        SnapResult lastSnap;
        Edit lastReported;

        void start(const Model& model, GestureKind kind, uint32_t id);
        Edit makeEdit(const Model& model, ui::EditPhase phase) const;
        void report(const Model& model, std::vector<Edit>& out);
        void reset();
    };

}
