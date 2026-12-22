// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "spline/SplineEvaluator.h"
#include "vfx/VfxPaths.h"

#include <cmath>
#include <string>
#include <vector>

namespace VfxPathsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

namespace {

    constexpr double kTestPi = 3.14159265358979323846;

    void expectNear(const Vector3& actual, double x, double y, double z){
        EXPECT_NEAR(actual.x, x, 1e-4);
        EXPECT_NEAR(actual.y, y, 1e-4);
        EXPECT_NEAR(actual.z, z, 1e-4);
    }

    double rad(double degrees){
        return degrees * kTestPi / 180.0;
    }

}

// R5, AC4: every template expands to the knots it promises (the line, arc, circle, rise and helix
// at their defaults are VFX.LAB's TEMPLATES points)
TEST(VfxPaths, TemplatesExpand){
    {
        const spline::SplineData s = buildSpline(makeTemplatePath("line"));
        ASSERT_EQ(s.knotCount(), 2u);
        expectNear(s.knot(0).position, -2.5, 1.0, 0.0);
        expectNear(s.knot(1).position, 2.5, 1.0, 0.0);
        EXPECT_FALSE(s.closed());
    }
    {
        // 7 points from -105 to 105 degrees: [sin(a) * 1.9, 1.2, cos(a) * 1.9 - 0.4]
        const spline::SplineData s = buildSpline(makeTemplatePath("arc"));
        ASSERT_EQ(s.knotCount(), 7u);
        for (size_t i = 0; i < 7; i++){
            const double a = rad(-105.0 + 35.0 * (double)i);
            expectNear(s.knot(i).position, std::sin(a) * 1.9, 1.2, std::cos(a) * 1.9 - 0.4);
        }
        EXPECT_EQ(s.type(), spline::SplineType::CatmullRom);
    }
    {
        // the spec's sample: radius 2.2, angle 150, tilt 20 gives 5 knots, rising toward +X
        Path arc = makeTemplatePath("arc");
        ASSERT_TRUE(setPathParam(arc, "radius", 2.2f));
        ASSERT_TRUE(setPathParam(arc, "angle", 150.0f));
        ASSERT_TRUE(setPathParam(arc, "tilt", 20.0f));
        const spline::SplineData s = buildSpline(arc);
        ASSERT_EQ(s.knotCount(), 5u);
        const double x = std::sin(rad(75.0)) * 2.2;
        expectNear(s.knot(4).position, x, 1.2 + x * std::tan(rad(20.0)), std::cos(rad(75.0)) * 2.2 - 0.4);
    }
    {
        // 6 points 60 degrees apart on the floor, closed; tilted 90 degrees it stands up (VFX.LAB Hoop)
        const spline::SplineData s = buildSpline(makeTemplatePath("circle"));
        ASSERT_EQ(s.knotCount(), 6u);
        EXPECT_TRUE(s.closed());
        expectNear(s.knot(0).position, 1.4, 0.05, 0.0);
        expectNear(s.knot(1).position, 0.7, 0.05, std::sin(rad(60.0)) * 1.4);
        Path hoop = makeTemplatePath("circle");
        ASSERT_TRUE(setPathParam(hoop, "tilt", 90.0f));
        ASSERT_TRUE(setPathParam(hoop, "height", 1.6f));
        expectNear(buildSpline(hoop).knot(1).position, 0.7, 1.6 + std::sin(rad(60.0)) * 1.4, 0.0);
    }
    {
        const spline::SplineData s = buildSpline(makeTemplatePath("rise"));
        ASSERT_EQ(s.knotCount(), 2u);
        expectNear(s.knot(0).position, 0.0, 0.0, 0.0);
        expectNear(s.knot(1).position, 0.0, 3.0, 0.0);
    }
    {
        // a knot every quarter wave: crest, crossing, trough
        const spline::SplineData s = buildSpline(makeTemplatePath("wave"));
        ASSERT_EQ(s.knotCount(), 5u);
        expectNear(s.knot(0).position, -3.2, 1.25, 0.6);
        expectNear(s.knot(1).position, -1.6, 1.9, 0.0);
        expectNear(s.knot(3).position, 1.6, 0.6, 0.0);
    }
    {
        // two turns, 8 knots a turn, from the inner to the outer radius on the floor
        const spline::SplineData s = buildSpline(makeTemplatePath("spiral"));
        ASSERT_EQ(s.knotCount(), 17u);
        expectNear(s.knot(0).position, 0.2, 0.05, 0.0);
        expectNear(s.knot(16).position, 1.5, 0.05, 0.0);
    }
    {
        // 13 points 60 degrees apart, climbing 0.24 each
        const spline::SplineData s = buildSpline(makeTemplatePath("helix"));
        ASSERT_EQ(s.knotCount(), 13u);
        for (size_t i = 0; i < 13; i++){
            const double a = rad(60.0 * (double)i);
            expectNear(s.knot(i).position, std::cos(a) * 1.1, 0.24 * (double)i, std::sin(a) * 1.1);
        }
    }

    // every template gives a curve with a length, at effect scale
    for (const PathTemplateDesc& t : pathTemplates()){
        SCOPED_TRACE(t.key);
        const spline::SplineData s = buildSpline(makeTemplatePath(t.key));
        EXPECT_GE(s.knotCount(), 2u);
        EXPECT_GT(spline::length(s), 1.0f);
        EXPECT_LT(spline::length(s), 40.0f);
        EXPECT_EQ(s.closed(), t.closed);
    }
}

TEST(VfxPaths, ParametersAndKnots){
    Path arc = makeTemplatePath("arc");
    // a default value is not stored; a value out of range is clamped; a count is whole
    ASSERT_TRUE(setPathParam(arc, "radius", 1.9f));
    EXPECT_TRUE(arc.params.empty());
    ASSERT_TRUE(setPathParam(arc, "angle", 720.0f));
    EXPECT_FLOAT_EQ(pathParam(arc, "angle"), 359.0f);
    EXPECT_FALSE(setPathParam(arc, "turns", 2.0f));
    Path circle = makeTemplatePath("circle");
    ASSERT_TRUE(setPathParam(circle, "knots", 7.4f));
    EXPECT_FLOAT_EQ(pathParam(circle, "knots"), 7.0f);
    EXPECT_EQ(buildSpline(circle).knotCount(), 7u);

    // baking a template keeps its shape and stores the knots
    Path baked = makeTemplatePath("helix");
    const spline::SplineData before = buildSpline(baked);
    ASSERT_TRUE(bakeTemplate(baked));
    EXPECT_FALSE(baked.isTemplate());
    const spline::SplineData after = buildSpline(baked);
    ASSERT_EQ(after.knotCount(), before.knotCount());
    for (size_t i = 0; i < after.knotCount(); i++)
        EXPECT_EQ(after.knot(i).position, before.knot(i).position);
    EXPECT_FALSE(bakeTemplate(baked));

    // an unknown template is an empty path, never a crash
    Path unknown;
    unknown.templateKey = "lissajous";
    EXPECT_EQ(buildSpline(unknown).knotCount(), 0u);
    EXPECT_FLOAT_EQ(pathParam(unknown, "radius"), 0.0f);
    EXPECT_FALSE(makeTemplatePath("lissajous").isTemplate());
}

}
