// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R63, R72, R73, R74: the pure half of the Designer's viewport tools (VfxViewportMath.h) and
// of the Scene view path tool: the Draw Path planes for each Plane, the stroke's sample filter,
// the stroke attached to the selected layer as one edit, hit tests of knot and midpoint handles in
// screen space, a knot dragged in the view plane with the vertical lock, the pinned `at` under a
// screen position along a projected path, a template path turned into knots by its first knot
// edit, the gizmo's Euler turns, and a scene Spline brought into the effect's local space.

#include "vfx/VfxScenePathTool.h"
#include "vfx/designer/VfxViewportMath.h"

#include "spline/SplineEvaluator.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace VfxViewportToolsTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    const char* const kVfxToolsDoc = R"({
        "format": "jasperengine.vfx", "version": 1, "duration": 2, "seed": 1,
        "paths": {"arc1": {"template": "arc"}},
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "start": 0.5, "duration": 0.8},
            "sparks": {"name": "Sparks", "type": "particles", "order": 1, "start": 0.02, "effect": "Effects/sparks.particles"},
            "hit": {"name": "Hit", "type": "screen", "order": 2, "duration": 0.25}
        }
    })";

    vfx::VfxDocument vfxToolsDoc(){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(kVfxToolsDoc, doc, issues));
        return doc;
    }

    // a half ellipse on the floor, 2 units across
    std::vector<Vector3> vfxToolsStroke(){
        std::vector<Vector3> points;
        for (int i = 0; i <= 200; i++){
            const float a = 3.14159265f * (float)i / 200.0f;
            points.push_back(Vector3(std::cos(a), 0.05f, 0.6f * std::sin(a)));
        }
        return points;
    }

    ev::VfxScreenPoint vfxToolsAt(float x, float y, bool visible = true){
        ev::VfxScreenPoint p;
        p.at = ImVec2(x, y);
        p.visible = visible;
        return p;
    }

    void vfxToolsExpectNear(const Vector3& a, const Vector3& b, float eps = 1e-4f){
        EXPECT_NEAR(a.x, b.x, eps);
        EXPECT_NEAR(a.y, b.y, eps);
        EXPECT_NEAR(a.z, b.z, eps);
    }

}

TEST(VfxViewportTools, PlanesForEachPlaneAndCamera){
    const Vector3 pivot(1.0f, 1.5f, -2.0f);
    const Vector3 down(0.0f, -0.6f, -0.8f);

    const ev::VfxStrokePlane floor = ev::vfxToolPlane(ev::VfxStrokePlaneKind::Floor, pivot, down, 3.0f);
    EXPECT_EQ(floor.normal, Vector3(0.0f, 1.0f, 0.0f));
    // just above the grid whatever the pivot's height and the depth handle
    EXPECT_FLOAT_EQ(floor.point.y, ev::VFX_TOOL_FLOOR_HEIGHT);

    const ev::VfxStrokePlane wall = ev::vfxToolPlane(ev::VfxStrokePlaneKind::Wall, pivot, down, 0.0f);
    vfxToolsExpectNear(wall.normal, Vector3(0.0f, 0.0f, -1.0f));
    vfxToolsExpectNear(wall.point, pivot);
    // the depth handle slides the plane along its normal
    const ev::VfxStrokePlane deeper = ev::vfxToolPlane(ev::VfxStrokePlaneKind::Wall, pivot, down, 2.0f);
    vfxToolsExpectNear(deeper.point, pivot + Vector3(0.0f, 0.0f, -2.0f));

    const ev::VfxStrokePlane view = ev::vfxToolPlane(ev::VfxStrokePlaneKind::View, pivot, down, -1.0f);
    vfxToolsExpectNear(view.normal, down.normalized());
    vfxToolsExpectNear(view.point, pivot - down.normalized());

    // the depth handle's drag: the pointer ray's nearest point on the line along the normal
    float s = 0.0f;
    ASSERT_TRUE(ev::vfxClosestOnLine(Vector3(0.0f, 0.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), Vector3(2.0f, 5.0f, 0.0f),
                                     Vector3(0.0f, -1.0f, 0.0f), s));
    EXPECT_NEAR(s, 2.0f, 1e-5f);
    EXPECT_FALSE(ev::vfxClosestOnLine(Vector3(0.0f, 0.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f),
                                      Vector3(1.0f, 0.0f, 0.0f), s));
}

TEST(VfxViewportTools, StrokeSamplesAreFiltered){
    std::vector<Vector3> samples;
    EXPECT_TRUE(ev::vfxAcceptStrokeSample(samples, Vector3(0.0f, 0.0f, 0.0f)));
    samples.push_back(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(ev::vfxAcceptStrokeSample(samples, Vector3(0.02f, 0.0f, 0.0f)));
    EXPECT_TRUE(ev::vfxAcceptStrokeSample(samples, Vector3(0.05f, 0.0f, 0.0f)));
    samples.assign(ev::VFX_TOOL_MAX_SAMPLES, Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(ev::vfxAcceptStrokeSample(samples, Vector3(5.0f, 0.0f, 0.0f)));
}

TEST(VfxViewportTools, StrokeAttachesToTheSelectedLayer){
    const std::vector<Vector3> stroke = vfxToolsStroke();

    // a Ribbon follows it by its placement, and replays from just before its start
    vfx::VfxDocument doc = vfxToolsDoc();
    const ev::VfxDrawnPath ribbon = ev::vfxApplyDrawnPath(doc, stroke, "blade");
    ASSERT_TRUE(ribbon.ok) << ribbon.error;
    EXPECT_EQ(ribbon.path, "stroke1");
    EXPECT_EQ(ribbon.layer, "blade");
    EXPECT_LE(ribbon.knots, 14u);
    EXPECT_NEAR(ribbon.replayFrom, 0.45f, 1e-5f);
    EXPECT_EQ(doc.layers.find("blade")->placement.path, "stroke1");
    EXPECT_EQ(ev::vfxDrawnPathMessage(ribbon), "Blade now follows stroke1");

    // a Particles layer by its Emitter Path (the `path` field); its placement, on no path, stays
    const ev::VfxDrawnPath particles = ev::vfxApplyDrawnPath(doc, stroke, "sparks");
    ASSERT_TRUE(particles.ok) << particles.error;
    EXPECT_EQ(particles.path, "stroke2");
    EXPECT_EQ(vfx::tokenOf(*doc.layers.find("sparks"), "path"), "stroke2");
    EXPECT_TRUE(doc.layers.find("sparks")->placement.path.empty());
    EXPECT_NEAR(particles.replayFrom, 0.0f, 1e-6f);

    // a Screen layer takes no path: the stroke is a new path of its own
    const ev::VfxDrawnPath screen = ev::vfxApplyDrawnPath(doc, stroke, "hit");
    ASSERT_TRUE(screen.ok) << screen.error;
    EXPECT_TRUE(screen.layer.empty());
    EXPECT_TRUE(doc.paths.contains(screen.path));
    EXPECT_EQ(ev::vfxDrawnPathMessage(screen), "Drew the path " + screen.path);

    // too short: refused with the reason, the document untouched
    const std::string before = vfx::VfxCodec::write(doc);
    const std::vector<Vector3> dab = {Vector3(0.0f, 0.05f, 0.0f), Vector3(0.05f, 0.05f, 0.0f)};
    const ev::VfxDrawnPath shortStroke = ev::vfxApplyDrawnPath(doc, dab, "blade");
    EXPECT_FALSE(shortStroke.ok);
    EXPECT_NE(shortStroke.error.find("too short"), std::string::npos) << shortStroke.error;
    EXPECT_EQ(vfx::VfxCodec::write(doc), before);
}

TEST(VfxViewportTools, HandlesAreHitInScreenSpace){
    const std::vector<ev::VfxScreenPoint> knots = {vfxToolsAt(100.0f, 100.0f), vfxToolsAt(200.0f, 100.0f), vfxToolsAt(300.0f, 100.0f, false)};
    const std::vector<ev::VfxScreenPoint> mids = {vfxToolsAt(106.0f, 100.0f), vfxToolsAt(250.0f, 100.0f)};

    ev::VfxPathHandleHit hit = ev::vfxHitPathHandles(knots, mids, ImVec2(198.0f, 103.0f), 9.0f, 7.0f);
    EXPECT_EQ(hit.kind, ev::VfxPathHandleKind::Knot);
    EXPECT_EQ(hit.index, 1);
    // a knot wins over a midpoint just beside it
    hit = ev::vfxHitPathHandles(knots, mids, ImVec2(104.0f, 100.0f), 9.0f, 7.0f);
    EXPECT_EQ(hit.kind, ev::VfxPathHandleKind::Knot);
    EXPECT_EQ(hit.index, 0);
    hit = ev::vfxHitPathHandles(knots, mids, ImVec2(252.0f, 98.0f), 9.0f, 7.0f);
    EXPECT_EQ(hit.kind, ev::VfxPathHandleKind::Midpoint);
    EXPECT_EQ(hit.index, 1);
    // a knot behind the camera is not there
    hit = ev::vfxHitPathHandles(knots, mids, ImVec2(300.0f, 100.0f), 9.0f, 7.0f);
    EXPECT_EQ(hit.kind, ev::VfxPathHandleKind::None);
    hit = ev::vfxHitPathHandles(knots, mids, ImVec2(150.0f, 140.0f), 9.0f, 7.0f);
    EXPECT_EQ(hit.kind, ev::VfxPathHandleKind::None);
}

TEST(VfxViewportTools, KnotDragsInTheViewPlaneOrVertically){
    const Vector3 forward = Vector3(0.0f, -1.0f, -1.0f).normalized();
    const Vector3 knot(1.0f, 2.0f, 0.0f);
    const Vector3 eye = knot - forward * 10.0f;

    Vector3 pressHit;
    ASSERT_TRUE(ev::vfxKnotDragHit(knot, forward, false, eye, forward, pressHit));
    vfxToolsExpectNear(pressHit, knot);
    // the pointer moves: the knot stays in the plane facing the camera
    const Vector3 aim = (knot + Vector3(0.5f, 0.6f, 0.0f) - eye).normalized();
    Vector3 hit;
    ASSERT_TRUE(ev::vfxKnotDragHit(knot, forward, false, eye, aim, hit));
    const Vector3 moved = ev::vfxDraggedPoint(knot, pressHit, hit, false);
    EXPECT_NEAR((moved - knot).dotProduct(forward), 0.0f, 1e-4f);
    EXPECT_GT((moved - knot).length(), 0.1f);

    // Shift: vertical only, on the upright plane facing the camera
    Vector3 vPress;
    Vector3 vHit;
    ASSERT_TRUE(ev::vfxKnotDragHit(knot, forward, true, eye, forward, vPress));
    ASSERT_TRUE(ev::vfxKnotDragHit(knot, forward, true, eye, aim, vHit));
    const Vector3 lifted = ev::vfxDraggedPoint(knot, vPress, vHit, true);
    EXPECT_FLOAT_EQ(lifted.x, knot.x);
    EXPECT_FLOAT_EQ(lifted.z, knot.z);
    EXPECT_NEAR(lifted.y, knot.y + (vHit.y - vPress.y), 1e-5f);
    EXPECT_GT(std::fabs(lifted.y - knot.y), 0.1f);
}

TEST(VfxViewportTools, PinnedAtFollowsTheProjectedPath){
    std::vector<ev::VfxScreenPoint> samples;
    for (int i = 0; i <= 10; i++) samples.push_back(vfxToolsAt(10.0f * (float)i, 0.0f));
    float distance = 0.0f;
    EXPECT_NEAR(ev::vfxNearestPathParameter(samples, ImVec2(25.0f, 10.0f), &distance), 0.25f, 1e-5f);
    EXPECT_NEAR(distance, 10.0f, 1e-4f);
    EXPECT_NEAR(ev::vfxNearestPathParameter(samples, ImVec2(-30.0f, 0.0f)), 0.0f, 1e-6f);
    EXPECT_NEAR(ev::vfxNearestPathParameter(samples, ImVec2(500.0f, 3.0f)), 1.0f, 1e-6f);
    // a sample behind the camera breaks the line on both its sides
    samples[3].visible = false;
    EXPECT_NEAR(ev::vfxNearestPathParameter(samples, ImVec2(25.0f, 0.0f)), 0.2f, 1e-5f);
    EXPECT_LT(ev::vfxNearestPathParameter({}, ImVec2(0.0f, 0.0f)), 0.0f);

    // the parameter reads the path as a placement's `at` does: by arc length
    const vfx::Path line = vfx::makeTemplatePath("line");
    const spline::SplineData built = vfx::buildSpline(line);
    vfxToolsExpectNear(ev::vfxPathPointAt(line, 0.5f), spline::evaluateAtDistance(built, 0.5f * spline::length(built)).position);
}

TEST(VfxViewportTools, TemplateBecomesKnotsOnTheFirstKnotEdit){
    const vfx::Path arc = vfx::makeTemplatePath("arc");
    const std::vector<Vector3> expanded = ev::vfxPathKnotPositions(arc);
    ASSERT_GE(expanded.size(), 3u);

    vfx::Path moved = arc;
    ASSERT_TRUE(ev::vfxMovePathKnot(moved, 1, Vector3(0.0f, 3.0f, 0.0f)));
    EXPECT_FALSE(moved.isTemplate());
    ASSERT_EQ(moved.spline.knotCount(), expanded.size());
    for (size_t i = 0; i < expanded.size(); i++){
        if (i == 1) vfxToolsExpectNear(moved.spline.knot(i).position, Vector3(0.0f, 3.0f, 0.0f));
        else vfxToolsExpectNear(moved.spline.knot(i).position, expanded[i]);
    }

    // a midpoint inserts a knot where the curve passes
    vfx::Path inserted = arc;
    const std::vector<Vector3> mids = ev::vfxPathMidpoints(arc);
    size_t index = 0;
    ASSERT_TRUE(ev::vfxInsertPathKnot(inserted, 0, index));
    EXPECT_EQ(index, 1u);
    EXPECT_FALSE(inserted.isTemplate());
    EXPECT_EQ(inserted.spline.knotCount(), expanded.size() + 1);
    vfxToolsExpectNear(inserted.spline.knot(1).position, mids[0]);

    // removing keeps two knots at least, and a refusal leaves a template as it was
    vfx::Path removed = arc;
    ASSERT_TRUE(ev::vfxRemovePathKnot(removed, 0));
    EXPECT_EQ(removed.spline.knotCount(), expanded.size() - 1);
    vfx::Path pair = vfx::makeTemplatePath("line");
    if (ev::vfxPathKnotPositions(pair).size() == 2){
        EXPECT_FALSE(ev::vfxRemovePathKnot(pair, 0));
        EXPECT_TRUE(pair.isTemplate());
    }
    EXPECT_FALSE(ev::vfxMovePathKnot(removed, 99, Vector3(0.0f, 0.0f, 0.0f)));
}

TEST(VfxViewportTools, GizmoTurnsAndSizes){
    vfxToolsExpectNear(ev::vfxRotateEuler(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), 30.0f), Vector3(0.0f, 30.0f, 0.0f), 1e-3f);
    // a turn of nothing never flips the angles to their other solution
    vfxToolsExpectNear(ev::vfxRotateEuler(Vector3(170.0f, 10.0f, -170.0f), Vector3(1.0f, 0.0f, 0.0f), 0.0f), Vector3(170.0f, 10.0f, -170.0f), 1e-2f);
    // any turn: the angles describe the turned axes
    const Vector3 start(10.0f, 20.0f, 30.0f);
    const Vector3 axis = Vector3(1.0f, 2.0f, 0.5f).normalized();
    const Vector3 turned = ev::vfxRotateEuler(start, axis, 40.0f);
    Vector3 before[3];
    Vector3 after[3];
    ev::vfxEulerAxes(start, before);
    ev::vfxEulerAxes(turned, after);
    const float c = std::cos(40.0f * 3.14159265f / 180.0f);
    const float s = std::sin(40.0f * 3.14159265f / 180.0f);
    for (int i = 0; i < 3; i++){
        const Vector3& v = before[i];
        const Vector3 expected = v * c + axis.crossProduct(v) * s + axis * (axis.dotProduct(v) * (1.0f - c));
        vfxToolsExpectNear(after[i], expected, 1e-3f);
    }

    // a ring drag reads as the viewer sees it
    EXPECT_GT(ev::vfxRingDegrees(0.5f, Vector3(0.0f, 0.0f, 1.0f), Vector3(0.0f, 0.0f, 1.0f)), 0.0f);
    EXPECT_LT(ev::vfxRingDegrees(0.5f, Vector3(0.0f, 0.0f, 1.0f), Vector3(0.0f, 0.0f, -1.0f)), 0.0f);

    // which field the scale writes, per kind
    vfx::Layer mesh;
    mesh.type = vfx::LayerType::Mesh;
    EXPECT_EQ(ev::vfxPlacementSizeOf(mesh).kind, ev::VfxSizeKind::Vector);
    EXPECT_STREQ(ev::vfxPlacementSizeOf(mesh).key, "size");
    vfx::Layer media;
    media.type = vfx::LayerType::Media;
    EXPECT_EQ(ev::vfxPlacementSizeOf(media).kind, ev::VfxSizeKind::Uniform);
    EXPECT_STREQ(ev::vfxPlacementSizeOf(media).key, "scale");
    vfx::Layer ribbon;
    ribbon.type = vfx::LayerType::Ribbon;
    EXPECT_EQ(ev::vfxPlacementSizeOf(ribbon).kind, ev::VfxSizeKind::None);
    EXPECT_FALSE(ev::vfxLayerPlacedInWorld(ribbon));
    vfx::Layer overlay;
    overlay.type = vfx::LayerType::Overlay;
    EXPECT_FALSE(ev::vfxLayerPlacedInWorld(overlay));
    ASSERT_TRUE(vfx::setValue(overlay, "anchor", vfx::tokenValue("world")).ok);
    EXPECT_TRUE(ev::vfxLayerPlacedInWorld(overlay));
}

TEST(VfxViewportTools, SceneSplineComesIntoTheEffectSpace){
    spline::SplineData scene;
    spline::SplineKnot a;
    a.position = Vector3(1.0f, 0.0f, 0.0f);
    a.radius = 4.0f;
    spline::SplineKnot b;
    b.position = Vector3(1.0f, 2.0f, 0.0f);
    scene.setType(spline::SplineType::Linear);
    scene.setKnots({a, b});
    const vfx::Path path = ev::vfxPathFromSceneSpline(scene, Matrix4::translateMatrix(Vector3(5.0f, 0.0f, 0.0f)),
                                                      Matrix4::translateMatrix(Vector3(2.0f, 0.0f, 0.0f)));
    EXPECT_FALSE(path.isTemplate());
    EXPECT_EQ(path.spline.type(), spline::SplineType::Linear);
    ASSERT_EQ(path.spline.knotCount(), 2u);
    vfxToolsExpectNear(path.spline.knot(0).position, Vector3(4.0f, 0.0f, 0.0f));
    vfxToolsExpectNear(path.spline.knot(1).position, Vector3(4.0f, 2.0f, 0.0f));
    EXPECT_EQ(path.spline.knot(0).radius, spline::SplineKnot().radius);
}

}  // namespace VfxViewportToolsTest_cpp
