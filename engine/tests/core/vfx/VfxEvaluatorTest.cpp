// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "support/AllocationCounter.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxEvaluator.h"
#include "vfx/VfxGeometry.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace VfxEvaluatorTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;
namespace fs = std::filesystem;

namespace {

    std::string describe(const std::vector<Issue>& issues){
        std::string text;
        for (const Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    bool hasIssue(const std::vector<Issue>& issues, const std::string& code){
        for (const Issue& i : issues){
            if (i.code == code) return true;
        }
        return false;
    }

    VfxDocument readFixture(const char* file){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/vfx" / file;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        VfxDocument doc;
        std::vector<Issue> issues;
        EXPECT_TRUE(VfxCodec::read(text, doc, issues)) << file << "\n" << describe(issues);
        return doc;
    }

    CompiledEffect compileOrFail(const VfxDocument& doc){
        CompiledEffect compiled;
        std::vector<Issue> issues;
        EXPECT_TRUE(compile(doc, compiled, issues)) << describe(issues);
        return compiled;
    }

    // a straight path along +X, 4 units long
    Path linePath(){
        Path path;
        path.spline.setType(spline::SplineType::Linear);
        std::vector<spline::SplineKnot> knots(2);
        knots[0].position = Vector3(0.0f, 0.0f, 0.0f);
        knots[1].position = Vector3(4.0f, 0.0f, 0.0f);
        path.spline.setKnots(knots);
        return path;
    }

    Layer makeLayer(const std::string& id, LayerType type, int order){
        Layer layer;
        layer.id = id;
        layer.name = id;
        layer.type = type;
        layer.order = order;
        layer.duration = layerDefaultDuration(type);
        return layer;
    }

    void set(Layer& layer, const char* key, const Value& value){
        const FieldSetResult result = setValue(layer, key, value);
        ASSERT_TRUE(result.ok) << key << ": " << result.error;
    }

    void place(Layer& layer, const std::string& path){
        layer.hasPlacement = true;
        layer.placement.path = path;
    }

    uint64_t fnv(const void* data, size_t bytes, uint64_t h = 1469598103934665603ull){
        const unsigned char* p = (const unsigned char*)data;
        for (size_t i = 0; i < bytes; i++){
            h ^= p[i];
            h *= 1099511628211ull;
        }
        return h;
    }

    // the frame's hash, and every Ribbon's vertices
    uint64_t frameAndRibbons(const CompiledEffect& compiled, const EvalContext& context, FrameState& frame, std::vector<RibbonVertex>& buffer){
        evaluate(compiled, context, frame);
        uint64_t h = frameStateHash(frame);
        for (size_t i = 0; i < compiled.layers.size(); i++){
            const uint32_t n = buildRibbonFrame(compiled, i, frame.layers[i], context, buffer);
            h = fnv(&n, sizeof(n), h);
            if (n > 0)
                h = fnv(buffer.data(), sizeof(RibbonVertex) * n, h);
        }
        return h;
    }

    // the frame with its unwrapped clock set aside
    uint64_t wrappedLayersHash(const FrameState& frame){
        FrameState copy = frame;
        copy.time = 0.0f;
        return frameStateHash(copy);
    }

}

// AC5, R2, R23: a layer that is a function of time evaluates to the same bytes at the same time
// whatever was evaluated before: forward, backward and shuffled passes over the reference slash
// and blast give the same frame hash and the same ribbon vertices at every time
TEST(VfxEvaluator, IsAFunctionOfTime){
    for (const char* file : {"reference_slash.vfx", "reference_blast.vfx"}){
        SCOPED_TRACE(file);
        const CompiledEffect compiled = compileOrFail(readFixture(file));
        ASSERT_FALSE(compiled.layers.empty());
        std::vector<float> times;
        for (int i = 0; i <= 24; i++)
            times.push_back(-0.05f + compiled.duration * 1.1f * (float)i / 24.0f);

        EvalContext context;
        context.seed = compiled.seed;
        context.cameraPosition = Vector3(1.0f, 3.0f, 8.0f);
        std::vector<RibbonVertex> buffer(compiled.maxRibbonVertices + 1);
        FrameState frame;

        std::vector<uint64_t> forward;
        for (const float t : times){
            context.time = t;
            forward.push_back(frameAndRibbons(compiled, context, frame, buffer));
        }
        std::vector<uint64_t> backward(times.size());
        for (size_t i = times.size(); i-- > 0;){
            context.time = times[i];
            backward[i] = frameAndRibbons(compiled, context, frame, buffer);
        }
        std::vector<size_t> order(times.size());
        for (size_t i = 0; i < order.size(); i++)
            order[i] = i;
        std::mt19937 shuffler(7);
        std::shuffle(order.begin(), order.end(), shuffler);
        std::vector<uint64_t> shuffled(times.size());
        for (const size_t i : order){
            context.time = times[i];
            shuffled[i] = frameAndRibbons(compiled, context, frame, buffer);
        }
        // a fresh FrameState agrees too
        FrameState fresh;
        context.time = times[9];
        const uint64_t alone = frameAndRibbons(compiled, context, fresh, buffer);

        for (size_t i = 0; i < times.size(); i++){
            EXPECT_EQ(forward[i], backward[i]) << "t = " << times[i];
            EXPECT_EQ(forward[i], shuffled[i]) << "t = " << times[i];
        }
        EXPECT_EQ(alone, forward[9]);
        // the frames do change over the run: the hash is not blind
        EXPECT_NE(forward[4], forward[8]);
    }
}

// AC6, R23: a layer's random values depend on the seed, its id and its own fields: adding a layer
// (which shifts every index), or changing another layer's count or seed, leaves them unchanged
TEST(VfxEvaluator, LayersDoNotShareRandomness){
    auto makeDoc = [](){
        VfxDocument doc;
        doc.duration = 1.5f;
        doc.seed = 5;
        doc.paths.set("arc", makeTemplatePath("arc"));
        Layer a = makeLayer("a", LayerType::Ribbon, 0);
        place(a, "arc");
        set(a, "mode", tokenValue("full"));
        set(a, "strands", numberValue(3.0f));
        set(a, "segments", numberValue(32.0f));
        set(a, "jitterAmplitude", numberValue(0.3f));
        Layer b = makeLayer("b", LayerType::Lettering, 1);
        set(b, "jitterAmount", numberValue(0.2f));
        Layer c = makeLayer("c", LayerType::Overlay, 2);
        Layer d = makeLayer("d", LayerType::Mesh, 3);
        set(d, "shape", tokenValue("spikes"));
        set(d, "spikeCount", numberValue(20.0f));
        doc.layers.set("a", a);
        doc.layers.set("b", b);
        doc.layers.set("c", c);
        doc.layers.set("d", d);
        return doc;
    };
    struct Snapshot {
        std::vector<RibbonVertex> a;
        Matrix4 b;
        uint32_t c = 0;
        std::vector<MeshVertex> d;
    };
    auto snapshot = [](const VfxDocument& doc, uint32_t seed){
        CompiledEffect compiled;
        std::vector<Issue> issues;
        EXPECT_TRUE(compile(doc, compiled, issues)) << describe(issues);
        EvalContext context;
        context.seed = seed;
        context.time = 0.4f;
        FrameState frame;
        evaluate(compiled, context, frame);
        Snapshot s;
        const int32_t a = compiled.findLayer("a");
        const int32_t b = compiled.findLayer("b");
        const int32_t c = compiled.findLayer("c");
        const int32_t d = compiled.findLayer("d");
        EXPECT_TRUE(a >= 0 && b >= 0 && c >= 0 && d >= 0);
        if (a < 0 || b < 0 || c < 0 || d < 0)
            return s;
        s.a.resize(compiled.maxRibbonVertices);
        s.a.resize(buildRibbonFrame(compiled, (size_t)a, frame.layers[(size_t)a], context, s.a));
        EXPECT_FALSE(s.a.empty());
        s.b = frame.layers[(size_t)b].world;
        s.c = frame.layers[(size_t)c].overlay.lineSeed;
        s.d = compiled.geometries[(size_t)compiled.layers[(size_t)d].mesh.geometryIndex].vertices;
        return s;
    };
    auto sameRibbon = [](const std::vector<RibbonVertex>& x, const std::vector<RibbonVertex>& y){
        return x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size() * sizeof(RibbonVertex)) == 0;
    };
    auto sameMesh = [](const std::vector<MeshVertex>& x, const std::vector<MeshVertex>& y){
        return x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size() * sizeof(MeshVertex)) == 0;
    };

    const VfxDocument base = makeDoc();
    const Snapshot before = snapshot(base, 5);

    // the values are random at all: another seed moves every one
    const Snapshot reseeded = snapshot(base, 6);
    EXPECT_FALSE(sameRibbon(before.a, reseeded.a));
    EXPECT_NE(before.b, reseeded.b);
    EXPECT_NE(before.c, reseeded.c);

    {
        // a new jittered ribbon drawn first: every index moves
        VfxDocument doc = makeDoc();
        Layer e = makeLayer("e", LayerType::Ribbon, -1);
        place(e, "arc");
        set(e, "jitterAmplitude", numberValue(0.5f));
        doc.layers.set("e", e);
        const Snapshot after = snapshot(doc, 5);
        EXPECT_TRUE(sameRibbon(before.a, after.a));
        EXPECT_EQ(before.b, after.b);
        EXPECT_EQ(before.c, after.c);
        EXPECT_TRUE(sameMesh(before.d, after.d));
    }
    {
        VfxDocument doc = makeDoc();
        set(*doc.layers.find("a"), "strands", numberValue(5.0f));
        const Snapshot after = snapshot(doc, 5);
        EXPECT_FALSE(sameRibbon(before.a, after.a));
        EXPECT_EQ(before.b, after.b);
        EXPECT_EQ(before.c, after.c);
        EXPECT_TRUE(sameMesh(before.d, after.d));
    }
    {
        VfxDocument doc = makeDoc();
        set(*doc.layers.find("d"), "spikeCount", numberValue(30.0f));
        set(*doc.layers.find("c"), "seed", numberValue(9.0f));
        const Snapshot after = snapshot(doc, 5);
        EXPECT_TRUE(sameRibbon(before.a, after.a));
        EXPECT_EQ(before.b, after.b);
        EXPECT_NE(before.c, after.c);
        // each spike hashes its own index: the first 20 keep their shape when the count grows
        ASSERT_EQ(after.d.size(), 30u * 6u);
        EXPECT_EQ(std::memcmp(before.d.data(), after.d.data(), before.d.size() * sizeof(MeshVertex)), 0);
    }
}

// AC47, R4: with loop on, every layer reads the clip time (t wrapped at the duration) and keeps its
// start; a Particles layer also gets the unwrapped time for a seamless looping emitter
TEST(VfxEvaluator, LoopWraps){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.loop = true;
    doc.paths.set("line", linePath());
    Layer mesh = makeLayer("m", LayerType::Mesh, 0);
    mesh.start.seconds = 0.25f;
    mesh.duration = 0.5f;
    Layer ribbon = makeLayer("r", LayerType::Ribbon, 1);
    place(ribbon, "line");
    set(ribbon, "jitterAmplitude", numberValue(0.2f));
    set(ribbon, "jitterRate", numberValue(8.0f));
    Layer overlay = makeLayer("o", LayerType::Overlay, 2);
    Layer screen = makeLayer("s", LayerType::Screen, 3);
    screen.duration = 1.0f;
    doc.layers.set("m", mesh);
    doc.layers.set("r", ribbon);
    doc.layers.set("o", overlay);
    doc.layers.set("s", screen);
    const CompiledEffect compiled = compileOrFail(doc);
    const size_t m = (size_t)compiled.findLayer("m");

    EvalContext context;
    FrameState frame;
    for (const float t : {0.125f, 0.375f, 0.5f, 0.625f, 0.875f}){
        context.time = t;
        evaluate(compiled, context, frame);
        const uint64_t first = wrappedLayersHash(frame);
        for (const float cycle : {1.0f, 2.0f, 3.0f}){
            context.time = t + cycle;
            evaluate(compiled, context, frame);
            EXPECT_EQ(frame.wrappedTime, t);
            EXPECT_EQ(wrappedLayersHash(frame), first) << "t = " << t << " + " << cycle;
        }
    }

    // a looped layer keeps its start: before 0.25 of each cycle the mesh is not drawn
    context.time = 2.125f;
    evaluate(compiled, context, frame);
    EXPECT_FALSE(frame.layers[m].live);
    context.time = 3.375f;
    evaluate(compiled, context, frame);
    EXPECT_TRUE(frame.layers[m].live);
    EXPECT_FLOAT_EQ(frame.layers[m].u, 0.25f);

    // the emitter's clock does not wrap; the wrapped one is there for one-shot emitters
    Layer particles = makeLayer("p", LayerType::Particles, 4);
    particles.start.seconds = 0.25f;
    particles.inlineEmitter = Json::object();
    doc.layers.set("p", particles);
    const CompiledEffect withEmitter = compileOrFail(doc);
    const size_t p = (size_t)withEmitter.findLayer("p");
    context.time = 2.5f;
    evaluate(withEmitter, context, frame);
    EXPECT_FLOAT_EQ(frame.layers[p].particles.emitterTime, 2.25f);
    EXPECT_FLOAT_EQ(frame.layers[p].particles.emitterTimeWrapped, 0.25f);
    EXPECT_TRUE(frame.layers[p].live);

    // without loop nothing wraps: the mesh's bar is over
    doc.loop = false;
    const CompiledEffect once = compileOrFail(doc);
    context.time = 1.375f;
    evaluate(once, context, frame);
    EXPECT_EQ(frame.wrappedTime, 1.375f);
    EXPECT_FALSE(frame.layers[(size_t)once.findLayer("m")].live);
}

// AC48, R7, R25: fixed, pinned and travelling placements with each Align put a Mesh where
// expected, composed with the instance transform; a Particles layer refuses to travel and the
// issue names the fix
TEST(VfxEvaluator, Placements){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.paths.set("line", linePath());
    auto mesh = [&](const std::string& id, int order){
        Layer layer = makeLayer(id, LayerType::Mesh, order);
        layer.duration = 1.0f;
        set(layer, "size", vector3Value(Vector3(1.0f, 1.0f, 1.0f)));
        set(layer, "sizeCurve", curveValue(Curve::constant(1.0f)));
        return layer;
    };
    Layer fixed = mesh("fixed", 0);
    fixed.hasPlacement = true;
    fixed.placement.position = Vector3(1.0f, 2.0f, 3.0f);
    fixed.placement.rotation = Vector3(0.0f, 90.0f, 0.0f);
    Layer pinned = mesh("pinned", 1);
    place(pinned, "line");
    pinned.placement.pinned = true;
    pinned.placement.at = 0.5f;
    pinned.placement.position = Vector3(0.0f, 1.0f, 0.0f);
    Layer travelling = mesh("travelling", 2);
    place(travelling, "line");
    Layer eased = mesh("eased", 3);
    place(eased, "line");
    eased.placement.ease = "in";
    Layer alongPath = mesh("alongPath", 4);
    place(alongPath, "line");
    alongPath.placement.align = Align::Path;
    Layer facing = mesh("facing", 5);
    place(facing, "line");
    facing.placement.pinned = true;
    facing.placement.at = 1.0f;
    facing.placement.align = Align::Camera;
    Layer spinning = mesh("spinning", 6);
    set(spinning, "spin", numberValue(180.0f));
    for (const Layer* layer : {&fixed, &pinned, &travelling, &eased, &alongPath, &facing, &spinning})
        doc.layers.set(layer->id, *layer);
    const CompiledEffect compiled = compileOrFail(doc);

    auto world = [&](const FrameState& frame, const char* id){
        return frame.layers[(size_t)compiled.findLayer(id)].world;
    };
    auto expectColumn = [](const Matrix4& m, unsigned int column, float x, float y, float z){
        const Vector4 c = m.column(column);
        EXPECT_NEAR(c.x, x, 1e-3f) << "column " << column;
        EXPECT_NEAR(c.y, y, 1e-3f) << "column " << column;
        EXPECT_NEAR(c.z, z, 1e-3f) << "column " << column;
    };

    EvalContext context;
    context.time = 0.5f;
    context.cameraPosition = Vector3(4.0f, 0.0f, 10.0f);
    context.cameraForward = Vector3(0.0f, 0.0f, -1.0f);
    FrameState frame;
    evaluate(compiled, context, frame);

    expectColumn(world(frame, "fixed"), 3, 1.0f, 2.0f, 3.0f);
    // turned 90 degrees about +Y: +X goes to -Z
    expectColumn(world(frame, "fixed"), 0, 0.0f, 0.0f, -1.0f);
    // pinned halfway, offset by its position
    expectColumn(world(frame, "pinned"), 3, 2.0f, 1.0f, 0.0f);
    // travelling linearly over the life: halfway at u = 0.5; eased in: a quarter of the way
    expectColumn(world(frame, "travelling"), 3, 2.0f, 0.0f, 0.0f);
    expectColumn(world(frame, "eased"), 3, 1.0f, 0.0f, 0.0f);
    // Align Path: +Y along the path's tangent, +X along its normal
    expectColumn(world(frame, "alongPath"), 1, 1.0f, 0.0f, 0.0f);
    expectColumn(world(frame, "alongPath"), 0, 0.0f, 1.0f, 0.0f);
    // Align Camera: +Y toward the camera
    expectColumn(world(frame, "facing"), 3, 4.0f, 0.0f, 0.0f);
    expectColumn(world(frame, "facing"), 1, 0.0f, 0.0f, 1.0f);
    // Spin 180 degrees a second, half a second in: +X turned to -Z
    expectColumn(world(frame, "spinning"), 0, 0.0f, 0.0f, -1.0f);

    context.time = 0.25f;
    evaluate(compiled, context, frame);
    expectColumn(world(frame, "travelling"), 3, 1.0f, 0.0f, 0.0f);

    // the instance transform moves every world layer (R25)
    context.time = 0.5f;
    context.transform = Matrix4::translateMatrix(Vector3(10.0f, 0.0f, 0.0f));
    evaluate(compiled, context, frame);
    expectColumn(world(frame, "fixed"), 3, 11.0f, 2.0f, 3.0f);
    expectColumn(world(frame, "travelling"), 3, 12.0f, 0.0f, 0.0f);
    expectColumn(world(frame, "facing"), 3, 14.0f, 0.0f, 0.0f);

    // a Particles layer pinned on the path sits there; travelling is refused with its fix
    Layer emitter = makeLayer("sparks", LayerType::Particles, 7);
    emitter.inlineEmitter = Json::object();
    place(emitter, "line");
    emitter.placement.pinned = true;
    emitter.placement.at = 0.5f;
    doc.layers.set("sparks", emitter);
    const CompiledEffect withEmitter = compileOrFail(doc);
    context.transform = Matrix4();
    evaluate(withEmitter, context, frame);
    expectColumn(frame.layers[(size_t)withEmitter.findLayer("sparks")].world, 3, 2.0f, 0.0f, 0.0f);

    doc.layers.find("sparks")->placement.pinned = false;
    CompiledEffect refused;
    std::vector<Issue> issues;
    EXPECT_FALSE(compile(doc, refused, issues));
    ASSERT_TRUE(hasIssue(issues, "particles_travelling")) << describe(issues);
}

// AC12, R52: once the FrameState is sized, a frame's evaluation, its ribbon vertices and the
// marker query allocate nothing, with exposed overrides set
TEST(VfxEvaluator, NoAllocationPerFrame){
    std::vector<CompiledEffect> effects;
    effects.push_back(compileOrFail(readFixture("reference_slash.vfx")));
    effects.push_back(compileOrFail(readFixture("reference_blast.vfx")));
    std::array<ExposedOverride, 4> overrides{};
    overrides[0].set = true;
    overrides[0].value = 1.5f;

    std::vector<FrameState> frames(effects.size());
    std::vector<std::vector<RibbonVertex>> buffers(effects.size());
    for (size_t e = 0; e < effects.size(); e++){
        prepareFrameState(effects[e], frames[e]);
        buffers[e].resize(effects[e].maxRibbonVertices);
    }
    EvalContext context;
    context.overrides = overrides;
    std::array<uint32_t, 8> crossed{};
    size_t drawn = 0;

    const testsupport::ThreadAllocationCount count;
    for (int i = 0; i < 240; i++){
        for (size_t e = 0; e < effects.size(); e++){
            const CompiledEffect& compiled = effects[e];
            context.time = (float)i / 60.0f;
            evaluate(compiled, context, frames[e]);
            for (size_t l = 0; l < compiled.layers.size(); l++)
                drawn += buildRibbonFrame(compiled, l, frames[e].layers[l], context, buffers[e]);
            drawn += markersCrossed(compiled, context.time - 1.0f / 60.0f, context.time, false, crossed);
        }
    }
    const uint64_t allocations = count.count();
    EXPECT_GT(drawn, 0u);
    if (testsupport::countsAllocations()){
        EXPECT_EQ(allocations, 0u) << "evaluating a frame allocates nothing";
    }
}

// R3, R33: markers come out sorted with their sounds; crossing them going forward reports each
// once, across loop wraps in order; going backward (or standing still) reports nothing
TEST(VfxEvaluator, MarkersFireForwardOnly){
    VfxDocument doc;
    doc.duration = 1.0f;
    Marker late;
    late.time = 0.8f;
    Marker hit;
    hit.time = 0.5f;
    hit.sound = "Sounds/hit.soundevent";
    Marker early;
    early.time = 0.2f;
    doc.markers.set("late", late);
    doc.markers.set("hit", hit);
    doc.markers.set("early", early);
    Layer layer = makeLayer("s", LayerType::Screen, 0);
    layer.start.marker = "hit";
    doc.layers.set("s", layer);
    const CompiledEffect compiled = compileOrFail(doc);
    ASSERT_EQ(compiled.markers.size(), 3u);
    EXPECT_EQ(compiled.markers[0].id, "early");
    EXPECT_EQ(compiled.markers[1].id, "hit");
    EXPECT_EQ(compiled.markers[1].sound, "Sounds/hit.soundevent");
    EXPECT_EQ(compiled.markers[2].id, "late");
    // a layer attached to a marker starts at it
    EXPECT_FLOAT_EQ(compiled.layers[0].start, 0.5f);

    std::array<uint32_t, 8> out{};
    auto crossed = [&](float t0, float t1, bool loop){
        const size_t n = markersCrossed(compiled, t0, t1, loop, out);
        std::vector<std::string> ids;
        for (size_t i = 0; i < n; i++)
            ids.push_back(compiled.markers[out[i]].id);
        return ids;
    };
    using Ids = std::vector<std::string>;
    EXPECT_EQ(crossed(0.0f, 0.3f, false), Ids({"early"}));
    EXPECT_EQ(crossed(0.3f, 0.5f, false), Ids());
    EXPECT_EQ(crossed(0.5f, 0.6f, false), Ids({"hit"}));
    EXPECT_EQ(crossed(0.0f, 1.0f, false), Ids({"early", "hit", "late"}));
    EXPECT_EQ(crossed(0.6f, 0.3f, false), Ids());
    EXPECT_EQ(crossed(0.4f, 0.4f, false), Ids());
    EXPECT_EQ(crossed(0.9f, 1.25f, false), Ids());
    EXPECT_EQ(crossed(0.9f, 1.25f, true), Ids({"early"}));
    EXPECT_EQ(crossed(0.7f, 2.25f, true), Ids({"late", "early", "hit", "late", "early"}));
    // the output's size caps the count
    std::array<uint32_t, 2> small{};
    EXPECT_EQ(markersCrossed(compiled, 0.0f, 3.0f, true, small), 2u);
}

// R8, AC49: an exposed float sets or scales its targets and an exposed colour sets its own, at
// evaluation time from the same compiled effect: no recompile; without an override the default
// applies, and an override is held to the parameter's range
TEST(VfxEvaluator, ExposedOverridesChangeValuesWithoutRecompile){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.paths.set("line", linePath());
    Layer ribbon = makeLayer("b1", LayerType::Ribbon, 0);
    place(ribbon, "line");
    set(ribbon, "intensity", numberValue(2.0f));
    set(ribbon, "width", numberValue(0.3f));
    Layer screen = makeLayer("h1", LayerType::Screen, 1);
    screen.duration = 1.0f;
    doc.layers.set("b1", ribbon);
    doc.layers.set("h1", screen);
    Exposed power;
    power.type = ExposedType::Float;
    power.defaultFloat = 1.0f;
    power.min = 0.0f;
    power.max = 2.0f;
    power.targets.push_back(ExposedTarget{"b1", "intensity", TargetMode::Scale});
    Exposed thickness;
    thickness.type = ExposedType::Float;
    thickness.defaultFloat = 0.5f;
    thickness.min = 0.0f;
    thickness.max = 1.0f;
    thickness.targets.push_back(ExposedTarget{"b1", "width", TargetMode::Set});
    Exposed tint;
    tint.type = ExposedType::Color;
    tint.defaultColor = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    tint.targets.push_back(ExposedTarget{"h1", "flashColor", TargetMode::Set});
    doc.exposed.set("power", power);
    doc.exposed.set("thickness", thickness);
    doc.exposed.set("tint", tint);
    const CompiledEffect compiled = compileOrFail(doc);
    ASSERT_EQ(compiled.exposed.size(), 3u);
    const size_t b1 = (size_t)compiled.findLayer("b1");
    const size_t h1 = (size_t)compiled.findLayer("h1");
    const size_t stripsBefore = compiled.strips.size();

    EvalContext context;
    context.time = 0.5f;
    FrameState frame;
    evaluate(compiled, context, frame);
    EXPECT_FLOAT_EQ(frame.layers[b1].surface.intensity, 2.0f);   // scale by the default 1
    EXPECT_FLOAT_EQ(frame.layers[b1].ribbon.width, 0.5f);        // set to the default
    EXPECT_FLOAT_EQ(frame.layers[h1].flash.color.x, 1.0f);

    std::array<ExposedOverride, 3> overrides{};
    overrides[(size_t)compiled.findExposed("power")].set = true;
    overrides[(size_t)compiled.findExposed("power")].value = 1.5f;
    overrides[(size_t)compiled.findExposed("thickness")].set = true;
    overrides[(size_t)compiled.findExposed("thickness")].value = 3.0f;    // past its range
    overrides[(size_t)compiled.findExposed("tint")].set = true;
    overrides[(size_t)compiled.findExposed("tint")].color = Vector4(1.0f, 0.25f, 0.0f, 1.0f);
    context.overrides = overrides;
    evaluate(compiled, context, frame);
    EXPECT_FLOAT_EQ(frame.layers[b1].surface.intensity, 3.0f);
    EXPECT_FLOAT_EQ(frame.layers[b1].ribbon.width, 1.0f);
    EXPECT_FLOAT_EQ(frame.layers[h1].flash.color.y, 0.25f);
    EXPECT_FLOAT_EQ(frame.layers[h1].flash.color.z, 0.0f);
    EXPECT_EQ(compiled.strips.size(), stripsBefore);
}

// R93: the bounds over the whole run hold every vertex the reference effects draw at the sampled
// times: each Ribbon's built vertices and each Mesh's geometry through its world matrix
TEST(VfxEvaluator, BoundsOverRunHoldEveryVertex){
    for (const char* file : {"reference_slash.vfx", "reference_blast.vfx"}){
        SCOPED_TRACE(file);
        const CompiledEffect compiled = compileOrFail(readFixture(file));
        const uint32_t samples = 16;
        const VfxBounds bounds = boundsOverRun(compiled, samples);
        ASSERT_FALSE(bounds.empty);

        EvalContext context;
        context.seed = compiled.seed;
        FrameState frame;
        std::vector<RibbonVertex> buffer(compiled.maxRibbonVertices);
        size_t checked = 0;
        for (uint32_t i = 0; i < samples; i++){
            context.time = compiled.duration * (float)i / (float)(samples - 1);
            evaluate(compiled, context, frame);
            for (size_t l = 0; l < compiled.layers.size(); l++){
                const CompiledLayer& layer = compiled.layers[l];
                const LayerFrame& f = frame.layers[l];
                if (!f.live)
                    continue;
                if (layer.type == LayerType::Ribbon){
                    const uint32_t n = buildRibbonFrame(compiled, l, f, context, buffer);
                    for (uint32_t v = 0; v < n; v++){
                        ASSERT_TRUE(bounds.contains(buffer[v].position, 1e-4f)) << layer.id << " at t = " << context.time;
                        ASSERT_TRUE(f.bounds.contains(buffer[v].position, 1e-4f)) << layer.id << " at t = " << context.time;
                    }
                    checked += n;
                }else if (layer.type == LayerType::Mesh){
                    const MeshGeometry& geometry = compiled.geometries[(size_t)layer.mesh.geometryIndex];
                    for (const MeshVertex& v : geometry.vertices){
                        const Vector3 p = f.world.transformAffine(v.position);
                        ASSERT_TRUE(bounds.contains(p, 1e-4f)) << layer.id << " at t = " << context.time;
                        ASSERT_TRUE(f.bounds.contains(p, 1e-4f)) << layer.id << " at t = " << context.time;
                    }
                    checked += geometry.vertices.size();
                }
            }
        }
        EXPECT_GT(checked, 0u);
    }
}

}  // namespace VfxEvaluatorTest_cpp
