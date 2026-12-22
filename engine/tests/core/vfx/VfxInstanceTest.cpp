// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VfxInstance on the CPU (engine/core/vfx/VfxInstance.h; docs/specs/VFX-visual-effects.md R2,
// R4, R8, R24-R33, R44, AC12, AC17, AC18): the clock and Loop, when an instance is finished,
// markers forward only, exposed overrides, Endpoints and Spline path bindings, the bake recipe
// hash, solo and hidden layers, no allocation per frame once warm, and a video Media layer's own
// source (R20, R49: the video time it asks for, waiting on a fixed time step, let go when the layer
// is not live; a fake source through VideoSourceFactory's test override, which decodes nothing).
// Assets are made with VfxEffectAsset::fromDocument and nothing is drawn: no GPU.

#include <gtest/gtest.h>

#include "Engine.h"
#include "support/AllocationCounter.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxInstance.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxVideoSource.h"
#if JASPERENGINE_VIDEO
#include "media/IVideoSource.h"
#include "media/VideoSourceFactory.h"
#endif

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace VfxInstanceTest_cpp {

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

    VfxDocument readFixture(const char* file){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/vfx" / file;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        VfxDocument doc;
        std::vector<Issue> issues;
        EXPECT_TRUE(VfxCodec::read(text, doc, issues)) << file << "\n" << describe(issues);
        return doc;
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

    // a straight path from `a` to `b`
    Path linePath(const Vector3& a, const Vector3& b){
        Path path;
        path.spline.setType(spline::SplineType::Linear);
        std::vector<spline::SplineKnot> knots(2);
        knots[0].position = a;
        knots[1].position = b;
        path.spline.setKnots(knots);
        return path;
    }

    // a Mesh on the whole clip, pinned at `at` on path `path` (or at the origin without one)
    Layer pinnedMesh(const std::string& id, int order, const std::string& path, float at){
        Layer mesh = makeLayer(id, LayerType::Mesh, order);
        mesh.start.seconds = 0.0f;
        mesh.duration = 1.0f;
        if (!path.empty()){
            mesh.hasPlacement = true;
            mesh.placement.path = path;
            mesh.placement.pinned = true;
            mesh.placement.at = at;
        }
        return mesh;
    }

    // one emitter in the .particles form: an Analytic burst of `count` at its start, living `life`
    Json burstEmitter(int count, float life){
        return Json::parse(R"({"version": 1, "duration": 1, "looping": false, "simulationMode": "analytic", "maxParticles": 64,
            "modules": [
              {"type": "main", "startLifetime": )" + std::to_string(life) + R"(, "startSpeed": 0, "startSize": 0.1},
              {"type": "emission", "rateOverTime": 0, "bursts": [{"time": 0, "count": )" + std::to_string(count) + R"(}]},
              {"type": "shape", "shape": "sphere", "radius": 0.1}
            ]})");
    }

    VfxUpdate frameStep(double dt){
        VfxUpdate step;
        step.dt = dt;
        step.submitScreen = false;
        return step;
    }

    Vector3 positionOf(const Matrix4& world){
        const Vector4 c = world.column(3);
        return Vector3(c.x, c.y, c.z);
    }

    void expectNear(const Vector3& actual, const Vector3& expected, float tolerance, const char* what){
        EXPECT_NEAR(actual.x, expected.x, tolerance) << what;
        EXPECT_NEAR(actual.y, expected.y, tolerance) << what;
        EXPECT_NEAR(actual.z, expected.z, tolerance) << what;
    }

    std::vector<std::string> markerNames(const VfxInstance& instance){
        std::vector<std::string> names;
        for (const VfxMarkerEvent& event : instance.markers())
            names.push_back(event.name);
        return names;
    }

#if JASPERENGINE_VIDEO
    // the fake videos open now, and what the last one was asked for
    int vfxFakeVideos = 0;
    int vfxFakeIteration = -1;
    double vfxFakeSeconds = -1.0;
    bool vfxFakeWaited = false;

    // a 1 s video at 10 frames a second, open at once, whose frames carry no picture (nothing to
    // convert without a GPU)
    class VfxFakeVideo : public IVideoSource {
    public:
        VfxFakeVideo(){
            vfxFakeVideos++;
            info.hasVideo = true;
            info.width = info.height = info.displayWidth = info.displayHeight = 4;
            info.frameRate = 10.0;
            info.frameCount = 10;
            info.duration = 1.0;
            info.durationNs = 1000000000;
            info.container = "webm";
            info.videoCodec = "V_AV1";
        }
        ~VfxFakeVideo() override{ vfxFakeVideos--; }

        State getState() const override{ return State::READY; }
        State waitOpen() override{ return State::READY; }
        const VideoInfo& getInfo() const override{ return info; }
        MediaError getError() const override{ return MediaError(); }
        void setLoop(bool) override{}
        FrameResult acquireFrame(int iteration, double seconds, bool wait, int64_t shown, VideoFrame& frame) override{
            vfxFakeIteration = iteration;
            vfxFakeSeconds = seconds;
            vfxFakeWaited = wait;
            const int64_t sequence = sequenceFor(iteration, seconds);
            if (sequence == shown)
                return FrameResult::SAME;
            frame = VideoFrame();
            frame.sequence = sequence;
            frame.index = frameIndexFor(seconds);
            return FrameResult::NEW;
        }
        int64_t sequenceFor(int iteration, double seconds) const override{ return (int64_t)iteration * 10 + frameIndexFor(seconds); }
        int frameIndexFor(double seconds) const override{ return std::clamp((int)(seconds * 10.0 + 1e-6), 0, 9); }
        double keyframeTimeAtOrBefore(double) const override{ return 0.0; }
        void syncAudio(int64_t) override{}
        bool isAudioSyncPending() const override{ return false; }
        void waitAudioSync() override{}
        std::shared_ptr<VideoAudioRing> getAudioRing() const override{ return nullptr; }
        bool pump(int) override{ return false; }
        VideoStats getStats() const override{ return VideoStats(); }
        double getBufferedSeconds() const override{ return 1.0; }
        bool isFrameExact() const override{ return true; }
        const char* backendName() const override{ return "fake"; }

    private:
        VideoInfo info;
    };
#endif

}

// R2, R4, R24, R26: the clock adds each update's dt; Loop Asset follows the effect, On wraps the
// clip time at the duration and Off does not; a seek sets the time; restart goes back to 0
TEST(VfxInstance, ClockAdvancesAndLoops){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.layers.set("m", pinnedMesh("m", 0, "", 0.0f));
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));
    EXPECT_DOUBLE_EQ(instance->duration(), 1.0);

    for (int i = 0; i < 3; i++)
        instance->update(frameStep(0.25));
    EXPECT_NEAR(instance->time(), 0.75, 1e-9);
    EXPECT_NEAR(instance->frame().wrappedTime, 0.75f, 1e-6f);

    instance->update(frameStep(0.5));
    EXPECT_NEAR(instance->time(), 1.25, 1e-9);
    EXPECT_NEAR(instance->frame().wrappedTime, 1.25f, 1e-6f) << "the effect does not loop: Asset keeps the clip time";
    EXPECT_FALSE(instance->frame().layers[0].live);

    instance->setLoop(LoopMode::On);
    instance->update(frameStep(0.0));
    EXPECT_NEAR(instance->frame().wrappedTime, 0.25f, 1e-5f) << "Loop On wraps at the duration";
    EXPECT_NEAR(instance->time(), 1.25, 1e-9) << "the instance's own clock is never wrapped";
    EXPECT_TRUE(instance->frame().layers[0].live);

    doc.loop = true;
    instance->setEffect(VfxEffectAsset::fromDocument(doc));
    instance->setLoop(LoopMode::Off);
    instance->setTime(1.5);
    instance->update(frameStep(0.0));
    EXPECT_NEAR(instance->frame().wrappedTime, 1.5f, 1e-6f) << "Loop Off plays a looping effect once";

    instance->restart();
    EXPECT_DOUBLE_EQ(instance->time(), 0.0);
    instance->update(frameStep(0.1));
    EXPECT_NEAR(instance->time(), 0.1, 1e-9);
}

// R33, AC18: a marker fires once when the clock crosses it going forward, never on a seek, and
// again on each loop
TEST(VfxInstance, MarkersFireForwardOnly){
    VfxDocument doc;
    doc.duration = 1.0f;
    Marker impact;
    impact.time = 0.5f;
    impact.sound = "Sounds/hit.soundevent";
    doc.markers.set("impact", impact);
    Marker end;
    end.time = 0.9f;
    doc.markers.set("end", end);
    doc.layers.set("m", pinnedMesh("m", 0, "", 0.0f));
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));

    instance->update(frameStep(0.3));
    EXPECT_TRUE(instance->markers().empty());
    instance->update(frameStep(0.3));
    ASSERT_EQ(markerNames(*instance), std::vector<std::string>({"impact"}));
    EXPECT_EQ(instance->markers()[0].sound, "Sounds/hit.soundevent");
    EXPECT_FLOAT_EQ(instance->markers()[0].time, 0.5f);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->markers().empty()) << "standing still fires nothing";

    // a seek back and one forward across both markers fire nothing
    instance->setTime(0.1);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->markers().empty());
    instance->setTime(0.95);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->markers().empty()) << "a seek fires nothing (R33)";

    // played from the seek: the markers ahead fire again
    instance->setTime(0.1);
    instance->update(frameStep(0.0));
    instance->update(frameStep(0.85));
    EXPECT_EQ(markerNames(*instance), std::vector<std::string>({"impact", "end"}));

    // looping: crossing the wrap reaches the next run's markers
    instance->setLoop(LoopMode::On);
    instance->update(frameStep(0.6));
    EXPECT_EQ(markerNames(*instance), std::vector<std::string>({"impact"})) << "0.95 to 1.55: the second run's impact";
}

// R26, R33, R34: a Screen layer's shake starts when forward play enters its window, never on a
// seek into it nor on the update after one; the frame still carries the shake a scrub shows
TEST(VfxInstance, ShakesStartOnForwardPlayOnly){
    VfxDocument doc;
    doc.duration = 1.0f;
    Layer screen = makeLayer("s", LayerType::Screen, 0);
    screen.start.seconds = 0.5f;
    screen.duration = 0.2f;
    doc.layers.set("s", screen);
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));

    instance->update(frameStep(0.3));
    EXPECT_TRUE(instance->shakes().empty()) << "before the window";

    instance->setTime(0.55);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->shakes().empty()) << "a seek into the window starts no shake";
    EXPECT_TRUE(instance->frame().layers[0].shake.active) << "the scrubbed frame still shakes the preview";
    instance->update(frameStep(0.01));
    EXPECT_TRUE(instance->shakes().empty()) << "nor the play that follows the seek";

    instance->setTime(0.1);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->shakes().empty());
    instance->update(frameStep(0.45));
    ASSERT_EQ(instance->shakes().size(), 1u) << "playing forward into the window starts it once";
    EXPECT_EQ(instance->shakes()[0].layer, 0u);
    instance->update(frameStep(0.05));
    EXPECT_TRUE(instance->shakes().empty()) << "a live shake does not start again";
}

// R24, R31: a non-looping effect is finished once its time passed the duration and its last
// particle died; a looping one never is; no effect is finished
TEST(VfxInstance, FinishedAfterDurationAndLastParticle){
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->update(frameStep(0.1));
    EXPECT_TRUE(instance->finished()) << "an instance with no effect plays nothing";
    EXPECT_FALSE(instance->hasDraws());

    VfxDocument doc;
    doc.duration = 1.0f;
    doc.layers.set("m", pinnedMesh("m", 0, "", 0.0f));
    Layer sparks = makeLayer("p", LayerType::Particles, 1);
    sparks.start.seconds = 0.9f;
    sparks.hasDuration = true;
    sparks.duration = 0.1f;
    sparks.inlineEmitter = burstEmitter(20, 0.5f);
    doc.layers.set("p", sparks);
    const std::shared_ptr<VfxEffectAsset> asset = VfxEffectAsset::fromDocument(doc);
    EXPECT_TRUE(asset->issues().empty() || !asset->issues().front().error) << describe(asset->issues());
    instance->setEffect(asset);

    instance->update(frameStep(0.5));
    EXPECT_FALSE(instance->finished());
    instance->update(frameStep(0.55));
    EXPECT_NEAR(instance->time(), 1.05, 1e-9);
    EXPECT_GT(instance->particleCount(), 0u) << "the burst at 0.9 is alive";
    EXPECT_FALSE(instance->finished()) << "past the duration, but its particles live";
    for (int i = 0; i < 30; i++)
        instance->update(frameStep(0.1));
    EXPECT_EQ(instance->particleCount(), 0u);
    EXPECT_TRUE(instance->finished());

    instance->setLoop(LoopMode::On);
    instance->update(frameStep(0.1));
    EXPECT_FALSE(instance->finished()) << "a looping instance never finishes";
}

// R8, R30, AC49: exposed floats and colours write the frame per instance, by name and type;
// clearing them gives the document's defaults back; a gradient takes only a gradient parameter
TEST(VfxInstance, OverridesWriteTheFrame){
    VfxDocument doc;
    doc.duration = 1.0f;
    Layer mesh = pinnedMesh("m", 0, "", 0.0f);
    set(mesh, "intensity", numberValue(2.0f));
    doc.layers.set("m", mesh);
    Layer screen = makeLayer("h", LayerType::Screen, 1);
    screen.duration = 1.0f;
    doc.layers.set("h", screen);
    Gradient fire;
    fire.colorKeys = {GradientColorKey{0.0f, Vector3(1.0f, 0.0f, 0.0f)}, GradientColorKey{1.0f, Vector3(1.0f, 1.0f, 0.0f)}};
    doc.gradients.set("main", fire);
    Exposed power;
    power.type = ExposedType::Float;
    power.defaultFloat = 1.0f;
    power.min = 0.0f;
    power.max = 4.0f;
    power.targets.push_back(ExposedTarget{"m", "intensity", TargetMode::Scale});
    doc.exposed.set("power", power);
    Exposed tint;
    tint.type = ExposedType::Color;
    tint.targets.push_back(ExposedTarget{"h", "flashColor", TargetMode::Set});
    doc.exposed.set("tint", tint);
    Exposed palette;
    palette.type = ExposedType::Gradient;
    palette.role = "main";
    doc.exposed.set("palette", palette);

    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));
    instance->setTime(0.5);
    instance->update(frameStep(0.0));
    EXPECT_FLOAT_EQ(instance->frame().layers[0].surface.intensity, 2.0f);

    EXPECT_TRUE(instance->setFloat("power", 1.5f));
    EXPECT_TRUE(instance->setColor("tint", Vector4(0.0f, 0.5f, 1.0f, 1.0f)));
    instance->update(frameStep(0.0));
    EXPECT_FLOAT_EQ(instance->frame().layers[0].surface.intensity, 3.0f);
    EXPECT_FLOAT_EQ(instance->frame().layers[1].flash.color.y, 0.5f);

    EXPECT_FALSE(instance->setFloat("tint", 1.0f)) << "a colour parameter takes no float";
    EXPECT_FALSE(instance->setColor("power", Vector4(1.0f, 1.0f, 1.0f, 1.0f)));
    EXPECT_FALSE(instance->setFloat("missing", 1.0f));
    EXPECT_FALSE(instance->setGradient("power", fire));
    EXPECT_TRUE(instance->setGradient("palette", fire));

    // another instance of the same asset keeps the defaults
    std::unique_ptr<VfxInstance> other = VfxInstance::create();
    other->setEffect(instance->effect());
    other->setTime(0.5);
    other->update(frameStep(0.0));
    EXPECT_FLOAT_EQ(other->frame().layers[0].surface.intensity, 2.0f);

    instance->clearOverrides();
    instance->update(frameStep(0.0));
    EXPECT_FLOAT_EQ(instance->frame().layers[0].surface.intensity, 2.0f);
    EXPECT_FLOAT_EQ(instance->frame().layers[1].flash.color.y, 1.0f);
}

// R29, AC17: Endpoints moves, turns and scales the authored path so its ends land on the two
// world points, whatever the transform; a Spline binding follows a world-space spline; clearing
// brings the authored path back
TEST(VfxInstance, PathBindingsLandOnTheirPoints){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.paths.set("p", linePath(Vector3(0.0f, 0.0f, 0.0f), Vector3(4.0f, 0.0f, 0.0f)));
    doc.layers.set("a", pinnedMesh("a", 0, "p", 0.0f));
    doc.layers.set("b", pinnedMesh("b", 1, "p", 1.0f));
    doc.layers.set("c", pinnedMesh("c", 2, "p", 0.5f));
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));
    instance->setTransform(Matrix4::translateMatrix(Vector3(10.0f, 0.0f, 0.0f)) * Matrix4::scaleMatrix(Vector3(2.0f, 2.0f, 2.0f)));
    instance->setTime(0.5);
    instance->update(frameStep(0.0));
    expectNear(positionOf(instance->frame().layers[1].world), Vector3(18.0f, 0.0f, 0.0f), 1e-3f, "the authored end through the transform");

    EXPECT_FALSE(instance->setPathEndpoints("nope", Vector3(), Vector3()));
    ASSERT_TRUE(instance->setPathEndpoints("p", Vector3(1.0f, 2.0f, 3.0f), Vector3(1.0f, 2.0f, -5.0f)));
    instance->update(frameStep(0.0));
    expectNear(positionOf(instance->frame().layers[0].world), Vector3(1.0f, 2.0f, 3.0f), 1e-3f, "the start on the first point");
    expectNear(positionOf(instance->frame().layers[1].world), Vector3(1.0f, 2.0f, -5.0f), 1e-3f, "the end on the second point");
    expectNear(positionOf(instance->frame().layers[2].world), Vector3(1.0f, 2.0f, -1.0f), 1e-3f, "the middle between them");

    // the same points after the instance moved: still there
    instance->setTransform(Matrix4::translateMatrix(Vector3(-3.0f, 1.0f, 7.0f)));
    instance->update(frameStep(0.0));
    expectNear(positionOf(instance->frame().layers[1].world), Vector3(1.0f, 2.0f, -5.0f), 1e-3f, "the end after a move");

    spline::SplineData rise;
    rise.setType(spline::SplineType::Linear);
    std::vector<spline::SplineKnot> knots(2);
    knots[0].position = Vector3(0.0f, 0.0f, 0.0f);
    knots[1].position = Vector3(0.0f, 4.0f, 0.0f);
    rise.setKnots(knots);
    ASSERT_TRUE(instance->setPathSpline("p", rise));
    instance->update(frameStep(0.0));
    expectNear(positionOf(instance->frame().layers[1].world), Vector3(0.0f, 4.0f, 0.0f), 1e-3f, "the end on the spline's");
    expectNear(positionOf(instance->frame().layers[2].world), Vector3(0.0f, 2.0f, 0.0f), 1e-2f, "the middle on the spline's");

    ASSERT_TRUE(instance->clearPath("p"));
    instance->update(frameStep(0.0));
    expectNear(positionOf(instance->frame().layers[1].world), Vector3(1.0f, 1.0f, 7.0f), 1e-3f, "the authored path again");
}

// R7, R10: an Analytic emitter shown at exactly its layer's start (a seek to a marker) is at its
// placement from that first frame: its particles' box is around the path's end, not around the
// origin a fresh emitter starts from (surge_cannon's age-0 spray drew there on its first preview)
TEST(VfxInstance, AnalyticEmitterAtItsStartIsAtItsPlace){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.paths.set("p", linePath(Vector3(0.0f, 0.0f, 0.0f), Vector3(4.0f, 0.0f, 0.0f)));
    Layer spray = makeLayer("s", LayerType::Particles, 0);
    spray.start.seconds = 0.5f;
    spray.hasDuration = true;
    spray.duration = 0.3f;
    spray.hasPlacement = true;
    spray.placement.path = "p";
    spray.placement.pinned = true;
    spray.placement.at = 1.0f;
    spray.inlineEmitter = burstEmitter(8, 0.4f);
    doc.layers.set("s", spray);
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));
    instance->setTime(0.5);
    instance->update(frameStep(0.0));
    const VfxBounds box = instance->bounds();
    ASSERT_FALSE(box.empty) << "the emitter is live at its start";
    EXPECT_GT(box.max.x - box.min.x, 0.05f) << "the emitter's own box, not only its place";
    expectNear((box.min + box.max) * 0.5f, Vector3(4.0f, 0.0f, 0.0f), 0.05f, "around the path's end");
}

// R44: the bake recipe is the same for the same document, ignores the preview and library
// members (an export strips them) and changes with anything a bake would draw
TEST(VfxInstance, RecipeHashIsStable){
    const VfxDocument slash = readFixture("reference_slash.vfx");
    const std::string recipe = bakeRecipeHash(slash);
    EXPECT_EQ(recipe.size(), 16u);
    EXPECT_EQ(recipe.find_first_not_of("0123456789abcdef"), std::string::npos) << recipe;
    EXPECT_EQ(bakeRecipeHash(readFixture("reference_slash.vfx")), recipe);

    VfxDocument written;
    std::vector<Issue> issues;
    ASSERT_TRUE(VfxCodec::read(VfxCodec::write(slash), written, issues));
    EXPECT_EQ(bakeRecipeHash(written), recipe) << "a canonical round trip keeps it";

    VfxDocument previewed = slash;
    previewed.preview.figure = true;
    previewed.preview.look = "look/anime_glow";
    EXPECT_EQ(bakeRecipeHash(previewed), recipe) << "preview settings bake nothing";

    VfxDocument longer = slash;
    longer.duration += 0.5f;
    EXPECT_NE(bakeRecipeHash(longer), recipe);
    EXPECT_NE(bakeRecipeHash(readFixture("reference_blast.vfx")), recipe);

    EXPECT_EQ(bakeIndexPath("Effects/blast.vfx"), "Effects/blast.vfxbake.json");
    EXPECT_STREQ(builtinPatternPath("clouds"), "vfx/patterns/clouds.png");
}

// R36, the Designer's solo and eye: a culled update prepares nothing; a hidden or unsoloed layer
// draws nothing while the others still do
TEST(VfxInstance, SoloHiddenAndCulledLayersPrepareNothing){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.layers.set("a", pinnedMesh("a", 0, "", 0.0f));
    doc.layers.set("b", pinnedMesh("b", 1, "", 0.0f));
    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(VfxEffectAsset::fromDocument(doc));
    instance->setTime(0.5);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->hasDraws());
    EXPECT_FALSE(instance->bounds().empty);

    VfxUpdate culled = frameStep(0.1);
    culled.visible = false;
    instance->update(culled);
    EXPECT_FALSE(instance->hasDraws()) << "culled: time only (R36)";
    EXPECT_NEAR(instance->time(), 0.6, 1e-9);

    instance->setLayerHidden(0, true);
    instance->setLayerHidden(1, true);
    instance->update(frameStep(0.0));
    EXPECT_FALSE(instance->hasDraws());
    instance->setLayerHidden(1, false);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->hasDraws());
    instance->setSoloLayer(0);
    instance->update(frameStep(0.0));
    EXPECT_FALSE(instance->hasDraws()) << "solo on the hidden layer";
    instance->setSoloLayer(1);
    instance->update(frameStep(0.0));
    EXPECT_TRUE(instance->hasDraws());

    VfxQueueItem item;
    instance->fillQueueItem(item);
    EXPECT_NE(item.drawable, nullptr);
    EXPECT_FALSE(item.bounds.isNull());
}

// AC12: once warm, a frame of the reference slash and blast (ribbons rebuilt, meshes, sparks,
// screen requests) allocates nothing
TEST(VfxInstance, NoAllocationPerFrameOnceWarm){
    std::vector<std::unique_ptr<VfxInstance>> instances;
    for (const char* file : {"reference_slash.vfx", "reference_blast.vfx"}){
        std::unique_ptr<VfxInstance> instance = VfxInstance::create();
        instance->setEffect(VfxEffectAsset::fromDocument(readFixture(file)));
        instance->setSeed(7);
        instances.push_back(std::move(instance));
    }
    VfxUpdate step = frameStep(1.0 / 60.0);
    step.cameraPosition = Vector3(1.0f, 3.0f, 8.0f);
    // past every layer's start, every emitter started
    for (int i = 0; i < 30; i++){
        for (std::unique_ptr<VfxInstance>& instance : instances)
            instance->update(step);
    }
    bool drew = false;
    const testsupport::ThreadAllocationCount count;
    for (int i = 0; i < 120; i++){
        for (std::unique_ptr<VfxInstance>& instance : instances){
            instance->update(step);
            drew = drew || instance->hasDraws();
        }
    }
    const uint64_t allocations = count.count();
    EXPECT_TRUE(drew);
    if (testsupport::countsAllocations()){
        EXPECT_EQ(allocations, 0u) << "a warm frame allocates nothing";
    }
}

// R32, R23: the same seed gives the same frames and emitters; another seed other emitters
TEST(VfxInstance, SeedsRepeat){
    const VfxDocument blast = readFixture("reference_blast.vfx");
    const std::shared_ptr<VfxEffectAsset> asset = VfxEffectAsset::fromDocument(blast);
    std::unique_ptr<VfxInstance> first = VfxInstance::create();
    std::unique_ptr<VfxInstance> second = VfxInstance::create();
    first->setEffect(asset);
    second->setEffect(asset);
    first->setSeed(11);
    second->setSeed(11);
    for (int i = 0; i < 20; i++){
        first->update(frameStep(1.0 / 30.0));
        second->update(frameStep(1.0 / 30.0));
    }
    EXPECT_EQ(first->stateHash(), second->stateHash());
    EXPECT_GT(first->particleCount(), 0u);

    second->setSeed(12);
    second->setTime(first->time());
    second->update(frameStep(0.0));
    EXPECT_NE(first->stateHash(), second->stateHash());
}

// R26, AC50: a Simulated emitter sought backwards re-simulates from zero to the same state as a
// fresh instance sought straight to that time; played on past it, it is elsewhere
TEST(VfxInstance, BackwardSeekResimulates){
    VfxDocument doc;
    doc.duration = 2.0f;
    Layer sparks = makeLayer("p", LayerType::Particles, 0);
    sparks.start.seconds = 0.0f;
    sparks.hasDuration = true;
    sparks.duration = 2.0f;
    sparks.inlineEmitter = Json::parse(R"({"version": 1, "duration": 2, "looping": false, "simulationMode": "simulated",
        "maxParticles": 256, "modules": [
          {"type": "main", "startLifetime": 1.5, "startSpeed": 2, "startSize": 0.1},
          {"type": "emission", "rateOverTime": 60},
          {"type": "shape", "shape": "sphere", "radius": 0.5}
        ]})");
    doc.layers.set("p", sparks);
    const std::shared_ptr<VfxEffectAsset> asset = VfxEffectAsset::fromDocument(doc);
    for (const Issue& issue : asset->issues())
        EXPECT_FALSE(issue.error) << describe(asset->issues());

    // played forward frame by frame well past 0.5 s, then sought back to it
    std::unique_ptr<VfxInstance> played = VfxInstance::create();
    played->setEffect(asset);
    played->setSeed(5);
    for (int i = 0; i < 60; i++)
        played->update(frameStep(1.0 / 60.0));
    ASSERT_GT(played->particleCount(), 0u);
    const uint64_t atOneSecond = played->stateHash();
    played->setTime(0.5);
    played->update(frameStep(0.0));

    // a fresh instance of the same seed sought forward to 0.5 s
    std::unique_ptr<VfxInstance> fresh = VfxInstance::create();
    fresh->setEffect(asset);
    fresh->setSeed(5);
    fresh->setTime(0.5);
    fresh->update(frameStep(0.0));

    EXPECT_GT(fresh->particleCount(), 0u);
    EXPECT_EQ(played->particleCount(), fresh->particleCount());
    EXPECT_EQ(played->stateHash(), fresh->stateHash()) << "the backward seek re-simulated to the same state";
    EXPECT_NE(played->stateHash(), atOneSecond) << "and is not the state it came from";

    // both played on the same frames stay together
    for (int i = 0; i < 10; i++){
        played->update(frameStep(1.0 / 60.0));
        fresh->update(frameStep(1.0 / 60.0));
    }
    EXPECT_EQ(played->stateHash(), fresh->stateHash());
}

// R20: a card's video time wraps by the video's length when it loops and holds the last frame
// when it does not
TEST(VfxInstance, VideoTimeWrapsOrHolds){
    const VfxVideoPosition wrapped = videoPositionAt(2.5, 1.0, 10.0, true);
    EXPECT_EQ(wrapped.iteration, 2);
    EXPECT_NEAR(wrapped.seconds, 0.5, 1e-9);
    const VfxVideoPosition first = videoPositionAt(0.25, 1.0, 10.0, true);
    EXPECT_EQ(first.iteration, 0);
    EXPECT_NEAR(first.seconds, 0.25, 1e-9);
    // a whole number of lengths is the next loop's start
    const VfxVideoPosition whole = videoPositionAt(3.0, 1.5, 30.0, true);
    EXPECT_EQ(whole.iteration, 2);
    EXPECT_NEAR(whole.seconds, 0.0, 1e-9);

    const VfxVideoPosition held = videoPositionAt(2.5, 1.0, 10.0, false);
    EXPECT_EQ(held.iteration, 0);
    EXPECT_NEAR(held.seconds, 0.95, 1e-9) << "the last frame: half a frame before the end";
    EXPECT_NEAR(videoPositionAt(0.4, 1.0, 10.0, false).seconds, 0.4, 1e-9);

    const VfxVideoPosition preroll = videoPositionAt(-3.25, 1.0, 10.0, true);
    EXPECT_EQ(preroll.iteration, 0);
    EXPECT_EQ(preroll.seconds, 0.0) << "nothing before the start";
    EXPECT_NEAR(videoPositionAt(7.0, 0.0, 0.0, true).seconds, 7.0, 1e-9) << "before the metadata: the time as it is";
}

// R20: a Media layer's video goes after kVideoReleaseUpdates updates in a row not live, and a
// live update starts the count again
TEST(VfxInstance, VideoHoldLetsGoAfterIdleUpdates){
    VfxVideoHold hold;
    EXPECT_FALSE(hold.step(true));
    for (uint32_t k = 1; k < kVideoReleaseUpdates; k++)
        ASSERT_FALSE(hold.step(false)) << k;
    EXPECT_TRUE(hold.step(false));
    EXPECT_FALSE(hold.step(true)) << "live again: held";
    EXPECT_FALSE(hold.step(false));
}

#if JASPERENGINE_VIDEO
// R20, R49: each instance plays a video Media layer through a source of its own, asks it for the
// frame of Offset + Rate x layer time (wrapped by the video's length), waits for it only on a fixed
// time step (the Video Player's rule), and lets it go a while after the layer stops being live and
// with its effect. The asset no longer reports the layer as not drawn.
TEST(VfxInstance, VideoMediaPlaysItsOwnSource){
    VideoSourceFactory::setSourceOverrideForTesting([](const std::string& path, const VideoSourceFactory::Options& options){
        EXPECT_EQ(path, "Media/clip.webm");
        EXPECT_FALSE(options.audio) << "a card shows the picture only";
        return std::unique_ptr<IVideoSource>(new VfxFakeVideo());
    });
    struct Restore {
        ~Restore(){
            VideoSourceFactory::setSourceOverrideForTesting(nullptr);
            Engine::setFixedDeltatime(0.0);
        }
    } restore;

    VfxDocument doc;
    doc.duration = 4.0f;
    Layer card = makeLayer("card", LayerType::Media, 0);
    card.start.seconds = 0.0f;
    card.duration = 1.0f;
    set(card, "source", tokenValue("Media/clip.webm"));
    set(card, "videoOffset", numberValue(0.5f));
    set(card, "videoRate", numberValue(2.0f));
    doc.layers.set("card", card);
    const std::shared_ptr<VfxEffectAsset> asset = VfxEffectAsset::fromDocument(doc);
    for (const Issue& issue : asset->issues())
        EXPECT_TRUE(issue.code != "video_media" && issue.code != "module_off") << describe(asset->issues());

    std::unique_ptr<VfxInstance> instance = VfxInstance::create();
    instance->setEffect(asset);
    instance->setLoop(LoopMode::Off);
    const VfxUpdate step = frameStep(0.0);
    instance->setTime(0.6);
    instance->update(step);
    ASSERT_EQ(vfxFakeVideos, 1) << "the instance opened its own source";
    // 0.5 + 2 x 0.6 = 1.7 s of a 1 s video that loops
    EXPECT_EQ(vfxFakeIteration, 1);
    EXPECT_NEAR(vfxFakeSeconds, 0.7, 1e-5);
    EXPECT_FALSE(vfxFakeWaited) << "real time never waits for a frame";

    Engine::setFixedDeltatime(1.0 / 60.0);
    instance->setTime(0.2);
    instance->update(step);
    EXPECT_EQ(vfxFakeIteration, 0);
    EXPECT_NEAR(vfxFakeSeconds, 0.9, 1e-5);
    EXPECT_TRUE(vfxFakeWaited) << "a fixed time step waits for the frame";
    Engine::setFixedDeltatime(0.0);

    // another instance of the effect plays its own time on its own source
    std::unique_ptr<VfxInstance> other = VfxInstance::create();
    other->setEffect(asset);
    other->setTime(0.1);
    other->update(step);
    EXPECT_EQ(vfxFakeVideos, 2);
    EXPECT_NEAR(vfxFakeSeconds, 0.7, 1e-5);
    other.reset();
    EXPECT_EQ(vfxFakeVideos, 1) << "it goes with its instance";

    // past the layer: kept for a while, then let go
    instance->setTime(2.0);
    for (uint32_t k = 1; k < kVideoReleaseUpdates; k++)
        instance->update(step);
    EXPECT_EQ(vfxFakeVideos, 1) << "kept while the layer may come back";
    instance->update(step);
    EXPECT_EQ(vfxFakeVideos, 0) << "let go after the idle updates";

    // live again: opened again; a new effect lets it go
    instance->setTime(0.3);
    instance->update(step);
    EXPECT_EQ(vfxFakeVideos, 1);
    instance->setEffect(nullptr);
    EXPECT_EQ(vfxFakeVideos, 0);
}
#endif

}  // namespace VfxInstanceTest_cpp
