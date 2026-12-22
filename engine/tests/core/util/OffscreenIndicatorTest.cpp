// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The off-screen indicator geometry (indicators-camera-avoidance-stick-response R1, R13, AC1): a
// point in the area passes through; outside it clamps to the area's edge or its ellipse along the
// line from the centre; a point behind the camera clamps to the side it is on; the angle is
// clockwise from screen-up.

#include "util/OffscreenIndicator.h"

#include <gtest/gtest.h>

#include <cmath>

namespace OffscreenIndicatorTest_cpp {

using namespace jasperengine;

namespace {

    // a 200 x 100 area at (0, 0): centre (100, 50)
    const Rect AREA(0.0f, 0.0f, 200.0f, 100.0f);
    // a point in front of a perspective camera (the eye's z is negative in front)
    const Vector3 FRONT(0.0f, 0.0f, -10.0f);

}

TEST(OffscreenIndicator, InsideAPointPassesThrough){
    const IndicatorResult r = computeIndicator(FRONT, Vector2(150.0f, 20.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_TRUE(r.front);
    EXPECT_TRUE(r.inside);
    EXPECT_FALSE(r.clamped);
    EXPECT_FLOAT_EQ(r.point.x, 150.0f);
    EXPECT_FLOAT_EQ(r.point.y, 20.0f);
    // up-right of the centre: atan2(50, 30)
    EXPECT_NEAR(r.angle, std::atan2(50.0f, 30.0f) * 57.2957795f, 1e-3f);
}

TEST(OffscreenIndicator, OutsideClampsToTheEdgeOrTheEllipse){
    // straight right of the centre, far away: the right edge, angle 90
    IndicatorResult r = computeIndicator(FRONT, Vector2(1000.0f, 50.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_FALSE(r.inside);
    EXPECT_TRUE(r.clamped);
    EXPECT_NEAR(r.point.x, 200.0f, 1e-3f);
    EXPECT_NEAR(r.point.y, 50.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 90.0f, 1e-3f);
    // a diagonal (up-right at 45 degrees) meets the top edge first (half height 50 < half width 100)
    r = computeIndicator(FRONT, Vector2(100.0f + 500.0f, 50.0f - 500.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_NEAR(r.point.x, 150.0f, 1e-3f);
    EXPECT_NEAR(r.point.y, 0.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 45.0f, 1e-3f);
    // the ellipse inscribed: at 45 degrees its radius is 1 / sqrt(0.5/100^2 + 0.5/50^2)
    r = computeIndicator(FRONT, Vector2(100.0f + 500.0f, 50.0f - 500.0f), false, AREA, IndicatorClamp::Ellipse);
    const float radius = 1.0f / std::sqrt(0.5f / 10000.0f + 0.5f / 2500.0f);
    EXPECT_NEAR(r.point.x, 100.0f + radius * std::sqrt(0.5f), 1e-2f);
    EXPECT_NEAR(r.point.y, 50.0f - radius * std::sqrt(0.5f), 1e-2f);
    // no clamp: the projection, outside
    r = computeIndicator(FRONT, Vector2(1000.0f, 50.0f), false, AREA, IndicatorClamp::None);
    EXPECT_FALSE(r.clamped);
    EXPECT_FLOAT_EQ(r.point.x, 1000.0f);
}

TEST(OffscreenIndicator, BehindTheCameraClampsToItsOwnSide){
    // behind (eye z > 0) and to the right (eye x > 0): its projection is mirrored to the left, the
    // indicator goes right
    IndicatorResult r = computeIndicator(Vector3(5.0f, 0.0f, 10.0f), Vector2(-300.0f, 50.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_FALSE(r.front);
    EXPECT_FALSE(r.inside);
    EXPECT_NEAR(r.point.x, 200.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 90.0f, 1e-3f);
    // behind and left
    r = computeIndicator(Vector3(-5.0f, 0.0f, 10.0f), Vector2(500.0f, 50.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_NEAR(r.point.x, 0.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 270.0f, 1e-3f);
    // behind and above (view y up): the top edge
    r = computeIndicator(Vector3(0.0f, 5.0f, 10.0f), Vector2(100.0f, 400.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_NEAR(r.point.y, 0.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 0.0f, 1e-3f);
    // straight behind: the bottom edge
    r = computeIndicator(Vector3(0.0f, 0.0f, 10.0f), Vector2(100.0f, 50.0f), false, AREA, IndicatorClamp::Rect);
    EXPECT_NEAR(r.point.y, 100.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 180.0f, 1e-3f);
    // even a behind point that projects inside the area is not on screen
    r = computeIndicator(Vector3(0.0f, -1.0f, 10.0f), Vector2(120.0f, 40.0f), false, AREA, IndicatorClamp::Ellipse);
    EXPECT_FALSE(r.inside);
    EXPECT_TRUE(r.clamped);
    EXPECT_NEAR(r.point.y, 100.0f, 1e-3f);
}

TEST(OffscreenIndicator, AnOrthographicCameraIsAlwaysInFront){
    // a 2D camera: what its projection says, whatever the depth
    const IndicatorResult r = computeIndicator(Vector3(0.0f, 0.0f, 3.0f), Vector2(-50.0f, 50.0f), true, AREA, IndicatorClamp::Rect);
    EXPECT_TRUE(r.front);
    EXPECT_TRUE(r.clamped);
    EXPECT_NEAR(r.point.x, 0.0f, 1e-3f);
    EXPECT_NEAR(r.angle, 270.0f, 1e-3f);
}

}  // namespace OffscreenIndicatorTest_cpp
