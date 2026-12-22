// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What the backends feed for a trackpad, frame by frame: precise scrolls with their phases, the
// gesture they belong to, inertia, and the pinch, rotate and smart-magnify gestures

#include "util/PointerGestures.h"

#include <gtest/gtest.h>

namespace PointerGesturesTest_cpp {

using namespace jasperengine::editor;

namespace {

    struct GestureFeedReset {
        GestureFeedReset() { PointerGestures::reset(); }
        ~GestureFeedReset() { PointerGestures::reset(); }
    };

}

TEST(PointerGestures, AFrameSumsItsScrollsAndTheNextStartsEmpty) {
    GestureFeedReset reset;
    PointerGestures::addPreciseScroll(3.0f, -4.0f, ScrollPhase::Began, false, 1.0);
    PointerGestures::addPreciseScroll(1.0f, -2.0f, ScrollPhase::Changed, false, 1.01);
    PointerGestures::beginFrame();
    const PointerGestureFrame& f = PointerGestures::frame();
    EXPECT_TRUE(f.precise);
    EXPECT_FLOAT_EQ(f.scrollX, 4.0f);
    EXPECT_FLOAT_EQ(f.scrollY, -6.0f);
    EXPECT_TRUE(f.newGesture);
    EXPECT_FALSE(f.momentum);
    const uint32_t gesture = f.gestureId;

    PointerGestures::beginFrame();
    EXPECT_FALSE(PointerGestures::frame().precise);
    EXPECT_FALSE(PointerGestures::frame().any());
    EXPECT_EQ(PointerGestures::frame().gestureId, gesture) << "an empty frame keeps the latest gesture";
}

TEST(PointerGestures, PhasesTellGesturesAndInertiaApart) {
    GestureFeedReset reset;
    PointerGestures::addPreciseScroll(0.0f, 10.0f, ScrollPhase::Began, false, 1.0);
    PointerGestures::beginFrame();
    const uint32_t first = PointerGestures::frame().gestureId;

    PointerGestures::addPreciseScroll(0.0f, 10.0f, ScrollPhase::Ended, false, 1.02);
    PointerGestures::beginFrame();
    EXPECT_FALSE(PointerGestures::frame().newGesture);

    // fingers lifted: the inertial scroll is the same gesture, marked as momentum
    PointerGestures::addPreciseScroll(0.0f, 8.0f, ScrollPhase::Unphased, true, 1.04);
    PointerGestures::beginFrame();
    EXPECT_TRUE(PointerGestures::frame().momentum);
    EXPECT_FALSE(PointerGestures::frame().newGesture);
    EXPECT_EQ(PointerGestures::frame().gestureId, first);

    // fingers down again stop it; the next drag is a new gesture
    PointerGestures::addPreciseScroll(0.0f, 0.0f, ScrollPhase::MayBegin, false, 1.5);
    PointerGestures::beginFrame();
    EXPECT_TRUE(PointerGestures::frame().momentumStopped);
    EXPECT_FALSE(PointerGestures::frame().precise);
    PointerGestures::addPreciseScroll(0.0f, 5.0f, ScrollPhase::Began, false, 1.6);
    PointerGestures::beginFrame();
    EXPECT_TRUE(PointerGestures::frame().newGesture);
    EXPECT_NE(PointerGestures::frame().gestureId, first);

    // a frame with a finger scroll and inertia is not inertial
    PointerGestures::addPreciseScroll(0.0f, 5.0f, ScrollPhase::Changed, false, 1.62);
    PointerGestures::addPreciseScroll(0.0f, 5.0f, ScrollPhase::Unphased, true, 1.63);
    PointerGestures::beginFrame();
    EXPECT_FALSE(PointerGestures::frame().momentum);
}

TEST(PointerGestures, ACancelledScrollIsDropped) {
    GestureFeedReset reset;
    // macOS: the release of the tap that stopped an inertial scroll carries a large spurious delta
    PointerGestures::addPreciseScroll(0.0f, 900.0f, ScrollPhase::Cancelled, false, 1.0);
    PointerGestures::beginFrame();
    EXPECT_FALSE(PointerGestures::frame().precise);
    EXPECT_FLOAT_EQ(PointerGestures::frame().scrollY, 0.0f);
}

TEST(PointerGestures, WithoutPhasesAPauseStartsANewGesture) {
    GestureFeedReset reset;
    // Windows and Linux report no phases
    PointerGestures::addPreciseScroll(0.0f, 30.0f, ScrollPhase::Unphased, false, 10.0);
    PointerGestures::beginFrame();
    EXPECT_TRUE(PointerGestures::frame().newGesture);
    const uint32_t first = PointerGestures::frame().gestureId;
    PointerGestures::addPreciseScroll(0.0f, 30.0f, ScrollPhase::Unphased, false, 10.0 + PointerGestures::gestureGap() * 0.5);
    PointerGestures::beginFrame();
    EXPECT_FALSE(PointerGestures::frame().newGesture);
    EXPECT_EQ(PointerGestures::frame().gestureId, first);
    PointerGestures::addPreciseScroll(0.0f, 30.0f, ScrollPhase::Unphased, false, 11.0 + PointerGestures::gestureGap());
    PointerGestures::beginFrame();
    EXPECT_TRUE(PointerGestures::frame().newGesture);
    EXPECT_NE(PointerGestures::frame().gestureId, first);
}

TEST(PointerGestures, PinchStepsMultiplyAndBrokenStepsAreIgnored) {
    GestureFeedReset reset;
    PointerGestures::addMagnify(0.5f);
    PointerGestures::addMagnify(-0.2f);
    PointerGestures::addMagnify(-1.0f);   // would collapse the content
    PointerGestures::addRotate(10.0f);
    PointerGestures::addRotate(-4.0f);
    PointerGestures::addSmartMagnify();
    PointerGestures::beginFrame();
    const PointerGestureFrame& f = PointerGestures::frame();
    EXPECT_FLOAT_EQ(f.magnify, 1.5f * 0.8f);
    EXPECT_FLOAT_EQ(f.rotate, 6.0f);
    EXPECT_TRUE(f.smartMagnify);
    EXPECT_FALSE(f.precise);
    EXPECT_TRUE(f.any());
}

}  // namespace PointerGesturesTest_cpp
