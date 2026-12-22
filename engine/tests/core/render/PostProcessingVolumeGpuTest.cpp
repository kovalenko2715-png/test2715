// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Post-processing Volumes on the headless device (docs/specs/scene-rendering-controls.md R3, R5,
// R7, R8, AC4): a Global volume's exposure darkens the frame; a camera moving through a Box's blend
// shell rebakes the colour LUT at most 15 times a second and, once it stops, the frame is the exact
// resolved look; a scene without a volume bakes nothing after its first bake; a cave on a new
// scene's settings darkens inside only; a second view resolves at its own camera with its own LUT;
// a bake the throttle holds back leaves the LUTs unsettled; two bakes before one frame draw it with
// the later, and a bake after its image went up waits for the next frame: no test updates an image
// twice in one frame (sokol's rule, which only debug builds check). The throttle reads a
// clock the test steps 1/60 s per frame, so the counts do not depend on the machine's speed. A white sky fills
// the view (the sky's shader applies the post-processing colour as every scene shader).

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "object/environment/PostProcessingVolume.h"
#include "object/environment/Skybox.h"
#include "render/PostProcessingProfile.h"
#include "render/PostProcessingResolve.h"
#include "render/TextureRender.h"
#include "subsystem/RenderSystem.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace PostProcessingVolumeGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    constexpr const char* kCave = "PostProcessingProfiles/cave.postprofile";

    class PostProcessingVolumeGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Skybox sky{&scene};
        double clock = 0.0;
        uint64_t repeatedBefore = 0;

        void SetUp() override{
            // (before the scene's load: its first update bakes)
            repeatedBefore = TextureRender::getRepeatedUpdateCount();
            GpuEnvironment::resetView();
            PostProcessingProfileLibrary::clear();
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 0.0f, 0.0f);
            camera.setTarget(0.0f, 0.0f, -1.0f);
            camera.activate();
            sky.setColor(1.0f, 1.0f, 1.0f);
            // the colour curve on (ACES), so the exposure is in the shaders' LUT
            PostProcessingSettings base;
            base.tonemap = TonemapMode::ACES;
            scene.setPostProcessing(base);
            PostProcessingSettings values;
            values.exposure = -2.0f;
            PostProcessingProfileLibrary::set(kCave, PostProcessingProfileData::fromSettings(values, "Cave"));
            Engine::setScene(&scene);
            render().setPostLutClock([this](){ return clock; });
        }

        void TearDown() override{
            EXPECT_EQ(repeatedUpdates(), 0u) << "a texture updated twice in one frame (sokol takes one update per image and frame)";
            render().setPostLutClock(nullptr);
            Engine::removeScene(&scene);
            PostProcessingProfileLibrary::clear();
        }

        RenderSystem& render(){ return *scene.getSystem<RenderSystem>(); }

        uint64_t repeatedUpdates() const{ return TextureRender::getRepeatedUpdateCount() - repeatedBefore; }

        void loaded(){
            Scene* current = &scene;
            ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
            GpuEnvironment::drawFrames(2);
        }

        // one frame, 1/60 s of the throttle's clock on
        void step(){
            clock += 1.0 / 60.0;
            GpuEnvironment::drawFrames(1);
        }

        // frames until the LUT holds the values the passes read; false when it does not within
        // R8's 100 ms (6 frames of the clock)
        bool settle(){
            for (int frame = 0; frame < 6; frame++){
                step();
                if (render().isPostLutCurrent()){
                    step();
                    return true;
                }
            }
            return false;
        }

        // the red of a target's pixel at (fx, fy) of its size
        static int redAt(Framebuffer& target, float fx, float fy){
            const int width = (int)target.getWidth();
            const int height = (int)target.getHeight();
            std::vector<uint8_t> rgba;
            if (!readTexture(target.getRender().getColorTexture(), width, height, rgba) || rgba.size() < (size_t)width * height * 4)
                return -1;
            const int x = std::min(width - 1, (int)(fx * (float)width));
            const int y = std::min(height - 1, (int)(fy * (float)height));
            return rgba[((size_t)y * width + x) * 4];
        }

        // the whole frame's RGBA
        static bool readFrame(std::vector<uint8_t>& rgba){
            Framebuffer& target = GpuEnvironment::target();
            const int width = (int)target.getWidth();
            const int height = (int)target.getHeight();
            return readTexture(target.getRender().getColorTexture(), width, height, rgba) && rgba.size() >= (size_t)width * height * 4;
        }

        // the largest difference of a colour channel between two frames
        static int maxDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
            if (a.size() != b.size())
                return 256;
            int most = 0;
            for (size_t i = 0; i < a.size(); i++){
                if (i % 4 != 3)
                    most = std::max(most, std::abs((int)a[i] - (int)b[i]));
            }
            return most;
        }

        // frames until the settings and their new passes and variants apply, then a few to show them
        bool applied(){
            Scene* current = &scene;
            const bool ready = GpuEnvironment::runFrames([current](){
                RenderSystem& r = *current->getSystem<RenderSystem>();
                return r.isPostProcessingApplied() && r.isAllLoaded();
            });
            // a chain (bloom, blur, depth of field) whose program still builds is left out of a frame
            for (int i = 0; i < 120; i++){
                const uint32_t waits = render().getPostChainWaitCount();
                step();
                if (render().getPostChainWaitCount() == waits)
                    break;
            }
            for (int i = 0; i < 4; i++)
                step();
            return ready;
        }

        int centreRed(){
            return redAt(GpuEnvironment::target(), 0.5f, 0.5f);
        }

        int cornerRed(){
            return redAt(GpuEnvironment::target(), 0.02f, 0.02f);
        }

        void placeCamera(float x){
            camera.setPosition(x, 0.0f, 0.0f);
            camera.setTarget(x, 0.0f, -1.0f);
        }

        // the cave of scene-rendering-controls R3: a Box at the origin, 10 m wide, its blend 5 m
        void makeBox(PostProcessingVolume& volume, const char* profile){
            volume.setShape(PostProcessingVolumeShape::BOX);
            volume.setSize(10.0f, 10.0f, 10.0f);
            volume.setBlendDistance(5.0f);
            volume.setProfile(profile);
        }
    };

}

TEST_F(PostProcessingVolumeGpu, GlobalVolumeExposureDarkensTheFrame){
    JASPER_REQUIRE_GPU();
    loaded();
    const int bright = centreRed();
    ASSERT_GT(bright, 150) << "white sky through ACES";

    PostProcessingVolume volume(&scene);
    volume.setProfile(kCave);
    ASSERT_TRUE(settle());
    ASSERT_NE(render().getPostProcessingResolve(), nullptr);
    EXPECT_FLOAT_EQ(render().postSettings().exposure, -2.0f);
    const int dark = centreRed();
    EXPECT_LT(dark, bright - 40) << "two stops down: " << bright << " -> " << dark;

    // the pass set is the scene's: the volume compiled no variant
    EXPECT_EQ(render().getActivePostProcessingTiers().tailColor, true);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, MovingThroughABoxBakesAtMostFifteenPerSecond){
    JASPER_REQUIRE_GPU();
    PostProcessingVolume volume(&scene);
    volume.setShape(PostProcessingVolumeShape::BOX);
    volume.setSize(10.0f, 10.0f, 10.0f);
    volume.setBlendDistance(30.0f);
    volume.setProfile(kCave);
    camera.setPosition(40.0f, 0.0f, 0.0f);
    camera.setTarget(40.0f, 0.0f, -1.0f);
    loaded();
    ASSERT_TRUE(settle());

    // the camera walks in through the shell, one step a frame
    const uint32_t bakesBefore = render().getPostLutBakeCount();
    float previous = render().postSettings().exposure;
    int changes = 0;
    constexpr int frames = 60;
    for (int frame = 1; frame <= frames; frame++){
        const float x = 40.0f - 0.5f * (float)frame;
        camera.setPosition(x, 0.0f, 0.0f);
        camera.setTarget(x, 0.0f, -1.0f);
        step();
        const float exposure = render().postSettings().exposure;
        changes += exposure != previous ? 1 : 0;
        previous = exposure;
    }
    // one second of the clock, the inputs moving on 50 of its frames: a bake every 4th frame
    const uint32_t bakes = render().getPostLutBakeCount() - bakesBefore;
    EXPECT_GE(changes, 45) << "the resolved exposure moved every frame in the shell";
    EXPECT_GE(bakes, 10u) << "the LUT follows the blend";
    EXPECT_LE(bakes, 15u) << "at most 15 bakes in one second";

    // it stops: the next bake is exact, and the frame is the resolved look
    ASSERT_TRUE(settle());
    const float resolved = render().postSettings().exposure;
    EXPECT_LT(resolved, -0.5f);
    const int blended = centreRed();

    // the same exposure as the scene's own, without a volume, draws the same pixels
    volume.setProfile("");
    PostProcessingSettings direct = scene.getPostProcessing();
    direct.exposure = resolved;
    scene.setPostProcessing(direct);
    GpuEnvironment::drawFrames(3);
    EXPECT_EQ(render().getPostProcessingResolve(), nullptr);
    EXPECT_LE(std::abs(centreRed() - blended), 1) << "the last frame holds the exact resolved values";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, NoVolumeNoBakeAfterTheFirst){
    JASPER_REQUIRE_GPU();
    loaded();
    const uint32_t bakes = render().getPostLutBakeCount();
    EXPECT_GE(bakes, 1u) << "the scene's own curve bakes once";
    for (int i = 0; i < 30; i++){
        camera.setPosition((float)i, 0.0f, 0.0f);
        GpuEnvironment::drawFrames(1);
    }
    EXPECT_EQ(render().getPostLutBakeCount(), bakes) << "R48: no volume, no resolve, no extra bake";
    EXPECT_EQ(render().getPostProcessingResolve(), nullptr);

    // a volume without a profile resolves nothing either
    PostProcessingVolume volume(&scene);
    GpuEnvironment::drawFrames(5);
    EXPECT_EQ(render().getPostLutBakeCount(), bakes);
    EXPECT_EQ(render().getPostProcessingResolve(), nullptr);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, CaveOnADefaultSceneDarkensInsideOnly){
    // R3: a new scene's settings (no curve, no vignette) and a cave profile of exposure -2 and
    // vignette 0.4: the volume's effects run in the whole scene at zero strength, so the frame
    // darkens inside and is the scene's own outside, with one pass set throughout
    JASPER_REQUIRE_GPU();
    scene.setPostProcessing(PostProcessingSettings());
    constexpr const char* kDefaultCave = "PostProcessingProfiles/default_cave.postprofile";
    PostProcessingSettings values;
    values.exposure = -2.0f;
    values.vignetteIntensity = 0.4f;
    PostProcessingProfileLibrary::set(kDefaultCave, PostProcessingProfileData::fromSettings(values, "Cave"));
    placeCamera(40.0f);
    loaded();
    const int plainCentre = centreRed();
    const int plainCorner = cornerRed();
    ASSERT_GT(plainCentre, 150) << "white sky, no post-processing";
    EXPECT_FALSE(render().getActivePostProcessingTiers().tailColor);

    // the camera inside: the volume's effects switch on (once: new variants) and darken the frame
    PostProcessingVolume volume(&scene);
    makeBox(volume, kDefaultCave);
    placeCamera(0.0f);
    // (the throttle's clock steps with the frames: the LUT first baked from the camera's last place
    // takes the cave's values on a later bake, R8)
    ASSERT_TRUE(GpuEnvironment::runFrames([this, plainCentre](){
        clock += 1.0 / 60.0;
        return render().isPostProcessingApplied() && render().isAllLoaded() && centreRed() < plainCentre - 40;
    })) << "two stops down inside the cave: exposure " << render().postSettings().exposure << ", LUT current "
        << render().isPostLutCurrent() << ", in-shader colour " << render().getActivePostProcessingTiers().tailColor;
    ASSERT_TRUE(settle());
    const PostProcessingTiers inside = render().getActivePostProcessingTiers();
    EXPECT_TRUE(inside.tailColor) << "the volume's exposure runs the curve's LUT";
    EXPECT_NEAR(render().postSettings().exposure, -2.0f, 1e-4f);
    const int darkCentre = centreRed();
    EXPECT_LT(darkCentre, plainCentre - 40) << plainCentre << " -> " << darkCentre;
    EXPECT_LT(cornerRed(), darkCentre - 5) << "the vignette darkens the corners";

    // outside: the same passes at zero strength draw the scene's own frame
    placeCamera(40.0f);
    ASSERT_TRUE(settle());
    const PostProcessingTiers outside = render().getActivePostProcessingTiers();
    EXPECT_EQ(outside.tailColor, inside.tailColor);
    EXPECT_EQ(outside.tailGrade, inside.tailGrade);
    EXPECT_EQ(outside.uber, inside.uber);
    EXPECT_EQ(outside.uberFeatures, inside.uberFeatures);
    EXPECT_NEAR(render().postSettings().exposure, 0.0f, 1e-4f);
    EXPECT_LE(std::abs(centreRed() - plainCentre), 3) << "outside the cave the frame is the scene's own";
    EXPECT_LE(std::abs(cornerRed() - plainCorner), 3) << "no vignette outside";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, EveryEffectAtItsNeutralDrawsTheSceneUnchanged){
    // R3: a profile ticking an effect's switch on puts the effect in the pass set at its neutral
    // strength (a Global volume of weight 0: everywhere outside it). Its frame is the frame without
    // the effect, within a few levels (the uber pass's offscreen round trip); at weight 1 the
    // effects that show on this content (a black box on a white sky) change it
    JASPER_REQUIRE_GPU();
    scene.setPostProcessing(PostProcessingSettings());
    Primitive box(&scene);
    box.createBox(1.5f, 1.5f, 1.5f);
    box.setColor(0.0f, 0.0f, 0.0f);
    box.setPosition(0.4f, 0.2f, -5.0f);
    loaded();
    std::vector<uint8_t> plain;
    ASSERT_TRUE(readFrame(plain));

    struct Case{ const char* effect; const char* switchField; bool shows; };
    const Case cases[] = {
        {"CRT", "crtEnabled", true}, {"VHS", "vhsEnabled", true}, {"Glitch", "glitchEnabled", false}, {"Blur", "blurEnabled", true},
        {"Cavity", "cavityEnabled", false}, {"Depth of Field", "depthOfFieldEnabled", true}, {"Vignette", "vignetteEnabled", true},
        {"Pixelate", "pixelateEnabled", true}, {"Edge Detect", "edgeDetectEnabled", true}, {"Bloom", "bloomEnabled", false},
        {"Chromatic Aberration", "chromaticAberrationEnabled", false}, {"Film Grain", "filmGrainEnabled", false},
        {"Sharpen", "sharpenEnabled", false}, {"Halation", "halationEnabled", false}, {"Film Damage", "filmDamageEnabled", false},
        {"Monochrome", "monochromeEnabled", false}};
    PostProcessingVolume volume(&scene);
    for (const Case& c : cases){
        SCOPED_TRACE(c.effect);
        PostProcessingSettings values;
        size_t index = 0;
        ASSERT_TRUE(PostFields::find(c.switchField, index));
        *(bool*)PostFields::info(index).field->ref(values) = true;
        PostProcessingProfileData profile;
        profile.setFrom(values, index);
        const std::string path = std::string("PostProcessingProfiles/neutral_") + c.switchField + ".postprofile";
        PostProcessingProfileLibrary::set(path, profile);
        volume.setWeight(0.0f);
        volume.setProfile(path);
        ASSERT_TRUE(applied());
        std::vector<uint8_t> neutral;
        ASSERT_TRUE(readFrame(neutral));
        EXPECT_LE(maxDifference(neutral, plain), 3) << "at its neutral strength the effect draws nothing";

        // the blend from neutral: inside the volume the effect at the profile's strength
        volume.setWeight(1.0f);
        ASSERT_TRUE(applied());
        std::vector<uint8_t> inside;
        ASSERT_TRUE(readFrame(inside));
        if (c.shows){
            EXPECT_GT(maxDifference(inside, plain), 10) << "the profile's strength shows inside the volume";
        }
        volume.setProfile("");
        ASSERT_TRUE(applied());
    }
    std::vector<uint8_t> after;
    ASSERT_TRUE(readFrame(after));
    EXPECT_LE(maxDifference(after, plain), 1) << "without a volume the scene's own frame again";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, EachViewResolvesAtItsOwnCamera){
    // R5: a second view of the scene (the editor's Scene view while the game plays, its Game view
    // at edit time) resolves the volumes at its own camera, as Fog Zones do, with its own colour
    // LUT: the frame's camera outside the cave, the view's inside, and neither rebakes the other's
    JASPER_REQUIRE_GPU();
    constexpr uint32_t kViewId = 7;
    PostProcessingVolume volume(&scene);
    makeBox(volume, kCave);
    placeCamera(40.0f);
    Camera inside(&scene);
    inside.setType(CameraType::CAMERA_PERSPECTIVE);
    inside.setPosition(0.0f, 0.0f, 0.0f);
    inside.setTarget(0.0f, 0.0f, -1.0f);
    loaded();
    ASSERT_TRUE(settle());
    const int frameBright = centreRed();
    ASSERT_GT(frameBright, 150) << "the frame's camera is outside the cave";

    // what RenderSystem::drawView (the editor's views) does around a view's pass, after each frame
    float viewExposure = 0.0f;
    auto frameAndView = [&](){
        step();
        ASSERT_TRUE(render().beginViewPostProcessing(kViewId, inside.getEntity(), Vector3(0.0f, 0.0f, 0.0f)));
        viewExposure = render().postSettings().exposure;
        EXPECT_TRUE(render().getActivePostProcessingTiers().tailColor);
        render().endViewPostProcessing(kViewId);
    };
    const uint32_t bakesBefore = render().getPostLutBakeCount();
    frameAndView();
    EXPECT_EQ(render().getPostLutBakeCount(), bakesBefore + 1) << "the view's own LUT, baked on its first draw";
    for (int i = 0; i < 2; i++)
        frameAndView();
    EXPECT_NEAR(viewExposure, -2.0f, 1e-4f) << "the view's passes read its own resolve, inside";
    EXPECT_NEAR(render().postSettings().exposure, 0.0f, 1e-4f) << "and the frame's are back after it";

    const PostProcessingResolve* frameResolve = render().getPostProcessingResolve();
    const PostProcessingResolve* viewResolve = render().getPostProcessingResolve(kViewId);
    ASSERT_NE(frameResolve, nullptr);
    ASSERT_NE(viewResolve, nullptr);
    EXPECT_NE(frameResolve, viewResolve);
    EXPECT_NEAR(frameResolve->resolved.exposure, 0.0f, 1e-4f) << "the frame resolves at its camera, outside";
    EXPECT_NEAR(viewResolve->resolved.exposure, -2.0f, 1e-4f) << "the view at its own, inside";
    EXPECT_FLOAT_EQ(viewResolve->weightOf(volume.getEntity()), 1.0f);
    EXPECT_FLOAT_EQ(frameResolve->weightOf(volume.getEntity()), 0.0f);
    EXPECT_EQ(render().findPostProcessingResolve(inside.getEntity()), viewResolve);
    EXPECT_EQ(render().findPostProcessingResolve(camera.getEntity()), frameResolve);
    EXPECT_TRUE(render().isPostLutSettled());

    // both drawn every frame: no LUT bakes back and forth, and the frame keeps its own look (one
    // shared LUT would hold the view's two stops down when the next frame draws)
    const uint32_t bakes = render().getPostLutBakeCount();
    for (int i = 0; i < 10; i++)
        frameAndView();
    EXPECT_EQ(render().getPostLutBakeCount(), bakes) << "each view keeps its own LUT";
    step();
    EXPECT_LE(std::abs(centreRed() - frameBright), 1) << "the frame drawn after a view is still outside the cave";

    // a view at the frame's camera position uses the frame's resolve and LUTs
    EXPECT_FALSE(render().beginViewPostProcessing(kViewId + 1, camera.getEntity(), Vector3(40.0f, 0.0f, 0.0f)));
    EXPECT_EQ(render().getPostProcessingResolve(kViewId + 1), render().getPostProcessingResolve());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, ThrottledBakeKeepsTheLutUnsettled){
    // R8: a bake the throttle holds back leaves the LUTs unsettled (the editor keeps drawing,
    // App's sceneNeedsRender) until the final bake of the exact values
    JASPER_REQUIRE_GPU();
    PostProcessingVolume volume(&scene);
    makeBox(volume, kCave);
    volume.setBlendDistance(30.0f);
    placeCamera(40.0f);
    loaded();
    ASSERT_TRUE(settle());
    EXPECT_TRUE(render().isPostLutSettled());
    // one step into the shell bakes at once (the last bake a second past), the next within 1/15 s waits
    // (two frames a move: the resolve may read the camera's place a frame late)
    clock += 1.0;
    placeCamera(30.0f);
    step();
    step();
    EXPECT_TRUE(render().isPostLutCurrent()) << "baked at once";
    placeCamera(29.0f);
    step();
    step();
    EXPECT_FALSE(render().isPostLutCurrent()) << "1/30 s after the last bake";
    EXPECT_FALSE(render().isPostLutSettled()) << "a held-back bake is not settled";
    ASSERT_TRUE(settle());
    EXPECT_TRUE(render().isPostLutSettled());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, TwoBakesBeforeAFrameDrawItWithTheLater){
    // a scene's load bakes the LUT in its first update, and its first frame bakes it again when
    // the settings changed between them (a volume or a script's settings): sokol takes one update
    // per image and frame, so the frame draws with one upload, of the later values
    JASPER_REQUIRE_GPU();
    loaded();
    auto exposed = [this](float exposure){
        PostProcessingSettings settings = scene.getPostProcessing();
        settings.exposure = exposure;
        scene.setPostProcessing(settings);
    };
    exposed(-2.0f);
    GpuEnvironment::drawFrames(2);
    const int twoDown = centreRed();
    exposed(-1.0f);
    GpuEnvironment::drawFrames(2);
    const int oneDown = centreRed();
    ASSERT_GT(oneDown, twoDown + 10) << "one stop apart";

    // the load's first update (RenderSystem::load) bakes two stops down, the frame one stop down
    exposed(-2.0f);
    const uint32_t bakes = render().getPostLutBakeCount();
    render().update(0.0);
    ASSERT_EQ(render().getPostLutBakeCount(), bakes + 1) << "the update baked";
    exposed(-1.0f);
    GpuEnvironment::drawFrames(1);
    ASSERT_EQ(render().getPostLutBakeCount(), bakes + 2) << "and the frame baked again";
    EXPECT_EQ(repeatedUpdates(), 0u) << "one upload of the LUT in the frame";
    EXPECT_LE(std::abs(centreRed() - oneDown), 1) << "the frame draws with the later bake (two stops down: " << twoDown << ")";
    EXPECT_TRUE(render().isPostLutCurrent());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(PostProcessingVolumeGpu, ABakeAfterItsImageWentUpWaitsForTheNextFrame){
    // a bake after the frame uploaded its LUT (a second draw before the frame's end): the frame
    // keeps what it drew with, the LUT is neither current nor settled (a capture waits), and the
    // bake goes up with the next frame
    JASPER_REQUIRE_GPU();
    loaded();
    PostProcessingVolume volume(&scene);
    volume.setProfile(kCave);
    volume.setWeight(0.25f);
    ASSERT_TRUE(settle());
    const int quarter = centreRed();
    volume.setWeight(0.5f);
    ASSERT_TRUE(settle());
    const int half = centreRed();
    ASSERT_GT(quarter, half + 5) << "a quarter of the cave is brighter than half of it";

    // the update bakes a quarter, a draw uploads it, then the frame's update bakes half
    const uint32_t bakes = render().getPostLutBakeCount();
    clock += 1.0;
    volume.setWeight(0.25f);
    render().update(0.0);
    render().draw();
    clock += 1.0;
    volume.setWeight(0.5f);
    GpuEnvironment::drawFrames(1);
    ASSERT_EQ(render().getPostLutBakeCount(), bakes + 2) << "both baked";
    EXPECT_EQ(repeatedUpdates(), 0u) << "one upload of the LUT in the frame";
    EXPECT_LE(std::abs(centreRed() - quarter), 1) << "the frame keeps the LUT it drew with first (half: " << half << ")";
    EXPECT_FALSE(render().isPostLutCurrent()) << "half is not on the GPU yet";
    EXPECT_FALSE(render().isPostLutSettled());

    // the next frame uploads it, without a bake
    step();
    EXPECT_EQ(render().getPostLutBakeCount(), bakes + 2);
    EXPECT_LE(std::abs(centreRed() - half), 1) << "the held bake drawn";
    EXPECT_TRUE(render().isPostLutCurrent());
    EXPECT_TRUE(render().isPostLutSettled());
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace PostProcessingVolumeGpuTest_cpp
