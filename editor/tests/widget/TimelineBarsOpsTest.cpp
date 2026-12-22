// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The bar timeline's model layer (docs/specs/VFX-visual-effects.md R64-R67, D13, AC37)

#include "widget/TimelineBarsOps.h"

#include <gtest/gtest.h>

#include <algorithm>

namespace TimelineBarsOpsTest_cpp {

// only the timeline's names: the engine's own Model would make a bare Model ambiguous
using namespace jasperengine::editor::timelinebars;
using jasperengine::editor::ui::EditPhase;

namespace {

    Row timelineBarsRow(const std::string& id, float start, float duration, const std::string& marker = std::string()) {
        Row r;
        r.id = id;
        r.name = id;
        r.bar.start = start;
        r.bar.duration = duration;
        r.bar.marker = marker;
        return r;
    }

    // a 0..1, b 2..3, c 6..6.5 following the marker m1 at 5.5; the playhead at 8 of 10 s
    Model timelineBarsModel() {
        Model m;
        m.duration = 10.0f;
        m.playhead = 8.0f;
        m.fps = 30.0f;
        m.rows = {timelineBarsRow("a", 0.0f, 1.0f), timelineBarsRow("b", 2.0f, 1.0f), timelineBarsRow("c", 6.0f, 0.5f, "m1")};
        m.markers = {{"m1", "Hit", 5.5f}};
        m.snap.ticks = false;
        return m;
    }

    // 100 px a second from t = 0 at x = 100 (the header column is 100 px)
    View timelineBarsView() {
        View v;
        v.t0 = 0.0f;
        v.scale = 100.0f;
        v.x0 = 100.0f;
        v.x1 = 1100.0f;
        return v;
    }

    Layout timelineBarsLayout() {
        Layout l;
        l.x0 = 0.0f;
        l.y0 = 0.0f;
        l.x1 = 1100.0f;
        l.y1 = 400.0f;
        l.headerWidth = 100.0f;
        l.rulerHeight = 20.0f;
        l.markerHeight = 20.0f;
        l.rowHeight = 20.0f;
        l.iconWidth = 20.0f;
        return l;
    }

    float timelineBarsRowY(const Layout& l, int row) {
        return l.rowTop(row) + l.rowHeight * 0.5f;
    }

    Modifiers timelineBarsNoSnap() {
        Modifiers m;
        m.noSnap = true;
        return m;
    }

}

TEST(TimelineBarsOps, HitTestFindsBodyEdgesHeaderRulerAndMarkers) {
    const Model model = timelineBarsModel();
    const View view = timelineBarsView();
    const Layout layout = timelineBarsLayout();
    const float y0 = timelineBarsRowY(layout, 0);
    // a spans x 100..200
    Hit hit = hitTest(model, view, layout, 150.0f, y0, 6.0f, 5.0f);
    EXPECT_EQ(hit.part, Part::BarBody);
    EXPECT_EQ(hit.row, 0);
    EXPECT_NEAR(hit.time, 0.5f, 1e-5f);
    EXPECT_EQ(hitTest(model, view, layout, 103.0f, y0, 6.0f, 5.0f).part, Part::BarStart);
    EXPECT_EQ(hitTest(model, view, layout, 197.0f, y0, 6.0f, 5.0f).part, Part::BarEnd);
    EXPECT_EQ(hitTest(model, view, layout, 250.0f, y0, 6.0f, 5.0f).part, Part::Track);
    // the header: eye, solo, then the name
    EXPECT_EQ(hitTest(model, view, layout, 5.0f, y0, 6.0f, 5.0f).part, Part::Eye);
    EXPECT_EQ(hitTest(model, view, layout, 25.0f, y0, 6.0f, 5.0f).part, Part::Solo);
    hit = hitTest(model, view, layout, 60.0f, timelineBarsRowY(layout, 2), 6.0f, 5.0f);
    EXPECT_EQ(hit.part, Part::Name);
    EXPECT_EQ(hit.row, 2);
    // the ruler, the marker's flag at x 650, the lane beside it
    EXPECT_EQ(hitTest(model, view, layout, 300.0f, 10.0f, 6.0f, 5.0f).part, Part::Ruler);
    hit = hitTest(model, view, layout, 652.0f, 30.0f, 6.0f, 5.0f);
    EXPECT_EQ(hit.part, Part::Marker);
    EXPECT_EQ(hit.marker, 0);
    EXPECT_EQ(hitTest(model, view, layout, 700.0f, 30.0f, 6.0f, 5.0f).part, Part::MarkerLane);
    // below the rows: track space with no row
    hit = hitTest(model, view, layout, 300.0f, 300.0f, 6.0f, 5.0f);
    EXPECT_EQ(hit.part, Part::Track);
    EXPECT_EQ(hit.row, -1);
    // outside the widget
    EXPECT_EQ(hitTest(model, view, layout, 1200.0f, y0, 6.0f, 5.0f).part, Part::None);
}

TEST(TimelineBarsOps, NarrowBarIsMovedByItsBodyAndRetimedJustOutside) {
    View view = timelineBarsView();
    view.x0 = 0.0f;
    Bar bar;
    bar.start = 1.0f;
    bar.duration = 0.02f;   // 2 px at x 100..102
    EXPECT_EQ(hitBar(bar, view, 101.0f, 6.0f), BarPart::Body);
    // the body is at least edgePx wide about the middle
    EXPECT_EQ(hitBar(bar, view, 98.5f, 6.0f), BarPart::Body);
    EXPECT_EQ(hitBar(bar, view, 103.5f, 6.0f), BarPart::Body);
    EXPECT_EQ(hitBar(bar, view, 95.0f, 6.0f), BarPart::Start);
    EXPECT_EQ(hitBar(bar, view, 107.0f, 6.0f), BarPart::End);
    EXPECT_EQ(hitBar(bar, view, 120.0f, 6.0f), BarPart::None);
    // a wide bar's edges are inside it
    bar.duration = 1.0f;    // x 100..200
    EXPECT_EQ(hitBar(bar, view, 95.0f, 6.0f), BarPart::None);
    EXPECT_EQ(hitBar(bar, view, 102.0f, 6.0f), BarPart::Start);
    EXPECT_EQ(hitBar(bar, view, 198.0f, 6.0f), BarPart::End);
    EXPECT_EQ(hitBar(bar, view, 150.0f, 6.0f), BarPart::Body);
}

TEST(TimelineBarsOps, MoveAndRetimeClampToTheTimeline) {
    const View view = timelineBarsView();
    Model model = timelineBarsModel();
    std::vector<Edit> edits;
    Gesture g;
    // a moved left of zero stays at zero: nothing changed, nothing reported
    g.beginMove(model, "a", 0.5f, 1);
    g.update(model, view, -1.5f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[0].bar.start, 0.0f);
    EXPECT_TRUE(edits.empty());
    // and past the end ends at the duration
    g.update(model, view, 20.0f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[0].bar.start, 9.0f);
    ASSERT_EQ(edits.size(), 2u);
    EXPECT_EQ(edits[0].phase, EditPhase::Begin);
    EXPECT_FLOAT_EQ(edits[0].bars[0].start, 0.0f);
    EXPECT_EQ(edits[1].phase, EditPhase::Changing);
    EXPECT_FLOAT_EQ(edits[1].bars[0].start, 9.0f);
    g.commit(model, edits);
    ASSERT_EQ(edits.size(), 3u);
    EXPECT_EQ(edits[2].phase, EditPhase::Committed);
    EXPECT_EQ(edits[2].kind, EditKind::Bars);
    EXPECT_EQ(edits[2].gesture, 1u);
    EXPECT_EQ(edits[2].mergeKey(), "timelinebars.1");
    EXPECT_FALSE(g.active());

    // b's start: left to zero, right to its end less the shortest bar
    model = timelineBarsModel();
    g.beginRetime(model, "b", Edge::Start, 2.0f, 2);
    g.update(model, view, -3.0f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[1].bar.start, 0.0f);
    EXPECT_FLOAT_EQ(model.rows[1].bar.duration, 3.0f);
    g.update(model, view, 5.0f, timelineBarsNoSnap(), edits);
    EXPECT_NEAR(model.rows[1].bar.start, 3.0f - model.minDuration, 1e-5f);
    EXPECT_NEAR(model.rows[1].bar.duration, model.minDuration, 1e-5f);
    g.cancel(model, edits);
    // b's end: right to the duration, left to the shortest bar
    g.beginRetime(model, "b", Edge::End, 3.0f, 3);
    g.update(model, view, 30.0f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[1].bar.start, 2.0f);
    EXPECT_FLOAT_EQ(model.rows[1].bar.duration, 8.0f);
    g.update(model, view, -30.0f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[1].bar.start, 2.0f);
    EXPECT_NEAR(model.rows[1].bar.duration, model.minDuration, 1e-5f);
    g.commit(model, edits);
    EXPECT_EQ(edits.back().phase, EditPhase::Committed);
    EXPECT_EQ(edits.back().label, "Retime Bar");
}

TEST(TimelineBarsOps, SnapsToEachTarget) {
    const Model model = timelineBarsModel();
    const View view = timelineBarsView();   // 8 px is 0.08 s
    const std::vector<SnapTarget> targets = snapTargets(model, {"a"}, "");
    SnapResult r = snapTime(targets, model, view, 7.95f);
    EXPECT_EQ(r.kind, SnapKind::Playhead);
    EXPECT_FLOAT_EQ(r.time, 8.0f);
    r = snapTime(targets, model, view, 5.46f);
    EXPECT_EQ(r.kind, SnapKind::Marker);
    EXPECT_FLOAT_EQ(r.time, 5.5f);
    r = snapTime(targets, model, view, 2.96f);
    EXPECT_EQ(r.kind, SnapKind::Edge);
    EXPECT_FLOAT_EQ(r.time, 3.0f);
    r = snapTime(targets, model, view, 0.03f);
    EXPECT_EQ(r.kind, SnapKind::Zero);
    EXPECT_FLOAT_EQ(r.time, 0.0f);
    r = snapTime(targets, model, view, 9.97f);
    EXPECT_EQ(r.kind, SnapKind::Duration);
    EXPECT_FLOAT_EQ(r.time, 10.0f);
    // nothing near: unchanged
    r = snapTime(targets, model, view, 4.21f);
    EXPECT_EQ(r.kind, SnapKind::None);
    EXPECT_FLOAT_EQ(r.time, 4.21f);
    // the ruler's minor ticks (0.2 s at 100 px a second)
    Model ticked = model;
    ticked.snap.ticks = true;
    r = snapTime(targets, ticked, view, 4.21f);
    EXPECT_EQ(r.kind, SnapKind::Tick);
    EXPECT_NEAR(r.time, 4.2f, 1e-5f);
    // the threshold is pixels: zoomed in 10 times, 0.05 s is too far
    View close = view;
    close.scale = 1000.0f;
    EXPECT_EQ(snapTime(targets, model, close, 7.95f).kind, SnapKind::None);
    // a dragged bar's edges are not its own targets
    const std::vector<SnapTarget> withA = snapTargets(model, {}, "");
    EXPECT_EQ(snapTime(withA, model, view, 0.97f).kind, SnapKind::Edge);
    EXPECT_EQ(snapTime(targets, model, view, 0.97f).kind, SnapKind::None);
}

TEST(TimelineBarsOps, DragSnapsAndCtrlOrTheSwitchTurnsItOff) {
    const View view = timelineBarsView();
    Model model = timelineBarsModel();
    std::vector<Edit> edits;
    Gesture g;
    // a's end lands near the marker: the bar takes 4.5..5.5
    g.beginMove(model, "a", 0.5f, 1);
    g.update(model, view, 0.5f + 4.47f, Modifiers(), edits);
    EXPECT_NEAR(model.rows[0].bar.start, 4.5f, 1e-5f);
    EXPECT_EQ(g.snap().kind, SnapKind::Marker);
    // the playhead
    g.update(model, view, 0.5f + 7.03f, Modifiers(), edits);
    EXPECT_NEAR(model.rows[0].bar.start, 7.0f, 1e-5f);
    EXPECT_EQ(g.snap().kind, SnapKind::Playhead);
    // Ctrl: where the pointer says
    g.update(model, view, 0.5f + 7.03f, timelineBarsNoSnap(), edits);
    EXPECT_NEAR(model.rows[0].bar.start, 7.03f, 1e-5f);
    EXPECT_EQ(g.snap().kind, SnapKind::None);
    g.cancel(model, edits);
    // snapping switched off in the model
    model.snap.enabled = false;
    g.beginMove(model, "a", 0.5f, 2);
    g.update(model, view, 0.5f + 7.03f, Modifiers(), edits);
    EXPECT_NEAR(model.rows[0].bar.start, 7.03f, 1e-5f);
    g.commit(model, edits);
    // a retimed end snaps to b's start
    model = timelineBarsModel();
    g.beginRetime(model, "a", Edge::End, 1.0f, 3);
    g.update(model, view, 1.96f, Modifiers(), edits);
    EXPECT_NEAR(model.rows[0].bar.duration, 2.0f, 1e-5f);
    EXPECT_EQ(g.snap().kind, SnapKind::Edge);
    g.commit(model, edits);
}

TEST(TimelineBarsOps, GroupMoveKeepsOffsetsAndClampsAsAGroup) {
    const View view = timelineBarsView();
    Model model = timelineBarsModel();
    model.rows[0].selected = true;
    model.rows[1].selected = true;
    std::vector<Edit> edits;
    Gesture g;
    g.beginMove(model, "b", 2.5f, 1);
    ASSERT_EQ(g.rows().size(), 2u);
    // a would pass zero: the group stops there
    g.update(model, view, 1.5f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[0].bar.start, 0.0f);
    EXPECT_FLOAT_EQ(model.rows[1].bar.start, 2.0f);
    // b would pass the end: the group stops with b ending at the duration
    g.update(model, view, 10.5f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[0].bar.start, 7.0f);
    EXPECT_FLOAT_EQ(model.rows[1].bar.start, 9.0f);
    EXPECT_FLOAT_EQ(model.rows[1].bar.start - model.rows[0].bar.start, 2.0f);
    // c was not selected and did not move
    EXPECT_FLOAT_EQ(model.rows[2].bar.start, 6.0f);
    g.commit(model, edits);
    ASSERT_FALSE(edits.empty());
    EXPECT_EQ(edits.back().bars.size(), 2u);
    EXPECT_EQ(edits.back().label, "Move Bars");
    // dragging an unselected bar moves it alone
    g.beginMove(model, "c", 6.0f, 2);
    EXPECT_EQ(g.rows(), std::vector<std::string>{"c"});
    g.cancel(model, edits);
}

TEST(TimelineBarsOps, ClickModifiersAndMarqueeSelect) {
    Model model = timelineBarsModel();
    int anchor = -1;
    clickSelect(model, 0, false, false, anchor);
    EXPECT_EQ(selectedRows(model), std::vector<std::string>{"a"});
    // Shift: a range from the anchor
    clickSelect(model, 2, true, false, anchor);
    EXPECT_EQ(selectedRows(model), (std::vector<std::string>{"a", "b", "c"}));
    // Ctrl: one flips
    clickSelect(model, 1, false, true, anchor);
    EXPECT_EQ(selectedRows(model), (std::vector<std::string>{"a", "c"}));
    clickSelect(model, 1, false, true, anchor);
    EXPECT_EQ(selectedRows(model).size(), 3u);
    // a plain click: that one alone
    clickSelect(model, 1, false, false, anchor);
    EXPECT_EQ(selectedRows(model), std::vector<std::string>{"b"});
    selectAll(model);
    EXPECT_EQ(selectedRows(model).size(), 3u);
    clearSelection(model);
    EXPECT_TRUE(selectedRows(model).empty());

    // the marquee over 0.5..2.5 on every row catches a and b
    std::vector<bool> before = {false, false, true};
    marqueeSelect(model, before, 2.5f, 0.5f, 2, 0, MarqueeMode::Replace);
    EXPECT_EQ(selectedRows(model), (std::vector<std::string>{"a", "b"}));
    marqueeSelect(model, before, 0.5f, 2.5f, 0, 2, MarqueeMode::Add);
    EXPECT_EQ(selectedRows(model), (std::vector<std::string>{"a", "b", "c"}));
    before = {true, false, true};
    marqueeSelect(model, before, 0.5f, 2.5f, 0, 2, MarqueeMode::Toggle);
    EXPECT_EQ(selectedRows(model), (std::vector<std::string>{"b", "c"}));
    // rows outside the box's rows are not caught
    marqueeSelect(model, {}, 0.0f, 10.0f, 1, 1, MarqueeMode::Replace);
    EXPECT_EQ(selectedRows(model), std::vector<std::string>{"b"});
}

TEST(TimelineBarsOps, RowReorderResults) {
    const std::vector<std::string> order = {"a", "b", "c"};
    EXPECT_EQ(reorder(order, {"c"}, 0), (std::vector<std::string>{"c", "a", "b"}));
    EXPECT_EQ(reorder(order, {"a"}, 3), (std::vector<std::string>{"b", "c", "a"}));
    EXPECT_EQ(reorder(order, {"a"}, 1), order);
    EXPECT_EQ(reorder(order, {"c", "a"}, 2), (std::vector<std::string>{"b", "a", "c"}));

    Model model = timelineBarsModel();
    model.rows[2].selected = true;
    std::vector<Edit> edits;
    Gesture g;
    g.beginReorder(model, "c", 4);
    g.updateReorder(model, 0, edits);
    EXPECT_EQ(rowOrder(model), (std::vector<std::string>{"c", "a", "b"}));
    EXPECT_TRUE(model.rows[0].selected);
    g.commit(model, edits);
    ASSERT_EQ(edits.size(), 3u);
    EXPECT_EQ(edits[0].phase, EditPhase::Begin);
    EXPECT_EQ(edits[0].order, (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_EQ(edits[2].phase, EditPhase::Committed);
    EXPECT_EQ(edits[2].kind, EditKind::Order);
    EXPECT_EQ(edits[2].order, (std::vector<std::string>{"c", "a", "b"}));

    // the gap under the pointer
    const Layout layout = timelineBarsLayout();
    EXPECT_EQ(layout.gapAt(layout.rowsY0() + 2.0f, 3), 0);
    EXPECT_EQ(layout.gapAt(layout.rowsY0() + 28.0f, 3), 1);
    EXPECT_EQ(layout.gapAt(layout.rowsY0() + 500.0f, 3), 3);
}

TEST(TimelineBarsOps, ZoomAboutAPointKeepsItsTime) {
    const View view = timelineBarsView();
    const float at = view.toTime(400.0f);
    const View in = zoomAbout(view, 400.0f, 2.0f);
    EXPECT_FLOAT_EQ(in.scale, 200.0f);
    EXPECT_NEAR(in.toTime(400.0f), at, 1e-5f);
    const View out = zoomAbout(view, 400.0f, 0.25f);
    EXPECT_NEAR(out.toTime(400.0f), at, 1e-5f);
    // the limits hold, the point too
    const View far = zoomAbout(view, 400.0f, 1e6f);
    EXPECT_FLOAT_EQ(far.scale, kMaxScale);
    EXPECT_NEAR(far.toTime(400.0f), at, 1e-5f);
    // a pan: the axis follows the pointer
    const View panned = pan(view, 50.0f);
    EXPECT_NEAR(panned.toTime(450.0f), at, 1e-5f);
    // fit: 0 and the duration at the margins
    const View fit = zoomToFit(view, 10.0f, 20.0f);
    EXPECT_NEAR(fit.toX(0.0f), 120.0f, 1e-3f);
    EXPECT_NEAR(fit.toX(10.0f), 1080.0f, 1e-3f);
}

TEST(TimelineBarsOps, TickSpacingFollowsTheZoom) {
    TickSpacing s = tickSpacing(100.0f, 70.0f);
    EXPECT_FLOAT_EQ(s.major, 1.0f);
    EXPECT_FLOAT_EQ(s.minor, 0.2f);
    s = tickSpacing(1000.0f, 70.0f);
    EXPECT_FLOAT_EQ(s.major, 0.1f);
    EXPECT_FLOAT_EQ(s.minor, 0.02f);
    s = tickSpacing(10.0f, 70.0f);
    EXPECT_FLOAT_EQ(s.major, 10.0f);
    EXPECT_FLOAT_EQ(s.minor, 2.0f);
    // as far out as it goes
    EXPECT_FLOAT_EQ(tickSpacing(0.001f, 70.0f).major, 600.0f);
    const std::vector<float> t = ticks(0.05f, 1.01f, 0.25f);
    ASSERT_EQ(t.size(), 4u);
    EXPECT_FLOAT_EQ(t[0], 0.25f);
    EXPECT_FLOAT_EQ(t[3], 1.0f);
    EXPECT_EQ(ticks(-0.5f, 0.5f, 0.5f).size(), 3u);
}

TEST(TimelineBarsOps, MarkerDragMovesItsBarsAndAltDetaches) {
    const View view = timelineBarsView();
    Model model = timelineBarsModel();
    std::vector<Edit> edits;
    Gesture g;
    g.beginMarker(model, "m1", 5.5f, 1);
    EXPECT_EQ(g.rows(), std::vector<std::string>{"c"});
    g.update(model, view, 4.5f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.markers[0].time, 4.5f);
    EXPECT_FLOAT_EQ(model.rows[2].bar.start, 5.0f);
    g.commit(model, edits);
    const Edit& moved = edits.back();
    EXPECT_EQ(moved.phase, EditPhase::Committed);
    EXPECT_EQ(moved.kind, EditKind::Markers);
    ASSERT_EQ(moved.markers.size(), 1u);
    EXPECT_FLOAT_EQ(moved.markers[0].time, 4.5f);
    ASSERT_EQ(moved.bars.size(), 1u);
    EXPECT_EQ(moved.bars[0].marker, "m1");
    EXPECT_FLOAT_EQ(moved.bars[0].offset, 0.5f);
    // the marker and its bars stay within the timeline: c ends at the duration
    g.beginMarker(model, "m1", 4.5f, 2);
    g.update(model, view, 20.0f, timelineBarsNoSnap(), edits);
    EXPECT_FLOAT_EQ(model.rows[2].bar.start, 9.5f);
    EXPECT_FLOAT_EQ(model.markers[0].time, 9.0f);
    g.cancel(model, edits);

    // dragging the bar: its offset changes, it still follows the marker
    g.beginMove(model, "c", 5.0f, 3);
    g.update(model, view, 6.0f, timelineBarsNoSnap(), edits);
    EXPECT_EQ(edits.back().bars[0].marker, "m1");
    EXPECT_FLOAT_EQ(edits.back().bars[0].offset, 1.5f);
    // Alt: it lets go
    Modifiers alt = timelineBarsNoSnap();
    alt.detach = true;
    g.update(model, view, 6.0f, alt, edits);
    EXPECT_EQ(model.rows[2].bar.marker, "");
    g.commit(model, edits);
    EXPECT_EQ(edits.back().bars[0].marker, "");
    EXPECT_FLOAT_EQ(edits.back().bars[0].offset, 0.0f);
    // the marker now moves alone
    g.beginMarker(model, "m1", 4.5f, 4);
    EXPECT_TRUE(g.rows().empty());
    g.cancel(model, edits);
}

TEST(TimelineBarsOps, MarkersAddRenameDelete) {
    Model model = timelineBarsModel();
    const std::string id = addMarker(model, 20.0f, "");
    EXPECT_EQ(id, "marker1");
    ASSERT_NE(model.findMarker(id), nullptr);
    EXPECT_FLOAT_EQ(model.findMarker(id)->time, 10.0f);
    EXPECT_EQ(model.findMarker(id)->name, "Marker 1");
    EXPECT_EQ(model.findMarker(addMarker(model, 1.0f, ""))->name, "Marker 2");
    EXPECT_TRUE(renameMarker(model, "m1", "Impact"));
    EXPECT_FALSE(renameMarker(model, "m1", ""));
    EXPECT_EQ(model.findMarker("m1")->name, "Impact");
    // deleting a marker lets its bars go where they are
    EXPECT_EQ(deleteMarkers(model, {"m1"}), std::vector<std::string>{"c"});
    EXPECT_EQ(model.findMarker("m1"), nullptr);
    EXPECT_EQ(model.rows[2].bar.marker, "");
    EXPECT_FLOAT_EQ(model.rows[2].bar.start, 6.0f);
}

TEST(TimelineBarsOps, DurationShrinkClampsBars) {
    Model model = timelineBarsModel();
    model.loop = true;
    model.loopStart = 1.0f;
    model.loopEnd = 9.0f;
    const Edit edit = clampEdit(model, 2.5f, 7);
    EXPECT_EQ(edit.phase, EditPhase::Applied);
    EXPECT_EQ(edit.kind, EditKind::ClampBars);
    ASSERT_EQ(edit.bars.size(), 2u);
    EXPECT_EQ(edit.bars[0].row, "b");
    EXPECT_EQ(edit.bars[1].row, "c");
    EXPECT_FLOAT_EQ(model.duration, 2.5f);
    // a fits and stays
    EXPECT_FLOAT_EQ(model.rows[0].bar.start, 0.0f);
    EXPECT_FLOAT_EQ(model.rows[0].bar.duration, 1.0f);
    // b ends at the duration
    EXPECT_FLOAT_EQ(model.rows[1].bar.start, 2.0f);
    EXPECT_FLOAT_EQ(model.rows[1].bar.duration, 0.5f);
    // c, past it, keeps the shortest bar at the end
    EXPECT_FLOAT_EQ(model.rows[2].bar.start, 2.5f - model.minDuration);
    EXPECT_NEAR(model.rows[2].bar.duration, model.minDuration, 1e-5f);
    ASSERT_EQ(edit.markers.size(), 1u);
    EXPECT_FLOAT_EQ(model.markers[0].time, 2.5f);
    EXPECT_FLOAT_EQ(model.loopEnd, 2.5f);
    EXPECT_FLOAT_EQ(model.playhead, 2.5f);
    // a longer duration changes no bar
    EXPECT_TRUE(clampToDuration(model, 20.0f).empty());
}

TEST(TimelineBarsOps, CancelRestoresTheExactStartingModel) {
    const View view = timelineBarsView();
    Model model = timelineBarsModel();
    model.rows[0].selected = true;
    model.rows[2].selected = true;
    const Model original = model;
    std::vector<Edit> edits;
    Gesture g;
    g.beginMove(model, "c", 6.0f, 9);
    g.update(model, view, 6.37f, Modifiers(), edits);
    Modifiers alt;
    alt.detach = true;
    g.update(model, view, 7.91f, alt, edits);
    EXPECT_FALSE(model == original);
    g.cancel(model, edits);
    EXPECT_EQ(model, original);
    ASSERT_GE(edits.size(), 3u);
    EXPECT_EQ(edits.front().phase, EditPhase::Begin);
    EXPECT_EQ(edits.back().phase, EditPhase::Cancelled);
    EXPECT_EQ(edits.back().bars, edits.front().bars);
    EXPECT_EQ(std::count_if(edits.begin(), edits.end(), [](const Edit& e) { return e.phase == EditPhase::Begin; }), 1);

    // a reorder and a marker drag too
    g.beginReorder(model, "a", 10);
    g.updateReorder(model, 3, edits);
    g.cancel(model, edits);
    EXPECT_EQ(model, original);
    g.beginMarker(model, "m1", 5.5f, 11);
    g.update(model, view, 1.0f, timelineBarsNoSnap(), edits);
    g.cancel(model, edits);
    EXPECT_EQ(model, original);

    // dragged back where it began: the gesture ends with no step
    edits.clear();
    g.beginMove(model, "a", 0.5f, 12);
    g.update(model, view, 2.0f, timelineBarsNoSnap(), edits);
    g.update(model, view, 0.5f, timelineBarsNoSnap(), edits);
    g.commit(model, edits);
    EXPECT_EQ(edits.back().phase, EditPhase::Cancelled);
    EXPECT_EQ(model, original);
}

TEST(TimelineBarsOps, FrameStepsAndScrub) {
    EXPECT_NEAR(stepFrames(0.0f, 1, 30.0f, 10.0f), 1.0f / 30.0f, 1e-6f);
    // off the grid: one step lands on the next frame that way
    EXPECT_NEAR(stepFrames(0.51f, 1, 10.0f, 10.0f), 0.6f, 1e-6f);
    EXPECT_NEAR(stepFrames(0.51f, -1, 10.0f, 10.0f), 0.5f, 1e-6f);
    EXPECT_NEAR(stepFrames(0.5f, -2, 10.0f, 10.0f), 0.3f, 1e-6f);
    // the ends hold
    EXPECT_FLOAT_EQ(stepFrames(10.0f, 1, 30.0f, 10.0f), 10.0f);
    EXPECT_FLOAT_EQ(stepFrames(0.0f, -1, 30.0f, 10.0f), 0.0f);
    EXPECT_NEAR(snapToFrame(0.51f, 10.0f), 0.5f, 1e-6f);
    EXPECT_FLOAT_EQ(snapToFrame(0.51f, 0.0f), 0.51f);
    // a scrub: on the frame grid, within the timeline
    const Model model = timelineBarsModel();
    const View view = timelineBarsView();
    EXPECT_NEAR(scrubTime(model, view, 100.0f + 251.0f), 2.5f, 1e-5f);
    EXPECT_FLOAT_EQ(scrubTime(model, view, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(scrubTime(model, view, 5000.0f), 10.0f);
}

}
