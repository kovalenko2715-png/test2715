// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Scene view's material channel Draw Modes (docs/specs/scene-rendering-controls.md R25-R29,
// AC12) on the headless device, one golden per mode and the numbers behind them:
//
// material_view_<key> (unlit, albedo, normals, roughness, metallic, ambient_occlusion, emission,
// mipmaps, validate_albedo): a ground plane of one known material, under a sphere and a box beside
// it, seen from above. The plane's centre is read back too: its albedo, its +Y normal as (128, 255,
// 128), its roughness and metallic as grey, its emission; Mipmaps mid grey without a texture,
// Validate Albedo dark grey for the metal.
//
// Validate Albedo marks a dark, a bright and a mid albedo red, blue and grey, and a new range shows
// on the next frame without a variant being built. Mipmaps draws a 4 x 4 texture close up blue and
// a 1024 x 1024 one tiled far away red. A library shader, which has no hook, draws slate and is
// listed as a stand-in.

#include "Engine.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Primitive.h"
#include "object/Terrain.h"
#include "component/TerrainComponent.h"
#include "pool/TextureDataPool.h"
#include "render/ViewDrawMode.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"
#include "HeadlessContext.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace MaterialChannelViewGpuTest_cpp {

using namespace jasperengine;

// (a named namespace, tests included: a unity build merges the test sources)
namespace material_channel_view_gpu_test {
    using namespace jasperengine::test;

    bool mcvIsGoldenBackend(){
        return std::strcmp(HeadlessContext::getBackendName(), "glcore") == 0;
    }

    // glcore against its own goldens: exact; another backend: the cross-backend bound
    CompareOptions mcvExactOnGolden(){
        CompareOptions options;
        if (mcvIsGoldenBackend()){
            options.pixelThreshold = 0;
            options.maxBadFraction = 0.0;
            options.maxMeanDiff = 0.0;
        }else{
            options.pixelThreshold = 16;
            options.maxBadFraction = 0.03;
            options.maxMeanDiff = 3.0;
        }
        return options;
    }

    // a side x side texture of one texel value (RGBA8, as stored: sRGB colour)
    Texture mcvFlatTexture(const std::string& id, int side, std::array<uint8_t, 4> texel){
        TextureDataPool::setGenerator(id, [side, texel]() -> TextureData {
            const int size = side * side * 4;
            unsigned char* pixels = static_cast<unsigned char*>(std::malloc((size_t)size));
            if (!pixels)
                return TextureData();
            for (int i = 0; i < side * side; i++)
                std::copy(texel.begin(), texel.end(), pixels + i * 4);
            return TextureData(side, side, (unsigned int)size, ColorFormat::RGBA, 4, pixels);
        });
        Texture texture;
        texture.setId(id);
        return texture;
    }

    // a linear colour channel of an sRGB byte (the shaders' 2.2 gamma)
    float mcvLinear(int srgb){
        return std::pow((float)srgb / 255.0f, 2.2f);
    }

    struct McvPixel{
        int r = 0, g = 0, b = 0;
    };

    bool mcvNear(const McvPixel& pixel, int r, int g, int b, int tolerance){
        return std::abs(pixel.r - r) <= tolerance && std::abs(pixel.g - g) <= tolerance && std::abs(pixel.b - b) <= tolerance;
    }

    std::string mcvText(const McvPixel& pixel){
        return "(" + std::to_string(pixel.r) + ", " + std::to_string(pixel.g) + ", " + std::to_string(pixel.b) + ")";
    }

    struct McvMode{
        ViewDrawMode mode;
        const char* key;
    };
    const McvMode mcvModes[] = {
        {ViewDrawMode::UNLIT, "unlit"},
        {ViewDrawMode::ALBEDO, "albedo"},
        {ViewDrawMode::NORMALS, "normals"},
        {ViewDrawMode::ROUGHNESS, "roughness"},
        {ViewDrawMode::METALLIC, "metallic"},
        {ViewDrawMode::AMBIENT_OCCLUSION, "ambient_occlusion"},
        {ViewDrawMode::EMISSION, "emission"},
        {ViewDrawMode::MIPMAPS, "mipmaps"},
        {ViewDrawMode::VALIDATE_ALBEDO, "validate_albedo"},
    };

    class MaterialChannelViewGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Light sun{&scene};

        void SetUp() override{
            GpuEnvironment::resetView();
            scene.setBackgroundColor(0.12f, 0.14f, 0.18f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 6.0f, 2.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.setFarClip(2000.0f);
            camera.activate();
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(-0.5f, -1.0f, -0.6f);
            sun.setIntensity(2.0f);
            sun.setShadows(false);
            Engine::setScene(&scene);
        }

        void TearDown() override{
            scene.getSystem<RenderSystem>()->setDrawMode(ViewDrawMode::SHADED);
            scene.getSystem<RenderSystem>()->setValidateAlbedoRange(30.0f / 255.0f, 240.0f / 255.0f);
            Engine::removeScene(&scene);
        }

        RenderSystem& render(){
            return *scene.getSystem<RenderSystem>();
        }

        // loaded, and no view variant still being made
        bool settle(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){
                const auto system = current->getSystem<RenderSystem>();
                return system->isAllLoaded() && !system->isViewVariantPending();
            });
        }

        // the target's pixel at a share of its width and height (rows top first)
        McvPixel pixelAt(float x, float y){
            GpuEnvironment::drawFrames(2);
            Framebuffer& target = GpuEnvironment::target();
            const int width = (int)target.getWidth();
            const int height = (int)target.getHeight();
            std::vector<uint8_t> rgba;
            McvPixel pixel;
            EXPECT_TRUE(readTexture(target.getRender().getColorTexture(), width, height, rgba));
            const int px = std::min(width - 1, (int)(x * (float)width));
            const int py = std::min(height - 1, (int)(y * (float)height));
            const size_t at = ((size_t)py * (size_t)width + (size_t)px) * 4;
            if (rgba.size() >= at + 4){
                pixel.r = rgba[at];
                pixel.g = rgba[at + 1];
                pixel.b = rgba[at + 2];
            }
            return pixel;
        }

        McvPixel centre(){
            return pixelAt(0.5f, 0.5f);
        }

        void expectGolden(const std::string& name){
            const CompareResult result = compareTargetWithGolden(name, mcvExactOnGolden());
            std::printf("[gpu] %s on %s: largest difference %d, %zu pixels over the threshold, mean %.4f\n",
                        name.c_str(), HeadlessContext::getBackendName(), result.maxDiff, result.badPixels, result.meanDiff);
            EXPECT_TRUE(result.passed) << result.message;
        }
    };

TEST_F(MaterialChannelViewGpu, EachModeDrawsItsChannel){
    JASPER_REQUIRE_GPU();
    Primitive ground(&scene);
    ground.createPlane(40.0f, 40.0f);
    Material material;
    material.baseColorFactor = Vector4(0.2f, 0.5f, 0.8f, 1.0f);
    material.metallicFactor = 0.75f;
    material.roughnessFactor = 0.25f;
    material.emissiveFactor = Vector3(0.5f, 0.25f, 0.0f);
    ground.setMaterial(material);
    // beside it, for the goldens: a textured metal sphere and a rough red box
    Primitive sphere(&scene);
    sphere.createSphere(1.0f);
    sphere.setPosition(-2.6f, 1.0f, -0.5f);
    Material metal;
    metal.baseColorTexture = mcvFlatTexture("mcv-sphere", 16, {200, 180, 120, 255});
    metal.metallicFactor = 1.0f;
    metal.roughnessFactor = 0.4f;
    sphere.setMaterial(metal);
    Primitive box(&scene);
    box.createBox(1.2f, 1.2f, 1.2f);
    box.setPosition(2.6f, 0.6f, -0.5f);
    Material red;
    red.baseColorFactor = Vector4(0.6f, 0.05f, 0.04f, 1.0f);
    red.metallicFactor = 0.0f;
    red.roughnessFactor = 0.9f;
    box.setMaterial(red);

    ASSERT_TRUE(settle()) << "the scene never finished loading";
    const McvPixel shaded = centre();

    for (const McvMode& mode : mcvModes){
        SCOPED_TRACE(mode.key);
        render().setDrawMode(mode.mode);
        ASSERT_TRUE(settle()) << "the view variants never finished";
        expectGolden(std::string("material_view_") + mode.key);
        const McvPixel pixel = centre();
        std::printf("[gpu] material view %s: the plane's centre %s (shaded %s)\n", mode.key, mcvText(pixel).c_str(), mcvText(shaded).c_str());
        switch (mode.mode){
            case ViewDrawMode::UNLIT:
                // base colour plus emission, (0.7, 0.75, 0.8) linear
                EXPECT_TRUE(mcvNear(pixel, 217, 224, 230, 3)) << mcvText(pixel);
                break;
            case ViewDrawMode::ALBEDO:
                EXPECT_TRUE(mcvNear(pixel, 123, 186, 230, 3)) << mcvText(pixel);
                break;
            case ViewDrawMode::NORMALS:
                EXPECT_TRUE(mcvNear(pixel, 128, 255, 128, 2)) << "a +Y face: " << mcvText(pixel);
                break;
            case ViewDrawMode::ROUGHNESS:
                EXPECT_TRUE(mcvNear(pixel, 64, 64, 64, 2)) << mcvText(pixel);
                break;
            case ViewDrawMode::METALLIC:
                EXPECT_TRUE(mcvNear(pixel, 191, 191, 191, 2)) << mcvText(pixel);
                break;
            case ViewDrawMode::AMBIENT_OCCLUSION:
                EXPECT_TRUE(mcvNear(pixel, 255, 255, 255, 2)) << "no occlusion map: " << mcvText(pixel);
                break;
            case ViewDrawMode::EMISSION:
                EXPECT_TRUE(mcvNear(pixel, 186, 136, 0, 3)) << mcvText(pixel);
                break;
            case ViewDrawMode::MIPMAPS:
                EXPECT_TRUE(mcvNear(pixel, 128, 128, 128, 2)) << "untextured: " << mcvText(pixel);
                break;
            default:
                EXPECT_TRUE(mcvNear(pixel, 31, 31, 31, 2)) << "a metal: " << mcvText(pixel);
                break;
        }
        EXPECT_FALSE(mcvNear(pixel, shaded.r, shaded.g, shaded.b, 1)) << "the mode draws something else than Shaded";
    }
    EXPECT_TRUE(render().getMaterialChannelStandIns().empty()) << "every shader here is the built-in Lit";

    // leaving the modes lets their variants go, and the scene draws shaded again
    render().setDrawMode(ViewDrawMode::SHADED);
    ASSERT_TRUE(settle());
    GpuEnvironment::drawFrames(6);
    EXPECT_FALSE(render().isViewVariantPending());
    EXPECT_TRUE(mcvNear(centre(), shaded.r, shaded.g, shaded.b, 1));
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(MaterialChannelViewGpu, ValidateAlbedoMarksTheRange){
    JASPER_REQUIRE_GPU();
    Primitive ground(&scene);
    ground.createPlane(40.0f, 40.0f);
    auto albedo = [&](int srgb){
        Material material;
        material.baseColorFactor = Vector4(mcvLinear(srgb), mcvLinear(srgb), mcvLinear(srgb), 1.0f);
        material.metallicFactor = 0.0f;
        ground.setMaterial(material);
    };
    render().setDrawMode(ViewDrawMode::VALIDATE_ALBEDO);

    albedo(10);
    ASSERT_TRUE(settle()) << "the scene never finished loading";
    McvPixel pixel = centre();
    EXPECT_TRUE(mcvNear(pixel, 230, 26, 26, 2)) << "below 30/255: red " << mcvText(pixel);

    albedo(250);
    ASSERT_TRUE(settle());
    pixel = centre();
    EXPECT_TRUE(mcvNear(pixel, 26, 77, 255, 2)) << "above 240/255: blue " << mcvText(pixel);

    albedo(128);
    ASSERT_TRUE(settle());
    pixel = centre();
    EXPECT_TRUE(mcvNear(pixel, 128, 128, 128, 2)) << "inside: its luminance " << mcvText(pixel);

    // a new range is read at the draw: the next frame shows it, no variant is made for it
    render().setValidateAlbedoRange(0.6f, 0.95f);
    pixel = centre();
    EXPECT_FALSE(render().isViewVariantPending());
    EXPECT_TRUE(mcvNear(pixel, 230, 26, 26, 2)) << "below 0.6 now: red " << mcvText(pixel);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(MaterialChannelViewGpu, MipmapsBlueNearRedFar){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 0.0f, 1.5f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    // a 2 m wall 1.5 m away with a 4 x 4 texture: a texel spans a hundred pixels
    Primitive nearWall(&scene);
    nearWall.createWall(2.0f, 2.0f);
    Material small;
    small.baseColorTexture = mcvFlatTexture("mcv-small", 4, {128, 128, 128, 255});
    small.metallicFactor = 0.0f;
    nearWall.setMaterial(small);
    render().setDrawMode(ViewDrawMode::MIPMAPS);
    ASSERT_TRUE(settle()) << "the scene never finished loading";
    McvPixel pixel = centre();
    EXPECT_GT(pixel.b, pixel.r + 60) << "magnified: blue " << mcvText(pixel);

    // a 400 m wall 300 m away, a 1024 x 1024 texture ten times across: some sixteen texels a pixel
    nearWall.setEnabled(false);
    Primitive farWall(&scene);
    farWall.createWall(400.0f, 400.0f, 10);
    farWall.setPosition(0.0f, 0.0f, -300.0f);
    Material large;
    large.baseColorTexture = mcvFlatTexture("mcv-large", 1024, {128, 128, 128, 255});
    large.metallicFactor = 0.0f;
    farWall.setMaterial(large);
    ASSERT_TRUE(settle());
    pixel = centre();
    EXPECT_GT(pixel.r, pixel.b + 60) << "minified: red " << mcvText(pixel);

    // an unlit wall without a texture (its base texture the 1x1 stand-in) close up: neutral grey,
    // not "could be larger"
    farWall.setEnabled(false);
    Primitive unlitWall(&scene);
    unlitWall.createWall(2.0f, 2.0f);
    unlitWall.setColor(0.5f, 0.5f, 0.5f);
    unlitWall.setReceiveLights(false);
    ASSERT_TRUE(settle());
    pixel = centre();
    EXPECT_LT(std::abs(pixel.r - pixel.b), 12) << "untextured unlit: grey " << mcvText(pixel);
    EXPECT_NEAR(pixel.g, 128, 20) << "untextured unlit: mid grey " << mcvText(pixel);
    EXPECT_NO_ENGINE_ERRORS();
}

// R26, R27: a Terrain (drawn by the Lit path) shows its own values: its colour as Albedo, its flat
// surface's normal straight up; Mipmaps judges a base colour texture, which a terrain's layers are
// not, so it draws the untextured mid grey
TEST_F(MaterialChannelViewGpu, TerrainShowsItsValues){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 8.0f, 0.01f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    std::vector<uint8_t> heights((size_t)65 * 65, 0);
    Terrain terrain(&scene);
    terrain.setSize(64.0f);
    terrain.setMaxHeight(1.0f);
    terrain.setColor(0.4f, 0.5f, 0.3f);
    TerrainComponent& component = scene.getComponent<TerrainComponent>(terrain.getEntity());
    component.heightMap.setData("mcv-terrain-height", TextureData(65, 65, (unsigned int)heights.size(), ColorFormat::RED, 1, heights.data()));
    component.heightMap.setReleaseDataAfterLoad(false);
    component.needUpdateTexture = true;
    component.needUpdateTerrain = true;

    render().setDrawMode(ViewDrawMode::ALBEDO);
    ASSERT_TRUE(settle()) << "the terrain never finished loading";
    McvPixel albedo = centre();
    // 0.4, 0.5, 0.3 linear in display values: about 170, 188, 149
    EXPECT_GT(albedo.g, albedo.b + 15) << "the terrain's colour " << mcvText(albedo);
    EXPECT_GT(albedo.r, albedo.b + 5) << "the terrain's colour " << mcvText(albedo);

    render().setDrawMode(ViewDrawMode::NORMALS);
    ASSERT_TRUE(settle());
    McvPixel normal = centre();
    EXPECT_NEAR(normal.g, 255, 12) << "up: " << mcvText(normal);
    EXPECT_NEAR(normal.r, 128, 12) << "up: " << mcvText(normal);
    EXPECT_NEAR(normal.b, 128, 12) << "up: " << mcvText(normal);

    render().setDrawMode(ViewDrawMode::MIPMAPS);
    ASSERT_TRUE(settle());
    McvPixel mip = centre();
    EXPECT_LT(std::abs(mip.r - mip.b), 12) << "a terrain's layers are not judged: grey " << mcvText(mip);
    render().setDrawMode(ViewDrawMode::SHADED);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(MaterialChannelViewGpu, AShaderWithoutTheHookDrawsSlate){
    JASPER_REQUIRE_GPU();
    Primitive ground(&scene);
    ground.createPlane(40.0f, 40.0f);
    Material material;
    material.shader = "library:unlit";
    material.baseColorFactor = Vector4(0.9f, 0.2f, 0.1f, 1.0f);
    ground.setMaterial(material);
    render().setDrawMode(ViewDrawMode::ALBEDO);
    ASSERT_TRUE(settle()) << "the scene never finished loading";
    EXPECT_NE(scene.getComponent<MeshComponent>(ground.getEntity()).submeshes[0].customShaderId, 0u);
    const McvPixel pixel = centre();
    // slate, (0.25, 0.28, 0.33) as display values
    EXPECT_TRUE(mcvNear(pixel, 64, 71, 84, 2)) << "the stand-in: " << mcvText(pixel);
    const std::vector<std::string> standIns = render().getMaterialChannelStandIns();
    ASSERT_EQ(standIns.size(), 1u);
    EXPECT_EQ(standIns[0].rfind("library:unlit", 0), 0u) << standIns[0];
    EXPECT_NO_ENGINE_ERRORS();
}

} // namespace material_channel_view_gpu_test

}  // namespace MaterialChannelViewGpuTest_cpp
