// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract
// - Purpose: what the pointing device did this frame beyond ImGui's mouse wheel: a trackpad's (or
//   Magic Mouse's, or a precision touchpad's) precise scroll with its gesture phases, and the pinch,
//   rotate and smart-magnify gestures ImGui has no event for. ImGui still gets every scroll as its
//   wheel (lists and inspectors scroll as before); the canvases ask widget/CanvasNavigation.h, which
//   reads this to tell a two-finger drag (pan) from a wheel notch (zoom).
// - Fed by the platform backends: macOS from NSEvent (hasPreciseScrollingDeltas, phase,
//   momentumPhase, magnification, rotation, smart magnify; editor/backend/BackendMac.mm), Windows
//   from WM_MOUSEWHEEL deltas that are not whole notches (editor/backend/BackendWin.cpp), Linux from
//   XInput2 smooth scrolling of a touchpad and XI 2.4 pinch gestures (editor/backend/BackendLinux.cpp).
//   A platform that tells nothing leaves it empty: every scroll is then a wheel, as before.
// - beginFrame() publishes what arrived since the previous call; frame() is that until the next.
// - Scroll units: points (ImGui's units) of content movement, natural scrolling already applied by
//   the system (+x: the content moves right, +y: the content moves down), so 100 points is one
//   wheel notch (ImGui's scale for precise deltas).
// - Thread-safety: main thread only (the backends' event handlers and the UI run there).

#pragma once

#include <cstdint>

namespace jasperengine::editor {

    // NSEventPhase's states (the other platforms report Unphased)
    enum class ScrollPhase : uint8_t { Unphased, MayBegin, Began, Changed, Ended, Cancelled };

    struct PointerGestureFrame {
        // precise scroll, in points of content movement (see the contract)
        float scrollX = 0.0f;
        float scrollY = 0.0f;
        bool precise = false;          // a precise scroll arrived this frame
        bool momentum = false;         // every precise scroll of this frame was inertial (fingers lifted)
        bool newGesture = false;       // a precise scroll gesture started this frame
        bool momentumStopped = false;  // fingers touched down to stop an inertial scroll
        uint32_t gestureId = 0;        // the latest precise scroll gesture (counts up)
        // pinch: the product of this frame's magnification steps (1: none, 2: twice as large)
        float magnify = 1.0f;
        // rotate gesture, degrees counter-clockwise
        float rotate = 0.0f;
        // two-finger double tap (macOS smart magnify)
        bool smartMagnify = false;

        bool any() const { return precise || magnify != 1.0f || rotate != 0.0f || smartMagnify || momentumStopped; }
    };

    class PointerGestures {
    public:
        // A precise scroll, points (see the contract). `seconds` is a monotonic time: a scroll more
        // than gestureGap() after the previous one starts a new gesture on platforms without phases.
        static void addPreciseScroll(float x, float y, ScrollPhase phase, bool momentum, double seconds);
        // One magnification step: the content grows by 1 + amount (NSEvent.magnification)
        static void addMagnify(float amount);
        static void addRotate(float degrees);
        static void addSmartMagnify();

        static void beginFrame();
        static const PointerGestureFrame& frame();
        // drops what is pending and published (tests, a backend shutting down)
        static void reset();

        static constexpr double gestureGap() { return 0.25; }
        static constexpr float pointsPerNotch() { return 100.0f; }
    };

}
