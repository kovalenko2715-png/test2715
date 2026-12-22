// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX D11, R43, R59, R62, R93, R95: the CPU half of the preview renderer (vfx/VfxPreviewMath.h):
// the filmstrip's cell plan and labels, the cells' sizes (16:9 with screen layers), the camera
// framed once from a run's bounds (every corner of the box in view, from each view), the orbit
// convention and the projections both ways, what a frame drawn on black and on white measures,
// the cell over its background, the pixel hash, the busiest time and the capture's frame times.
// The GPU half is checked through preview_vfx and bake_vfx (tools/mcp/tests/test_vfx.py).

#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxEvaluator.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxLibraryVerify.h"
#include "vfx/VfxPreviewMath.h"
#include "vfx/VfxPreviewRender.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace VfxPreviewRenderTest_cpp {

namespace vx = jasperengine::vfx;
using jasperengine::Vector2;
using jasperengine::Vector3;
using namespace jasperengine::editor::vfxedit;

namespace {

    // w x h pixels of one colour
    VfxPixels previewPixels(int w, int h, uint8_t r, uint8_t g, uint8_t b){
        VfxPixels p;
        p.width = w;
        p.height = h;
        p.rgba.resize((size_t)w * h * 4);
        for (size_t i = 0; i < p.rgba.size(); i += 4){
            p.rgba[i] = r;
            p.rgba[i + 1] = g;
            p.rgba[i + 2] = b;
            p.rgba[i + 3] = 255;
        }
        return p;
    }

    void previewSet(VfxPixels& p, int x, int y, uint8_t r, uint8_t g, uint8_t b){
        uint8_t* o = &p.rgba[((size_t)y * p.width + x) * 4];
        o[0] = r;
        o[1] = g;
        o[2] = b;
    }

    vx::VfxBounds previewBox(const Vector3& lo, const Vector3& hi){
        vx::VfxBounds box;
        box.add(lo);
        box.add(hi);
        return box;
    }

    vx::CompiledEffect previewCompiled(vx::LayerType type){
        vx::VfxDocument doc;
        vx::Layer layer;
        layer.id = "l1";
        layer.name = "Layer";
        layer.type = type;
        layer.duration = 0.5f;
        doc.layers.set("l1", layer);
        vx::CompiledEffect compiled;
        std::vector<vx::Issue> issues;
        vx::compile(doc, compiled, issues);
        return compiled;
    }

}

// R93: one row per layer above the composite row, one column per time
TEST(VfxPreviewRender, CellsAreLaidOutLayersAboveTheComposite){
    const std::vector<VfxCellPlan> plan = vfxPlanCells({0.1, 0.5, 0.9}, {2, 0});
    ASSERT_EQ(plan.size(), 9u);
    EXPECT_EQ(plan[0].row, 0);
    EXPECT_EQ(plan[0].layer, 2);
    EXPECT_EQ(plan[0].col, 0);
    EXPECT_DOUBLE_EQ(plan[0].time, 0.1);
    EXPECT_EQ(plan[4].row, 1);
    EXPECT_EQ(plan[4].layer, 0);
    EXPECT_EQ(plan[4].col, 1);
    EXPECT_EQ(plan[8].row, 2);
    EXPECT_EQ(plan[8].layer, -1) << "the composite is the last row";
    EXPECT_DOUBLE_EQ(plan[8].time, 0.9);
    EXPECT_EQ(vfxPlanCells({0.2}, {}).size(), 1u);
    EXPECT_TRUE(vfxPlanCells({}, {1}).empty());
}

TEST(VfxPreviewRender, LabelsNameTheTimeTheLayersAndTheParticles){
    EXPECT_EQ(vfxCellLabel(0.3, 3, 412), "t=0.30s  3 layers  412 p");
    EXPECT_EQ(vfxCellLabel(1.0, 1, -1), "t=1.00s  1 layer");
    EXPECT_EQ(vfxCellLabel(0.126, 0, 0), "t=0.13s  0 layers  0 p");
}

// R93: world layers in a square cell, an effect with screen layers in a 16:9 band
TEST(VfxPreviewRender, ScreenLayersMakeTheCellWide){
    EXPECT_TRUE(vfxHasScreenLayers(previewCompiled(vx::LayerType::Screen)));
    EXPECT_TRUE(vfxHasScreenLayers(previewCompiled(vx::LayerType::Overlay)));
    EXPECT_FALSE(vfxHasScreenLayers(previewCompiled(vx::LayerType::Mesh)));
    int w = 0, h = 0;
    vfxCellSize(192, false, w, h);
    EXPECT_EQ(w, 192);
    EXPECT_EQ(h, 192);
    vfxCellSize(192, true, w, h);
    EXPECT_EQ(h, 192);
    EXPECT_EQ(w, 342);
    EXPECT_EQ(w % 2, 0);
    vfxCellSize(4, false, w, h);
    EXPECT_EQ(h, 16) << "a cell is at least 16 pixels";
}

// R93: framed once from the run's bounds: every corner of the box is in the view, from each view
TEST(VfxPreviewRender, FramingKeepsTheWholeRunInView){
    const vx::VfxBounds box = previewBox(Vector3(-1.0f, 0.0f, -0.5f), Vector3(2.0f, 3.0f, 0.5f));
    for (const char* view : {"front", "side", "top", "three_quarter"}){
        for (const float aspect : {1.0f, 16.0f / 9.0f, 0.5f}){
            const VfxCameraSetup camera = vfxFrameBounds(box, view, aspect);
            EXPECT_NEAR((camera.target - Vector3(0.5f, 1.5f, 0.0f)).length(), 0.0f, 1e-4f) << view;
            const float w = 100.0f * aspect, h = 100.0f;
            for (int corner = 0; corner < 8; corner++){
                const Vector3 p((corner & 1) ? 2.0f : -1.0f, (corner & 2) ? 3.0f : 0.0f, (corner & 4) ? 0.5f : -0.5f);
                Vector2 pixel;
                ASSERT_TRUE(vfxWorldToPixel(camera, p, w, h, pixel)) << view;
                EXPECT_GE(pixel.x, 0.0f) << view << " " << aspect;
                EXPECT_LE(pixel.x, w) << view << " " << aspect;
                EXPECT_GE(pixel.y, 0.0f) << view << " " << aspect;
                EXPECT_LE(pixel.y, h) << view << " " << aspect;
                const float depth = (p - camera.position).dotProduct(camera.forward());
                EXPECT_GT(depth, camera.nearClip) << view;
                EXPECT_LT(depth, camera.farClip) << view;
            }
        }
    }
    // the front looks down -Z, the top down -Y with -Z up the image
    const VfxCameraSetup front = vfxFrameBounds(box, "front", 1.0f);
    EXPECT_NEAR(front.forward().z, -1.0f, 1e-5f);
    const VfxCameraSetup top = vfxFrameBounds(box, "top", 1.0f);
    EXPECT_NEAR(top.forward().y, -1.0f, 1e-5f);
    EXPECT_NEAR(top.trueUp().z, -1.0f, 1e-5f);
    // nothing to frame: a unit around the origin
    EXPECT_NEAR(vfxFrameBounds(vx::VfxBounds(), "front", 1.0f).target.length(), 0.0f, 1e-6f);
    EXPECT_FALSE(vfxPreviewViewKnown("perspective"));
}

// R9, R62: yaw 0 looks down -Z from +Z; pitch raises the camera; the shake moves it sideways
TEST(VfxPreviewRender, OrbitAndProjectionsAgree){
    const VfxCameraSetup camera = vfxOrbitCamera(Vector3(0.0f, 1.0f, 0.0f), 0.0f, 0.0f, 5.0f, 1.0f);
    EXPECT_NEAR((camera.position - Vector3(0.0f, 1.0f, 5.0f)).length(), 0.0f, 1e-5f);
    const VfxCameraSetup raised = vfxOrbitCamera(Vector3(0.0f, 0.0f, 0.0f), 90.0f, 30.0f, 2.0f, 1.0f);
    EXPECT_NEAR(raised.position.y, 1.0f, 1e-5f);
    EXPECT_NEAR(raised.position.x, std::sqrt(3.0f), 1e-4f);

    // the pivot is the middle of the view; a pixel's ray goes through what projects to it
    Vector2 pixel;
    ASSERT_TRUE(vfxWorldToPixel(camera, Vector3(0.0f, 1.0f, 0.0f), 200.0f, 100.0f, pixel));
    EXPECT_NEAR(pixel.x, 100.0f, 1e-3f);
    EXPECT_NEAR(pixel.y, 50.0f, 1e-3f);
    const Vector3 point(0.4f, 1.3f, -0.7f);
    ASSERT_TRUE(vfxWorldToPixel(camera, point, 200.0f, 100.0f, pixel));
    EXPECT_LT(pixel.y, 50.0f) << "up is up the image";
    Vector3 origin, direction;
    vfxPixelRay(camera, pixel.x, pixel.y, 200.0f, 100.0f, origin, direction);
    const Vector3 toPoint = (point - origin).normalized();
    EXPECT_NEAR(direction.dotProduct(toPoint), 1.0f, 1e-5f);
    Vector2 behind;
    EXPECT_FALSE(vfxWorldToPixel(camera, Vector3(0.0f, 1.0f, 9.0f), 200.0f, 100.0f, behind));

    const VfxCameraSetup shaken = vfxShakenCamera(camera, Vector2(0.1f, -0.2f));
    EXPECT_NEAR((shaken.position - camera.position - Vector3(0.1f, -0.2f, 0.0f)).length(), 0.0f, 1e-5f);
    EXPECT_NEAR(vfxViewWidthAt(camera, Vector3(0.0f, 1.0f, 0.0f)), 2.0f * 5.0f * std::tan(kVfxPreviewFov * 0.5f), 1e-4f);
}

// R95: coverage, luma, clipped pixels and the box, from a frame drawn on black and on white
TEST(VfxPreviewRender, StatsComeFromTheBlackAndWhiteDraws){
    VfxPixels black = previewPixels(8, 6, 0, 0, 0);
    VfxPixels white = previewPixels(8, 6, 255, 255, 255);
    // an opaque red pixel, a half-covered grey, an additive glow (light without coverage), a
    // clipped white
    previewSet(black, 1, 1, 200, 0, 0);
    previewSet(white, 1, 1, 200, 0, 0);
    previewSet(black, 2, 1, 64, 64, 64);
    previewSet(white, 2, 1, 191, 191, 191);
    previewSet(black, 5, 4, 6, 0, 0);
    previewSet(white, 5, 4, 255, 255, 255);
    previewSet(black, 6, 2, 255, 255, 255);
    previewSet(white, 6, 2, 255, 255, 255);
    const VfxPixelMeasure m = vfxMeasurePixels(black, white);
    EXPECT_EQ(m.coveragePixels, 4u);
    EXPECT_EQ(m.clippedPixels, 1u);
    EXPECT_NEAR(m.maxLuma, 1.0f, 1e-5f);
    EXPECT_FALSE(m.empty);
    EXPECT_EQ(m.minX, 1.0f);
    EXPECT_EQ(m.minY, 1.0f);
    EXPECT_EQ(m.maxX, 7.0f);
    EXPECT_EQ(m.maxY, 5.0f);
    EXPECT_EQ(vfxCoverageAlpha(black.at(1, 1), white.at(1, 1)), 255);
    EXPECT_EQ(vfxCoverageAlpha(black.at(2, 1), white.at(2, 1)), 128);
    EXPECT_EQ(vfxCoverageAlpha(black.at(5, 4), white.at(5, 4)), 2);
    EXPECT_TRUE(vfxPixelDrawn(black.at(5, 4), white.at(5, 4))) << "additive light counts as drawn";

    const VfxPixelMeasure nothing = vfxMeasurePixels(previewPixels(4, 4, 0, 0, 0), previewPixels(4, 4, 255, 255, 255));
    EXPECT_EQ(nothing.coveragePixels, 0u);
    EXPECT_TRUE(nothing.empty);
    EXPECT_EQ(vfxMeasurePixels(black, previewPixels(2, 2, 255, 255, 255)).coveragePixels, 0u) << "sizes differ";
}

// the shown cell: premultiplied colour over the background, additive light added to it
TEST(VfxPreviewRender, CellsAreComposedOverTheirBackground){
    VfxPixels black = previewPixels(24, 24, 0, 0, 0);
    VfxPixels white = previewPixels(24, 24, 255, 255, 255);
    previewSet(black, 0, 0, 200, 0, 0);
    previewSet(white, 0, 0, 200, 0, 0);
    previewSet(black, 1, 0, 0, 100, 0);
    previewSet(white, 1, 0, 255, 255, 255);
    VfxPixels out;
    vfxComposeOver(black, white, VfxBackdrop::Dark, out);
    ASSERT_EQ(out.width, 24);
    EXPECT_EQ(out.at(0, 0)[0], 200);
    EXPECT_EQ(out.at(0, 0)[1], 0);
    // the glow's 100 over what of the dark background shows through it (coverage 34 of 255)
    EXPECT_EQ(out.at(1, 0)[1], 127);
    EXPECT_EQ(out.at(5, 5)[0], 31);
    EXPECT_EQ(out.at(5, 5)[3], 255);
    vfxComposeOver(black, white, VfxBackdrop::Checker, out);
    EXPECT_EQ(out.at(2, 2)[0], 64);
    EXPECT_EQ(out.at(13, 2)[0], 96) << "12 pixel squares";
    vfxComposeOver(black, white, VfxBackdrop::Light, out);
    EXPECT_EQ(out.at(5, 5)[0], 217);
}

// AC29: equal pixels hash equal; a byte or the size changes the hash
TEST(VfxPreviewRender, PixelHashFollowsEveryByte){
    VfxPixels a = previewPixels(4, 4, 10, 20, 30);
    const VfxPixels b = previewPixels(4, 4, 10, 20, 30);
    EXPECT_EQ(vfxPixelHash(a), vfxPixelHash(b));
    previewSet(a, 3, 3, 10, 20, 31);
    EXPECT_NE(vfxPixelHash(a), vfxPixelHash(b));
    EXPECT_NE(vfxPixelHash(previewPixels(2, 8, 10, 20, 30)), vfxPixelHash(previewPixels(8, 2, 10, 20, 30)));
    EXPECT_EQ(vfxHashText(0x1234u), "0000000000001234");
}

// R59: the busiest time has the most live layers, then the most particles, the middle of equals
TEST(VfxPreviewRender, TheBusiestTimeHasTheMostLayersThenParticles){
    EXPECT_DOUBLE_EQ(vfxBusiestTime({}), 0.0);
    EXPECT_DOUBLE_EQ(vfxBusiestTime({{0.1, 1, 500.0}, {0.2, 3, 10.0}, {0.3, 3, 40.0}, {0.4, 2, 900.0}}), 0.3);
    EXPECT_DOUBLE_EQ(vfxBusiestTime({{0.1, 2, 5.0}, {0.2, 2, 5.0}}), 0.1);
    // a lone layer is live from its start: the middle of its equal samples, not its first
    EXPECT_DOUBLE_EQ(vfxBusiestTime({{0.0, 1, 0.0}, {0.1, 1, 0.0}, {0.2, 1, 0.0}, {0.3, 1, 0.0}, {0.4, 1, 0.0}, {0.5, 0, 0.0}}), 0.2);
}

// R43: frames at a fixed rate over the range, the end left out, at most the cap
TEST(VfxPreviewRender, CaptureTimesStepAtTheirRate){
    const std::vector<double> times = vfxCaptureTimes(30.0, 0.0, 1.0, 256);
    ASSERT_EQ(times.size(), 30u);
    EXPECT_DOUBLE_EQ(times.front(), 0.0);
    EXPECT_NEAR(times.back(), 29.0 / 30.0, 1e-12);
    EXPECT_EQ(vfxCaptureTimes(10.0, 0.5, 0.52, 256).size(), 1u) << "a range shorter than a frame still has one";
    EXPECT_EQ(vfxCaptureTimes(60.0, 0.0, 10.0, 256).size(), 256u);
    EXPECT_TRUE(vfxCaptureTimes(30.0, 1.0, 1.0, 256).empty());
    EXPECT_TRUE(vfxCaptureTimes(0.0, 0.0, 1.0, 256).empty());
}

// R93: a render frames where a Particles layer's particles go (its analytic reach), not its
// emitter point alone: a burst of debris alone was framed a few centimetres wide and drew nothing
TEST(VfxPreviewRender, FramingHoldsWhereParticlesGo){
    VfxLibrary library;
    const VfxLibraryEntry* debris = library.find(VfxLibraryKind::LayerPreset, "debris");
    ASSERT_TRUE(debris);
    vx::VfxDocument doc;
    std::string error;
    ASSERT_TRUE(vfxLibraryEntryDocument(*debris, library, doc, error)) << error;
    VfxPreviewRequest request;
    request.hasDocument = true;
    request.document = doc;
    request.frames = 0;
    VfxRunInputs inputs;
    ASSERT_TRUE(buildVfxRunInputs(nullptr, request, inputs, error)) << error;
    vx::EvalContext base;
    base.seed = inputs.seed;
    const vx::VfxBounds emitters = vx::boundsOverRun(inputs.compiled, 33, &base);
    const vx::VfxBounds framed = vfxRenderFraming(inputs);
    ASSERT_FALSE(framed.empty);
    const float emitterSize = emitters.empty ? 0.0f : (emitters.max - emitters.min).length();
    EXPECT_GT((framed.max - framed.min).length(), emitterSize + 0.5f);
    if (!emitters.empty){
        EXPECT_TRUE(framed.contains(emitters.min, 1e-4f));
        EXPECT_TRUE(framed.contains(emitters.max, 1e-4f));
    }
}

}
