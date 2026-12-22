// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "widget/CanvasNavigation.h"

#include "AppSettings.h"

#include "imgui.h"

#include <cmath>

namespace jasperengine::editor {

namespace {

// a pinch that doubles the content zooms as far as this many wheel notches of the views that zoom
// 1.15x a notch (the graph canvas, the image viewer)
constexpr float PINCH_ZOOM_PER_NOTCH = 1.15f;

}

CanvasNav decideCanvasNav(const CanvasNavInput& input, uint32_t id, bool hovered, const CanvasNavOptions& options,
                          CanvasNavState& state) {
    CanvasNav nav;
    // 0 is "no view" in the state
    if (id == 0) return nav;
    const PointerGestureFrame& g = input.gestures;
    const bool owned = state.owner == id && state.gestureId == g.gestureId;
    if (!hovered) {
        // the pointer left the view: its gesture's momentum does not follow it back in
        if (owned && g.precise && g.momentum) state.owner = 0;
        return nav;
    }

    if (!g.precise || input.twoFingerDrag == TwoFingerDrag::Zoom) {
        nav.wheelX = input.wheelX;
        nav.wheelY = input.wheelY;
    } else {
        if (g.newGesture && state.gestureId != g.gestureId) {
            // the view the gesture starts over owns it; one that starts over a list leaves the views alone
            state.gestureId = g.gestureId;
            state.owner = id;
            state.primary = input.primary;
            state.shift = input.shift;
            state.alt = input.alt;
            state.axis = -1;
        }
        if (state.owner == id && state.gestureId == g.gestureId &&
            (input.primary != state.primary || input.shift != state.shift || input.alt != state.alt)) {
            if (g.momentum) {
                // a modifier changed after the fingers lifted: the drift stops
                state.owner = 0;
            } else {
                // fingers still down: the gesture changes meaning
                state.primary = input.primary;
                state.shift = input.shift;
                state.alt = input.alt;
                state.axis = -1;
            }
        }
        if (state.owner == id && state.gestureId == g.gestureId) {
            float x = g.scrollX;
            float y = g.scrollY;
            if (state.primary) {
                nav.zoom = y / PointerGestures::pointsPerNotch();
            } else if (state.alt && options.orbit) {
                nav.orbitX = x;
                nav.orbitY = y;
            } else {
                if (state.shift) {
                    if (state.axis < 0 && (x != 0.0f || y != 0.0f)) state.axis = std::fabs(x) >= std::fabs(y) ? 0 : 1;
                    if (state.axis == 0) y = 0.0f;
                    if (state.axis == 1) x = 0.0f;
                }
                nav.panX = x;
                nav.panY = y;
            }
        }
    }

    if (g.magnify != 1.0f && g.magnify > 0.0f) {
        nav.zoom += std::log(g.magnify) / std::log(PINCH_ZOOM_PER_NOTCH);
    }
    if (options.orbit) nav.rotate = g.rotate;
    nav.frame = g.smartMagnify;

    if (options.stepped && nav.zoom != 0.0f) {
        float& remainder = state.stepRemainder[id];
        // turning back starts from zero, so the first notch back is as far as the first one forward
        if (remainder * nav.zoom < 0.0f) remainder = 0.0f;
        remainder += nav.zoom;
        const float steps = std::trunc(remainder);
        remainder -= steps;
        nav.zoom = steps;
    }
    return nav;
}

CanvasNavState& canvasNavState() {
    static CanvasNavState state;
    return state;
}

float canvasMouseWheel() {
    const bool trackpad = PointerGestures::frame().precise && !AppSettings::getSceneViewSettings().twoFingerZoom;
    return trackpad ? 0.0f : ImGui::GetIO().MouseWheel;
}

CanvasNav canvasNavigation(uint32_t id, bool hovered, const CanvasNavOptions& options) {
    const ImGuiIO& io = ImGui::GetIO();
    CanvasNavInput input;
    input.gestures = PointerGestures::frame();
    input.wheelX = io.MouseWheelH;
    input.wheelY = io.MouseWheel;
    input.primary = io.KeyCtrl || io.KeySuper;
    input.shift = io.KeyShift;
    input.alt = io.KeyAlt;
    input.twoFingerDrag = AppSettings::getSceneViewSettings().twoFingerZoom ? TwoFingerDrag::Zoom : TwoFingerDrag::Pan;
    return decideCanvasNav(input, id, hovered, options, canvasNavState());
}

}
