// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "util/PointerGestures.h"

namespace jasperengine::editor {

namespace {

struct PointerGestureFeed {
    PointerGestureFrame pending;
    PointerGestureFrame published;
    uint32_t gestureCounter = 0;
    double lastPreciseSeconds = -1.0;
    // the pending frame got a precise scroll that was not inertial
    bool pendingDirect = false;
    // fingers are on the surface (between Began and Ended) on a platform with phases
    bool touching = false;
};

PointerGestureFeed& pointerGestureFeed() {
    static PointerGestureFeed instance;
    return instance;
}

}

void PointerGestures::addPreciseScroll(float x, float y, ScrollPhase phase, bool momentum, double seconds) {
    PointerGestureFeed& f = pointerGestureFeed();
    PointerGestureFrame& p = f.pending;
    if (phase == ScrollPhase::MayBegin) {
        // fingers resting on the surface: an inertial scroll stops, no movement yet
        p.momentumStopped = true;
        return;
    }
    // macOS 12.1+: the release of a two-finger tap that stopped an inertial scroll carries
    // spurious large deltas (imgui_impl_osx drops it too)
    if (phase == ScrollPhase::Cancelled) {
        f.touching = false;
        return;
    }
    bool started = false;
    if (phase == ScrollPhase::Began) {
        started = true;
        f.touching = true;
    } else if (phase == ScrollPhase::Unphased && !momentum && !f.touching) {
        // no phases (Windows, Linux, older macOS devices): a pause separates gestures
        started = f.lastPreciseSeconds < 0.0 || seconds - f.lastPreciseSeconds > gestureGap();
    }
    if (phase == ScrollPhase::Ended) f.touching = false;
    f.lastPreciseSeconds = seconds;
    if (started) {
        f.gestureCounter++;
        p.newGesture = true;
    }
    p.gestureId = f.gestureCounter;
    p.scrollX += x;
    p.scrollY += y;
    if (!momentum) f.pendingDirect = true;
    p.precise = true;
    p.momentum = !f.pendingDirect;
}

void PointerGestures::addMagnify(float amount) {
    // a step of -1 or below would flip or collapse the content: a broken event
    if (!(amount > -0.95f && amount < 10.0f)) return;
    pointerGestureFeed().pending.magnify *= 1.0f + amount;
}

void PointerGestures::addRotate(float degrees) {
    pointerGestureFeed().pending.rotate += degrees;
}

void PointerGestures::addSmartMagnify() {
    pointerGestureFeed().pending.smartMagnify = true;
}

void PointerGestures::beginFrame() {
    PointerGestureFeed& f = pointerGestureFeed();
    f.published = f.pending;
    if (!f.published.precise) f.published.gestureId = f.gestureCounter;
    f.pending = PointerGestureFrame();
    f.pending.gestureId = f.gestureCounter;
    f.pendingDirect = false;
}

const PointerGestureFrame& PointerGestures::frame() {
    return pointerGestureFeed().published;
}

void PointerGestures::reset() {
    pointerGestureFeed() = PointerGestureFeed();
}

}
