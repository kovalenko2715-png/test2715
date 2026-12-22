// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R72, AC38: the Draw Path tool (pointer rays onto a drawing plane, its sample filter, then
// its one edit of the document) and edit_vfx's `stroke` give the same path from the same points;
// at most 14 knots; a stroke whose ends meet closes without a doubled tail; a short stroke is
// refused with a message.

#include "vfx/VfxOps.h"
#include "vfx/VfxStroke.h"
#include "vfx/designer/VfxViewportMath.h"

#include "vfx/VfxCodec.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace VfxStrokeTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    constexpr float kVfxStrokePi = 3.14159265358979f;

    // what the tool does with a drag: one pointer ray per sample through the stage camera, onto
    // the View plane through the pivot. The pointer sweeps `turn` of an ellipse around the pivot.
    std::vector<Vector3> vfxStrokeToolPoints(float turn, int samples){
        const Vector3 camera(0.0f, 1.5f, 8.0f);
        const Vector3 pivot(0.0f, 1.0f, 0.0f);
        const ev::VfxStrokePlane plane = ev::vfxToolPlane(ev::VfxStrokePlaneKind::View, pivot, pivot - camera, 0.0f);
        std::vector<Vector3> points;
        for (int i = 0; i <= samples; i++){
            const float a = turn * 2.0f * kVfxStrokePi * (float)i / (float)samples;
            // a slightly wobbly hand
            const float wobble = 0.02f * std::sin(37.0f * a);
            const Vector3 aim = pivot + Vector3((2.0f + wobble) * std::cos(a), (1.0f + wobble) * std::sin(a), 0.0f);
            Vector3 hit;
            if (ev::rayPlanePoint(camera, (aim - camera).normalized(), plane, hit)) points.push_back(hit);
        }
        return points;
    }

    vfx::Json vfxStrokeOp(const std::vector<Vector3>& points){
        vfx::Json pts = vfx::Json::array();
        for (const Vector3& p : points) pts.push_back(vfx::Json::array({p.x, p.y, p.z}));
        vfx::Json stroke = vfx::Json::object();
        stroke["points"] = std::move(pts);
        vfx::Json op = vfx::Json::object();
        op["op"] = "add_path";
        op["id"] = "drawn";
        op["stroke"] = std::move(stroke);
        return vfx::Json::array({op});
    }

    vfx::VfxDocument vfxStrokeEmptyDoc(){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(R"({"format": "jasperengine.vfx", "version": 1, "duration": 1, "layers": {}})", doc, issues));
        return doc;
    }

}

TEST(VfxPaths, StrokeMatchesTool){
    const std::vector<Vector3> points = vfxStrokeToolPoints(0.6f, 300);
    ASSERT_EQ(points.size(), 301u);
    const ev::VfxStrokeResult tool = ev::strokeToPath(points);
    ASSERT_TRUE(tool.ok) << tool.error;
    EXPECT_LE(tool.path.spline.knotCount(), 14u);
    EXPECT_GE(tool.path.spline.knotCount(), 3u);
    EXPECT_FALSE(tool.closed);
    EXPECT_FALSE(tool.path.isTemplate());

    vfx::VfxDocument doc = vfxStrokeEmptyDoc();
    ev::VfxOpResult r;
    ASSERT_TRUE(ev::applyOps(doc, vfxStrokeOp(points), ev::VfxOpContext(), r)) << ev::vfxOpErrorText(r.error);
    const vfx::Path* drawn = doc.paths.find("drawn");
    ASSERT_NE(drawn, nullptr);
    EXPECT_EQ(vfx::VfxCodec::canonicalText(vfx::VfxCodec::pathToJson(*drawn)),
              vfx::VfxCodec::canonicalText(vfx::VfxCodec::pathToJson(tool.path)));

    // the Designer's tool keeps the samples its distance filter lets through and adds the path in
    // one edit (VfxViewportMath.h): the op on those same points gives the same path
    std::vector<Vector3> sampled;
    for (const Vector3& p : points){
        if (ev::vfxAcceptStrokeSample(sampled, p)) sampled.push_back(p);
    }
    ASSERT_LT(sampled.size(), points.size());
    vfx::VfxDocument toolDoc = vfxStrokeEmptyDoc();
    const ev::VfxDrawnPath stroke = ev::vfxApplyDrawnPath(toolDoc, sampled, "");
    ASSERT_TRUE(stroke.ok) << stroke.error;
    EXPECT_LE(stroke.knots, 14u);
    EXPECT_EQ(toolDoc.paths.size(), 1u);
    vfx::VfxDocument opDoc = vfxStrokeEmptyDoc();
    ev::VfxOpResult opResult;
    ASSERT_TRUE(ev::applyOps(opDoc, vfxStrokeOp(sampled), ev::VfxOpContext(), opResult)) << ev::vfxOpErrorText(opResult.error);
    ASSERT_NE(toolDoc.paths.find(stroke.path), nullptr);
    ASSERT_NE(opDoc.paths.find("drawn"), nullptr);
    EXPECT_EQ(vfx::VfxCodec::canonicalText(vfx::VfxCodec::pathToJson(*toolDoc.paths.find(stroke.path))),
              vfx::VfxCodec::canonicalText(vfx::VfxCodec::pathToJson(*opDoc.paths.find("drawn"))));
}

TEST(VfxPaths, StrokeWhoseEndsMeetClosesWithoutADoubledTail){
    // a full turn and a little more: the ends overlap
    const std::vector<Vector3> points = vfxStrokeToolPoints(1.03f, 400);
    const ev::VfxStrokeResult r = ev::strokeToPath(points);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.closed);
    EXPECT_TRUE(r.path.spline.closed());
    const size_t n = r.path.spline.knotCount();
    ASSERT_GE(n, 4u);
    EXPECT_LE(n, 14u);
    // the tail that came back over the start was dropped
    const float seam = (r.path.spline.knot(n - 1).position - r.path.spline.knot(0).position).length();
    EXPECT_GT(seam, ev::VFX_STROKE_CLOSE_SHARE * r.length);

    ev::VfxStrokeOptions open;
    open.close = ev::VfxStrokeClose::Open;
    EXPECT_FALSE(ev::strokeToPath(points, open).closed);
}

TEST(VfxPaths, ShortStrokesAreRefusedWithAMessage){
    const std::vector<Vector3> tiny = {Vector3(0.0f, 0.0f, 0.0f), Vector3(0.05f, 0.0f, 0.0f), Vector3(0.1f, 0.0f, 0.0f)};
    const ev::VfxStrokeResult r = ev::strokeToPath(tiny);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("too short"), std::string::npos) << r.error;

    vfx::VfxDocument doc = vfxStrokeEmptyDoc();
    ev::VfxOpResult op;
    EXPECT_FALSE(ev::applyOps(doc, vfxStrokeOp(tiny), ev::VfxOpContext(), op));
    EXPECT_EQ(op.error.field, "stroke.points");
    EXPECT_EQ(op.error.message, r.error);
}

TEST(VfxPaths, DrawingPlanesAndRays){
    const Vector3 pivot(1.0f, 0.5f, 0.0f);
    const ev::VfxStrokePlane floor = ev::strokePlane(ev::VfxStrokePlaneKind::Floor, pivot, Vector3(0.0f, -1.0f, 0.0f));
    EXPECT_EQ(floor.normal, Vector3(0.0f, 1.0f, 0.0f));
    // looking straight down, the Wall faces -Z
    const ev::VfxStrokePlane wall = ev::strokePlane(ev::VfxStrokePlaneKind::Wall, pivot, Vector3(0.0f, -1.0f, 0.0f));
    EXPECT_EQ(wall.normal, Vector3(0.0f, 0.0f, -1.0f));
    const ev::VfxStrokePlane upright = ev::strokePlane(ev::VfxStrokePlaneKind::Wall, pivot, Vector3(3.0f, -4.0f, 0.0f));
    EXPECT_NEAR(upright.normal.x, 1.0f, 1e-6f);
    EXPECT_NEAR(upright.normal.y, 0.0f, 1e-6f);

    Vector3 hit;
    ASSERT_TRUE(ev::rayPlanePoint(Vector3(1.0f, 5.0f, 2.0f), Vector3(0.0f, -1.0f, 0.0f), floor, hit));
    EXPECT_NEAR(hit.y, 0.5f, 1e-6f);
    EXPECT_NEAR(hit.z, 2.0f, 1e-6f);
    // parallel, behind, and a grazing hit too far away
    EXPECT_FALSE(ev::rayPlanePoint(Vector3(0.0f, 5.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), floor, hit));
    EXPECT_FALSE(ev::rayPlanePoint(Vector3(0.0f, 5.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), floor, hit));
    EXPECT_FALSE(ev::rayPlanePoint(Vector3(0.0f, 5.0f, 0.0f), Vector3(1.0f, -0.01f, 0.0f).normalized(), floor, hit));

    ev::VfxStrokePlaneKind kind = ev::VfxStrokePlaneKind::Floor;
    EXPECT_TRUE(ev::vfxStrokePlaneFromName("view", kind));
    EXPECT_EQ(kind, ev::VfxStrokePlaneKind::View);
    EXPECT_FALSE(ev::vfxStrokePlaneFromName("ceiling", kind));
}

}  // namespace VfxStrokeTest_cpp
