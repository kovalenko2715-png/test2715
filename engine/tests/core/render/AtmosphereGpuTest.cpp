// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The atmosphere on the headless device (docs/specs/S12-atmosphere.md): height fog goldens in
// perspective, orthographic and Sky colour mode (AC4), the volumetric fog's handoff to the
// analytic fog (AC5), light shafts (AC6), Local Volumetric Fog volumes (AC7), the clouds in both
// modes with converged frames bit-identical (AC8), the zero-cost rule (AC2), transparents (AC16)
// and the RGBA8 targets (R14); the Lit colour mode under day and night (docs/specs/S101-vapor.md AC5)
// and with volumes (AC17). Goldens in engine/tests/core/golden/atmosphere_*.png, made on
// glcore (JASPER_TEST_UPDATE_GOLDEN=1) and matched on Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Primitive.h"
#include "object/environment/Fog.h"
#include "object/environment/LocalVolumetricFog.h"
#include "object/environment/VolumetricClouds.h"
#include "object/environment/Skybox.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/AtmosphereRenderer.h"
#include "render/AtmospherePresets.h"
#include "render/FogProfile.h"
#include "render/FogResolve.h"
#include "object/environment/FogZone.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"
#include "HeadlessContext.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace AtmosphereGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // the spec's golden tolerance: mean difference 1/255, 99% of the pixels within 8/255. The
    // goldens are glcore's; another backend is held to AC11's cross-backend bound (mean 3/255),
    // with up to 5% of the pixels over 8/255 (the thin cloud edges near the horizon move)
    CompareOptions atmosphereGoldenTolerance(){
        CompareOptions options;
        const bool goldenBackend = std::strcmp(HeadlessContext::getBackendName(), "glcore") == 0;
        options.pixelThreshold = 8;
        options.maxBadFraction = goldenBackend ? 0.01 : 0.05;
        options.maxMeanDiff = goldenBackend ? 1.0 : 3.0;
        return options;
    }

    std::vector<uint8_t> readAtmosphereTarget(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        return rgba;
    }

    // mean over the pixels of the largest channel difference (0..255)
    double atmosphereMeanDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
        if (a.size() != b.size() || a.empty())
            return 255.0;
        double sum = 0.0;
        const size_t pixels = a.size() / 4;
        for (size_t i = 0; i < pixels; i++){
            int largest = 0;
            for (int c = 0; c < 3; c++)
                largest = std::max(largest, std::abs((int)a[i * 4 + c] - (int)b[i * 4 + c]));
            sum += largest;
        }
        return sum / (double)pixels;
    }

    // Rec. 709 luminance of the mean colour of a w x h block at (x, y), rows top first
    double atmosphereLuminance(const std::vector<uint8_t>& rgba, int x, int y, int w, int h){
        const int width = (int)GpuEnvironment::target().getWidth();
        double r = 0.0, g = 0.0, b = 0.0;
        for (int j = y; j < y + h; j++){
            for (int i = x; i < x + w; i++){
                const size_t p = ((size_t)j * width + i) * 4;
                r += rgba[p];
                g += rgba[p + 1];
                b += rgba[p + 2];
            }
        }
        const double n = (double)(w * h);
        return 0.2126 * r / n + 0.7152 * g / n + 0.0722 * b / n;
    }

    // the target pixel a world point is drawn at (rows top first)
    bool project(const Camera& camera, const Vector3& world, int& x, int& y){
        const Vector4 clip = camera.getViewProjectionMatrix() * Vector4(world.x, world.y, world.z, 1.0f);
        if (clip.w <= 0.0f)
            return false;
        const float width = (float)GpuEnvironment::target().getWidth();
        const float height = (float)GpuEnvironment::target().getHeight();
        x = (int)std::lround((clip.x / clip.w * 0.5f + 0.5f) * width);
        y = (int)std::lround((1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * height);
        return x >= 0 && y >= 0 && x < (int)width && y < (int)height;
    }

    class AtmosphereGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        std::vector<std::unique_ptr<Primitive>> primitives;

        void SetUp() override{
            scene.setBackgroundColor(0.42f, 0.58f, 0.82f, 1.0f);
            // the goldens were drawn before S11's Lit Quality: Standard is that shader exactly
            scene.setLitQuality(LitQuality::STANDARD);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.activate();
            Engine::setScene(&scene);
            Engine::setAtmosphereQuality(AtmosphereQuality::HIGH);
        }

        void TearDown() override{
            Engine::resetAtmosphereQuality();
            AtmosphereRenderer::setForceLowPrecisionTargets(false);
            Engine::removeScene(&scene);
        }

        RenderSystem& renderSystem(){
            return *scene.getSystem<RenderSystem>();
        }

        bool render(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
        }

        Primitive& box(const Vector3& position, const Vector3& size, const Vector3& color){
            primitives.push_back(std::make_unique<Primitive>(&scene));
            Primitive& primitive = *primitives.back();
            primitive.createBox(size.x, size.y, size.z);
            primitive.setPosition(position.x, position.y + size.y * 0.5f, position.z);
            primitive.setColor(color.x, color.y, color.z);
            return primitive;
        }

        Primitive& ground(float size, const Vector3& color){
            primitives.push_back(std::make_unique<Primitive>(&scene));
            Primitive& primitive = *primitives.back();
            primitive.createPlane(size, size);
            primitive.setColor(color.x, color.y, color.z);
            return primitive;
        }

        // a ground with buildings at rising distances and a low sun
        void buildValley(Light& sun){
            ground(1200.0f, Vector3(0.35f, 0.42f, 0.30f));
            for (int i = 0; i < 8; i++){
                const float z = -15.0f - 30.0f * (float)i;
                const float x = (i % 2 ? -1.0f : 1.0f) * (6.0f + 3.0f * (float)i);
                box(Vector3(x, 0.0f, z), Vector3(5.0f, 8.0f + 4.0f * (float)i, 5.0f), Vector3(0.7f, 0.66f, 0.6f));
            }
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(-0.35f, -0.25f, -1.0f);
            sun.setColor(1.0f, 0.86f, 0.7f);
            sun.setIntensity(2.0f);
            sun.setShadows(false);
        }

        void valleyFog(Fog& fog){
            fog.setType(FogType::HEIGHT);
            fog.setColor(0.62f, 0.68f, 0.78f);
            fog.setAttenuationDistance(90.0f);
            fog.setBaseHeight(0.0f);
            fog.setMaximumHeight(30.0f);
            fog.setDirectionalInscattering(0.5f);
            fog.setAnisotropy(0.6f);
            fog.setMaxFogDistance(3000.0f);
        }

        // a Lit fog of the valley: its look comes from the scene's light (docs/specs/S101-vapor.md R12)
        void litFog(Fog& fog){
            valleyFog(fog);
            fog.setColorMode(FogColorMode::LIT);
            fog.setAlbedo(Vector3(0.88f, 0.92f, 1.0f));
            fog.setAmbientMultiplier(1.5f);
            fog.setEmissive(Vector3(0.03f, 0.03f, 0.04f));
        }

        const AtmosphereInfo& info(){
            return renderSystem().getAtmosphereInfo(0);
        }
    };

}

TEST_F(AtmosphereGpu, NothingRunsWithoutAtmosphere){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    buildValley(sun);
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    ASSERT_TRUE(render());
    EXPECT_TRUE(info().passes.empty());
    EXPECT_EQ(info().vramBytes, 0u);

    // a distance fog runs none either
    Fog fog(&scene);
    fog.setType(FogType::EXPONENTIAL);
    fog.setDensity(0.01f);
    ASSERT_TRUE(render());
    EXPECT_TRUE(info().passes.empty());

    // a height fog without sky fill: still none
    valleyFog(fog);
    fog.setSkyFill(false);
    ASSERT_TRUE(render());
    EXPECT_TRUE(info().passes.empty());
    EXPECT_EQ(info().vramBytes, 0u);

    // with sky fill: the sky composite alone
    fog.setSkyFill(true);
    ASSERT_TRUE(render());
    ASSERT_EQ(info().passes.size(), 1u);
    EXPECT_EQ(info().passes[0], "Atmosphere/SkyComposite");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, HeightFogValley){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    buildValley(sun);
    Fog fog(&scene);
    valleyFog(fog);
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN_OPTIONS("atmosphere_valley", atmosphereGoldenTolerance());
    EXPECT_TRUE(info().heightFog);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, HeightFogOrthographic){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.5f, -1.0f, -0.3f);
    sun.setShadows(false);
    ground(200.0f, Vector3(0.4f, 0.4f, 0.42f));
    // a tall tower: its top is above the fog, its foot in it
    box(Vector3(0.0f, 0.0f, 0.0f), Vector3(4.0f, 40.0f, 4.0f), Vector3(0.85f, 0.3f, 0.25f));
    box(Vector3(14.0f, 0.0f, -10.0f), Vector3(4.0f, 6.0f, 4.0f), Vector3(0.25f, 0.5f, 0.85f));
    Fog fog(&scene);
    fog.setType(FogType::HEIGHT);
    fog.setColor(0.9f, 0.9f, 0.92f);
    fog.setAttenuationDistance(25.0f);
    fog.setBaseHeight(2.0f);
    fog.setMaximumHeight(24.0f);
    fog.setDirectionalInscattering(0.0f);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.setOrtho(-40.0f, 40.0f, -22.5f, 22.5f, 1.0f, 400.0f);
    camera.setPosition(60.0f, 60.0f, 60.0f);
    camera.setTarget(0.0f, 10.0f, 0.0f);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN_OPTIONS("atmosphere_ortho_iso", atmosphereGoldenTolerance());

    // the fog varies with world height (not with the ortho depth): the tower's top keeps its
    // red, its foot takes the fog's white
    const std::vector<uint8_t> image = readAtmosphereTarget();
    int topX = 0, topY = 0, footX = 0, footY = 0;
    ASSERT_TRUE(project(camera, Vector3(1.9f, 22.0f, 1.9f), topX, topY));
    ASSERT_TRUE(project(camera, Vector3(1.9f, 1.0f, 1.9f), footX, footY));
    const int width = (int)GpuEnvironment::target().getWidth();
    const uint8_t* top = &image[((size_t)topY * width + topX) * 4];
    const uint8_t* foot = &image[((size_t)footY * width + footX) * 4];
    // red over blue: the colour of the tower shows at the top, washed towards white at the foot
    EXPECT_GT((int)top[0] - (int)top[2], 60);
    EXPECT_LT((int)foot[0] - (int)foot[2], (int)top[0] - (int)top[2] - 40);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, HeightFogSkyColorModeFromACubemap){
    JASPER_REQUIRE_GPU();
    // a cube map sky: blue above, a warm horizon (reddish towards +X, greenish towards -X)
    const int size = 32;
    static std::vector<uint8_t> faces[6];
    for (int f = 0; f < 6; f++){
        faces[f].assign((size_t)size * size * 4, 255);
        for (int y = 0; y < size; y++){
            for (int x = 0; x < size; x++){
                uint8_t* p = &faces[f][((size_t)y * size + x) * 4];
                float r = 0.25f, g = 0.45f, b = 0.85f;           // the zenith's blue (and the nadir's)
                if (f != 2 && f != 3){
                    // the side faces: a band of colour at the horizon (the middle rows, so the
                    // faces' row order does not matter)
                    const float t = std::clamp(((float)y + 0.5f - size * 0.5f) / (size * 0.5f), -1.0f, 1.0f);
                    const float warm = 1.0f - std::min(std::fabs(t) * 3.0f, 1.0f);
                    const Vector3 horizon = f == 0 ? Vector3(0.95f, 0.55f, 0.35f) : (f == 1 ? Vector3(0.55f, 0.85f, 0.45f) : Vector3(0.9f, 0.75f, 0.5f));
                    r = r + (horizon.x - r) * warm;
                    g = g + (horizon.y - g) * warm;
                    b = b + (horizon.z - b) * warm;
                }
                p[0] = (uint8_t)std::lround(r * 255.0f);
                p[1] = (uint8_t)std::lround(g * 255.0f);
                p[2] = (uint8_t)std::lround(b * 255.0f);
            }
        }
    }
    auto face = [&](int f){
        return TextureData(size, size, (unsigned int)faces[f].size(), ColorFormat::RGBA, 4, faces[f].data());
    };
    Skybox sky(&scene);
    sky.setTextures("atmosphere-test-sky", face(0), face(1), face(2), face(3), face(4), face(5));

    Light sun(&scene);
    buildValley(sun);
    Fog fog(&scene);
    valleyFog(fog);
    fog.setColorMode(FogColorMode::SKY);
    fog.setSkyFillAngle(8.0f);
    camera.setPosition(0.0f, 6.0f, 30.0f);
    camera.setTarget(40.0f, 6.0f, -60.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    EXPECT_EQ(info().horizonSource, "cubemap");
    EXPECT_GOLDEN_OPTIONS("atmosphere_sky_mode_cubemap", atmosphereGoldenTolerance());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, VolumetricFogHandsOffToTheAnalyticFog){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    buildValley(sun);
    Fog fog(&scene);
    valleyFog(fog);
    fog.setVolumetricDistance(70.0f);
    // looking down the valley floor: every pixel is geometry
    camera.setPosition(0.0f, 14.0f, 30.0f);
    camera.setTarget(0.0f, 0.0f, -60.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> analytic = readAtmosphereTarget();
    const int width = (int)GpuEnvironment::target().getWidth();
    const int height = (int)GpuEnvironment::target().getHeight();
    writePng(getOutputDirectory() + "/atmosphere_handoff_analytic.png", analytic, width, height);

    fog.setVolumetric(true);
    for (AtmosphereQuality quality : {AtmosphereQuality::LOW, AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH}){
        Engine::setAtmosphereQuality(quality);
        ASSERT_TRUE(render());
        EXPECT_TRUE(info().volumetricActive) << AtmosphereTiers::getName(quality);
        const std::vector<uint8_t> volumetric = readAtmosphereTarget();
        writePng(getOutputDirectory() + "/atmosphere_handoff_" + AtmosphereTiers::getName(quality) + ".png", volumetric, width, height);
        const double difference = atmosphereMeanDifference(analytic, volumetric);
        std::printf("[atmosphere] handoff %s: mean difference %.3f\n", AtmosphereTiers::getName(quality), difference);
        EXPECT_LE(difference, 2.0) << AtmosphereTiers::getName(quality);
    }

    // the Lit colour mode hands off the same (docs/specs/S101-vapor.md R12, AC17): the march scatters
    // the untinted light by the albedo and adds the emissive, as the analytic fog has them folded
    Engine::setAtmosphereQuality(AtmosphereQuality::HIGH);
    fog.setVolumetric(false);
    fog.setColorMode(FogColorMode::LIT);
    fog.setAlbedo(Vector3(0.6f, 0.8f, 1.0f));
    fog.setAmbientMultiplier(2.0f);
    fog.setEmissive(Vector3(0.15f, 0.08f, 0.0f));
    scene.setGlobalIllumination(0.4f, Vector3(0.7f, 0.8f, 1.0f));
    ASSERT_TRUE(render());
    const std::vector<uint8_t> litAnalytic = readAtmosphereTarget();
    writePng(getOutputDirectory() + "/atmosphere_handoff_lit_analytic.png", litAnalytic, width, height);
    // Lit is not the Color mode's look
    EXPECT_GE(atmosphereMeanDifference(analytic, litAnalytic), 10.0);
    fog.setVolumetric(true);
    for (AtmosphereQuality quality : {AtmosphereQuality::LOW, AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH}){
        Engine::setAtmosphereQuality(quality);
        ASSERT_TRUE(render());
        EXPECT_TRUE(info().volumetricActive) << AtmosphereTiers::getName(quality);
        const std::vector<uint8_t> volumetric = readAtmosphereTarget();
        writePng(getOutputDirectory() + "/atmosphere_handoff_lit_" + AtmosphereTiers::getName(quality) + ".png", volumetric, width, height);
        const double difference = atmosphereMeanDifference(litAnalytic, volumetric);
        std::printf("[atmosphere] handoff lit %s: mean difference %.3f\n", AtmosphereTiers::getName(quality), difference);
        EXPECT_LE(difference, 2.0) << AtmosphereTiers::getName(quality);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// docs/specs/S101-vapor.md AC5: one Lit fog under a noon sun and on a moonlit night takes each
// scene's light; its Color is not used
TEST_F(AtmosphereGpu, LitFogDay){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    buildValley(sun);
    sun.setDirection(-0.2f, -1.0f, -0.35f);
    sun.setColor(1.0f, 0.97f, 0.92f);
    sun.setIntensity(3.0f);
    scene.setGlobalIllumination(0.6f, Vector3(0.55f, 0.7f, 1.0f));
    Fog fog(&scene);
    litFog(fog);
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN_OPTIONS("atmosphere_lit_day", atmosphereGoldenTolerance());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, LitFogNight){
    JASPER_REQUIRE_GPU();
    scene.setBackgroundColor(0.02f, 0.03f, 0.06f, 1.0f);
    Light moon(&scene);
    buildValley(moon);
    moon.setDirection(-0.3f, -0.6f, -1.0f);
    moon.setColor(0.55f, 0.65f, 1.0f);
    moon.setIntensity(0.15f);
    scene.setGlobalIllumination(0.08f, Vector3(0.3f, 0.35f, 0.6f));
    Fog fog(&scene);
    litFog(fog);
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    EXPECT_GOLDEN_OPTIONS("atmosphere_lit_night", atmosphereGoldenTolerance());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, LowPrecisionTargetsMatchFloatOnes){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    buildValley(sun);
    Fog fog(&scene);
    valleyFog(fog);
    fog.setVolumetric(true);
    fog.setNoiseIntensity(0.6f);
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> floatTargets = readAtmosphereTarget();
    AtmosphereRenderer::setForceLowPrecisionTargets(true);
    ASSERT_TRUE(render());
    EXPECT_FALSE(info().floatTargets);
    EXPECT_LE(atmosphereMeanDifference(floatTargets, readAtmosphereTarget()), 3.0);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // a roof over the scene with one gap the sun shines through: a lit slab of fog among the
    // shadowed one, along the view (light shafts)
    struct ShaftsScene{
        Light sun;
        Fog fog;
        explicit ShaftsScene(Scene* scene): sun(scene), fog(scene){}
    };

}

TEST_F(AtmosphereGpu, LightShafts){
    JASPER_REQUIRE_GPU();
    ShaftsScene shafts(&scene);
    ground(400.0f, Vector3(0.2f, 0.2f, 0.2f));
    box(Vector3(0.0f, 0.0f, -60.0f), Vector3(160.0f, 30.0f, 2.0f), Vector3(0.08f, 0.08f, 0.1f));
    // a roof at 12 m over the camera and the view, in two parts with a gap at x 9..17
    box(Vector3(-35.5f, 12.0f, -24.0f), Vector3(89.0f, 1.0f, 72.0f), Vector3(0.1f, 0.1f, 0.1f));
    box(Vector3(49.0f, 12.0f, -24.0f), Vector3(64.0f, 1.0f, 72.0f), Vector3(0.1f, 0.1f, 0.1f));
    shafts.sun.setType(LightType::DIRECTIONAL);
    // falling to +X: the beam through the gap reaches x 6..14 at the camera's height
    shafts.sun.setDirection(0.35f, -1.0f, 0.0f);
    shafts.sun.setIntensity(1.0f);
    shafts.sun.setShadows(true);
    shafts.fog.setType(FogType::HEIGHT);
    shafts.fog.setColor(0.02f, 0.02f, 0.03f);
    shafts.fog.setAttenuationDistance(40.0f);
    shafts.fog.setBaseHeight(20.0f);
    shafts.fog.setMaximumHeight(60.0f);
    shafts.fog.setDirectionalInscattering(0.5f);
    // isotropic: without shadows two columns mirrored about the view see the same fog
    shafts.fog.setAnisotropy(0.0f);
    shafts.fog.setVolumetric(true);
    shafts.fog.setVolumetricDistance(80.0f);
    shafts.fog.setSkyFill(false);
    camera.setPosition(0.0f, 3.0f, 10.0f);
    camera.setTarget(0.0f, 3.0f, -60.0f);
    camera.setFarClip(150.0f);

    // two columns mirrored about the view, at the horizon: the right one crosses the beam
    const int height = (int)GpuEnvironment::target().getHeight();
    int litX = 0, litY = 0, shadowX = 0, shadowY = 0;
    ASSERT_TRUE(project(camera, Vector3(25.0f, 3.0f, -59.0f), litX, litY));
    ASSERT_TRUE(project(camera, Vector3(-25.0f, 3.0f, -59.0f), shadowX, shadowY));
    const int band = height / 8;

    const char* goldens[] = {"atmosphere_shafts_low", "atmosphere_shafts_medium", "atmosphere_shafts_high"};
    int index = 0;
    for (AtmosphereQuality quality : {AtmosphereQuality::LOW, AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH}){
        Engine::setAtmosphereQuality(quality);
        shafts.fog.setLightShafts(true);
        ASSERT_TRUE(render());
        const std::vector<uint8_t> image = readAtmosphereTarget();
        const double lit = atmosphereLuminance(image, litX - 4, litY - band / 2, 8, band);
        const double shadowed = atmosphereLuminance(image, shadowX - 4, shadowY - band / 2, 8, band);
        std::printf("[atmosphere] shafts %s: lit %.1f shadowed %.1f\n", AtmosphereTiers::getName(quality), lit, shadowed);
        EXPECT_LE(shadowed, lit * 0.85) << AtmosphereTiers::getName(quality);
        EXPECT_GOLDEN_OPTIONS(goldens[index++], atmosphereGoldenTolerance());
        // the two rotated sun taps and the 5x5 denoise are static per pixel: a frame is the one
        // before it (S12 R12, docs/specs/S101-vapor.md AC7)
        GpuEnvironment::drawFrames(1);
        EXPECT_TRUE(readAtmosphereTarget() == image) << AtmosphereTiers::getName(quality);

        // without light shafts the fog is lit everywhere
        shafts.fog.setLightShafts(false);
        ASSERT_TRUE(render());
        const std::vector<uint8_t> flat = readAtmosphereTarget();
        const double litFlat = atmosphereLuminance(flat, litX - 4, litY - band / 2, 8, band);
        const double shadowedFlat = atmosphereLuminance(flat, shadowX - 4, shadowY - band / 2, 8, band);
        std::printf("[atmosphere] shafts off %s: lit %.1f shadowed %.1f\n", AtmosphereTiers::getName(quality), litFlat, shadowedFlat);
        EXPECT_NEAR(shadowedFlat, litFlat, std::max(litFlat, shadowedFlat) * 0.02) << AtmosphereTiers::getName(quality);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, LocalVolumetricFog){
    JASPER_REQUIRE_GPU();
    ground(200.0f, Vector3(0.15f, 0.15f, 0.15f));
    box(Vector3(0.0f, 0.0f, -40.0f), Vector3(80.0f, 30.0f, 2.0f), Vector3(0.05f, 0.05f, 0.06f));
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.2f, -1.0f, -0.3f);
    sun.setShadows(false);
    Fog fog(&scene);
    fog.setType(FogType::HEIGHT);
    fog.setColor(0.5f, 0.5f, 0.5f);
    fog.setAttenuationDistance(20000.0f);
    fog.setDirectionalInscattering(0.0f);
    fog.setVolumetric(true);
    fog.setVolumetricDistance(60.0f);
    fog.setSkyFill(false);
    camera.setPosition(0.0f, 3.0f, 10.0f);
    camera.setTarget(0.0f, 3.0f, -40.0f);
    camera.setFarClip(200.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> clear = readAtmosphereTarget();

    LocalVolumetricFog volume(&scene);
    volume.setPosition(0.0f, 3.0f, -10.0f);
    volume.setSize(6.0f, 6.0f, 6.0f);
    volume.setAttenuationDistance(2.0f);
    volume.setAlbedo(0.9f, 0.9f, 0.9f);
    volume.setBlendDistance(0.5f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> boxed = readAtmosphereTarget();
    EXPECT_EQ(info().volumesUsed, 1);

    int insideX = 0, insideY = 0, outsideX = 0, outsideY = 0, cornerX = 0, cornerY = 0;
    ASSERT_TRUE(project(camera, Vector3(0.0f, 3.0f, -10.0f), insideX, insideY));
    // 1 m outside the size plus the blend distance
    ASSERT_TRUE(project(camera, Vector3(4.5f, 3.0f, -10.0f), outsideX, outsideY));
    ASSERT_TRUE(project(camera, Vector3(3.9f, 3.0f, -10.0f), cornerX, cornerY));
    EXPECT_GT(atmosphereLuminance(boxed, insideX - 2, insideY - 2, 4, 4), atmosphereLuminance(clear, insideX - 2, insideY - 2, 4, 4) + 20.0);
    EXPECT_NEAR(atmosphereLuminance(boxed, outsideX - 2, outsideY - 2, 4, 4), atmosphereLuminance(clear, outsideX - 2, outsideY - 2, 4, 4), 1.5);
    // the box's corner is beyond 3.9 m only when it turns
    EXPECT_NEAR(atmosphereLuminance(boxed, cornerX - 1, cornerY - 2, 2, 4), atmosphereLuminance(clear, cornerX - 1, cornerY - 2, 2, 4), 1.5);
    volume.setRotation(0.0f, 45.0f, 0.0f);
    ASSERT_TRUE(render());
    EXPECT_GT(atmosphereLuminance(readAtmosphereTarget(), cornerX - 1, cornerY - 2, 2, 4), atmosphereLuminance(clear, cornerX - 1, cornerY - 2, 2, 4) + 3.0);

    // ten volumes: the tier's cap, the nearest first
    std::vector<std::unique_ptr<LocalVolumetricFog>> more;
    for (int i = 0; i < 9; i++){
        more.push_back(std::make_unique<LocalVolumetricFog>(&scene));
        more.back()->setPosition(-8.0f + 2.0f * (float)i, 1.0f, -14.0f - 2.0f * (float)i);
        more.back()->setSize(1.0f, 1.0f, 1.0f);
    }
    const int caps[3] = {2, 4, 8};
    int index = 0;
    for (AtmosphereQuality quality : {AtmosphereQuality::LOW, AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH}){
        Engine::setAtmosphereQuality(quality);
        ASSERT_TRUE(render());
        EXPECT_EQ(info().volumesUsed, caps[index]) << AtmosphereTiers::getName(quality);
        EXPECT_EQ(info().volumesCulled, 10 - caps[index]) << AtmosphereTiers::getName(quality);
        index++;
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// docs/specs/S101-vapor.md AC17: a white Local Volumetric Fog inside green Lit fog scatters the
// light white: the fog's albedo tints the fog, not the volume
TEST_F(AtmosphereGpu, LitVolumeNotDoubleTinted){
    JASPER_REQUIRE_GPU();
    scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
    ground(200.0f, Vector3(0.02f, 0.02f, 0.02f));
    box(Vector3(0.0f, 0.0f, -40.0f), Vector3(80.0f, 30.0f, 2.0f), Vector3(0.02f, 0.02f, 0.02f));
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.2f, -1.0f, -0.3f);
    sun.setColor(1.0f, 1.0f, 1.0f);
    // dim enough that nothing saturates: a tint shows in the channels' ratios
    sun.setIntensity(0.4f);
    sun.setShadows(false);
    scene.setGlobalIllumination(0.2f, Vector3(1.0f, 1.0f, 1.0f));
    Fog fog(&scene);
    fog.setType(FogType::HEIGHT);
    fog.setColorMode(FogColorMode::LIT);
    fog.setAlbedo(Vector3(0.1f, 1.0f, 0.1f));
    fog.setAttenuationDistance(60.0f);
    fog.setMaximumHeight(60.0f);
    fog.setDirectionalInscattering(0.5f);
    fog.setAnisotropy(0.0f);
    fog.setVolumetric(true);
    fog.setVolumetricDistance(60.0f);
    fog.setSkyFill(false);
    LocalVolumetricFog volume(&scene);
    volume.setPosition(0.0f, 3.0f, -10.0f);
    volume.setSize(6.0f, 6.0f, 6.0f);
    volume.setAttenuationDistance(1.0f);
    volume.setAlbedo(1.0f, 1.0f, 1.0f);
    volume.setBlendDistance(0.5f);
    camera.setPosition(0.0f, 3.0f, 0.0f);
    camera.setTarget(0.0f, 3.0f, -40.0f);
    camera.setFarClip(200.0f);
    ASSERT_TRUE(render());
    EXPECT_TRUE(info().volumetricActive);
    EXPECT_EQ(info().volumesUsed, 1);

    const std::vector<uint8_t> image = readAtmosphereTarget();
    const int width = (int)GpuEnvironment::target().getWidth();
    writePng(getOutputDirectory() + "/atmosphere_lit_volume.png", image, width, (int)GpuEnvironment::target().getHeight());
    int insideX = 0, insideY = 0, outsideX = 0, outsideY = 0;
    ASSERT_TRUE(project(camera, Vector3(0.0f, 3.0f, -10.0f), insideX, insideY));
    // beside the volume on screen: the fog alone, up to the wall
    ASSERT_TRUE(project(camera, Vector3(22.0f, 3.0f, -39.0f), outsideX, outsideY));
    auto mean = [&](int x, int y, int c){
        double sum = 0.0;
        for (int j = y - 2; j < y + 2; j++)
            for (int i = x - 2; i < x + 2; i++)
                sum += image[((size_t)j * width + i) * 4 + c];
        return sum / 16.0;
    };
    const double insideR = mean(insideX, insideY, 0), insideG = mean(insideX, insideY, 1), insideB = mean(insideX, insideY, 2);
    const double outsideR = mean(outsideX, outsideY, 0), outsideG = mean(outsideX, outsideY, 1);
    std::printf("[atmosphere] lit volume: inside %.1f %.1f %.1f, fog %.1f %.1f\n", insideR, insideG, insideB, outsideR, outsideG);
    // the fog is green: its albedo scatters green
    EXPECT_GT(outsideG, 20.0);
    EXPECT_LT(outsideR, outsideG * 0.5);
    // the volume is bright and white: only the thin green fog in front of it tints it
    EXPECT_GT(insideR, 60.0);
    EXPECT_LT(insideG, 250.0);
    EXPECT_GT(insideR, insideG * 0.8);
    EXPECT_NEAR(insideB, insideR, insideR * 0.05);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    bool waitForNoise(Scene& scene){
        RenderSystem* system = scene.getSystem<RenderSystem>().get();
        return GpuEnvironment::runFrames([system](){ return system->isAllLoaded() && system->getAtmosphereInfo(0).noiseReady; }, 3000);
    }

    bool settleClouds(Scene& scene){
        if (!waitForNoise(scene))
            return false;
        // A second of game time covers the half-second fade and a Sky Map refresh with its crossfade.
        const double previous = Engine::getFixedDeltatime();
        Engine::setFixedDeltatime(1.0 / 20.0);
        GpuEnvironment::drawFrames(20);
        Engine::setFixedDeltatime(previous);
        return true;
    }

}

TEST_F(AtmosphereGpu, VolumetricClouds){
    JASPER_REQUIRE_GPU();
    ground(20000.0f, Vector3(0.3f, 0.35f, 0.28f));
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.4f, -0.5f, -1.0f);
    sun.setIntensity(2.5f);
    sun.setShadows(false);
    camera.setPosition(0.0f, 20.0f, 0.0f);
    camera.setTarget(0.0f, 400.0f, -1500.0f);
    camera.setFarClip(50000.0f);

    VolumetricClouds clouds(&scene);
    const char* presets[3] = {"sparse", "cloudy", "overcast"};
    const AtmosphereQuality qualities[3] = {AtmosphereQuality::LOW, AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH};
    const char* qualityNames[3] = {"low", "medium", "high"};
    for (int p = 0; p < 3; p++){
        CloudsPreset preset;
        ASSERT_TRUE(AtmospherePresets::findCloudsPreset(presets[p], preset));
        clouds.setPreset(preset);
        clouds.setWindSpeed(0.0f);
        for (int q = 0; q < 3; q++){
            Engine::setAtmosphereQuality(qualities[q]);
            ASSERT_TRUE(settleClouds(scene)) << presets[p];
            EXPECT_TRUE(info().cloudsActive);
            EXPECT_EQ(info().cloudsMode, q == 2 ? CloudsRendering::SCREEN : CloudsRendering::SKY_MAP);
            const std::vector<uint8_t> first = readAtmosphereTarget();
            GpuEnvironment::drawFrames(1);
            const std::vector<uint8_t> second = readAtmosphereTarget();
            // static per-pixel jitter, no history: a converged frame is the one before it
            EXPECT_TRUE(first == second) << presets[p] << " " << qualityNames[q];
            EXPECT_GOLDEN_OPTIONS(std::string("atmosphere_clouds_") + presets[p] + "_" + qualityNames[q], atmosphereGoldenTolerance());
        }
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// R17: the cloud noise is shared by every scene and goes with the last one using it, so a scene
// without clouds after one with them holds none (it stayed for the process; the order of the
// tests decided NothingRunsWithoutAtmosphere)
TEST_F(AtmosphereGpu, TheCloudNoiseGoesWithTheLastSceneUsingIt){
    JASPER_REQUIRE_GPU();
    {
        Scene cloudy;
        Camera cloudyCamera(&cloudy);
        cloudyCamera.setType(CameraType::CAMERA_PERSPECTIVE);
        cloudyCamera.setPosition(0.0f, 20.0f, 0.0f);
        cloudyCamera.setTarget(0.0f, 400.0f, -1500.0f);
        cloudyCamera.setFarClip(50000.0f);
        cloudyCamera.activate();
        VolumetricClouds clouds(&cloudy);
        Engine::setScene(&cloudy);
        ASSERT_TRUE(waitForNoise(cloudy));
        EXPECT_GT(cloudy.getSystem<RenderSystem>()->getAtmosphereInfo(0).vramBytes, 0u);
        Engine::removeScene(&cloudy);
    }
    Engine::setScene(&scene);
    Light sun(&scene);
    buildValley(sun);
    ASSERT_TRUE(render());
    EXPECT_TRUE(info().passes.empty());
    EXPECT_FALSE(info().noiseReady);
    EXPECT_EQ(info().vramBytes, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// The wrap of a component's weather map is its authored setting, saved with the scene: a draw does
// not write it (spec S63), and the clouds tile whatever it says
TEST_F(AtmosphereGpu, AWeatherMapTilesWhateverItsWrap){
    JASPER_REQUIRE_GPU();
    ground(20000.0f, Vector3(0.3f, 0.35f, 0.28f));
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.4f, -0.5f, -1.0f);
    sun.setIntensity(2.5f);
    sun.setShadows(false);
    camera.setPosition(0.0f, 20.0f, 0.0f);
    camera.setTarget(0.0f, 400.0f, -1500.0f);
    camera.setFarClip(50000.0f);

    // full cover on one half of the map, none on the other: clamped, it would stay one colour past
    // its edge; tiled, bands of cloud repeat every kilometre of the scale
    const int size = 16;
    std::vector<uint8_t> pixels((size_t)size * size * 4, 255);
    for (int y = 0; y < size; y++){
        for (int x = 0; x < size; x++){
            uint8_t* p = &pixels[((size_t)y * size + x) * 4];
            p[0] = p[1] = p[2] = x < size / 2 ? 255 : 0;
        }
    }
    const auto weatherData = [&](){
        return TextureData(size, size, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data());
    };

    VolumetricClouds clouds(&scene);
    clouds.setPreset(CloudsPreset::OVERCAST);
    clouds.setWindSpeed(0.0f);
    clouds.setWeatherMapScale(2.0f);
    Texture& map = scene.getComponent<VolumetricCloudsComponent>(clouds.getEntity()).weatherMap;

    for (AtmosphereQuality quality : {AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH}){
        Engine::setAtmosphereQuality(quality);

        map.setData("weather-repeat", weatherData());
        ASSERT_TRUE(settleClouds(scene));
        EXPECT_TRUE(info().cloudsActive);
        const std::vector<uint8_t> tiled = readAtmosphereTarget();

        map.setData("weather-clamp", weatherData());
        map.setWrapU(TextureWrap::CLAMP_TO_EDGE);
        map.setWrapV(TextureWrap::CLAMP_TO_EDGE);
        ASSERT_TRUE(settleClouds(scene));
        EXPECT_TRUE(info().cloudsActive);
        EXPECT_EQ(map.getWrapU(), TextureWrap::CLAMP_TO_EDGE) << "a draw wrote the component's wrap";
        EXPECT_EQ(map.getWrapV(), TextureWrap::CLAMP_TO_EDGE) << "a draw wrote the component's wrap";
        EXPECT_LE(atmosphereMeanDifference(tiled, readAtmosphereTarget()), 0.05) << "the clouds tile whatever the wrap";

        map.setWrapU(TextureWrap::REPEAT);
        map.setWrapV(TextureWrap::REPEAT);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, ScreenCloudsHideFarTerrain){
    JASPER_REQUIRE_GPU();
    ground(40000.0f, Vector3(0.3f, 0.35f, 0.28f));
    // a far mountain rising through the cloud layer
    box(Vector3(0.0f, 0.0f, -7000.0f), Vector3(9000.0f, 4500.0f, 1000.0f), Vector3(0.45f, 0.4f, 0.38f));
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.4f, -0.5f, -1.0f);
    sun.setShadows(false);
    camera.setPosition(0.0f, 30.0f, 0.0f);
    camera.setTarget(0.0f, 1500.0f, -7000.0f);
    camera.setFarClip(60000.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> bare = readAtmosphereTarget();

    int mountainX = 0, mountainY = 0;
    ASSERT_TRUE(project(camera, Vector3(0.0f, 2200.0f, -6500.0f), mountainX, mountainY));

    VolumetricClouds clouds(&scene);
    clouds.setPreset(CloudsPreset::OVERCAST);
    clouds.setWindSpeed(0.0f);
    Engine::setAtmosphereQuality(AtmosphereQuality::HIGH);
    ASSERT_TRUE(settleClouds(scene));
    EXPECT_EQ(info().cloudsMode, CloudsRendering::SCREEN);
    EXPECT_GT(std::fabs(atmosphereLuminance(readAtmosphereTarget(), mountainX - 8, mountainY - 8, 16, 16) - atmosphereLuminance(bare, mountainX - 8, mountainY - 8, 16, 16)), 4.0);

    // the Sky Map clouds are behind every surface
    clouds.setRendering(CloudsRendering::SKY_MAP);
    ASSERT_TRUE(settleClouds(scene));
    EXPECT_EQ(info().cloudsMode, CloudsRendering::SKY_MAP);
    EXPECT_NEAR(atmosphereLuminance(readAtmosphereTarget(), mountainX - 8, mountainY - 8, 16, 16), atmosphereLuminance(bare, mountainX - 8, mountainY - 8, 16, 16), 1.0);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, TransparentsTakeTheAnalyticFog){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    buildValley(sun);
    camera.setPosition(0.0f, 4.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -10.0f);
    camera.setFarClip(3000.0f);
    primitives.push_back(std::make_unique<Primitive>(&scene));
    Primitive& glass = *primitives.back();
    glass.createSphere(3.0f);
    glass.setPosition(0.0f, 4.0f, -20.0f);
    glass.setColor(0.2f, 0.8f, 0.3f, 0.5f);
    glass.setTransparent(true);
    ASSERT_TRUE(render());
    int x = 0, y = 0;
    ASSERT_TRUE(project(camera, Vector3(0.0f, 4.0f, -20.0f), x, y));
    const std::vector<uint8_t> clear = readAtmosphereTarget();

    Fog fog(&scene);
    valleyFog(fog);
    fog.setAttenuationDistance(30.0f);
    fog.setVolumetric(true);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> fogged = readAtmosphereTarget();
    // the glass's green is washed towards the fog's grey-blue
    const int width = (int)GpuEnvironment::target().getWidth();
    const uint8_t* before = &clear[((size_t)y * width + x) * 4];
    const uint8_t* after = &fogged[((size_t)y * width + x) * 4];
    EXPECT_LT((int)after[1] - (int)after[0], (int)before[1] - (int)before[0] - 20);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // the valley fog written into the component itself: a running scene's Fog setters go to the
    // runtime layer (docs/specs/S101-vapor.md R43), which is a layer to resolve
    FogComponent& valleyFogComponent(Scene& scene, Fog& fog){
        FogComponent& component = scene.getComponent<FogComponent>(fog.getEntity());
        component.type = FogType::HEIGHT;
        component.color = Color::sRGBToLinear(Vector3(0.62f, 0.68f, 0.78f));
        component.attenuationDistance = 90.0f;
        component.baseHeight = 0.0f;
        component.maximumHeight = 30.0f;
        component.directionalInscattering = 0.5f;
        component.anisotropy = 0.6f;
        component.maxFogDistance = 3000.0f;
        return component;
    }


    // docs/specs/S101-vapor.md AC6: a ceiling (the wall between the light and the view) with one
    // hole under a point or spot light above it; the camera, below, looks along the room. The
    // light reaches the fog below only through the hole: a lit column in the middle of the view,
    // and none to its sides, where an unshadowed light shines through the ceiling.
    struct FogLightRoom{
        Light light;
        Fog fog;
        int columnX = 0, columnY = 0, sideX = 0, sideY = 0, band = 0;
        explicit FogLightRoom(Scene* scene): light(scene), fog(scene){}
    };

}

TEST_F(AtmosphereGpu, NoProfileNoResolve){
    // R11, R20 (AC4): with no profile, zone, blend or runtime write the passes read the Fog itself:
    // no resolve, the same uploads, the same passes; a profile holding the very same values renders
    // the very same frame through the resolve
    JASPER_REQUIRE_GPU();
    FogProfileLibrary::clear();
    Light sun(&scene);
    buildValley(sun);
    Fog fog(&scene);
    FogComponent& component = valleyFogComponent(scene, fog);
    component.volumetric = true;
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    camera.setFarClip(3000.0f);

    ASSERT_TRUE(render());
    EXPECT_EQ(renderSystem().getFogLook(), &component);
    EXPECT_EQ(component.runtime.get(), nullptr);
    const std::vector<uint8_t> plain = readAtmosphereTarget();
    const std::vector<std::string> plainPasses = info().passes;
    ASSERT_FALSE(plainPasses.empty());

    // the same look as a profile: resolved, and the frame is the same to the bit
    FogProfileLibrary::set("FogProfiles/same.fogprofile", FogProfileData::fromFog(component, "Same"));
    component.profile = "FogProfiles/same.fogprofile";
    ASSERT_TRUE(render());
    const FogComponent* look = renderSystem().getFogLook();
    ASSERT_NE(look, nullptr);
    EXPECT_NE(look, &component);
    EXPECT_EQ(atmosphereMeanDifference(readAtmosphereTarget(), plain), 0.0);
    EXPECT_EQ(info().passes, plainPasses);

    // unlinked: the Fog itself again
    component.profile.clear();
    ASSERT_TRUE(render());
    EXPECT_EQ(renderSystem().getFogLook(), &component);
    EXPECT_EQ(atmosphereMeanDifference(readAtmosphereTarget(), plain), 0.0);
    FogProfileLibrary::clear();
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereGpu, ProfilesZonesAndWritesReachThePasses){
    // R7: what the renderer draws is the resolved look: a profile's colour, a zone around the
    // camera, a runtime write, each on the frame it is set
    JASPER_REQUIRE_GPU();
    FogProfileLibrary::clear();
    Light sun(&scene);
    buildValley(sun);
    Fog fog(&scene);
    FogComponent& component = valleyFogComponent(scene, fog);
    camera.setPosition(0.0f, 8.0f, 30.0f);
    camera.setTarget(0.0f, 4.0f, -100.0f);
    camera.setFarClip(3000.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> own = readAtmosphereTarget();

    // the far buildings sit in the fog: their colour follows the fog's
    int x = 0, y = 0;
    ASSERT_TRUE(project(camera, Vector3(0.0f, 2.0f, -400.0f), x, y));
    auto redness = [&](const std::vector<uint8_t>& rgba){
        const int width = (int)GpuEnvironment::target().getWidth();
        const size_t p = ((size_t)y * width + x) * 4;
        return (int)rgba[p] - (int)rgba[p + 2];
    };

    FogComponent red;
    red.color = Vector3(0.8f, 0.05f, 0.02f);
    FogProfileData redProfile;
    redProfile.setFrom(red, FogField::Color);
    FogProfileLibrary::set("FogProfiles/red.fogprofile", redProfile);
    component.profile = "FogProfiles/red.fogprofile";
    ASSERT_TRUE(render());
    const std::vector<uint8_t> linked = readAtmosphereTarget();
    EXPECT_GT(atmosphereMeanDifference(linked, own), 2.0);
    EXPECT_GT(redness(linked), redness(own) + 40);

    // an edit of the profile shows on the next frame (R5)
    FogComponent blue;
    blue.color = Vector3(0.02f, 0.05f, 0.8f);
    FogProfileData blueProfile;
    blueProfile.setFrom(blue, FogField::Color);
    FogProfileLibrary::set("FogProfiles/red.fogprofile", blueProfile);
    ASSERT_TRUE(render());
    EXPECT_LT(redness(readAtmosphereTarget()), redness(own) - 20);
    FogProfileLibrary::set("FogProfiles/red.fogprofile", redProfile);

    // a zone around the camera with the own look wins over the profile
    FogProfileLibrary::set("FogProfiles/own.fogprofile", FogProfileData::fromFog(component, "Own"));
    FogZone zone(&scene);
    zone.setPosition(0.0f, 8.0f, 30.0f);
    zone.setProfile("FogProfiles/own.fogprofile");
    zone.setPriority(1);
    ASSERT_TRUE(render());
    EXPECT_EQ(atmosphereMeanDifference(readAtmosphereTarget(), own), 0.0);
    // the camera leaves it: the profile's look again
    zone.setPosition(0.0f, 8.0f, 500.0f);
    ASSERT_TRUE(render());
    EXPECT_EQ(atmosphereMeanDifference(readAtmosphereTarget(), linked), 0.0);

    // a script's write (the scene runs) shows over all of it
    fog.setColor(0.62f, 0.68f, 0.78f);
    EXPECT_TRUE(FogScene::hasOverride(component, FogField::Color));
    ASSERT_TRUE(render());
    EXPECT_EQ(atmosphereMeanDifference(readAtmosphereTarget(), own), 0.0);
    FogScene::resetRuntime(&scene);
    FogProfileLibrary::clear();
    EXPECT_NO_ENGINE_ERRORS();
}

class AtmosphereFogLightGpu : public AtmosphereGpu {
protected:
    void buildRoom(FogLightRoom& room, LightType type){
        ground(200.0f, Vector3(0.3f, 0.3f, 0.3f));
        box(Vector3(0.0f, 0.0f, -50.0f), Vector3(80.0f, 11.0f, 1.0f), Vector3(0.1f, 0.1f, 0.1f));
        // the ceiling at 10 m, with a 4 x 4 m hole at x -2..2, z -27..-23
        const Vector3 dark(0.1f, 0.1f, 0.1f);
        box(Vector3(-21.0f, 10.0f, -20.0f), Vector3(38.0f, 1.0f, 60.0f), dark);
        box(Vector3(21.0f, 10.0f, -20.0f), Vector3(38.0f, 1.0f, 60.0f), dark);
        box(Vector3(0.0f, 10.0f, -38.5f), Vector3(4.0f, 1.0f, 23.0f), dark);
        box(Vector3(0.0f, 10.0f, -6.5f), Vector3(4.0f, 1.0f, 33.0f), dark);

        room.light.setType(type);
        room.light.setPosition(0.0f, 18.0f, -25.0f);
        room.light.setDirection(0.0f, -1.0f, 0.0f);
        room.light.setConeAngle(60.0f, 80.0f);
        room.light.setRange(40.0f);
        room.light.setColor(1.0f, 0.9f, 0.75f);
        room.light.setIntensity(300.0f);
        room.light.setShadows(true);

        room.fog.setType(FogType::HEIGHT);
        room.fog.setColor(0.01f, 0.01f, 0.015f);
        room.fog.setAttenuationDistance(30.0f);
        room.fog.setBaseHeight(20.0f);
        room.fog.setMaximumHeight(60.0f);
        room.fog.setDirectionalInscattering(0.0f);
        room.fog.setAnisotropy(0.0f);
        room.fog.setVolumetric(true);
        room.fog.setVolumetricDistance(60.0f);
        room.fog.setSkyFill(false);
        room.fog.setLightShafts(true);

        camera.setPosition(0.0f, 3.0f, 0.0f);
        camera.setTarget(0.0f, 3.0f, -25.0f);
        camera.setFarClip(150.0f);
        // the column under the hole, and a column of fog 8 m to its side (in the light's cone,
        // under the ceiling): the side's rays never cross the lit column
        const int height = (int)GpuEnvironment::target().getHeight();
        room.band = height / 8;
        ASSERT_TRUE(project(camera, Vector3(0.0f, 3.0f, -25.0f), room.columnX, room.columnY));
        ASSERT_TRUE(project(camera, Vector3(-8.0f, 3.0f, -25.0f), room.sideX, room.sideY));
    }

    double column(const FogLightRoom& room, const std::vector<uint8_t>& image){
        return atmosphereLuminance(image, room.columnX - 4, room.columnY - room.band / 2, 8, room.band);
    }

    double side(const FogLightRoom& room, const std::vector<uint8_t>& image){
        return atmosphereLuminance(image, room.sideX - 4, room.sideY - room.band / 2, 8, room.band);
    }

    // what get_atmosphere_info reports of the room's one light (non-fatal: the images are checked
    // whatever it says)
    void expectFogLight(const FogLightRoom& room, const char* name, bool scattered, bool shadowed, const char* reason){
        const std::vector<AtmosphereFogLight>& lights = info().fogLights;
        EXPECT_EQ(lights.size(), 1u) << name;
        if (lights.size() != 1)
            return;
        EXPECT_EQ(lights[0].entity, room.light.getEntity()) << name;
        EXPECT_EQ(lights[0].scattered, scattered) << name;
        EXPECT_EQ(lights[0].shadowed, shadowed) << name;
        EXPECT_EQ(lights[0].reason, reason) << name;
    }

    // every tier: the light scatters through the hole only; without light shafts (no shadows in
    // the fog) it shines through the ceiling too. High last: the golden.
    void checkRoom(FogLightRoom& room, const char* golden){
        for (AtmosphereQuality quality : {AtmosphereQuality::LOW, AtmosphereQuality::MEDIUM, AtmosphereQuality::HIGH}){
            const char* name = AtmosphereTiers::getName(quality);
            Engine::setAtmosphereQuality(quality);
            room.light.setVolumetricIntensity(0.0f);
            room.fog.setLightShafts(true);
            ASSERT_TRUE(render());
            const std::vector<uint8_t> dark = readAtmosphereTarget();
            expectFogLight(room, name, false, false, "volumetric_intensity");

            room.light.setVolumetricIntensity(1.0f);
            room.fog.setLightShafts(false);
            ASSERT_TRUE(render());
            const std::vector<uint8_t> unshadowed = readAtmosphereTarget();
            expectFogLight(room, name, true, false, "");

            room.fog.setLightShafts(true);
            ASSERT_TRUE(render());
            const std::vector<uint8_t> shadowed = readAtmosphereTarget();
            expectFogLight(room, name, true, true, "");
            EXPECT_EQ(info().localLights, 1) << name;

            std::printf("[atmosphere] %s %s: column dark %.1f unshadowed %.1f shadowed %.1f, side dark %.1f unshadowed %.1f shadowed %.1f\n",
                        golden, name, column(room, dark), column(room, unshadowed), column(room, shadowed), side(room, dark),
                        side(room, unshadowed), side(room, shadowed));
            // the light through the hole
            EXPECT_GE(column(room, shadowed), column(room, dark) + 10.0) << name;
            // without shadows it shines through the ceiling (the scene shows what shadows remove)
            EXPECT_GE(side(room, unshadowed), side(room, dark) + 10.0) << name;
            // with them, no light behind the wall
            EXPECT_LE(side(room, shadowed), side(room, dark) + 1.5) << name;
        }
        EXPECT_GOLDEN_OPTIONS(golden, atmosphereGoldenTolerance());
    }
};

TEST_F(AtmosphereFogLightGpu, SpotLightShadowedInTheFog){
    JASPER_REQUIRE_GPU();
    FogLightRoom room(&scene);
    ASSERT_NO_FATAL_FAILURE(buildRoom(room, LightType::SPOT));
    ASSERT_NO_FATAL_FAILURE(checkRoom(room, "fog_spot_shadowed"));
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AtmosphereFogLightGpu, PointLightShadowedInTheFog){
    JASPER_REQUIRE_GPU();
    FogLightRoom room(&scene);
    ASSERT_NO_FATAL_FAILURE(buildRoom(room, LightType::POINT));
    ASSERT_NO_FATAL_FAILURE(checkRoom(room, "fog_point_shadowed"));
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace AtmosphereGpuTest_cpp
