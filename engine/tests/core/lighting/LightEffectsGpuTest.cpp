// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Light effects on the headless device (docs/specs/S105-baked-dynamic-lighting.md AC2): a strobing
// shadowed point light at two pinned times against the goldens light_effect_strobe_on and _off
// (JASPER_TEST_UPDATE_GOLDEN=1 rewrites them on glcore; Vulkan matches them), the multiplier
// applied after the photometric resolve, no shadow pass while it strobes, and the effect on the
// scaled clock of the engine's frames.

#include "Engine.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "lighting/LightEffects.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Primitive.h"
#include "render/LightingTiers.h"
#include "subsystem/RenderSystem.h"
#include "util/LightPhotometry.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <vector>

namespace LightEffectsGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace light_effects_gpu_test {

    class LightEffectsGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        std::unique_ptr<Primitive> ground;
        std::unique_ptr<Primitive> box;
        std::unique_ptr<Light> lamp;

        void SetUp() override{
            GpuEnvironment::resetView();
            Engine::setPinnedShaderTime(0.25);
            LightingTiers::setTier(LightingTier::HIGH);
            LightingTiers::setLightMode(LightMode::PER_OBJECT);
            scene.setBackgroundColor(0.05f, 0.05f, 0.07f, 1.0f);
            scene.setGlobalIllumination(0.02f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 4.5f, 6.5f);
            camera.setTarget(0.0f, 0.3f, 0.0f);
            camera.activate();

            ground = std::make_unique<Primitive>(&scene);
            ground->createPlane(10.0f, 10.0f);
            ground->setColor(0.8f, 0.8f, 0.8f);
            box = std::make_unique<Primitive>(&scene);
            box->createBox(0.6f, 0.6f, 0.6f);
            box->setPosition(0.6f, 0.3f, 0.3f);
            box->setColor(0.85f, 0.45f, 0.25f);
            for (Primitive* primitive : {ground.get(), box.get()}){
                Material& material = scene.getComponent<MeshComponent>(primitive->getEntity()).submeshes[0].material;
                material.metallicFactor = 0.0f;
                material.roughnessFactor = 0.6f;
            }

            // a warm point light strobing twice a second (on during [0, 0.5) s, off in [0.5, 1))
            lamp = std::make_unique<Light>(&scene);
            lamp->setType(LightType::POINT);
            lamp->setPosition(-0.3f, 1.4f, 0.0f);
            lamp->setRange(8.0f);
            lamp->setIntensity(6.0f);
            lamp->setColor(1.0f, 0.85f, 0.6f);
            lamp->setEffect(LightEffect::STROBE);
            lamp->setEffectRate(2.0f);
            lamp->setEffectMinimum(0.2f);
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            LightingTiers::setLightMode(LightMode::AUTOMATIC);
            LightingTiers::resetTier();
            Engine::setPinnedShaderTime(-1.0);
            Engine::setTimeScale(1.0f);
            Engine::setFixedDeltatime(0.0);
        }

        bool render(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
        }

        LightComponent& lampComponent(){
            return scene.getComponent<LightComponent>(lamp->getEntity());
        }

        std::vector<uint8_t> readTarget(){
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
            return rgba;
        }

        static int largestDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
            if (a.size() != b.size() || a.empty())
                return 255;
            int largest = 0;
            for (size_t i = 0; i + 3 < a.size(); i += 4){
                for (int c = 0; c < 3; c++)
                    largest = std::max(largest, std::abs((int)a[i + c] - (int)b[i + c]));
            }
            return largest;
        }
    };

}

using namespace light_effects_gpu_test;

TEST_F(LightEffectsGpu, StrobeOnAndOffGoldens){
    JASPER_REQUIRE_GPU();
    lamp->setShadows(true);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    // its map drawn again once everything has loaded, so the goldens do not depend on the frame
    // the casters' depth programs arrived in
    lamp->requestShadowUpdate();
    ASSERT_TRUE(render());
    EXPECT_FLOAT_EQ(lampComponent().effectValue, 1.0f);
    EXPECT_GOLDEN("light_effect_strobe_on");

    Engine::setPinnedShaderTime(0.75);
    GpuEnvironment::drawFrames(2);
    EXPECT_FLOAT_EQ(lampComponent().effectValue, 0.2f);
    EXPECT_FLOAT_EQ(lampComponent().intensity, 6.0f) << "the effect wrote the intensity";
    EXPECT_GOLDEN("light_effect_strobe_off");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(LightEffectsGpu, MultipliesResolvedIntensity){
    JASPER_REQUIRE_GPU();
    // in lumens: the multiplier comes after the photometric resolve, so a light at 0.5 draws as
    // half its lumens without an effect (the lumens that give 6 at the scene's exposure)
    const float lumens = LightPhotometry::fromEngineIntensity(6.0f, LightUnit::LUMEN, scene.getPhysicalLightEV100());
    lamp->setIntensityUnit(LightUnit::LUMEN);
    lamp->setIntensity(lumens);
    lamp->setEffectMinimum(0.5f);
    Engine::setPinnedShaderTime(0.75);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    ASSERT_FLOAT_EQ(lampComponent().effectValue, 0.5f);
    const std::vector<uint8_t> dimmed = readTarget();

    lamp->setEffect(LightEffect::NONE);
    lamp->setIntensity(0.5f * lumens);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> half = readTarget();
    EXPECT_LE(largestDifference(dimmed, half), 1) << "the effect at 0.5 does not draw as half the intensity";

    lamp->setIntensity(lumens);
    ASSERT_TRUE(render());
    EXPECT_GT(largestDifference(dimmed, readTarget()), 20) << "the light at full looks like the dimmed one";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(LightEffectsGpu, DoesNotRedrawStaticShadowCache){
    JASPER_REQUIRE_GPU();
    lamp->setShadows(true);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    GpuEnvironment::drawFrames(2);
    std::shared_ptr<RenderSystem> renderSystem = scene.getSystem<RenderSystem>();
    const std::vector<uint8_t> on = readTarget();

    uint32_t passes = 0;
    for (int frame = 0; frame < 8; frame++){
        // on, off, on, off...
        Engine::setPinnedShaderTime(0.25 + 0.5 * frame);
        GpuEnvironment::drawFrames(1);
        passes += renderSystem->getShadowStats().passes;
    }
    EXPECT_EQ(passes, 0u) << "the strobe redrew the light's shadow map";
    // the frames did strobe: the last (off) differs from the first
    EXPECT_GT(largestDifference(on, readTarget()), 20) << "the strobe did not reach the frame";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(LightEffectsGpu, FollowsTheScaledFrames){
    JASPER_REQUIRE_GPU();
    lamp->setEffect(LightEffect::CANDLE);
    Engine::setPinnedShaderTime(-1.0);
    Engine::setFixedDeltatime(0.02);
    Engine::setTimeScale(0.5f);
    ASSERT_TRUE(render()) << "the scene never finished loading";
    const double start = scene.getSceneTime();
    GpuEnvironment::drawFrames(10);
    EXPECT_GT(scene.getSceneTime(), start) << "no frame ran its update";
    const LightComponent& light = lampComponent();
    EXPECT_EQ(light.effectValue, LightEffects::evaluate(LightEffect::CANDLE, LightEffects::paramsOf(light),
                                                        LightEffects::resolveSeed(0u, lamp->getEntity()), scene.getSceneTime()));
    // paused, the effect holds
    scene.setSceneTimePaused(true);
    const float held = light.effectValue;
    GpuEnvironment::drawFrames(5);
    EXPECT_EQ(light.effectValue, held);
    scene.setSceneTimePaused(false);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace LightEffectsGpuTest_cpp
