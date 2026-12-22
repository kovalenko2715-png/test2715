// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The screen transition on the GPU (S48 R12, R13, R17, R32, AC12): the Engine's overlay pass over
// a black scene in the headless target (glcore; Vulkan on lavapipe with GRAPHIC_BACKEND=vulkan),
// read back and compared with ScreenTransition::evaluate, the CPU twin of transition.frag, for
// every kind at coverage 0.25, 0.5 and 0.9 and pixel sizes 1 and 3: every block of screen pixels
// of one art pixel is one colour, the image is the twin's, coverage 1 is all ink, coverage 0 draws
// nothing, and the program exists only once a transition drew.

#include "Engine.h"
#include "Scene.h"
#include "manager/SceneManager.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "pixelart/ScreenTransition.h"
#include "pool/ShaderPool.h"
#include "render/SystemRender.h"
#include "shader/RuntimeShaderCompiler.h"
#include "texture/Framebuffer.h"

#include "GpuEnvironment.h"
#include "Readback.h"

#include "sokol_gfx.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

// the tests in Pixel Art's namespace, in a namespace of this file's own: a file-scope using-directive
// or helper would reach the next source of a unity unit (docs/testing.md, Unity build)
namespace jasperengine::pixelart::ScreenTransitionGpuTest_cpp {

using namespace jasperengine::test;

namespace {

    const TransitionKind kGpuKinds[] = {TransitionKind::IRIS, TransitionKind::BLINDS, TransitionKind::SLASH, TransitionKind::PIXEL_DISSOLVE,
                                        TransitionKind::CRT_OFF, TransitionKind::BURN_AWAY, TransitionKind::FADE};

    class ScreenTransitionGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override{
            JASPER_REQUIRE_GPU();
            GpuEnvironment::resetView();
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setOrtho(-320.0f, 320.0f, -180.0f, 180.0f, -100.0f, 100.0f);
            camera.activate();
            Engine::setScene(&scene);
            ScreenTransition::reset();
            ScreenTransition::setEngineDrawEnabled(true);
        }

        void TearDown() override{
            ScreenTransition::reset();
            Engine::removeScene(&scene);
        }

        std::vector<uint8_t> drawn(int& width, int& height){
            GpuEnvironment::runFrames([]{ return ScreenTransition::isProgramCreated() || !ScreenTransition::needsDraw(); }, 600);
            GpuEnvironment::drawFrames(2);
            Framebuffer& target = GpuEnvironment::target();
            width = int(target.getWidth());
            height = int(target.getHeight());
            std::vector<uint8_t> rgba;
            EXPECT_TRUE(readTexture(target.getRender().getColorTexture(), width, height, rgba));
            return rgba;
        }
    };

}

TEST_F(ScreenTransitionGpu, MatchesTheCpuTwinWithHardPixels){
    int largestDifference = 0;
    for (TransitionKind kind : kGpuKinds){
        for (int pixelSize : {1, 3}){
            for (float coverage : {0.25f, 0.5f, 0.9f}){
                TransitionOptions options;
                options.pixelSize = pixelSize;
                options.seed = 5;
                ScreenTransition::setPreview(kind, options, coverage, TransitionPhase::COVER);
                int width = 0, height = 0;
                const std::vector<uint8_t> rgba = drawn(width, height);
                ASSERT_EQ(rgba.size(), size_t(width) * size_t(height) * 4);
                const int artWidth = (width + pixelSize - 1) / pixelSize, artHeight = (height + pixelSize - 1) / pixelSize;
                TransitionImage image;
                ScreenTransition::evaluate(kind, options, coverage, TransitionPhase::COVER, artWidth, artHeight, image);
                const std::string what = std::string(transitionKindName(kind)) + " pixel size " + std::to_string(pixelSize) +
                                         " at " + std::to_string(coverage);
                int blocksBroken = 0, differing = 0, near = 0;
                for (int ay = 0; ay < artHeight; ay++){
                    for (int ax = 0; ax < artWidth; ax++){
                        const uint8_t* first = &rgba[(size_t(ay * pixelSize) * width + size_t(ax * pixelSize)) * 4];
                        // hard edges: every screen pixel of the art pixel is the same colour
                        for (int sy = ay * pixelSize; sy < std::min((ay + 1) * pixelSize, height); sy++){
                            for (int sx = ax * pixelSize; sx < std::min((ax + 1) * pixelSize, width); sx++){
                                const uint8_t* p = &rgba[(size_t(sy) * width + size_t(sx)) * 4];
                                if (p[0] != first[0] || p[1] != first[1] || p[2] != first[2]) blocksBroken++;
                            }
                        }
                        // over the black scene the premultiplied output is the colour
                        const Rgba8 want = image.colors[size_t(ay) * artWidth + ax];
                        const int d = std::max({std::abs(first[0] - want.r), std::abs(first[1] - want.g), std::abs(first[2] - want.b)});
                        if (d > 1) differing++;
                        else if (d == 1) near++;
                        largestDifference = std::max(largestDifference, d);
                    }
                }
                EXPECT_EQ(blocksBroken, 0) << what;
                // the twin's floats may round a field differently on an edge pixel or two
                EXPECT_LE(differing, artWidth * artHeight / 500) << what << " (" << near << " within 1)";
                std::printf("[transition-twin] %s: %d of %d art pixels differ by 1, %d by more\n", what.c_str(), near, artWidth * artHeight, differing);
            }
        }
    }
    std::printf("[transition-twin] largest channel difference: %d of 255\n", largestDifference);
}

TEST_F(ScreenTransitionGpu, CoveredIsAllInkAndIdleDrawsNothing){
    TransitionOptions options;
    options.ink = Vector4(0.2f, 0.4f, 0.6f, 1.0f);
    for (TransitionKind kind : kGpuKinds){
        ScreenTransition::setPreview(kind, options, 1.0f, TransitionPhase::HOLD);
        int width = 0, height = 0;
        const std::vector<uint8_t> rgba = drawn(width, height);
        int wrong = 0;
        for (size_t i = 0; i < rgba.size(); i += 4)
            wrong += (rgba[i] != 51 || rgba[i + 1] != 102 || rgba[i + 2] != 153) ? 1 : 0;
        EXPECT_EQ(wrong, 0) << transitionKindName(kind);
    }
    ScreenTransition::setPreview(TransitionKind::IRIS, options, 0.0f, TransitionPhase::COVER);
    EXPECT_FALSE(ScreenTransition::needsDraw());
    int width = 0, height = 0;
    const std::vector<uint8_t> rgba = drawn(width, height);
    int lit = 0;
    for (size_t i = 0; i < rgba.size(); i += 4)
        lit += (rgba[i] | rgba[i + 1] | rgba[i + 2]) != 0 ? 1 : 0;
    EXPECT_EQ(lit, 0);
}

// The numbers behind the covered frames (spec S32 deviation), opt-in: a Transition.loadScene into a
// scene of PROGRAMS meshes, each its own GL program (the same Lit source under its own key: with
// MESA_SHADER_CACHE_DISABLE=true the driver compiles each), at 1280x720, in GL's deferred mode
// (JASPER_ASYNC_SHADERS=deferred). Run once per JASPER_COVERED_FRAMES=none|fixed|(unset: adaptive):
// seconds and frames from the load to the end of the reveal, and the longest frame while visible
TEST_F(ScreenTransitionGpu, DISABLED_BenchAHiddenLoadOfManyPrograms){
    const char* countText = std::getenv("JASPER_COVER_BENCH_PROGRAMS");
    const int PROGRAMS = countText ? std::max(1, std::atoi(countText)) : 300;
    // the heavy-raster case: this many screen-filling transparent layers over the meshes (overdraw)
    const char* layersText = std::getenv("JASPER_COVER_BENCH_LAYERS");
    const int LAYERS = layersText ? std::max(0, std::atoi(layersText)) : 0;
    const int width = LAYERS > 0 ? 1920 : 1280, height = LAYERS > 0 ? 1080 : 720;
    GpuEnvironment::setView(width, height, width, height, Scaling::LETTERBOX);
    ScreenTransition::play(TransitionKind::FADE, 0.2f);
    ASSERT_TRUE(GpuEnvironment::runFrames([]{ return ScreenTransition::isProgramCreated() && !ScreenTransition::isActive(); }, 3000));

    std::vector<uint16_t> benchIds;
    for (int i = 0; i < PROGRAMS; i++)
        benchIds.push_back(ShaderPool::registerCustomShader("bench/cover_" + std::to_string(i) + ".frag"));
    ShaderPool::setShaderBuilder([benchIds](ShaderKey key){
        const uint16_t id = ShaderPool::getCustomIdFromKey(key);
        if (id != 0 && std::find(benchIds.begin(), benchIds.end(), id) != benchIds.end())
            return RuntimeShaderCompiler::request(ShaderPool::getShaderKey(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key), 0));
        return RuntimeShaderCompiler::request(key);
    });
    Scene next;
    Camera nextCamera(&next);
    nextCamera.setType(CameraType::CAMERA_PERSPECTIVE);
    nextCamera.setPosition(0.0f, 0.0f, 40.0f);
    nextCamera.setTarget(0.0f, 0.0f, 0.0f);
    nextCamera.activate();
    std::vector<std::unique_ptr<Primitive>> meshes;
    const int columns = 20;
    for (int i = 0; i < PROGRAMS; i++){
        meshes.push_back(std::make_unique<Primitive>(&next));
        meshes.back()->createBox(1.0f, 1.0f, 1.0f);
        meshes.back()->setColor(0.2f + 0.6f * (float)(i % 7) / 6.0f, 0.5f, 0.3f);
        meshes.back()->setPosition(-19.0f + 2.0f * (float)(i % columns), -12.0f + 1.6f * (float)(i / columns), 0.0f);
        meshes.back()->setCustomShader("bench/cover_" + std::to_string(i) + ".frag");
    }
    for (int i = 0; i < LAYERS; i++){
        meshes.push_back(std::make_unique<Primitive>(&next));
        meshes.back()->createBox(80.0f, 50.0f, 0.01f);
        meshes.back()->setColor(0.5f, 0.5f, 0.6f, 0.05f);
        meshes.back()->setTransparent(true);
        meshes.back()->setPosition(0.0f, 0.0f, 1.0f + 0.05f * (float)i);
    }
    struct Cleanup {
        Scene* scene;
        ~Cleanup(){
            ScreenTransition::reset();
            ShaderPool::setShaderBuilder(nullptr);
            SceneManager::clearAll();
            Engine::setScene(scene);
            GpuEnvironment::resetView();
        }
    } cleanup{&scene};
    SceneManager::setLoadingTimeout(600.0f);
    SceneManager::registerScene(57602, "CoverBench", [&next](){ Engine::setScene(&next); }, {57602});
    SceneManager::setScenePtr(57602, &next);

    const double start = Engine::getSystemTime();
    double last = start;
    double longestVisible = 0.0;
    int frames = 0;
    bool revealed = false;
    // the most programs one frame created, and the frames that created any
    uint64_t created = SystemRender::getGpuCreationStats().createdShaders;
    uint64_t mostCreated = 0;
    int creatingFrames = 0;
    // the frames a held cover hid
    int holdingFrames = 0;
    ScreenTransition::loadScene("CoverBench", TransitionKind::FADE, 0.4f);
    const bool done = GpuEnvironment::runFrames([&](){
        const double now = Engine::getSystemTime();
        frames++;
        const uint64_t nowCreated = SystemRender::getGpuCreationStats().createdShaders;
        mostCreated = std::max(mostCreated, nowCreated - created);
        creatingFrames += nowCreated > created ? 1 : 0;
        created = nowCreated;
        holdingFrames += ScreenTransition::isHolding() ? 1 : 0;
        // a frame the player sees: the reveal and after it
        if (revealed)
            longestVisible = std::max(longestVisible, now - last);
        revealed = revealed || (ScreenTransition::getPhase() == TransitionPhase::REVEAL);
        last = now;
        return !ScreenTransition::isActive();
    }, 100000);
    const double seconds = Engine::getSystemTime() - start;
    // the visible frames after it, until the scene's shaders all exist
    GpuEnvironment::runFrames([&](){
        const double now = Engine::getSystemTime();
        longestVisible = std::max(longestVisible, now - last);
        last = now;
        return SystemRender::isGpuCreationIdle();
    }, 100000);
    // the loaded scene's frame (its raster, everything created)
    const double steadyStart = Engine::getSystemTime();
    GpuEnvironment::drawFrames(10);
    const double steadyMs = (Engine::getSystemTime() - steadyStart) * 100.0;
    const char* mode = std::getenv("JASPER_COVERED_FRAMES");
    std::printf("[bench] cover load of %d programs, %d layers at %dx%d, covered frames %s: %.2f s to the end of the reveal in %d frames, "
                "longest visible frame %.1f ms, loaded frame %.1f ms; programs created in %d frames, at most %llu a frame; held %d frames\n",
                PROGRAMS, LAYERS, width, height, mode ? mode : "adaptive", seconds, frames, longestVisible * 1000.0, steadyMs,
                creatingFrames, (unsigned long long)mostCreated, holdingFrames);
    EXPECT_TRUE(done);
}

// R17: no program before the first transition; made on first use and kept
// The transition's program reads no buffer, image or sampler: it must not apply an empty
// sg_bindings (sokol's validation, on in Debug builds and the web Debug gate, rejects it and the
// transition does not draw; S48 AC26 found it on WebGL2)
TEST_F(ScreenTransitionGpu, AppliesNoEmptyBindings){
    struct Count {
        int empty = 0;
        int applied = 0;
    } count;
    sg_trace_hooks hooks = {};
    hooks.user_data = &count;
    hooks.apply_bindings = [](const sg_bindings* bindings, void* data){
        Count& c = *static_cast<Count*>(data);
        c.applied++;
        bool any = bindings->index_buffer.id != SG_INVALID_ID;
        for (const sg_buffer& b : bindings->vertex_buffers) any = any || b.id != SG_INVALID_ID;
        for (const sg_view& v : bindings->views) any = any || v.id != SG_INVALID_ID;
        for (const sg_sampler& smp : bindings->samplers) any = any || smp.id != SG_INVALID_ID;
        if (!any) c.empty++;
    };
    const sg_trace_hooks previous = sg_install_trace_hooks(&hooks);
    TransitionOptions options;
    ScreenTransition::setPreview(TransitionKind::IRIS, options, 0.5f, TransitionPhase::COVER);
    int width = 0, height = 0;
    const std::vector<uint8_t> rgba = drawn(width, height);
    sg_install_trace_hooks(&previous);
    EXPECT_FALSE(rgba.empty());
    EXPECT_EQ(count.empty, 0) << count.applied << " sg_apply_bindings in all";
}

TEST_F(ScreenTransitionGpu, ProgramMadeOnFirstUse){
    ScreenTransition::releaseGpu();
    GpuEnvironment::drawFrames(3);
    EXPECT_FALSE(ScreenTransition::isProgramCreated());
    ScreenTransition::setPreview(TransitionKind::FADE, TransitionOptions(), 0.5f);
    int width = 0, height = 0;
    drawn(width, height);
    EXPECT_TRUE(ScreenTransition::isProgramCreated());
    ScreenTransition::setPreview(TransitionKind::FADE, TransitionOptions(), -1.0f);
    GpuEnvironment::drawFrames(2);
    EXPECT_TRUE(ScreenTransition::isProgramCreated());
}

}
