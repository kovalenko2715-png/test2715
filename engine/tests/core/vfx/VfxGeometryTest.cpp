// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxEvaluator.h"
#include "vfx/VfxGeometry.h"
#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace VfxGeometryTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

namespace {

    std::string describe(const std::vector<Issue>& issues){
        std::string text;
        for (const Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    float length(const Vector3& v){
        return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    }

    float dot(const Vector3& a, const Vector3& b){
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    // every index in range, every normal unit length, every uv in [0, 1], the bounds holding every position
    void expectSane(const MeshGeometry& g){
        ASSERT_FALSE(g.vertices.empty());
        ASSERT_FALSE(g.indices.empty());
        EXPECT_EQ(g.indices.size() % 3, 0u);
        for (const uint16_t i : g.indices)
            ASSERT_LT(i, g.vertices.size());
        for (const MeshVertex& v : g.vertices){
            EXPECT_NEAR(length(v.normal), 1.0f, 1e-3f);
            EXPECT_GE(v.uv.x, 0.0f);
            EXPECT_LE(v.uv.x, 1.0f);
            EXPECT_GE(v.uv.y, 0.0f);
            EXPECT_LE(v.uv.y, 1.0f);
            EXPECT_GE(v.position.x, g.boundsMin.x);
            EXPECT_GE(v.position.y, g.boundsMin.y);
            EXPECT_GE(v.position.z, g.boundsMin.z);
            EXPECT_LE(v.position.x, g.boundsMax.x);
            EXPECT_LE(v.position.y, g.boundsMax.y);
            EXPECT_LE(v.position.z, g.boundsMax.z);
        }
    }

    void expectBounds(const MeshGeometry& g, Vector3 lo, Vector3 hi){
        EXPECT_NEAR(g.boundsMin.x, lo.x, 1e-3f);
        EXPECT_NEAR(g.boundsMin.y, lo.y, 1e-3f);
        EXPECT_NEAR(g.boundsMin.z, lo.z, 1e-3f);
        EXPECT_NEAR(g.boundsMax.x, hi.x, 1e-3f);
        EXPECT_NEAR(g.boundsMax.y, hi.y, 1e-3f);
        EXPECT_NEAR(g.boundsMax.z, hi.z, 1e-3f);
    }

    // a document with a straight 4-unit path along +X and one Ribbon on it
    struct RibbonDoc {
        VfxDocument doc;
        Layer* ribbon = nullptr;

        RibbonDoc(){
            doc.duration = 1.0f;
            Path path;
            path.spline.setType(spline::SplineType::Linear);
            std::vector<spline::SplineKnot> knots(2);
            knots[1].position = Vector3(4.0f, 0.0f, 0.0f);
            path.spline.setKnots(knots);
            doc.paths.set("line", path);
            Layer layer;
            layer.id = "r";
            layer.name = "Ribbon";
            layer.type = LayerType::Ribbon;
            layer.duration = 1.0f;
            layer.hasPlacement = true;
            layer.placement.path = "line";
            ribbon = &doc.layers.set("r", layer);
            set("width", numberValue(0.2f));
            set("widthCurve", curveValue(Curve::constant(1.0f)));
            set("visibilityCurve", curveValue(Curve::constant(1.0f)));
            set("pathEase", tokenValue("linear"));
            set("facing", tokenValue("flat"));
            set("segments", numberValue(8.0f));
        }

        void set(const char* key, const Value& value){
            const FieldSetResult result = setValue(*ribbon, key, value);
            EXPECT_TRUE(result.ok) << key << ": " << result.error;
        }
    };

    struct RibbonRun {
        CompiledEffect compiled;
        FrameState frame;
        std::vector<RibbonVertex> vertices;

        explicit RibbonRun(const VfxDocument& doc){
            std::vector<Issue> issues;
            EXPECT_TRUE(compile(doc, compiled, issues)) << describe(issues);
            vertices.resize(compiled.maxRibbonVertices);
        }

        // the ribbon's vertices at t (empty when it draws nothing)
        std::vector<RibbonVertex> at(float t, const EvalContext& base = EvalContext()){
            EvalContext context = base;
            context.time = t;
            evaluate(compiled, context, frame);
            const uint32_t n = buildRibbonFrame(compiled, 0, frame.layers[0], context, vertices);
            return std::vector<RibbonVertex>(vertices.begin(), vertices.begin() + n);
        }
    };

    bool same(const std::vector<RibbonVertex>& a, const std::vector<RibbonVertex>& b){
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(RibbonVertex)) == 0;
    }

}

// R13: every Mesh shape has VFX.LAB's grid (or six vertices per spike), unit normals, uv in
// [0, 1], bounds around its positions, and the shapes that close on themselves duplicate their
// seam (u = 0 and u = 1 at one place) so a whole-number tiling matches across it
TEST(VfxGeometry, EveryMeshShapeIsSane){
    const MeshShape shapes[] = {MeshShape::Ring, MeshShape::Disc, MeshShape::Cylinder, MeshShape::Sphere, MeshShape::Dome,
                                MeshShape::Torus, MeshShape::Plane, MeshShape::Spikes, MeshShape::SpikeBurst};
    for (const MeshShape shape : shapes){
        SCOPED_TRACE((int)shape);
        MeshGeometry g;
        buildMeshShape(shape, 0.78f, 1.0f, 28, 1, 12345u, g);
        expectSane(g);
        EXPECT_EQ(g.wrapped, isWrappedShape(shape));
        uint32_t su = 0;
        uint32_t sv = 0;
        meshShapeGrid(shape, su, sv);
        if (shape == MeshShape::Spikes || shape == MeshShape::SpikeBurst){
            EXPECT_EQ(g.vertices.size(), 28u * 6u);
            EXPECT_EQ(g.indices.size(), 28u * 6u);
            continue;
        }
        ASSERT_GT(su, 0u);
        EXPECT_EQ(g.vertices.size(), (size_t)(su + 1) * (sv + 1));
        EXPECT_EQ(g.indices.size(), (size_t)su * sv * 6);
        if (!g.wrapped)
            continue;
        for (uint32_t j = 0; j <= sv; j++){
            const MeshVertex& first = g.vertices[(size_t)j * (su + 1)];
            const MeshVertex& last = g.vertices[(size_t)j * (su + 1) + su];
            EXPECT_EQ(first.uv.x, 0.0f);
            EXPECT_EQ(last.uv.x, 1.0f);
            EXPECT_NEAR(first.position.x, last.position.x, 1e-4f);
            EXPECT_NEAR(first.position.y, last.position.y, 1e-4f);
            EXPECT_NEAR(first.position.z, last.position.z, 1e-4f);
        }
    }

    MeshGeometry ring;
    buildMeshShape(MeshShape::Ring, 0.5f, 1.0f, 0, 0, 0, ring);
    expectBounds(ring, Vector3(-1.0f, 0.0f, -1.0f), Vector3(1.0f, 0.0f, 1.0f));
    MeshGeometry cone;
    buildMeshShape(MeshShape::Cylinder, 0.0f, 0.0f, 0, 0, 0, cone);
    expectBounds(cone, Vector3(-1.0f, 0.0f, -1.0f), Vector3(1.0f, 1.0f, 1.0f));
    MeshGeometry sphere;
    buildMeshShape(MeshShape::Sphere, 0.0f, 1.0f, 0, 0, 0, sphere);
    expectBounds(sphere, Vector3(-1.0f, -1.0f, -1.0f), Vector3(1.0f, 1.0f, 1.0f));
}

// R23: the spikes hash this layer's Seed and id only
TEST(VfxGeometry, SpikesDependOnSeedAndLayer){
    MeshGeometry a;
    MeshGeometry b;
    MeshGeometry c;
    MeshGeometry d;
    buildMeshShape(MeshShape::Spikes, 0.1f, 1.0f, 44, 4, 777u, a);
    buildMeshShape(MeshShape::Spikes, 0.1f, 1.0f, 44, 4, 777u, b);
    buildMeshShape(MeshShape::Spikes, 0.1f, 1.0f, 44, 5, 777u, c);
    buildMeshShape(MeshShape::Spikes, 0.1f, 1.0f, 44, 4, 778u, d);
    ASSERT_EQ(a.vertices.size(), b.vertices.size());
    EXPECT_EQ(std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(MeshVertex)), 0);
    EXPECT_NE(std::memcmp(a.vertices.data(), c.vertices.data(), a.vertices.size() * sizeof(MeshVertex)), 0);
    EXPECT_NE(std::memcmp(a.vertices.data(), d.vertices.data(), a.vertices.size() * sizeof(MeshVertex)), 0);
    // v runs base to tip; a spike's tip is further out than its base
    for (size_t i = 0; i + 2 < a.vertices.size(); i += 3){
        EXPECT_EQ(a.vertices[i].uv.y, 0.0f);
        EXPECT_EQ(a.vertices[i + 2].uv.y, 1.0f);
        EXPECT_GT(length(a.vertices[i + 2].position), length(a.vertices[i].position));
    }
}

// R19, R20: the occluder shapes stand on y = 0 at unit size; the card is a unit quad facing +Z
TEST(VfxGeometry, OccluderShapesAndTheCard){
    struct Case {
        OccluderShape shape;
        Vector3 lo;
        Vector3 hi;
    };
    const Case cases[] = {
        {OccluderShape::Box, Vector3(-0.5f, 0.0f, -0.5f), Vector3(0.5f, 1.0f, 0.5f)},
        {OccluderShape::Sphere, Vector3(-0.5f, 0.0f, -0.5f), Vector3(0.5f, 1.0f, 0.5f)},
        {OccluderShape::Capsule, Vector3(-0.5f, 0.0f, -0.5f), Vector3(0.5f, 1.0f, 0.5f)},
        {OccluderShape::Cylinder, Vector3(-0.5f, 0.0f, -0.5f), Vector3(0.5f, 1.0f, 0.5f)},
        {OccluderShape::Wall, Vector3(-0.5f, 0.0f, 0.0f), Vector3(0.5f, 1.0f, 0.0f)},
        {OccluderShape::Floor, Vector3(-0.5f, 0.0f, -0.5f), Vector3(0.5f, 0.0f, 0.5f)},
    };
    for (const Case& c : cases){
        SCOPED_TRACE((int)c.shape);
        MeshGeometry g;
        buildOccluderShape(c.shape, g);
        expectSane(g);
        expectBounds(g, c.lo, c.hi);
    }

    MeshGeometry card;
    buildCard(card);
    expectSane(card);
    EXPECT_EQ(card.vertices.size(), 4u);
    EXPECT_EQ(card.indices.size(), 6u);
    expectBounds(card, Vector3(-0.5f, -0.5f, 0.0f), Vector3(0.5f, 0.5f, 0.0f));
    for (const MeshVertex& v : card.vertices)
        EXPECT_EQ(v.normal, Vector3(0.0f, 0.0f, 1.0f));
}

// R51: a ribbon's strip has strands x (segments + 1) x 2 vertices, the document's count; past
// 8,192 it is refused (an error naming Strands) and the layer draws nothing
TEST(VfxGeometry, RibbonStripFollowsTheCapFormula){
    RibbonStrip strip;
    ASSERT_TRUE(buildRibbonStrip(3, 160, strip));
    EXPECT_EQ(strip.vertexCount(), ribbonStripVertexCount(3, 160));
    EXPECT_EQ(strip.vertexCount(), 3u * 161u * 2u);
    EXPECT_EQ(strip.indices.size(), 3u * 160u * 6u);
    for (const uint16_t i : strip.indices)
        ASSERT_LT(i, strip.vertexCount());
    EXPECT_FALSE(buildRibbonStrip(24, 512, strip));
    EXPECT_TRUE(strip.vertices.empty());

    RibbonDoc fits;
    fits.set("strands", numberValue(3.0f));
    fits.set("segments", numberValue(160.0f));
    RibbonRun run(fits.doc);
    ASSERT_EQ(run.compiled.layers.size(), 1u);
    ASSERT_GE(run.compiled.layers[0].ribbon.stripIndex, 0);
    EXPECT_EQ(run.compiled.strips[0].vertexCount(), ribbonVertexCount(*fits.ribbon));
    EXPECT_EQ(run.compiled.maxRibbonVertices, ribbonVertexCount(*fits.ribbon));
    EXPECT_EQ(run.at(0.4f).size(), (size_t)ribbonVertexCount(*fits.ribbon));

    RibbonDoc tooMany;
    tooMany.set("strands", numberValue(24.0f));
    tooMany.set("segments", numberValue(512.0f));
    CompiledEffect compiled;
    std::vector<Issue> issues;
    EXPECT_FALSE(compile(tooMany.doc, compiled, issues));
    bool named = false;
    for (const Issue& i : issues)
        named = named || (i.code == "ribbon_vertex_cap" && i.message.find("Strands") != std::string::npos);
    EXPECT_TRUE(named) << describe(issues);
    EXPECT_EQ(compiled.layers[0].ribbon.stripIndex, -1);
    FrameState frame;
    EvalContext context;
    context.time = 0.4f;
    evaluate(compiled, context, frame);
    std::vector<RibbonVertex> buffer(8192);
    EXPECT_EQ(buildRibbonFrame(compiled, 0, frame.layers[0], context, buffer), 0u);
}

// R12: the head runs from `from` to `to` in Travel of the life and the tail follows from Tail
// Delay on; the visible window [tail, head] is spread over the strip, head first; the dissolve
// grows toward the tail by Tail Erode
TEST(VfxGeometry, RibbonFrameWindow){
    RibbonDoc d;
    d.set("travel", numberValue(0.5f));
    d.set("tailDelay", numberValue(0.25f));
    RibbonRun run(d.doc);
    struct Case {
        float t;
        float headX;
        float tailX;
    };
    // u 0.25: head halfway (x 2), tail at the start; u 0.5: head at the end, tail halfway;
    // u 0.6: tail at 0.7 of the path
    const Case cases[] = {{0.25f, 2.0f, 0.0f}, {0.5f, 4.0f, 2.0f}, {0.6f, 4.0f, 2.8f}};
    for (const Case& c : cases){
        SCOPED_TRACE(c.t);
        const std::vector<RibbonVertex> v = run.at(c.t);
        ASSERT_EQ(v.size(), 18u);
        for (size_t point = 0; point < 9; point++){
            const float s = (float)point / 8.0f;
            const float x = c.headX + (c.tailX - c.headX) * s;
            for (size_t side = 0; side < 2; side++){
                const RibbonVertex& vertex = v[point * 2 + side];
                EXPECT_NEAR(vertex.position.x, x, 1e-3f);
                EXPECT_NEAR(vertex.position.y, 0.0f, 1e-4f);
                // Flat on a floor-level path: the width lies along Z
                EXPECT_NEAR(vertex.position.z, side == 0 ? -0.1f : 0.1f, 1e-4f);
                EXPECT_FLOAT_EQ(vertex.s, s);
                EXPECT_EQ(vertex.v, side == 0 ? 0.0f : 1.0f);
                EXPECT_EQ(vertex.strand, 0.0f);
                EXPECT_NEAR(vertex.dissolve, 0.5f * s, 1e-6f);
                EXPECT_NEAR(vertex.widthFactor, 1.0f, 1e-6f);
            }
        }
    }
    // the tail has caught the head: nothing to draw; after the bar: not live
    EXPECT_TRUE(run.at(0.75f).empty());
    EXPECT_TRUE(run.at(1.1f).empty());
}

// R12, R23: the jitter is held between steps (floor(time x Jitter Rate)), the same for the same
// step whatever came before, re-struck at the next step, frozen at rate 0, and seeded
TEST(VfxGeometry, RibbonJitterIsSteppedAndDeterministic){
    RibbonDoc d;
    d.set("mode", tokenValue("full"));
    d.set("strands", numberValue(2.0f));
    d.set("segments", numberValue(16.0f));
    d.set("jitterAmplitude", numberValue(0.3f));
    d.set("jitterRate", numberValue(10.0f));
    RibbonRun run(d.doc);
    const std::vector<RibbonVertex> a = run.at(0.31f);
    const std::vector<RibbonVertex> b = run.at(0.35f);
    const std::vector<RibbonVertex> c = run.at(0.41f);
    const std::vector<RibbonVertex> again = run.at(0.31f);
    ASSERT_EQ(a.size(), 2u * 17u * 2u);
    EXPECT_TRUE(same(a, b));
    EXPECT_FALSE(same(a, c));
    EXPECT_TRUE(same(a, again));
    float displaced = 0.0f;
    for (const RibbonVertex& v : a)
        displaced = std::max(displaced, std::fabs(v.position.y));
    EXPECT_GT(displaced, 1e-3f);

    EvalContext other;
    other.seed = 2;
    EXPECT_FALSE(same(a, run.at(0.31f, other)));

    d.set("jitterRate", numberValue(0.0f));
    RibbonRun frozen(d.doc);
    EXPECT_TRUE(same(frozen.at(0.31f), frozen.at(0.71f)));
}

// R12: Facing Flat lays the width across the path's binormal, Upright along its normal, Camera
// at right angles to the path and to the line to the camera
TEST(VfxGeometry, RibbonFacingModes){
    for (const char* facing : {"flat", "upright", "camera"}){
        SCOPED_TRACE(facing);
        RibbonDoc d;
        d.set("mode", tokenValue("full"));
        d.set("facing", tokenValue(facing));
        RibbonRun run(d.doc);
        EvalContext context;
        context.cameraPosition = Vector3(2.0f, 3.0f, 4.0f);
        const std::vector<RibbonVertex> v = run.at(0.5f, context);
        ASSERT_EQ(v.size(), 18u);
        for (size_t i = 0; i < v.size(); i += 2){
            const Vector3 across = v[i + 1].position - v[i].position;
            const Vector3 middle = (v[i + 1].position + v[i].position) * 0.5f;
            EXPECT_NEAR(length(across), 0.2f, 1e-4f);
            EXPECT_NEAR(across.x, 0.0f, 1e-4f);
            if (std::string(facing) == "flat")
                EXPECT_NEAR(across.y, 0.0f, 1e-4f);
            else if (std::string(facing) == "upright")
                EXPECT_NEAR(across.z, 0.0f, 1e-4f);
            else
                EXPECT_NEAR(dot(across, context.cameraPosition - middle), 0.0f, 1e-4f);
        }
    }
}

}  // namespace VfxGeometryTest_cpp
