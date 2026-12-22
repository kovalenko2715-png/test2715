// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract
// - Purpose: one navigation model for every pannable or zoomable view of the editor (the Scene
//   view, graph, curve, timeline, sprite, texture and canvas editors): a mouse wheel zooms as it
//   always did; on a trackpad a pinch zooms, a two-finger drag pans, Ctrl/Cmd + two-finger drag
//   zooms (a Windows precision touchpad's pinch arrives that way), Alt/Option + two-finger drag
//   orbits a 3D view (pans elsewhere), Shift + two-finger drag pans along one axis. Lists and
//   inspectors keep ImGui's own scrolling of the same events.
// - Preferences > Scene View > Two-Finger Drag = Zoom (AppSettings::getSceneViewSettings) gives a
//   two-finger drag the old meaning: it acts as the wheel, so it zooms.
// - Inertial scrolling: a two-finger drag belongs to the view it started over. Its momentum stops
//   moving that view when the pointer leaves it or a modifier changes, and never spills into
//   another view; a drag that started over a list never pans a view.
// - decide() is the pure rule (unit tested with synthetic gesture frames); canvasNavigation() feeds
//   it this frame's PointerGestures, ImGui's wheel and modifiers and the preference.
// - Thread-safety: main thread only.

#pragma once

#include "util/PointerGestures.h"

#include <cstdint>
#include <unordered_map>

namespace jasperengine::editor {

    enum class TwoFingerDrag : uint8_t { Pan, Zoom };

    struct CanvasNavOptions {
        // Alt/Option + two-finger drag and the rotate gesture orbit (a 3D view); else they pan / do nothing
        bool orbit = false;
        // the view zooms in whole steps (pixel zoom, a step per notch): a pinch's fraction carries over
        bool stepped = false;
    };

    struct CanvasNavInput {
        PointerGestureFrame gestures;
        float wheelX = 0.0f;           // ImGui's MouseWheelH, MouseWheel
        float wheelY = 0.0f;
        bool primary = false;          // Ctrl, or Cmd on macOS
        bool shift = false;
        bool alt = false;
        TwoFingerDrag twoFingerDrag = TwoFingerDrag::Pan;
    };

    struct CanvasNav {
        // A mouse wheel, as ImGui's MouseWheel / MouseWheelH were (0 when the scroll was a trackpad's,
        // unless Two-Finger Drag = Zoom): the view keeps its wheel behaviour, modifiers included
        float wheelX = 0.0f;
        float wheelY = 0.0f;
        // trackpad zoom in wheel notches (+ zooms in): a pinch, Ctrl/Cmd + two-finger drag
        float zoom = 0.0f;
        // screen points the content moves (as a middle-button drag's mouse delta)
        float panX = 0.0f;
        float panY = 0.0f;
        // screen points of orbit (as a middle-button orbit drag's mouse delta), with CanvasNavOptions::orbit
        float orbitX = 0.0f;
        float orbitY = 0.0f;
        // degrees counter-clockwise (rotate gesture), with CanvasNavOptions::orbit
        float rotate = 0.0f;
        // two-finger double tap: frame what is selected (or everything)
        bool frame = false;

        bool moved() const { return zoom != 0.0f || panX != 0.0f || panY != 0.0f || orbitX != 0.0f || orbitY != 0.0f || rotate != 0.0f; }
        // the zoom of the wheel and the trackpad together, in notches (+ zooms in)
        float zoomNotches() const { return wheelY + zoom; }
    };

    // What a precise scroll gesture is doing, shared by the views (one gesture at a time)
    struct CanvasNavState {
        uint32_t gestureId = 0;
        uint32_t owner = 0;            // the view that claimed the gesture (0: none, or a list)
        bool primary = false, shift = false, alt = false;
        int axis = -1;                 // Shift's axis: -1 not chosen, 0 x, 1 y
        std::unordered_map<uint32_t, float> stepRemainder;
    };

    // The view `id` (nonzero) this frame; `hovered`: the pointer is over it
    CanvasNav decideCanvasNav(const CanvasNavInput& input, uint32_t id, bool hovered, const CanvasNavOptions& options,
                              CanvasNavState& state);

    // decideCanvasNav() with this frame's PointerGestures, ImGui's wheel and modifiers and the preference
    CanvasNav canvasNavigation(uint32_t id, bool hovered, const CanvasNavOptions& options = {});
    // ImGui's MouseWheel when a wheel turned it (or Two-Finger Drag = Zoom), 0 when it was a trackpad's
    // two-finger drag: for a modifier + wheel gesture beside a view's navigation (Ctrl+wheel cycles picks)
    float canvasMouseWheel();
    // the shared state canvasNavigation() uses (tests reset it)
    CanvasNavState& canvasNavState();

}
