// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A Visual Effect instance drawn by RenderSystem (engine/core/vfx/VfxInstance.h;
// docs/specs/VFX-visual-effects.md R11, R19, R37, R50, AC7, AC22, AC26, AC54) on the headless
// device, through a test VfxQueueSource that updates the instance once a frame: the reference
// slash and blast at three times each against goldens, a Particles layer's Path shape drawing
// along its path, an Occluder hiding a Ribbon, the Baked quad matching the Live frame, one draw
// per layer of each kind, a Lettering layer whose title has no bake rendering in Realtime at two
// animation times (R16, Risk 5), and a video Media card showing the frame of its time, frame-exact
// on a fixed time step (R20, R49), and a Looping emitter with no seam across the loop's wrap
// (AC47). VfxLayersGpu (AC22): each Overlay kind as a layer, several overlays in one screen draw
// and an Impact Frame in one frame copy, Reduce Flashing 0 removing an Impact Frame, a Lettering
// layer facing the camera. VfxLooksGpu (AC23): the sixteen Looks on the reference blast, read
// from the cooked settings the editor test PostProcessingPresets.LookFixturesAreTheShippedLooks
// writes (the Looks' reader is editor code). The built-in patterns are stood in for by a
// generated tileable noise under their paths. Named to run after VfxRenderGpuTest.cpp, whose
// first test needs no Visual Effect variant requested before it in the process. Goldens: glcore,
// matched on Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "serialization/CookStream.h"
#include "serialization/SceneSettingsCodec.h"
#include "subsystem/RenderSystem.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxInstance.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxRandom.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace VfxRenderInstanceGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;
namespace fs = std::filesystem;

namespace {

    constexpr int VIEW = 128;

    // the owner of one instance: updated once a frame when RenderSystem first asks for the
    // items, at a fixed time (a scrub), its queue item while it has something to draw
    class InstanceSource : public vfx::VfxQueueSource {
    public:
        std::unique_ptr<vfx::VfxInstance> instance = vfx::VfxInstance::create();
        vfx::VfxUpdate step;
        double time = 0.0;
        bool show = true;
        // an effect with an Impact Frame layer (what VfxSystem tells RenderSystem)
        bool impactFrames = false;

        bool mayDrawImpactFrames() const override{
            return impactFrames;
        }

        const std::vector<vfx::VfxQueueItem>& vfxQueueItems() const override{
            const uint64_t frame = Engine::getFrameIndex();
            if (frame != updatedFrame){
                updatedFrame = frame;
                items.clear();
                if (show){
                    instance->setTime(time);
                    instance->update(step);
                    if (instance->hasDraws()){
                        vfx::VfxQueueItem item;
                        instance->fillQueueItem(item);
                        items.push_back(item);
                    }
                }
            }
            return items;
        }

    private:
        mutable std::vector<vfx::VfxQueueItem> items;
        mutable uint64_t updatedFrame = UINT64_MAX;
    };

    std::vector<uint8_t> readTarget(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        return rgba;
    }

    // a pixel at world (x, y) of the orthographic view: one unit a pixel, centred on the origin
    const uint8_t* pixelAt(const std::vector<uint8_t>& rgba, float x, float y){
        const int column = std::min(std::max((int)std::floor(x + VIEW * 0.5f), 0), VIEW - 1);
        const int row = std::min(std::max((int)std::floor(VIEW * 0.5f - y), 0), VIEW - 1);
        return &rgba[((size_t)row * VIEW + (size_t)column) * 4];
    }

    vfx::VfxDocument readFixture(const char* file){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/vfx" / file;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(text, doc, issues)) << file;
        return doc;
    }

    vfx::Layer makeLayer(const std::string& id, vfx::LayerType type, int order){
        vfx::Layer layer;
        layer.id = id;
        layer.name = id;
        layer.type = type;
        layer.order = order;
        layer.duration = vfx::layerDefaultDuration(type);
        return layer;
    }

    void set(vfx::Layer& layer, const char* key, const vfx::Value& value){
        const vfx::FieldSetResult result = vfx::setValue(layer, key, value);
        ASSERT_TRUE(result.ok) << key << ": " << result.error;
    }

    vfx::Path linePath(const Vector3& a, const Vector3& b){
        vfx::Path path;
        path.spline.setType(spline::SplineType::Linear);
        std::vector<spline::SplineKnot> knots(2);
        knots[0].position = a;
        knots[1].position = b;
        path.spline.setKnots(knots);
        return path;
    }

    Gradient solid(float r, float g, float b){
        Gradient gradient;
        gradient.colorKeys = {GradientColorKey{0.0f, Vector3(r, g, b)}, GradientColorKey{1.0f, Vector3(r, g, b)}};
        return gradient;
    }

    Curve flatCurve(){
        Curve curve;
        curve.addKey(0.0f, 1.0f);
        curve.addKey(1.0f, 1.0f);
        return curve;
    }

    // a surface showing its gradient whole: no pattern, nothing eroded, no boost, no core
    void solidSurface(vfx::Layer& layer, const Gradient& gradient){
        set(layer, "pattern", vfx::tokenValue("none"));
        set(layer, "cutoff", vfx::numberValue(0.0f));
        set(layer, "fill", vfx::numberValue(1.0f));
        set(layer, "edgeBoost", vfx::numberValue(0.0f));
        set(layer, "core", vfx::numberValue(0.0f));
        set(layer, "intensity", vfx::numberValue(1.0f));
        set(layer, "additive", vfx::numberValue(0.0f));
        set(layer, "gradientSource", vfx::tokenValue("life"));
        set(layer, "gradient", vfx::gradientValue(gradient));
    }

    // a tileable value noise (an 8 x 8 lattice, bilinear) for a built-in pattern's path
    std::vector<uint8_t> noisePixels(uint32_t seed){
        const int size = 64;
        const int cells = 8;
        std::vector<uint8_t> pixels((size_t)size * size);
        for (int y = 0; y < size; y++){
            for (int x = 0; x < size; x++){
                const float fx = (float)x * cells / size;
                const float fy = (float)y * cells / size;
                const int ix = (int)fx;
                const int iy = (int)fy;
                const float tx = fx - (float)ix;
                const float ty = fy - (float)iy;
                auto at = [&](int cx, int cy){
                    return vfx::hashFloat(seed, 0u, (uint32_t)((cy % cells) * cells + (cx % cells)), 0u);
                };
                const float top = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * tx;
                const float bottom = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * tx;
                pixels[(size_t)y * size + (size_t)x] = (uint8_t)std::lround((top + (bottom - top) * ty) * 255.0f);
            }
        }
        return pixels;
    }

    // Frames until the view shows a picture other than `before` and holds it for a few frames: a
    // Realtime title's render and a decoded video frame land frames after they are asked for.
    std::vector<uint8_t> vfxMediaSettledAfter(const std::vector<uint8_t>& before){
        std::vector<uint8_t> last;
        int same = 0;
        const bool stable = GpuEnvironment::runFrames([&](){
            std::vector<uint8_t> now = readTarget();
            if (now == before){
                same = 0;
                last.clear();
                return false;
            }
            same = now == last ? same + 1 : 0;
            last = std::move(now);
            return same >= 3;
        });
        if (!stable)
            last.clear();
        return last;
    }

    size_t vfxMediaLitPixels(const std::vector<uint8_t>& rgba){
        size_t lit = 0;
        for (size_t i = 0; i < rgba.size(); i += 4){
            if (rgba[i] > 60)
                lit++;
        }
        return lit;
    }

    // pixels where two frames differ by more than a filtering step in any channel
    size_t vfxDifferentPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
        size_t different = 0;
        for (size_t i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4){
            if (std::abs((int)a[i] - (int)b[i]) > 24 || std::abs((int)a[i + 1] - (int)b[i + 1]) > 24 ||
                    std::abs((int)a[i + 2] - (int)b[i + 2]) > 24)
                different++;
        }
        return different;
    }

    // pixels whose red channel dominates (an overlay inked red)
    size_t vfxRedPixels(const std::vector<uint8_t>& rgba){
        size_t red = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if (rgba[i] > 120 && rgba[i + 1] < 80 && rgba[i + 2] < 80)
                red++;
        }
        return red;
    }

    // a layer over the whole of a one-second clip
    vfx::Layer vfxClipLayer(const std::string& id, vfx::LayerType type, int order){
        vfx::Layer layer = makeLayer(id, type, order);
        layer.start.seconds = 0.0f;
        layer.duration = 1.0f;
        return layer;
    }

    // an Overlay layer of `kind`, inked red, whole for its clip
    vfx::Layer vfxOverlayLayer(const std::string& id, const char* kind, int order){
        vfx::Layer layer = vfxClipLayer(id, vfx::LayerType::Overlay, order);
        set(layer, "kind", vfx::tokenValue(kind));
        set(layer, "color", vfx::colorValue(Vector4(1.0f, 0.0f, 0.0f, 1.0f)));
        set(layer, "visibilityCurve", vfx::curveValue(flatCurve()));
        return layer;
    }

    class VfxInstanceGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        InstanceSource source;
        std::vector<std::vector<uint8_t>> patternPixels;
        std::vector<std::shared_ptr<Texture>> patterns;

        void SetUp() override{
            GpuEnvironment::setView(VIEW, VIEW, VIEW, VIEW, Scaling::STRETCH);
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            ortho();
            camera.activate();
            Engine::setScene(&scene);
            vfx::ScreenCollector::instance().clear();
            // the built-in patterns the effects name, generated here (the editor's job in a project)
            const char* names[] = {"clouds", "flames"};
            for (uint32_t i = 0; i < 2; i++){
                patternPixels.push_back(noisePixels(i + 1));
                std::vector<uint8_t>& pixels = patternPixels.back();
                const std::string id = std::string("vfx-test-pattern-") + names[i];
                patterns.push_back(vfx::PatternCache::put(vfx::builtinPatternPath(names[i]),
                                       Texture(id, TextureData(64, 64, (unsigned int)pixels.size(), ColorFormat::RED, 1, pixels.data()))));
            }
        }

        void TearDown() override{
            renderSystem()->setVfxQueueSource(nullptr);
            source.instance.reset();
            vfx::ScreenCollector::instance().clear();
            // the texture pool keeps a pattern's pixels by id, and they are this fixture's: a test that
            // never drew one left the next test's pattern reading freed memory
            for (const std::shared_ptr<Texture>& pattern : patterns)
                pattern->destroy();
            vfx::PatternCache::clear();
            Engine::removeScene(&scene);
            GpuEnvironment::resetView();
        }

        RenderSystem* renderSystem(){
            return scene.getSystem<RenderSystem>().get();
        }

        // one world unit is one pixel, looking down -Z
        void ortho(){
            camera.setType(CameraType::CAMERA_ORTHO);
            camera.setOrtho(-64.0f, 64.0f, -64.0f, 64.0f, 1.0f, 300.0f);
            camera.setPosition(0.0f, 0.0f, 100.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            aimStep(Vector3(0.0f, 0.0f, 100.0f), Vector3(0.0f, 0.0f, 0.0f));
        }

        // a perspective view of an effect at its preview distance
        void perspective(const Vector3& eye, const Vector3& target){
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setNearClip(0.1f);
            camera.setFarClip(100.0f);
            camera.setPosition(eye.x, eye.y, eye.z);
            camera.setTarget(target.x, target.y, target.z);
            aimStep(eye, target);
        }

        void aimStep(const Vector3& eye, const Vector3& target){
            const Vector3 d = target - eye;
            const Vector3 forward = d * (1.0f / std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
            Vector3 right(forward.y * 0.0f - forward.z * 1.0f, forward.z * 0.0f - forward.x * 0.0f, forward.x * 1.0f - forward.y * 0.0f);
            right = right * (1.0f / std::sqrt(right.x * right.x + right.y * right.y + right.z * right.z));
            const Vector3 up(right.y * forward.z - right.z * forward.y, right.z * forward.x - right.x * forward.z, right.x * forward.y - right.y * forward.x);
            source.step.cameraPosition = eye;
            source.step.cameraForward = forward;
            source.step.cameraRight = right;
            source.step.cameraUp = up;
            source.step.viewportAspect = 1.0f;
        }

        void play(const vfx::VfxDocument& doc, double time){
            source.instance->setEffect(vfx::VfxEffectAsset::fromDocument(doc));
            source.instance->setSeed(1);
            source.time = time;
            source.show = true;
            renderSystem()->setVfxQueueSource(&source);
        }

        // frames until everything loaded and the frame's draws held for a few frames, at least `least`
        bool settle(uint32_t least){
            uint32_t last = UINT32_MAX;
            int steady = 0;
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current, least, &last, &steady](){
                const uint32_t draws = Engine::getFrameStats().drawCalls;
                steady = draws == last ? steady + 1 : 0;
                last = draws;
                return current->getSystem<RenderSystem>()->isAllLoaded() && draws >= least && steady >= 3;
            }, 600);
        }

        // the frame's draws with the instance away
        uint32_t baselineDraws(){
            source.show = false;
            renderSystem()->setVfxQueueSource(&source);
            EXPECT_TRUE(settle(0));
            GpuEnvironment::drawFrames(1);
            return Engine::getFrameStats().drawCalls;
        }
    };

    // AC22: the layer kinds drawn through an instance (Overlay, Lettering, Impact Frame)
    class VfxLayersGpu : public VfxInstanceGpu {
    protected:
        // frames until the screen pass drew a few times with everything loaded
        bool settleScreen(){
            RenderSystem* system = renderSystem();
            const uint64_t before = system->getVfxScreenDraws();
            return GpuEnvironment::runFrames([system, before](){
                return system->isAllLoaded() && system->getVfxScreenDraws() > before + 2;
            }, 600);
        }
    };

    // AC23: the sixteen Looks on the reference blast
    // the Looks' grain, noise and tape passes read the shader clock: pinned, as golden tests do
    class VfxLooksGpu : public VfxInstanceGpu {
    protected:
        void SetUp() override{
            VfxInstanceGpu::SetUp();
            Engine::setPinnedShaderTime(1.0);
        }

        void TearDown() override{
            Engine::setPinnedShaderTime(-1.0);
            VfxInstanceGpu::TearDown();
        }
    };

    const char* const kVfxLookSlugs[] = {"anime_glow", "cel_shade", "ink_and_paper", "ink_negative", "manga_tone", "pixel_art",
                                         "game_boy", "neon_night", "pastel_dream", "comic_pop", "noir", "retro_tape",
                                         "hologram", "ember_gold", "frost", "blueprint"};

    // FNV-1a of a frame's pixels
    uint64_t vfxFrameHash(const std::vector<uint8_t>& rgba){
        uint64_t hash = 1469598103934665603ull;
        for (uint8_t byte : rgba){
            hash ^= byte;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    // A Look's resolved settings and passes as the editor writes them (PostProcessingPresets.
    // LookFixturesAreTheShippedLooks): its strings, then a cooked scene settings record. False with
    // `error` when the file is missing or does not read.
    bool vfxApplyLookFixture(const char* slug, Scene& scene, std::string& error){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "engine/tests/core/fixtures/vfx_looks" / (std::string(slug) + ".settings");
        std::ifstream in(path, std::ios::binary);
        if (!in){
            error = path.generic_string() + " is missing: the editor test writes it (JASPER_TEST_UPDATE_FIXTURES=1)";
            return false;
        }
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::vector<std::string> noStrings;
        cook::Reader file(std::span<const uint8_t>(bytes.data(), bytes.size()), noStrings, [](uint32_t){ return NULL_ENTITY; });
        const uint64_t count = file.varint();
        std::vector<std::string> strings;
        for (uint64_t i = 0; i < count && !file.failed(); i++){
            const std::span<const uint8_t> text = file.blob();
            strings.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
        }
        const std::span<const uint8_t> record = file.blob();
        if (file.failed()){
            error = path.generic_string() + ": " + file.error();
            return false;
        }
        cook::Reader settings(record, strings, [](uint32_t){ return NULL_ENTITY; });
        cook::readSceneSettings(settings, scene);
        if (settings.failed()){
            error = path.generic_string() + ": " + settings.error();
            return false;
        }
        return true;
    }

}

// AC7, D16: the reference slash and blast at their start, peak and fade, through a perspective
// camera at their preview framing (their spark layers too)
TEST_F(VfxInstanceGpu, ReferenceEffectsAtThreeTimes){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    struct Case {
        const char* file;
        const char* name;
        Vector3 eye;
        Vector3 target;
        double times[3];
    };
    const Case cases[] = {
        {"reference_slash.vfx", "slash", Vector3(1.6f, 6.3f, 6.0f), Vector3(0.0f, 1.1f, 0.0f), {0.18, 0.36, 0.72}},
        {"reference_blast.vfx", "blast", Vector3(4.8f, 5.2f, 8.7f), Vector3(0.0f, 1.4f, 0.0f), {0.16, 0.4, 0.9}},
    };
    for (const Case& c : cases){
        SCOPED_TRACE(c.file);
        perspective(c.eye, c.target);
        play(readFixture(c.file), c.times[0]);
        for (int i = 0; i < 3; i++){
            source.time = c.times[i];
            ASSERT_TRUE(settle(1));
            EXPECT_TRUE(source.instance->hasDraws());
            EXPECT_GOLDEN(std::string("vfx_instance_") + c.name + "_" + std::to_string(i));
        }
    }
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R11: a Particles layer whose emitter has the Path shape emits along the layer's path, bound
// into the emitter's space by the instance
TEST_F(VfxInstanceGpu, PathShapeDrawsAlongThePath){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    vfx::VfxDocument doc;
    doc.duration = 4.0f;
    doc.paths.set("line", linePath(Vector3(-40.0f, 0.0f, 0.0f), Vector3(40.0f, 0.0f, 0.0f)));
    vfx::Layer sparks = makeLayer("p", vfx::LayerType::Particles, 0);
    sparks.start.seconds = 0.0f;
    sparks.hasDuration = false;
    sparks.inlineEmitter = vfx::Json::parse(R"({"version": 1, "duration": 1, "looping": true, "simulationMode": "analytic",
        "maxParticles": 1024, "modules": [
          {"type": "main", "startLifetime": 5, "startSpeed": 0, "startSize": 3, "startColor": [1, 1, 1, 1]},
          {"type": "emission", "rateOverTime": 400},
          {"type": "shape", "shape": "path"},
          {"type": "renderer", "renderMode": "billboard", "blend": "additive"}
        ]})");
    set(sparks, "path", vfx::tokenValue("line"));
    doc.layers.set("p", sparks);

    const uint32_t baseline = baselineDraws();
    play(doc, 2.0);
    ASSERT_TRUE(settle(baseline + 1));
    EXPECT_GT(source.instance->particleCount(), 300u);
    const std::vector<uint8_t> rgba = readTarget();
    size_t onPath = 0;
    size_t offPath = 0;
    float left = 100.0f;
    float right = -100.0f;
    for (int y = -60; y <= 60; y++){
        for (int x = -60; x <= 60; x++){
            if (pixelAt(rgba, (float)x + 0.5f, (float)y + 0.5f)[0] < 60)
                continue;
            if (std::abs(y) <= 4){
                onPath++;
                left = std::min(left, (float)x);
                right = std::max(right, (float)x);
            }else if (std::abs(y) > 8){
                offPath++;
            }
        }
    }
    EXPECT_GT(onPath, 150u) << "the particles lie along the path";
    EXPECT_EQ(offPath, 0u) << "and nowhere else";
    EXPECT_LT(left, -30.0f) << "from its start";
    EXPECT_GT(right, 30.0f) << "to its end";
    EXPECT_GOLDEN("vfx_instance_path_shape");
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R19, AC22: an Occluder drawn first hides the part of the instance's Ribbon behind it
TEST_F(VfxInstanceGpu, OccluderHidesARibbon){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    doc.paths.set("line", linePath(Vector3(-50.0f, 0.0f, 0.0f), Vector3(50.0f, 0.0f, 0.0f)));
    vfx::Layer ribbon = makeLayer("r", vfx::LayerType::Ribbon, 1);
    ribbon.start.seconds = 0.0f;
    ribbon.duration = 1.0f;
    ribbon.hasPlacement = true;
    ribbon.placement.path = "line";
    set(ribbon, "mode", vfx::tokenValue("full"));
    set(ribbon, "width", vfx::numberValue(30.0f));
    set(ribbon, "widthCurve", vfx::curveValue(flatCurve()));
    set(ribbon, "tailErode", vfx::numberValue(0.0f));
    set(ribbon, "edgePower", vfx::numberValue(8.0f));
    set(ribbon, "segments", vfx::numberValue(16.0f));
    solidSurface(ribbon, solid(1.0f, 0.0f, 0.0f));
    doc.layers.set("r", ribbon);
    vfx::Layer occluder = makeLayer("o", vfx::LayerType::Occluder, 0);
    occluder.start.seconds = 0.0f;
    occluder.duration = 1.0f;
    occluder.hasPlacement = true;
    // the left half of the view, in front of the ribbon
    occluder.placement.position = Vector3(-32.0f, -64.0f, 10.0f);
    set(occluder, "shape", vfx::tokenValue("wall"));
    set(occluder, "size", vfx::vector3Value(Vector3(64.0f, 128.0f, 1.0f)));
    doc.layers.set("o", occluder);

    const uint32_t baseline = baselineDraws();
    play(doc, 0.5);
    ASSERT_TRUE(settle(baseline + 2));
    const std::vector<uint8_t> rgba = readTarget();
    EXPECT_LT(pixelAt(rgba, -20.0f, 0.0f)[0], 10) << "hidden behind the occluder";
    EXPECT_GT(pixelAt(rgba, 20.0f, 0.0f)[0], 150) << "drawn beside it";
    EXPECT_LT(pixelAt(rgba, 20.0f, 30.0f)[0], 10) << "nothing past its width";
    EXPECT_GOLDEN("vfx_instance_occluder_ribbon");
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R37, AC26: the Baked mode's one camera-facing quad of a sheet frame matches the Live frame it
// was taken from (a synthetic sheet: the Live frame itself, one frame, one cell)
TEST_F(VfxInstanceGpu, BakedMatchesLive){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    vfx::Layer disc = makeLayer("d", vfx::LayerType::Mesh, 0);
    disc.start.seconds = 0.0f;
    disc.duration = 1.0f;
    disc.hasPlacement = true;
    // the floor disc turned to face the camera
    disc.placement.rotation = Vector3(90.0f, 0.0f, 0.0f);
    set(disc, "shape", vfx::tokenValue("disc"));
    set(disc, "size", vfx::vector3Value(Vector3(40.0f, 40.0f, 40.0f)));
    set(disc, "fadeStart", vfx::numberValue(0.0f));
    set(disc, "fadeEnd", vfx::numberValue(0.0f));
    set(disc, "visibilityCurve", vfx::curveValue(flatCurve()));
    set(disc, "sizeCurve", vfx::curveValue(flatCurve()));
    solidSurface(disc, solid(0.2f, 0.9f, 0.3f));
    doc.layers.set("d", disc);

    const uint32_t baseline = baselineDraws();
    play(doc, 0.5);
    ASSERT_TRUE(settle(baseline + 1));
    std::vector<uint8_t> live = readTarget();
    EXPECT_GT(pixelAt(live, 0.0f, 0.0f)[1], 150) << "the live disc";
    EXPECT_LT(pixelAt(live, 60.0f, 60.0f)[1], 10);

    // the sheet: the live frame (a disc centred in it: the same either way up), the effect's
    // origin at its centre, the view's width in world units
    vfx::BakedSheet sheet;
    sheet.image = "vfx-test-baked.png";
    sheet.width = VIEW;
    sheet.height = VIEW;
    sheet.cellWidth = VIEW;
    sheet.cellHeight = VIEW;
    sheet.sourceWidth = VIEW;
    sheet.sourceHeight = VIEW;
    sheet.worldSize = (float)VIEW;
    sheet.cells.push_back({0, 0, VIEW, VIEW});
    sheet.frames.push_back(0);
    std::vector<uint8_t> pixels = live;
    std::shared_ptr<Texture> image = std::make_shared<Texture>("vfx-test-baked",
        TextureData(VIEW, VIEW, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data()));
    vfx::VfxEffectData* data = dynamic_cast<vfx::VfxEffectData*>(source.instance->effect().get());
    ASSERT_NE(data, nullptr);
    data->setBakedSheet(sheet, image);
    ASSERT_TRUE(data->hasCurrentBake());
    source.instance->setRenderMode(vfx::RenderMode::Baked);
    EXPECT_EQ(source.instance->resolvedRenderMode(), vfx::RenderMode::Baked);
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(settle(baseline + 1));
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 1) << "Baked: one quad";

    const std::vector<uint8_t> baked = readTarget();
    ASSERT_EQ(baked.size(), live.size());
    double total = 0.0;
    size_t far = 0;
    for (size_t i = 0; i < baked.size(); i += 4){
        for (size_t k = 0; k < 3; k++){
            const int d = std::abs((int)baked[i + k] - (int)live[i + k]);
            total += d;
            if (d > 24)
                far++;
        }
    }
    const double mean = total / (double)(baked.size() / 4 * 3);
    EXPECT_LT(mean, 2.0) << "the baked frame is the live one (mean channel difference)";
    EXPECT_LT(far, (size_t)(VIEW * 4)) << "only the disc's rim may differ by filtering";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R50, AC54: each layer of the reference effects, soloed while it plays, costs one draw: a
// Ribbon all its strands, a Mesh, a Particles layer's emitter, a Screen layer the screen pass's
// fullscreen draw
TEST_F(VfxInstanceGpu, DrawCounts){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    for (const char* file : {"reference_slash.vfx", "reference_blast.vfx"}){
        SCOPED_TRACE(file);
        ortho();
        const uint32_t baseline = baselineDraws();
        const vfx::VfxDocument doc = readFixture(file);
        play(doc, 0.0);
        const vfx::CompiledEffect& compiled = source.instance->effect()->compiled();
        ASSERT_FALSE(compiled.layers.empty());
        for (size_t i = 0; i < compiled.layers.size(); i++){
            const vfx::CompiledLayer& layer = compiled.layers[i];
            SCOPED_TRACE(layer.id);
            source.instance->setSoloLayer((int32_t)i);
            source.time = layer.start + 0.05;
            ASSERT_TRUE(settle(baseline + 1)) << vfx::layerTypeKey(layer.type) << " never drew";
            EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 1) << vfx::layerTypeKey(layer.type) << ": one draw";
        }
        source.instance->setSoloLayer(-1);
    }
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

#if JASPERENGINE_TITLE_ART
// R16, Risk 5: a title with no bake renders through the Title Art runtime's Realtime path into a
// texture the Lettering layer's source owns, and the animation's time drives it: a disc whose size
// a re-render track animates is drawn larger later in the animation
TEST_F(VfxInstanceGpu, RealtimeLetteringFollowsItsAnimation){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    const test::TempDir dir;
    const std::string title = dir.write("grow.titleart", R"({"format": "jasperengine.titleart", "version": 1,
        "guid": "0123456789abcdef0123456789abcdef",
        "canvas": {"width": 256, "height": 128, "background": {"transparent": true, "color": "#000000"}},
        "layers": [{"id": "00000001", "type": "shape", "name": "Disc", "shape": "ellipse", "size": 20,
                    "style": {"face": {"fill": {"kind": "solid", "color": "#ffffff"}}, "rims": []}}],
        "animation": {"fps": 30, "default": "Grow", "animations": [{"id": "0000a001", "name": "Grow", "duration": 1,
            "tracks": [{"layer": "00000001", "field": "size", "keys": [[0, 20], [1, 120]]}]}]}})").generic_string();

    vfx::VfxDocument doc;
    doc.duration = 2.0f;
    vfx::Layer word = makeLayer("w", vfx::LayerType::Lettering, 0);
    word.start.seconds = 0.0f;
    word.duration = 2.0f;
    set(word, "title", vfx::tokenValue(title));
    set(word, "animation", vfx::tokenValue("Grow"));
    set(word, "facing", vfx::tokenValue("none"));
    // a card 100 units (pixels) high, whole for the clip, still
    set(word, "scale", vfx::numberValue(100.0f));
    set(word, "sizeCurve", vfx::curveValue(flatCurve()));
    set(word, "visibilityCurve", vfx::curveValue(flatCurve()));
    set(word, "jitterAmount", vfx::numberValue(0.0f));
    doc.layers.set("w", word);

    baselineDraws();
    const std::vector<uint8_t> empty = readTarget();
    play(doc, 0.2);
    const std::vector<uint8_t> early = vfxMediaSettledAfter(empty);
    ASSERT_FALSE(early.empty()) << "the title never rendered";
    for (const vfx::Issue& issue : source.instance->effect()->issues())
        EXPECT_NE(issue.layer, "w") << issue.code << ": " << issue.message;

    source.time = 0.8;
    const std::vector<uint8_t> late = vfxMediaSettledAfter(early);
    ASSERT_FALSE(late.empty()) << "the title did not render again at the later time";
    const size_t earlyLit = vfxMediaLitPixels(early);
    const size_t lateLit = vfxMediaLitPixels(late);
    EXPECT_GT(earlyLit, 200u) << "the disc at 0.2 s";
    EXPECT_GT(lateLit, earlyLit * 3) << "the disc at 0.8 s is far larger (40 px across, then 100)";
    EXPECT_GT(pixelAt(late, 0.0f, 0.0f)[0], 150) << "drawn at the card's centre";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}
#endif

#if JASPERENGINE_VIDEO
// R20, R49: a Media card plays its video through a source the instance owns, and on a fixed time
// step shows exactly the frame of its time: the test card's frame index (eight blocks under its
// bars, white for a set bit) read off the drawn card at 0.21 s and 1.21 s of a 30 fps clip
TEST_F(VfxInstanceGpu, VideoCardShowsTheFrameOfItsTime){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    struct FixedStep {
        FixedStep(){ Engine::setFixedDeltatime(1.0 / 60.0); }
        ~FixedStep(){ Engine::setFixedDeltatime(0.0); }
    } fixed;
    const std::string clip = (fs::path(JASPER_TEST_REPO_DIR) / "engine/tests/htmlui/fixtures/video/testcard-noaudio.webm").lexically_normal().generic_string();

    vfx::VfxDocument doc;
    doc.duration = 2.0f;
    vfx::Layer card = makeLayer("v", vfx::LayerType::Media, 0);
    card.start.seconds = 0.0f;
    card.duration = 2.0f;
    set(card, "source", vfx::tokenValue(clip));
    set(card, "facing", vfx::tokenValue("none"));
    // 320 x 180 at 0.4: the card 128 x 72 units, the view's width
    set(card, "scale", vfx::numberValue(72.0f));
    doc.layers.set("v", card);

    // the frame index of a test card drawn 128 x 72 about the origin (top row at y = 36)
    auto cardIndex = [](const std::vector<uint8_t>& rgba){
        int value = 0;
        for (int bit = 0; bit < 8; bit++){
            const float u = (16.0f + 36.0f * (float)bit + 16.0f) / 320.0f;
            const float v = (124.0f + 16.0f) / 180.0f;
            value = (value << 1) | (pixelAt(rgba, -64.0f + u * 128.0f, 36.0f - v * 72.0f)[1] > 128 ? 1 : 0);
        }
        return value;
    };

    baselineDraws();
    const std::vector<uint8_t> empty = readTarget();
    play(doc, 0.21);
    const std::vector<uint8_t> early = vfxMediaSettledAfter(empty);
    ASSERT_FALSE(early.empty()) << "the card never showed a frame";
    EXPECT_EQ(cardIndex(early), 6) << "0.21 s of a 30 fps clip";

    source.time = 1.21;
    const std::vector<uint8_t> late = vfxMediaSettledAfter(early);
    ASSERT_FALSE(late.empty()) << "the card did not change frame";
    EXPECT_EQ(cardIndex(late), 36) << "1.21 s of a 30 fps clip";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}
#endif

// R4, AC47: a looping effect whose Looping emitter runs on the unwrapped clock has no seam: the
// frames just before and just after the wrap differ no more than two frames as far apart in the
// middle of the loop, and the live particles do not jump (no pop)
TEST_F(VfxInstanceGpu, LoopHasNoSeam){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    doc.loop = true;
    vfx::Layer sparks = makeLayer("p", vfx::LayerType::Particles, 0);
    sparks.start.seconds = 0.0f;
    sparks.hasDuration = false;
    sparks.inlineEmitter = vfx::Json::parse(R"({"version": 1, "duration": 1, "looping": true, "simulationMode": "analytic",
        "maxParticles": 1024, "modules": [
          {"type": "main", "startLifetime": 0.5, "startSpeed": 40, "startSize": 3, "startColor": [1, 1, 1, 1]},
          {"type": "emission", "rateOverTime": 300},
          {"type": "shape", "shape": "sphere", "radius": 10},
          {"type": "renderer", "renderMode": "billboard", "blend": "additive"}
        ]})");
    doc.layers.set("p", sparks);

    const uint32_t baseline = baselineDraws();
    const double frame = 1.0 / 60.0;
    // each time's frame and live particles; a forward scrub, as a playing loop runs
    const double times[4] = {0.75 - frame, 0.75 + frame, 1.0 - frame, 1.0 + frame};
    std::vector<uint8_t> images[4];
    uint32_t counts[4] = {0, 0, 0, 0};
    play(doc, times[0]);
    for (int i = 0; i < 4; i++){
        source.time = times[i];
        ASSERT_TRUE(settle(baseline + 1)) << times[i];
        images[i] = readTarget();
        counts[i] = source.instance->particleCount();
        EXPECT_GT(vfxMediaLitPixels(images[i]), 100u) << "the sparks show at " << times[i];
    }
    EXPECT_NEAR(source.instance->frame().wrappedTime, (float)frame, 1e-4f) << "the last time is past the wrap";

    const size_t middle = vfxDifferentPixels(images[0], images[1]);
    const size_t seam = vfxDifferentPixels(images[2], images[3]);
    EXPECT_LE(seam, middle * 2 + 64) << "the wrap changes the picture no more than any two frames";
    const double steady = 0.5 * ((double)counts[0] + (double)counts[1]);
    ASSERT_GT(steady, 50.0);
    EXPECT_NEAR((double)counts[2], steady, steady * 0.2) << "before the wrap";
    EXPECT_NEAR((double)counts[3], steady, steady * 0.2) << "after the wrap: no pop";
    EXPECT_NEAR((double)counts[3], (double)counts[2], steady * 0.2);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R18, AC22: each Overlay kind as a layer of an effect, inked red over the black frame, against
// its golden (the screen pass's shader alone: VfxGpu.OverlayKindsDrawInTheirInk)
TEST_F(VfxLayersGpu, OverlayLayerOfEachKind){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    source.impactFrames = true;
    struct KindCase {
        const char* token;
        const char* name;
    };
    const KindCase kinds[] = {
        {"focusLines", "focus_lines"},
        {"speedLines", "speed_lines"},
        {"sunburst", "sunburst"},
        {"screentone", "screentone"},
        {"impactFrame", "impact_frame"},
    };
    for (const KindCase& kind : kinds){
        SCOPED_TRACE(kind.token);
        vfx::VfxDocument doc;
        doc.duration = 1.0f;
        vfx::Layer overlay = vfxOverlayLayer("o", kind.token, 0);
        if (std::string(kind.token) == "impactFrame"){
            // both sides of the threshold in the ink: the black frame turns red either way
            set(overlay, "color2", vfx::colorValue(Vector4(1.0f, 0.0f, 0.0f, 1.0f)));
            set(overlay, "invert", vfx::boolValue(false));
        }
        doc.layers.set("o", overlay);
        play(doc, 0.5);
        ASSERT_TRUE(settleScreen());
        GpuEnvironment::drawFrames(1);
        EXPECT_GT(vfxRedPixels(readTarget()), 400u) << "drawn in its ink";
        EXPECT_GOLDEN("vfx_layer_overlay_" + std::string(kind.name));
    }
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R18, R53, AC22: four overlay layers of the line and tone kinds cost the frame ONE draw (the
// screen pass's); an Impact Frame layer added to them costs one frame copy more, nothing else
TEST_F(VfxLayersGpu, OverlaysCostOneDrawAndAnImpactFrameOneCopy){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    source.impactFrames = true;
    RenderSystem* system = renderSystem();
    const uint32_t baseline = baselineDraws();
    EXPECT_EQ(system->getVfxScreenDraws(), 0u);

    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    doc.layers.set("f", vfxOverlayLayer("f", "focusLines", 0));
    doc.layers.set("s", vfxOverlayLayer("s", "speedLines", 1));
    doc.layers.set("b", vfxOverlayLayer("b", "sunburst", 2));
    doc.layers.set("t", vfxOverlayLayer("t", "screentone", 3));
    play(doc, 0.5);
    ASSERT_TRUE(settleScreen());
    uint64_t draws = system->getVfxScreenDraws();
    uint64_t copies = system->getVfxScreenCopies();
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(system->getVfxScreenDraws(), draws + 1) << "one screen draw for the four";
    EXPECT_EQ(system->getVfxScreenCopies(), copies) << "no frame copy without an Impact Frame";
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 1);

    vfx::Layer impact = vfxOverlayLayer("i", "impactFrame", 4);
    doc.layers.set("i", impact);
    play(doc, 0.5);
    ASSERT_TRUE(GpuEnvironment::runFrames([system, copies](){ return system->getVfxScreenCopies() > copies + 2; }, 600));
    draws = system->getVfxScreenDraws();
    copies = system->getVfxScreenCopies();
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(system->getVfxScreenDraws(), draws + 1) << "still one screen draw";
    EXPECT_EQ(system->getVfxScreenCopies(), copies + 1) << "and one copy of the frame";
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 2) << "the screen draw and the copy's";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R35, AC22: Reduce Flashing at 0 (the step's flash scale) removes an Impact Frame layer: no
// screen draw, no frame copy, the frame as without it; at 1 it turns the white disc Color 2 and
// the black background Color
TEST_F(VfxLayersGpu, ReduceFlashingRemovesAnImpactFrame){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    source.impactFrames = true;
    RenderSystem* system = renderSystem();
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    vfx::Layer disc = vfxClipLayer("d", vfx::LayerType::Mesh, 0);
    disc.hasPlacement = true;
    disc.placement.rotation = Vector3(90.0f, 0.0f, 0.0f);
    set(disc, "shape", vfx::tokenValue("disc"));
    set(disc, "size", vfx::vector3Value(Vector3(40.0f, 40.0f, 40.0f)));
    set(disc, "fadeStart", vfx::numberValue(0.0f));
    set(disc, "fadeEnd", vfx::numberValue(0.0f));
    set(disc, "visibilityCurve", vfx::curveValue(flatCurve()));
    set(disc, "sizeCurve", vfx::curveValue(flatCurve()));
    solidSurface(disc, solid(1.0f, 1.0f, 1.0f));
    doc.layers.set("d", disc);

    // the disc alone
    const uint32_t baseline = baselineDraws();
    play(doc, 0.5);
    ASSERT_TRUE(settle(baseline + 1));
    const std::vector<uint8_t> plain = readTarget();
    EXPECT_GT(pixelAt(plain, 0.0f, 0.0f)[1], 200) << "the white disc";

    vfx::Layer impact = vfxClipLayer("i", vfx::LayerType::Overlay, 1);
    set(impact, "kind", vfx::tokenValue("impactFrame"));
    set(impact, "color", vfx::colorValue(Vector4(0.0f, 0.0f, 1.0f, 1.0f)));
    set(impact, "color2", vfx::colorValue(Vector4(1.0f, 0.0f, 0.0f, 1.0f)));
    set(impact, "threshold", vfx::numberValue(0.5f));
    set(impact, "invert", vfx::boolValue(false));
    set(impact, "visibilityCurve", vfx::curveValue(flatCurve()));
    doc.layers.set("i", impact);
    play(doc, 0.5);
    const uint64_t before = system->getVfxScreenCopies();
    ASSERT_TRUE(GpuEnvironment::runFrames([system, before](){ return system->getVfxScreenCopies() > before + 2; }, 600));
    const std::vector<uint8_t> struck = readTarget();
    EXPECT_GT(pixelAt(struck, 0.0f, 0.0f)[0], 200) << "the bright disc in Color 2";
    EXPECT_GT(pixelAt(struck, -60.0f, 60.0f)[2], 200) << "the dark background in Color";

    source.step.flashScale = 0.0f;
    GpuEnvironment::drawFrames(2);
    const uint64_t draws = system->getVfxScreenDraws();
    const uint64_t copies = system->getVfxScreenCopies();
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(system->getVfxScreenDraws(), draws) << "Reduce Flashing 0: no screen draw";
    EXPECT_EQ(system->getVfxScreenCopies(), copies) << "and no copy";
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 1) << "the disc's draw only";
    EXPECT_EQ(vfxDifferentPixels(readTarget(), plain), 0u) << "the frame is the one without it";
    source.step.flashScale = 1.0f;
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

#if JASPERENGINE_TITLE_ART
// R16, AC22: a Lettering layer facing the camera turns its card to it: seen from the side (+X),
// where a card that kept facing +Z would be edge-on, it shows the title's disc whole, the same
// size as seen from the front
TEST_F(VfxLayersGpu, LetteringFacesTheCamera){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    const test::TempDir dir;
    const std::string title = dir.write("disc.titleart", R"({"format": "jasperengine.titleart", "version": 1,
        "guid": "0123456789abcdef0123456789abcdf0",
        "canvas": {"width": 256, "height": 128, "background": {"transparent": true, "color": "#000000"}},
        "layers": [{"id": "00000001", "type": "shape", "name": "Disc", "shape": "ellipse", "size": 60,
                    "style": {"face": {"fill": {"kind": "solid", "color": "#ffffff"}}, "rims": []}}],
        "animation": {"fps": 30, "default": "Hold", "animations": [{"id": "0000a001", "name": "Hold", "duration": 1,
            "tracks": [{"layer": "00000001", "field": "size", "keys": [[0, 60], [1, 60]]}]}]}})").generic_string();

    vfx::VfxDocument doc;
    doc.duration = 2.0f;
    vfx::Layer word = makeLayer("w", vfx::LayerType::Lettering, 0);
    word.start.seconds = 0.0f;
    word.duration = 2.0f;
    set(word, "title", vfx::tokenValue(title));
    set(word, "animation", vfx::tokenValue("Hold"));
    set(word, "facing", vfx::tokenValue("camera"));
    set(word, "scale", vfx::numberValue(100.0f));
    set(word, "sizeCurve", vfx::curveValue(flatCurve()));
    set(word, "visibilityCurve", vfx::curveValue(flatCurve()));
    set(word, "jitterAmount", vfx::numberValue(0.0f));
    doc.layers.set("w", word);

    // from the side: one world unit a pixel, looking down -X
    camera.setPosition(100.0f, 0.0f, 0.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    aimStep(Vector3(100.0f, 0.0f, 0.0f), Vector3(0.0f, 0.0f, 0.0f));
    baselineDraws();
    const std::vector<uint8_t> empty = readTarget();
    play(doc, 0.5);
    const std::vector<uint8_t> side = vfxMediaSettledAfter(empty);
    ASSERT_FALSE(side.empty()) << "the title never showed from the side";
    for (const vfx::Issue& issue : source.instance->effect()->issues())
        EXPECT_NE(issue.layer, "w") << issue.code << ": " << issue.message;
    const size_t sideLit = vfxMediaLitPixels(side);
    EXPECT_GT(sideLit, 400u) << "the card faces the camera, not edge-on";
    EXPECT_GT(pixelAt(side, 0.0f, 0.0f)[0], 150) << "the disc at the card's centre";
    EXPECT_GOLDEN("vfx_layer_lettering_facing");

    // from the front: the same disc
    ortho();
    GpuEnvironment::drawFrames(3);
    const size_t frontLit = vfxMediaLitPixels(readTarget());
    EXPECT_NEAR((double)frontLit, (double)sideLit, (double)sideLit * 0.15) << "the same size from either side";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}
#endif

// R39, R40, AC23: each of the sixteen Looks (its settings and passes as resolvePostProcessingLook
// gives a scene, through the editor's fixture) restyles the reference blast at its peak, against
// its golden; none leaves the frame as it was
TEST_F(VfxLooksGpu, EachLookOnTheReferenceBlast){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    perspective(Vector3(4.8f, 5.2f, 8.7f), Vector3(0.0f, 1.4f, 0.0f));
    play(readFixture("reference_blast.vfx"), 0.4);
    ASSERT_TRUE(settle(1));
    const uint64_t plain = vfxFrameHash(readTarget());
    for (const char* slug : kVfxLookSlugs){
        SCOPED_TRACE(slug);
        std::string error;
        ASSERT_TRUE(vfxApplyLookFixture(slug, scene, error)) << error;
        // the record carries the editor scene's background: the blast's own black instead
        scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
        ASSERT_TRUE(settle(1));
        GpuEnvironment::drawFrames(1);
        const std::vector<uint8_t> styled = readTarget();
        EXPECT_NE(vfxFrameHash(styled), plain) << "the Look changes the frame";
        EXPECT_GOLDEN(std::string("vfx_look_") + slug);
    }
    scene.setPostProcessing(PostProcessingSettings());
    scene.setPostProcessPasses({});
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

}  // namespace VfxRenderInstanceGpuTest_cpp
