// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The navigation rule every pannable view shares (widget/CanvasNavigation.h), fed synthetic
// trackpad frames: a wheel zooms, a two-finger drag pans, a pinch zooms, Ctrl/Cmd zooms, Alt/Option
// orbits a 3D view, Shift keeps one axis, and inertia stays with the view the drag started over

#include "widget/CanvasNavigation.h"

#include <gtest/gtest.h>

#include <cmath>

namespace CanvasNavigationTest_cpp {

using namespace jasperengine::editor;

namespace {

    constexpr uint32_t VIEW = 7;
    constexpr uint32_t OTHER_VIEW = 9;

    CanvasNavInput wheel(float notches) {
        CanvasNavInput input;
        input.wheelY = notches;
        return input;
    }

    // a precise scroll frame as PointerGestures publishes it, with ImGui's wheel at a hundredth
    CanvasNavInput scroll(float x, float y, uint32_t gesture, bool newGesture, bool momentum = false) {
        CanvasNavInput input;
        input.gestures.precise = true;
        input.gestures.scrollX = x;
        input.gestures.scrollY = y;
        input.gestures.gestureId = gesture;
        input.gestures.newGesture = newGesture;
        input.gestures.momentum = momentum;
        input.wheelX = x * 0.01f;
        input.wheelY = y * 0.01f;
        return input;
    }

    CanvasNavInput pinch(float magnify) {
        CanvasNavInput input;
        input.gestures.magnify = magnify;
        return input;
    }

    CanvasNavOptions orbitView() {
        CanvasNavOptions options;
        options.orbit = true;
        return options;
    }

}

TEST(CanvasNavigation, AWheelKeepsItsMeaning) {
    CanvasNavState state;
    CanvasNavInput input = wheel(-2.0f);
    input.wheelX = 1.0f;
    input.primary = true;
    const CanvasNav nav = decideCanvasNav(input, VIEW, true, {}, state);
    EXPECT_FLOAT_EQ(nav.wheelY, -2.0f);
    EXPECT_FLOAT_EQ(nav.wheelX, 1.0f);
    EXPECT_FLOAT_EQ(nav.zoom, 0.0f);
    EXPECT_FLOAT_EQ(nav.zoomNotches(), -2.0f);
    EXPECT_FALSE(nav.moved());
    // not over the view: nothing
    EXPECT_FLOAT_EQ(decideCanvasNav(wheel(1.0f), VIEW, false, {}, state).wheelY, 0.0f);
}

TEST(CanvasNavigation, ATwoFingerDragPansAndDoesNotZoom) {
    CanvasNavState state;
    CanvasNav nav = decideCanvasNav(scroll(12.0f, -30.0f, 1, true), VIEW, true, orbitView(), state);
    EXPECT_FLOAT_EQ(nav.panX, 12.0f);
    EXPECT_FLOAT_EQ(nav.panY, -30.0f);
    EXPECT_FLOAT_EQ(nav.wheelY, 0.0f) << "ImGui's wheel of a trackpad drag is not a zoom";
    EXPECT_FLOAT_EQ(nav.zoomNotches(), 0.0f);
    EXPECT_FLOAT_EQ(nav.orbitX, 0.0f);
    nav = decideCanvasNav(scroll(-5.0f, 6.0f, 1, false), VIEW, true, orbitView(), state);
    EXPECT_FLOAT_EQ(nav.panX, -5.0f);
    EXPECT_FLOAT_EQ(nav.panY, 6.0f);
}

TEST(CanvasNavigation, ModifiersZoomOrbitAndConstrain) {
    // Ctrl/Cmd: zoom (a Windows touchpad's pinch comes so), 100 points a notch, + up
    {
        CanvasNavState state;
        CanvasNavInput input = scroll(40.0f, 250.0f, 1, true);
        input.primary = true;
        const CanvasNav nav = decideCanvasNav(input, VIEW, true, {}, state);
        EXPECT_FLOAT_EQ(nav.zoom, 2.5f);
        EXPECT_FLOAT_EQ(nav.panX, 0.0f);
        EXPECT_FLOAT_EQ(nav.panY, 0.0f);
    }
    // Alt/Option: orbit in a 3D view, pan elsewhere
    {
        CanvasNavState state;
        CanvasNavInput input = scroll(20.0f, -10.0f, 1, true);
        input.alt = true;
        const CanvasNav nav = decideCanvasNav(input, VIEW, true, orbitView(), state);
        EXPECT_FLOAT_EQ(nav.orbitX, 20.0f);
        EXPECT_FLOAT_EQ(nav.orbitY, -10.0f);
        EXPECT_FLOAT_EQ(nav.panX, 0.0f);
        CanvasNavState flat;
        const CanvasNav pan = decideCanvasNav(input, VIEW, true, {}, flat);
        EXPECT_FLOAT_EQ(pan.panX, 20.0f);
        EXPECT_FLOAT_EQ(pan.orbitX, 0.0f);
    }
    // Shift: the axis the drag started along, for the whole drag
    {
        CanvasNavState state;
        CanvasNavInput input = scroll(30.0f, 4.0f, 1, true);
        input.shift = true;
        CanvasNav nav = decideCanvasNav(input, VIEW, true, {}, state);
        EXPECT_FLOAT_EQ(nav.panX, 30.0f);
        EXPECT_FLOAT_EQ(nav.panY, 0.0f);
        input = scroll(2.0f, 25.0f, 1, false);
        input.shift = true;
        nav = decideCanvasNav(input, VIEW, true, {}, state);
        EXPECT_FLOAT_EQ(nav.panX, 2.0f);
        EXPECT_FLOAT_EQ(nav.panY, 0.0f);
    }
}

TEST(CanvasNavigation, APinchZoomsInWheelNotches) {
    CanvasNavState state;
    CanvasNav nav = decideCanvasNav(pinch(1.15f * 1.15f), VIEW, true, {}, state);
    EXPECT_NEAR(nav.zoom, 2.0f, 1e-4f);
    nav = decideCanvasNav(pinch(1.0f / 1.15f), VIEW, true, {}, state);
    EXPECT_NEAR(nav.zoom, -1.0f, 1e-4f);
    EXPECT_FLOAT_EQ(decideCanvasNav(pinch(2.0f), VIEW, false, {}, state).zoom, 0.0f) << "only over the view";
}

TEST(CanvasNavigation, InertiaStopsWhenThePointerLeavesOrAModifierChanges) {
    {
        CanvasNavState state;
        decideCanvasNav(scroll(0.0f, 10.0f, 1, true), VIEW, true, {}, state);
        EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 8.0f, 1, false, true), VIEW, true, {}, state).panY, 8.0f);
        // the pointer left: the drift does not pan, nor resume when it comes back
        EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 6.0f, 1, false, true), VIEW, false, {}, state).panY, 0.0f);
        EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 4.0f, 1, false, true), VIEW, true, {}, state).panY, 0.0f);
    }
    {
        CanvasNavState state;
        decideCanvasNav(scroll(0.0f, 10.0f, 1, true), VIEW, true, {}, state);
        CanvasNavInput input = scroll(0.0f, 8.0f, 1, false, true);
        input.primary = true;
        const CanvasNav nav = decideCanvasNav(input, VIEW, true, {}, state);
        EXPECT_FLOAT_EQ(nav.zoom, 0.0f) << "Cmd pressed during the drift does not zoom";
        EXPECT_FLOAT_EQ(nav.panY, 0.0f);
    }
    {
        // fingers still down: the modifier changes what the drag does
        CanvasNavState state;
        decideCanvasNav(scroll(0.0f, 10.0f, 1, true), VIEW, true, {}, state);
        CanvasNavInput input = scroll(0.0f, 100.0f, 1, false);
        input.primary = true;
        const CanvasNav nav = decideCanvasNav(input, VIEW, true, {}, state);
        EXPECT_FLOAT_EQ(nav.zoom, 1.0f);
        EXPECT_FLOAT_EQ(nav.panY, 0.0f);
    }
}

TEST(CanvasNavigation, ADragBelongsToTheViewItStartedOver) {
    CanvasNavState state;
    // started over a list (no view hovered): no view pans with it, inertia included
    decideCanvasNav(scroll(0.0f, 10.0f, 1, true), VIEW, false, {}, state);
    EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 10.0f, 1, false), VIEW, true, {}, state).panY, 0.0f);
    EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 10.0f, 1, false, true), VIEW, true, {}, state).panY, 0.0f);
    // started over one view: another view under the pointer later does not take it
    decideCanvasNav(scroll(0.0f, 10.0f, 2, true), OTHER_VIEW, true, {}, state);
    EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 10.0f, 2, true), VIEW, true, {}, state).panY, 0.0f);
    EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 5.0f, 2, false, true), VIEW, true, {}, state).panY, 0.0f);
    // the next drag over the view is its own
    EXPECT_FLOAT_EQ(decideCanvasNav(scroll(0.0f, 3.0f, 3, true), VIEW, true, {}, state).panY, 3.0f);
    // a view of id 0 never takes part
    EXPECT_FALSE(decideCanvasNav(scroll(0.0f, 3.0f, 4, true), 0, true, {}, state).moved());
}

TEST(CanvasNavigation, TwoFingerDragZoomGivesTheOldMeaning) {
    CanvasNavState state;
    CanvasNavInput input = scroll(10.0f, 200.0f, 1, true);
    input.twoFingerDrag = TwoFingerDrag::Zoom;
    const CanvasNav nav = decideCanvasNav(input, VIEW, true, {}, state);
    EXPECT_FLOAT_EQ(nav.wheelY, 2.0f) << "the drag acts as ImGui's wheel did";
    EXPECT_FLOAT_EQ(nav.wheelX, 0.1f);
    EXPECT_FALSE(nav.moved());
    input = pinch(1.15f);
    input.twoFingerDrag = TwoFingerDrag::Zoom;
    EXPECT_NEAR(decideCanvasNav(input, VIEW, true, {}, state).zoom, 1.0f, 1e-4f) << "a pinch still zooms";
}

TEST(CanvasNavigation, SteppedViewsCarryAPinchsFraction) {
    CanvasNavState state;
    CanvasNavOptions stepped;
    stepped.stepped = true;
    const float third = std::pow(1.15f, 0.4f);
    EXPECT_FLOAT_EQ(decideCanvasNav(pinch(third), VIEW, true, stepped, state).zoom, 0.0f);
    EXPECT_FLOAT_EQ(decideCanvasNav(pinch(third), VIEW, true, stepped, state).zoom, 0.0f);
    EXPECT_FLOAT_EQ(decideCanvasNav(pinch(third), VIEW, true, stepped, state).zoom, 1.0f);
    // turning back starts from zero
    EXPECT_FLOAT_EQ(decideCanvasNav(pinch(1.0f / third), VIEW, true, stepped, state).zoom, 0.0f);
    EXPECT_FLOAT_EQ(decideCanvasNav(pinch(1.0f / (third * third * third)), VIEW, true, stepped, state).zoom, -1.0f);
}

TEST(CanvasNavigation, RotateOrbitsA3DViewAndADoubleTapFrames) {
    CanvasNavState state;
    CanvasNavInput input;
    input.gestures.rotate = 15.0f;
    input.gestures.smartMagnify = true;
    CanvasNav nav = decideCanvasNav(input, VIEW, true, orbitView(), state);
    EXPECT_FLOAT_EQ(nav.rotate, 15.0f);
    EXPECT_TRUE(nav.frame);
    nav = decideCanvasNav(input, VIEW, true, {}, state);
    EXPECT_FLOAT_EQ(nav.rotate, 0.0f) << "a flat view does not turn";
    EXPECT_TRUE(nav.frame);
}

}  // namespace CanvasNavigationTest_cpp
