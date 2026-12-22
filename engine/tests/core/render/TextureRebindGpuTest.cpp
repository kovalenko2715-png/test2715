// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// An image whose pixels are replaced after it was bound is bound again by whatever holds it
// (TexturePool::getRebindEpoch, Texture::isRenderOutdated; meshes: TextureLateBindGpuTest): a UI
// image, Points, a sky (its drawing and the lighting made of it), a terrain's height and blend
// maps. Each case draws what holds a file from the start with the pixels it must end up with (the
// reference), then what holds a file of other pixels, and takes the new pixels of that file as the
// hot reload does (reload::reloadTextures). What holds it must end up as the reference. The rest of
// a progressive load (a cooked file's levels past its tail, read after the tail was bound) is the
// same replacement, through a real cooked load, and it counts as loading until it is adopted
// (#1001). glcore and Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "io/FileData.h"
#include "jobs/JobSystem.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Points.h"
#include "object/Primitive.h"
#include "object/Terrain.h"
#include "object/environment/ReflectionProbe.h"
#include "object/environment/Skybox.h"
#include "object/ui/Image.h"
#include "pool/ShaderPool.h"
#include "pool/TextureDataPool.h"
#include "pool/TexturePool.h"
#include "render/SystemRender.h"
#include "render/TextureRender.h"
#include "subsystem/RenderSystem.h"
#include "texture/CookedTextures.h"
#include "texture/Ktx2.h"
#include "texture/Material.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TempDir.h"
#include "TextureLoadTestAccess.h"
#include "support/AsyncReceipts.h"

#include "stb_image_write.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace TextureRebindGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    struct TextureRebindRgba { uint8_t r, g, b, a; };
    constexpr TextureRebindRgba RED{230, 40, 30, 255};
    constexpr TextureRebindRgba BLUE{30, 60, 230, 255};
    constexpr TextureRebindRgba GREY_BRIGHT{240, 240, 240, 255};
    constexpr TextureRebindRgba GREY_DARK{40, 40, 40, 255};
    constexpr TextureRebindRgba WHITE{255, 255, 255, 255};
    constexpr TextureRebindRgba BLACK{0, 0, 0, 255};

    std::vector<uint8_t> readTextureRebindTarget(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        return rgba;
    }

    // mean over the pixels of the largest channel difference (0..255)
    double rebindMeanDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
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

    void writeColorPng(const std::string& path, TextureRebindRgba color){
        std::vector<uint8_t> pixels(16 * 16 * 4);
        for (size_t i = 0; i < pixels.size(); i += 4){
            pixels[i] = color.r;
            pixels[i + 1] = color.g;
            pixels[i + 2] = color.b;
            pixels[i + 3] = color.a;
        }
        ASSERT_TRUE(stbi_write_png(path.c_str(), 16, 16, 4, pixels.data(), 16 * 4)) << path;
    }

    // the file's new pixels as the hot reload takes them (reload::reloadTextures): decoded, in the
    // pool, the GPU texture stale; false when nothing loaded reads the file
    bool reloadFile(const std::string& path, TextureRebindRgba color){
        writeColorPng(path, color);
        bool found = false;
        for (const std::string& id : TextureDataPool::findIdsUsingFile(FileData::getSystemPath(path))){
            TextureSource source;
            if (!TextureDataPool::getSource(id, source))
                continue;
            TextureDataPool::replace(id, TextureDataPool::shareDecoded(TextureDataPool::decode(id, source)));
            TexturePool::invalidate(id);
            found = true;
        }
        return found;
    }

    // a scene with a perspective camera looking at the origin from above and in front, set as the
    // engine's scene while it lives
    struct Stage {
        Scene scene;
        Camera camera{&scene};

        Stage(){
            scene.setBackgroundColor(0.1f, 0.1f, 0.12f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 2.2f, 2.6f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        ~Stage(){
            Engine::removeScene(&scene);
        }
    };

    // what a case keeps alive while it draws
    using Keep = std::vector<std::shared_ptr<void>>;

    class TextureRebindGpu : public ::testing::Test {
    protected:
        TempDir dir;
        Scene* scene = nullptr;

        std::string png(const std::string& name, TextureRebindRgba color){
            const std::string path = dir.file(name + ".png").generic_string();
            writeColorPng(path, color);
            return path;
        }

        bool settled(){
            Scene* current = scene;
            const bool loaded = GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded() && TextureDataPool::getLoadingCount() == 0;
            }, 600);
            GpuEnvironment::drawFrames(3);
            return loaded;
        }

        // the reference with the final pixels from the start; then the holder of a file of other
        // pixels, its file reloaded after it was drawn
        void expectRebinds(const char* what, TextureRebindRgba first, TextureRebindRgba final, const std::function<void(Stage&, const std::string& path, TextureRebindRgba color, Keep& keep)>& make,
                           const std::function<void(Scene&)>& atTheEnd = nullptr){
            std::vector<uint8_t> reference;
            {
                Stage stage;
                scene = &stage.scene;
                Keep keep;
                make(stage, dir.file(std::string(what) + "-final.png").generic_string(), final, keep);
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_TRUE(settled()) << what << ": the reference never finished loading";
                reference = readTextureRebindTarget();
            }

            Stage stage;
            scene = &stage.scene;
            Keep keep;
            const std::string path = dir.file(std::string(what) + "-first.png").generic_string();
            make(stage, path, first, keep);
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(settled()) << what << ": the first image never finished loading";
            const std::vector<uint8_t> before = readTextureRebindTarget();
            ASSERT_GT(rebindMeanDifference(before, reference), 1.0) << what << ": the two images draw alike (the case shows nothing)";

            ASSERT_TRUE(reloadFile(path, final)) << what << ": nothing loaded reads " << path;
            ASSERT_TRUE(settled()) << what << ": the new image never finished loading";
            const std::vector<uint8_t> after = readTextureRebindTarget();
            EXPECT_LT(rebindMeanDifference(after, reference), 1.0) << what << ": it still draws the old image (mean difference to the old one "
                                                             << rebindMeanDifference(after, before) << ")";
            if (atTheEnd)
                atTheEnd(stage.scene);
            EXPECT_NO_ENGINE_ERRORS();
        }
    };

}

TEST_F(TextureRebindGpu, AUiImageBindsANewImage){
    JASPER_REQUIRE_GPU();
    expectRebinds("ui", RED, BLUE, [](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        stage.camera.setType(CameraType::CAMERA_UI);
        stage.camera.setPosition(0.0f, 0.0f, 1.0f);
        auto image = std::make_shared<Image>(&stage.scene);
        image->setTexture(path);
        image->setAnchorPreset(AnchorPreset::CENTER);
        image->setSize(256, 256);
        keep.push_back(image);
    });
}

TEST_F(TextureRebindGpu, PointsBindANewImage){
    JASPER_REQUIRE_GPU();
    expectRebinds("points", RED, BLUE, [](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        auto points = std::make_shared<Points>(&stage.scene);
        points->setTexture(path);
        points->addPoint(Vector3(0.0f, 0.0f, 0.0f), Vector4(1.0f, 1.0f, 1.0f, 1.0f), 200.0f);
        keep.push_back(points);
    });
}

TEST_F(TextureRebindGpu, ASkyBindsANewImage){
    JASPER_REQUIRE_GPU();
    expectRebinds("sky", RED, BLUE, [](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        auto sky = std::make_shared<Skybox>(&stage.scene);
        sky->setTextures(path, path, path, path, path, path);
        keep.push_back(sky);
    });
}

// The sky lights what is under it: a surface takes the new image's lighting too
TEST_F(TextureRebindGpu, ASkysLightingTakesANewImage){
    JASPER_REQUIRE_GPU();
    Entity surface = NULL_ENTITY;
    expectRebinds("sky-lighting", GREY_DARK, GREY_BRIGHT, [&surface](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        auto sky = std::make_shared<Skybox>(&stage.scene);
        sky->setTextures(path, path, path, path, path, path);
        keep.push_back(sky);
        auto plane = std::make_shared<Primitive>(&stage.scene);
        plane->createPlane(3.0f, 3.0f);
        Material material;
        material.baseColorFactor = Vector4(0.9f, 0.9f, 0.9f, 1.0f);
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 0.8f;
        plane->setMaterial(material);
        stage.scene.getComponent<MeshComponent>(plane->getEntity()).receiveIBL = true;
        surface = plane->getEntity();
        keep.push_back(plane);
    }, [&surface](Scene& scene){
        // (ShaderPool::getMeshProperties: 'Ibl')
        EXPECT_NE(scene.getComponent<MeshComponent>(surface).submeshes[0].shaderProperties & (1u << 19), 0u) << "the sky does not light the surface: the case shows nothing";
    });
}

// A cook of six files swapped in (TextureCookQueue::collectSwaps): the same image, the GPU's format,
// nothing the CPU reads. The sky draws it; the maps made of its source keep lighting the surface.
TEST_F(TextureRebindGpu, ASkysLightingStaysWhenACookComesInThatTheCpuCannotRead){
    JASPER_REQUIRE_GPU();
    const std::string path = dir.file("sky-cook.png").generic_string();
    writeColorPng(path, GREY_BRIGHT);
    Stage stage;
    scene = &stage.scene;
    Skybox sky(&stage.scene);
    sky.setTextures(path, path, path, path, path, path);
    Primitive plane(&stage.scene);
    plane.createPlane(3.0f, 3.0f);
    Material material;
    material.baseColorFactor = Vector4(0.9f, 0.9f, 0.9f, 1.0f);
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.8f;
    plane.setMaterial(material);
    stage.scene.getComponent<MeshComponent>(plane.getEntity()).receiveIBL = true;
    ASSERT_TRUE(settled());
    const std::vector<uint8_t> before = readTextureRebindTarget();

    // the same pixels as a cook's: BC1 blocks of the one colour, nothing plain to read
    if (!SystemRender::getTextureFormatSupport()(GpuTextureFormat::BC1))
        GTEST_SKIP() << "the device samples no BC1";
    std::vector<std::string> ids = TextureDataPool::findIdsUsingFile(FileData::getSystemPath(path));
    ASSERT_FALSE(ids.empty());
    const uint16_t grey565 = (uint16_t)(((GREY_BRIGHT.r >> 3) << 11) | ((GREY_BRIGHT.g >> 2) << 5) | (GREY_BRIGHT.b >> 3));
    std::vector<uint8_t> blocks(4 * 4 * 8, 0);
    for (size_t b = 0; b < blocks.size(); b += 8){
        blocks[b] = blocks[b + 2] = (uint8_t)(grey565 & 0xFF);
        blocks[b + 1] = blocks[b + 3] = (uint8_t)(grey565 >> 8);
    }
    auto faces = std::make_shared<std::array<TextureData, 6>>();
    for (int f = 0; f < 6; f++)
        faces->at(f).setLevels(GpuTextureFormat::BC1, true, 1, 16, 16, {blocks});
    TextureDataPool::replace(ids[0], faces);
    TexturePool::invalidate(ids[0]);
    ASSERT_TRUE(settled());
    // (the sky's own pixels are BC1's rounding of the colour: the surface's are what is compared, its middle)
    const std::vector<uint8_t> after = readTextureRebindTarget();
    const int width = (int)GpuEnvironment::target().getWidth();
    const int height = (int)GpuEnvironment::target().getHeight();
    double surface = 0.0;
    for (int y = height / 2 - 8; y < height / 2 + 8; y++){
        for (int x = width / 2 - 8; x < width / 2 + 8; x++)
            surface += std::abs((int)after[(size_t)(y * width + x) * 4] - (int)before[(size_t)(y * width + x) * 4]);
    }
    EXPECT_LT(surface / (16.0 * 16.0), 1.0) << "the surface lost its lighting with the cook";
    EXPECT_NE(stage.scene.getComponent<MeshComponent>(plane.getEntity()).submeshes[0].shaderProperties & (1u << 19), 0u) << "the sky does not light the surface anymore";
    EXPECT_NO_ENGINE_ERRORS();
}

// #995: a cook of new pixels swapped in, in the GPU's format with the CPU copy a six-file cube's
// faces carry: the sky's lighting is made again of the copy, so the surface ends as it is drawn
// with those pixels from the start (the lit surface, not the sky's own BC1-rounded pixels)
TEST_F(TextureRebindGpu, ASkysLightingTakesTheCopyOfACookOfNewPixels){
    JASPER_REQUIRE_GPU();
    if (!SystemRender::getTextureFormatSupport()(GpuTextureFormat::BC1))
        GTEST_SKIP() << "the device samples no BC1";
    auto makeStage = [](Stage& stage, const std::string& path, std::shared_ptr<Skybox>& sky, std::shared_ptr<Primitive>& plane){
        sky = std::make_shared<Skybox>(&stage.scene);
        sky->setTextures(path, path, path, path, path, path);
        plane = std::make_shared<Primitive>(&stage.scene);
        plane->createPlane(3.0f, 3.0f);
        Material material;
        material.baseColorFactor = Vector4(0.9f, 0.9f, 0.9f, 1.0f);
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 0.8f;
        plane->setMaterial(material);
        stage.scene.getComponent<MeshComponent>(plane->getEntity()).receiveIBL = true;
    };
    auto surfaceOf = [](const std::vector<uint8_t>& rgba){
        const int width = (int)GpuEnvironment::target().getWidth();
        const int height = (int)GpuEnvironment::target().getHeight();
        std::vector<uint8_t> middle;
        if (width < 16 || height < 16 || rgba.size() != (size_t)width * height * 4){
            ADD_FAILURE() << "no complete image to sample the lit surface";
            return middle;
        }
        for (int y = height / 2 - 8; y < height / 2 + 8; y++)
            middle.insert(middle.end(), rgba.begin() + (std::ptrdiff_t)(y * width + width / 2 - 8) * 4,
                          rgba.begin() + (std::ptrdiff_t)(y * width + width / 2 + 8) * 4);
        return middle;
    };
    std::vector<uint8_t> reference;
    {
        Stage stage;
        scene = &stage.scene;
        std::shared_ptr<Skybox> sky;
        std::shared_ptr<Primitive> plane;
        makeStage(stage, png("sky-copy-final", GREY_BRIGHT), sky, plane);
        ASSERT_TRUE(settled());
        reference = surfaceOf(readTextureRebindTarget());
    }
    Stage stage;
    scene = &stage.scene;
    const std::string path = png("sky-copy-first", GREY_DARK);
    std::shared_ptr<Skybox> sky;
    std::shared_ptr<Primitive> plane;
    makeStage(stage, path, sky, plane);
    ASSERT_TRUE(settled());
    const std::vector<uint8_t> before = surfaceOf(readTextureRebindTarget());
    ASSERT_GT(rebindMeanDifference(before, reference), 1.0) << "the two images light the surface alike (the case shows nothing)";

    // the cook: BC1 blocks of the bright grey (nothing plain to read) and the bright RGBA8 copy
    std::vector<std::string> ids = TextureDataPool::findIdsUsingFile(FileData::getSystemPath(path));
    ASSERT_FALSE(ids.empty());
    const uint16_t grey565 = (uint16_t)(((GREY_BRIGHT.r >> 3) << 11) | ((GREY_BRIGHT.g >> 2) << 5) | (GREY_BRIGHT.b >> 3));
    std::vector<uint8_t> blocks(4 * 4 * 8, 0);
    for (size_t b = 0; b < blocks.size(); b += 8){
        blocks[b] = blocks[b + 2] = (uint8_t)(grey565 & 0xFF);
        blocks[b + 1] = blocks[b + 3] = (uint8_t)(grey565 >> 8);
    }
    std::vector<uint8_t> bright(16 * 16 * 4);
    for (size_t i = 0; i < bright.size(); i += 4){
        bright[i] = GREY_BRIGHT.r;
        bright[i + 1] = GREY_BRIGHT.g;
        bright[i + 2] = GREY_BRIGHT.b;
        bright[i + 3] = 255;
    }
    auto copy = std::make_shared<std::array<TextureData, 6>>();
    for (int f = 0; f < 6; f++)
        copy->at(f).setLevels(GpuTextureFormat::RGBA8, true, 1, 16, 16, {bright});
    auto faces = std::make_shared<std::array<TextureData, 6>>();
    for (int f = 0; f < 6; f++)
        faces->at(f).setLevels(GpuTextureFormat::BC1, true, 1, 16, 16, {blocks});
    faces->at(0).setCpuCopy(copy);
    TextureDataPool::replace(ids[0], faces);
    TexturePool::invalidate(ids[0]);
    ASSERT_TRUE(settled());
    const std::vector<uint8_t> after = surfaceOf(readTextureRebindTarget());
    EXPECT_LT(rebindMeanDifference(after, reference), 1.0) << "the surface is not lit by the new pixels (mean difference to the old lighting "
                                                     << rebindMeanDifference(after, before) << ")";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {
    // a static reflection probe of six files of one image around a plane it lights, nothing else lighting it
    std::shared_ptr<ReflectionProbe> makeProbe(Stage& stage, const std::string& path){
        auto probe = std::make_shared<ReflectionProbe>(&stage.scene);
        probe->setMode(ReflectionProbeMode::STATIC);
        probe->setBoxSize(20.0f, 20.0f, 20.0f);
        probe->setTextures(path, path, path, path, path, path);
        return probe;
    }

    std::shared_ptr<Primitive> makeProbeSurface(Stage& stage, Entity* entity = nullptr){
        auto plane = std::make_shared<Primitive>(&stage.scene);
        plane->createPlane(3.0f, 3.0f);
        Material material;
        material.baseColorFactor = Vector4(0.9f, 0.9f, 0.9f, 1.0f);
        material.metallicFactor = 1.0f;
        material.roughnessFactor = 0.3f;
        plane->setMaterial(material);
        stage.scene.getComponent<MeshComponent>(plane->getEntity()).receiveIBL = true;
        if (entity)
            *entity = plane->getEntity();
        return plane;
    }

    // the same image as a cook's (TextureCookQueue::collectSwaps): BC1 blocks of the one colour, nothing plain to read
    void swapInACookOf(const std::string& path, TextureRebindRgba color){
        std::vector<std::string> ids = TextureDataPool::findIdsUsingFile(FileData::getSystemPath(path));
        ASSERT_FALSE(ids.empty());
        const uint16_t color565 = (uint16_t)(((color.r >> 3) << 11) | ((color.g >> 2) << 5) | (color.b >> 3));
        std::vector<uint8_t> blocks(4 * 4 * 8, 0);
        for (size_t b = 0; b < blocks.size(); b += 8){
            blocks[b] = blocks[b + 2] = (uint8_t)(color565 & 0xFF);
            blocks[b + 1] = blocks[b + 3] = (uint8_t)(color565 >> 8);
        }
        auto faces = std::make_shared<std::array<TextureData, 6>>();
        for (int f = 0; f < 6; f++)
            faces->at(f).setLevels(GpuTextureFormat::BC1, true, 1, 16, 16, {blocks});
        TextureDataPool::replace(ids[0], faces);
        TexturePool::invalidate(ids[0]);
    }
}

// A probe's maps are its image's as a sky's are (ASkysLightingTakesANewImage): nothing but its maps
// draws of the image, so no GPU texture of it goes stale to tell anything
TEST_F(TextureRebindGpu, AReflectionProbesLightingTakesANewImage){
    JASPER_REQUIRE_GPU();
    Entity surface = NULL_ENTITY;
    expectRebinds("probe-lighting", GREY_DARK, GREY_BRIGHT, [&surface](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        keep.push_back(makeProbe(stage, path));
        keep.push_back(makeProbeSurface(stage, &surface));
    }, [&surface](Scene& scene){
        // (ShaderPool::getMeshProperties: 'Ibl')
        EXPECT_NE(scene.getComponent<MeshComponent>(surface).submeshes[0].shaderProperties & (1u << 19), 0u) << "the probe does not light the surface: the case shows nothing";
    });
}

// Two probes of one image: the maps of the old pixels go with their last holder, the new ones are shared
TEST_F(TextureRebindGpu, TwoReflectionProbesOfAnImageBothTakeItsNewPixels){
    JASPER_REQUIRE_GPU();
    expectRebinds("probe-shared", GREY_DARK, GREY_BRIGHT, [](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        // (the one the surface takes, the nearer of the two, is made after the other)
        auto far = makeProbe(stage, path);
        far->setPosition(0.0f, 0.0f, 3.0f);
        keep.push_back(far);
        keep.push_back(makeProbe(stage, path));
        keep.push_back(makeProbeSurface(stage));
    });
}

// A probe that names no new image keeps what it made: no scene change makes its environment maps
// again (they are the costly part of a load)
TEST_F(TextureRebindGpu, AReflectionProbeKeepsItsMapsWhenAnotherImageTakesNewPixels){
    JASPER_REQUIRE_GPU();
    Stage stage;
    scene = &stage.scene;
    const std::string path = png("probe-kept", GREY_BRIGHT);
    const std::string other = png("probe-kept-other", RED);
    auto probe = makeProbe(stage, path);
    auto surface = makeProbeSurface(stage);
    Primitive unrelated(&stage.scene);
    unrelated.createPlane(0.2f, 0.2f);
    unrelated.setPosition(0.0f, -5.0f, 0.0f);
    Material material;
    material.baseColorTexture = Texture(other);
    unrelated.setMaterial(material);
    ASSERT_TRUE(settled());
    const std::string prefilteredId = stage.scene.getComponent<ReflectionProbeComponent>(probe->getEntity()).texture.getId() + "|probe|prefiltered";
    const std::shared_ptr<TextureRender> before = TexturePool::get(prefilteredId);
    ASSERT_TRUE(before && before->isCreated()) << prefilteredId;

    ASSERT_TRUE(reloadFile(other, BLUE));
    ASSERT_TRUE(settled());
    EXPECT_EQ(TexturePool::get(prefilteredId), before) << "another image's new pixels made the probe's maps again";
    EXPECT_NO_ENGINE_ERRORS();
}

// A cook of six files swapped in, as for a sky: the same image, nothing the CPU reads; the maps made
// of its source keep lighting the surface
TEST_F(TextureRebindGpu, AReflectionProbesLightingStaysWhenACookComesInThatTheCpuCannotRead){
    JASPER_REQUIRE_GPU();
    if (!SystemRender::getTextureFormatSupport()(GpuTextureFormat::BC1))
        GTEST_SKIP() << "the device samples no BC1";
    const std::string path = png("probe-cook", GREY_BRIGHT);
    Stage stage;
    scene = &stage.scene;
    auto probe = makeProbe(stage, path);
    Entity surface = NULL_ENTITY;
    auto plane = makeProbeSurface(stage, &surface);
    ASSERT_TRUE(settled());
    const std::vector<uint8_t> before = readTextureRebindTarget();

    swapInACookOf(path, GREY_BRIGHT);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(settled());
    EXPECT_LT(rebindMeanDifference(readTextureRebindTarget(), before), 1.0) << "the surface lost its lighting with the cook";
    EXPECT_NE(stage.scene.getComponent<MeshComponent>(surface).submeshes[0].shaderProperties & (1u << 19), 0u) << "the probe does not light the surface anymore";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {
    // a terrain under the camera: its first layer red, its second blue, weighted by its blend map
    std::shared_ptr<Terrain> textureRebindMakeTerrain(Stage& stage, const std::string& heightMap, const std::string& blendMap, const std::string& red, const std::string& blue){
        auto terrain = std::make_shared<Terrain>(&stage.scene);
        terrain->setSize(4.0f);
        terrain->setMaxHeight(1.5f);
        terrain->setHeightMap(heightMap);
        terrain->setBlendMap(blendMap);
        terrain->setTextureLayer(0, red);
        terrain->setTextureLayer(1, blue);
        return terrain;
    }
}

TEST_F(TextureRebindGpu, ATerrainsHeightMapBindsANewImage){
    JASPER_REQUIRE_GPU();
    const std::string blendMap = png("terrain-height-blend", TextureRebindRgba{255, 0, 0, 255});
    const std::string red = png("terrain-height-red", RED);
    const std::string blue = png("terrain-height-blue", BLUE);
    expectRebinds("terrain-height", BLACK, WHITE, [&](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        keep.push_back(textureRebindMakeTerrain(stage, path, blendMap, red, blue));
    });
}

TEST_F(TextureRebindGpu, ATerrainsBlendMapBindsANewImage){
    JASPER_REQUIRE_GPU();
    const std::string heightMap = png("terrain-blend-height", BLACK);
    const std::string red = png("terrain-blend-red", RED);
    const std::string blue = png("terrain-blend-blue", BLUE);
    expectRebinds("terrain-blend", TextureRebindRgba{255, 0, 0, 255}, TextureRebindRgba{0, 255, 0, 255}, [&](Stage& stage, const std::string& path, TextureRebindRgba color, Keep& keep){
        writeColorPng(path, color);
        keep.push_back(textureRebindMakeTerrain(stage, heightMap, path, red, blue));
    });
}

// A layer's image is read from its file into the terrain's array: the editor's file pick-up asks for
// the array again (reload::reloadTextures; the file's watcher and the broken file: test_hot_reload.py)
TEST_F(TextureRebindGpu, ATerrainsLayerImageBindsANewImage){
    JASPER_REQUIRE_GPU();
    const std::string heightMap = png("terrain-layer-height", BLACK);
    const std::string blendMap = png("terrain-layer-blend", TextureRebindRgba{255, 0, 0, 255});
    const std::string blue = png("terrain-layer-blue", BLUE);
    const auto draw = [&](const std::string& layer, const std::function<void(Scene&, Entity)>& then){
        Stage stage;
        scene = &stage.scene;
        auto terrain = textureRebindMakeTerrain(stage, heightMap, blendMap, layer, blue);
        EXPECT_TRUE(settled());
        if (then){
            then(stage.scene, terrain->getEntity());
            EXPECT_TRUE(settled());
        }
        return readTextureRebindTarget();
    };
    const std::string finalImage = png("terrain-layer-final", BLUE);
    const std::vector<uint8_t> reference = draw(finalImage, nullptr);

    const std::string layer = png("terrain-layer-first", RED);
    std::vector<uint8_t> before;
    const std::vector<uint8_t> after = draw(layer, [&](Scene& stageScene, Entity entity){
        before = readTextureRebindTarget();
        ASSERT_GT(rebindMeanDifference(before, reference), 1.0) << "the two images draw alike (the case shows nothing)";
        writeColorPng(layer, BLUE);
        stageScene.getSystem<RenderSystem>()->invalidateTerrainDetailArray(entity);
    });
    EXPECT_LT(rebindMeanDifference(after, reference), 1.0) << "it still draws the old image (mean difference to the old one " << rebindMeanDifference(after, before) << ")";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {
    // a cook of `size` px and its whole chain, as the raw writer stores it: the levels of at most
    // 64 px (the tail a progressive load reads first) one colour, the rest another
    std::vector<uint8_t> progressiveKtx2(int size, TextureRebindRgba top, TextureRebindRgba tail, uint64_t& tailBytes){
        std::vector<std::vector<uint8_t>> levels;
        for (int s = size; ; s /= 2){
            const TextureRebindRgba color = s <= 64 ? tail : top;
            std::vector<uint8_t> level((size_t)s * s * 4);
            for (size_t i = 0; i < level.size(); i += 4){
                level[i] = color.r;
                level[i + 1] = color.g;
                level[i + 2] = color.b;
                level[i + 3] = color.a;
            }
            levels.push_back(std::move(level));
            if (s == 1)
                break;
        }
        Ktx2::WriteDesc desc;
        desc.format = GpuTextureFormat::RGBA8;
        desc.srgb = true;
        desc.width = desc.height = size;
        for (const std::vector<uint8_t>& level : levels)
            desc.levels.push_back(std::span<const uint8_t>(level));
        std::vector<uint8_t> out;
        std::string error;
        EXPECT_TRUE(Ktx2::write(desc, out, error)) << error;
        // as TextureCooker::tailBytes
        Ktx2Info info;
        tailBytes = 0;
        EXPECT_TRUE(Ktx2::parseInfo(out, out.size(), info, error)) << error;
        for (uint32_t level = 0; level < info.levelCount; level++){
            if (std::max(info.levelWidth(level), info.levelHeight(level)) <= 64)
                tailBytes = std::max(tailBytes, info.levels[level].byteOffset + info.levels[level].byteLength);
        }
        return out;
    }

    struct ProgressiveScope {
        const bool previous = Engine::isAsyncLoading();

        ProgressiveScope(){
            Engine::setAsyncLoading(true);
        }

        ~ProgressiveScope(){
            CookedTextures::setProvider(nullptr, "");
            Engine::setAsyncLoading(previous);
        }
    };

    Material materialOfFile(const std::string& path){
        Material material;
        material.baseColorTexture = Texture(path);
        material.baseColorFactor = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        material.lighting = MaterialLighting::NONE;
        return material;
    }
}

// A real cooked load: the plane's image comes from a cooked file read in two stages, the tail
// (bound and drawn) and later the rest, which must reach the plane
TEST_F(TextureRebindGpu, TheRestOfAProgressiveLoadReachesTheMeshDrawingItsTail){
    JASPER_REQUIRE_GPU();
    uint64_t tailBytes = 0;
    const std::vector<uint8_t> file = progressiveKtx2(1024, RED, BLUE, tailBytes);
    ASSERT_GT(tailBytes, 0u);
    ASSERT_LT(tailBytes, file.size());
    const std::string cooked = dir.file("progressive.ktx2").generic_string();
    std::ofstream(cooked, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), (std::streamsize)file.size());

    const auto entryOf = [&](uint64_t tail){
        CookedTextureEntry entry;
        entry.file = cooked;
        entry.width = entry.height = 1024;
        entry.format = "RGBA8";
        entry.levels = 11;
        entry.bytes = file.size();
        entry.tailBytes = tail;
        return entry;
    };
    // (a load that reads in the background, as the editor and a player's do)
    ProgressiveScope progressive;
    std::map<std::string, CookedTextureEntry> entries = {
        // one read of the whole file: what the image is in the end
        {"bf17/whole.png", entryOf(0)},
        // the tail, then the rest
        {"bf17/progressive.png", entryOf(tailBytes)},
    };
    CookedTextures::setProvider([entries](const std::string& path, CookedTextureEntry& out){
        auto it = entries.find(path);
        if (it == entries.end())
            return false;
        out = it->second;
        return true;
    }, "desktop");

    std::vector<uint8_t> reference;
    {
        Stage stage;
        scene = &stage.scene;
        Primitive plane(&stage.scene);
        plane.createPlane(3.0f, 3.0f);
        plane.setMaterial(materialOfFile("bf17/whole.png"));
        ASSERT_TRUE(settled());
        reference = readTextureRebindTarget();
    }

    Stage stage;
    scene = &stage.scene;
    Primitive plane(&stage.scene);
    plane.createPlane(3.0f, 3.0f);
    plane.setMaterial(materialOfFile("bf17/progressive.png"));
    // the mesh bound the tail (the frame it was uploaded), the rest came after it: the one GPU
    // texture was made again in place (TexturePool::get)
    ASSERT_TRUE(settled());
    const std::vector<uint8_t> after = readTextureRebindTarget();
    std::shared_ptr<TextureRender> render = TexturePool::get("bf17/progressive.png");
    ASSERT_NE(render, nullptr) << "the mesh never made the GPU texture of its image";
    EXPECT_GE(render->getRevision(), 1u) << "the load was not progressive: the case shows nothing";
    EXPECT_EQ(render->getLevelCount(), 11);
    EXPECT_LT(rebindMeanDifference(after, reference), 1.0) << "the mesh still draws the tail";

    EXPECT_NO_ENGINE_ERRORS();
}

// #1001: the rest of a progressive load counts as loading until TextureDataPool::update adopts
// it, finished or not. The adoption replaces the image the draws bind, which take the new one
// only at the next scene update: counted as done once it finished, the next frame was taken for
// loaded (a game test's capture, a screenshot) while it still drew the tail
TEST_F(TextureRebindGpu, TheRestOfAProgressiveLoadCountsUntilItIsAdopted){
    JASPER_REQUIRE_GPU();
    uint64_t tailBytes = 0;
    const std::vector<uint8_t> file = progressiveKtx2(1024, RED, BLUE, tailBytes);
    ASSERT_GT(tailBytes, 0u);
    const std::string cooked = dir.file("counted.ktx2").generic_string();
    std::ofstream(cooked, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), (std::streamsize)file.size());
    CookedTextureEntry entry;
    entry.file = cooked;
    entry.width = entry.height = 1024;
    entry.format = "RGBA8";
    entry.levels = 11;
    entry.bytes = file.size();
    entry.tailBytes = tailBytes;
    ProgressiveScope progressive;
    CookedTextures::setProvider([entry](const std::string& path, CookedTextureEntry& out){
        if (path != "p1001/counted.png")
            return false;
        out = entry;
        return true;
    }, "desktop");

    Stage stage;
    scene = &stage.scene;
    Primitive plane(&stage.scene);
    plane.createPlane(3.0f, 3.0f);
    plane.setMaterial(materialOfFile("p1001/counted.png"));
    // frames until the plane draws the tail, and no further: the rest is not adopted yet
    std::shared_ptr<TextureRender> render;
    for (int frame = 0; frame < 600 && !(render && render->isCreated()); frame++){
        Engine::systemDraw();
        render = TexturePool::getKept("p1001/counted.png");
    }
    ASSERT_TRUE(render && render->isCreated()) << "the plane never drew its image";
    ASSERT_LT(render->getLevelCount(), 11) << "the load was not progressive: the case shows nothing";

    // Wait for the worker result without another frame adopting it.
    TextureLoadTestAccess::wait("p1001/counted.png", true);
    ASSERT_EQ(TextureDataPool::getAdoptableCount(), 1u) << "the rest never finished";
    EXPECT_EQ(TextureDataPool::getLoadingCount(), 1u) << "a finished rest the next frame adopts counted as loaded";
    EXPECT_TRUE(TextureDataPool::isLoading("p1001/counted.png"));
    EXPECT_NE(TextureDataPool::describeLoading(8, false).find("p1001/counted.png"), std::string::npos);

    TextureDataPool::update();
    EXPECT_EQ(TextureDataPool::getAdoptableCount(), 0u);
    EXPECT_EQ(TextureDataPool::getLoadingCount(), 0u);
    EXPECT_FALSE(TextureDataPool::isLoading("p1001/counted.png"));
    // and the next frame draws the whole image
    ASSERT_TRUE(settled());
    EXPECT_EQ(TexturePool::getKept("p1001/counted.png")->getLevelCount(), 11);

    EXPECT_NO_ENGINE_ERRORS();
}

// #1001: the frame that replaces a shown image (a progressive load's rest adopted, a cook swapped
// in) may still draw the old pixels: the editor's held frame updates its render system before the
// pool adopts the rest, and the holders bind the new image only at their next update. Nothing is
// loading by then, so a capture of loaded content takes neither that frame nor the next one
// (Engine::isSettledForCapture). Here the rest is adopted late, after the tail was drawn and
// counted no more, by TextureDataPool::update outside a frame, as the held frame's order does.
// Content a game writes each frame (here new pixels replaced and invalidated every frame, as a
// painted terrain or a palette ramp does) never holds the capture: only loads count.
TEST_F(TextureRebindGpu, AFrameThatReplacesAShownImageIsNotSettledForACapture){
    JASPER_REQUIRE_GPU();
    uint64_t tailBytes = 0;
    const std::vector<uint8_t> file = progressiveKtx2(1024, RED, BLUE, tailBytes);
    ASSERT_GT(tailBytes, 0u);
    const std::string cooked = dir.file("late.ktx2").generic_string();
    std::ofstream(cooked, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), (std::streamsize)file.size());
    CookedTextureEntry entry;
    entry.file = cooked;
    entry.width = entry.height = 1024;
    entry.format = "RGBA8";
    entry.levels = 11;
    entry.bytes = file.size();
    entry.tailBytes = tailBytes;
    ProgressiveScope progressive;
    CookedTextures::setProvider([entry](const std::string& path, CookedTextureEntry& out){
        if (path != "p1001/late.png" && path != "p1001/warm.png")
            return false;
        out = entry;
        // the warm-up image is read whole
        if (path == "p1001/warm.png")
            out.tailBytes = 0;
        return true;
    }, "desktop");

    Stage stage;
    scene = &stage.scene;
    // the variant and everything else made first, with a whole image of the same file: then the
    // only thing left to settle is the late image
    Primitive warm(&stage.scene);
    warm.createPlane(1.0f, 1.0f);
    warm.setPosition(-1.2f, 0.0f, 0.0f);
    warm.setMaterial(materialOfFile("p1001/warm.png"));
    ASSERT_TRUE(settled());
    ASSERT_TRUE(Engine::isSettledForCapture()) << "the warm-up never settled";
    Primitive plane(&stage.scene);
    plane.createPlane(3.0f, 3.0f);
    plane.setMaterial(materialOfFile("p1001/late.png"));
    std::shared_ptr<TextureRender> render;
    for (int frame = 0; frame < 600 && !(render && render->isCreated()); frame++){
        Engine::systemDraw();
        render = TexturePool::getKept("p1001/late.png");
    }
    ASSERT_TRUE(render && render->isCreated()) << "the plane never drew its image";
    ASSERT_LT(render->getLevelCount(), 11) << "the load was not progressive: the case shows nothing";
    TextureLoadTestAccess::wait("p1001/late.png", true);
    ASSERT_EQ(TextureDataPool::getAdoptableCount(), 1u) << "the rest never finished";
    ASSERT_TRUE(ShaderPool::isCreationIdle()) << "a shader is still made: the case would show that";

    // the rest adopted after the render update: the frame drawn now shows the tail
    TextureDataPool::update();
    ASSERT_EQ(TextureDataPool::getLoadingCount(), 0u);
    ASSERT_EQ(TextureDataPool::getPendingReplacementCount(), 0u);
    ASSERT_TRUE(render->isStale()) << "the tail was not replaced: the case shows nothing";
    EXPECT_FALSE(Engine::isSettledForCapture()) << "the frame that still draws the tail counted as settled";
    // the next frame binds the whole image; a capture waits one more
    Engine::systemDraw();
    EXPECT_FALSE(Engine::isSettledForCapture());
    Engine::systemDraw();
    Engine::systemDraw();
    EXPECT_TRUE(Engine::isSettledForCapture()) << "nothing changes any more, and a capture still waits";
    EXPECT_EQ(TexturePool::getKept("p1001/late.png")->getLevelCount(), 11);

    // a texture the game rewrites every frame: settled all along. The first image's pixels are
    // the test's (setData keeps them as given); each replacement's are malloc'ed for the pool,
    // whose decoded images free their pixels when let go (shareDecoded)
    static std::vector<uint8_t> first(4 * 4 * 4, 0);
    {
        Primitive painted(&stage.scene);
        painted.createPlane(1.0f, 1.0f);
        painted.setPosition(1.2f, 0.0f, 0.0f);
        painted.setTexture("p1001-painted", TextureData(4, 4, (unsigned int)first.size(), ColorFormat::RGBA, 4, first.data()));
        ASSERT_TRUE(settled());
        for (int frame = 0; frame < 8; frame++){
            const unsigned int bytes = (unsigned int)first.size();
            unsigned char* raw = static_cast<unsigned char*>(std::malloc(bytes));
            std::memset(raw, frame * 30, bytes);
            std::array<TextureData, 6> pixels;
            pixels[0] = TextureData(4, 4, bytes, ColorFormat::RGBA, 4, raw);
            TextureDataPool::replace("p1001-painted", TextureDataPool::shareDecoded(std::move(pixels)));
            TexturePool::invalidate("p1001-painted");
            Engine::systemDraw();
            EXPECT_TRUE(Engine::isSettledForCapture()) << "frame " << frame << ": a texture the game writes held the capture";
        }
    }
    TextureDataPool::remove("p1001-painted");

    EXPECT_NO_ENGINE_ERRORS();
}

// #1375: one image a material draws (GPU-only: it releases the pixels after its upload) and a spot
// light masks (the atlas reads the pixels on the CPU). Each replacement of the image (the rest of
// a progressive load adopted, a cook swapped in) is uploaded again by the material; the atlas
// released the new pixels first, so the material loaded the image again, and that load's rest
// replaced it again: a load every few frames for good (ao.png in the textures fixture, merge-queue
// run 50541414442). The image settles: no load of it once both show it.
TEST_F(TextureRebindGpu, AnImageAMaterialDrawsAndASpotLightMasksStopsLoading){
    JASPER_REQUIRE_GPU();
    uint64_t tailBytes = 0;
    const std::vector<uint8_t> file = progressiveKtx2(256, RED, BLUE, tailBytes);
    ASSERT_GT(tailBytes, 0u);
    ASSERT_LT(tailBytes, file.size());
    const std::string cooked = dir.file("masked.ktx2").generic_string();
    std::ofstream(cooked, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), (std::streamsize)file.size());
    CookedTextureEntry entry;
    entry.file = cooked;
    entry.width = entry.height = 256;
    entry.format = "RGBA8";
    entry.levels = 9;
    entry.bytes = file.size();
    entry.tailBytes = tailBytes;
    ProgressiveScope progressive;
    const std::string path = "p1375/masked.png";
    CookedTextures::setProvider([entry, path](const std::string& asked, CookedTextureEntry& out){
        if (asked != path)
            return false;
        out = entry;
        return true;
    }, "desktop");
    auto loads = std::make_shared<std::atomic<int>>(0);
    setTextureDecodeHook([loads, path](const std::string& decoded){
        if (decoded == path)
            (*loads)++;
    });
    struct HookScope { ~HookScope(){ setTextureDecodeHook(nullptr); } } hookScope;

    Stage stage;
    scene = &stage.scene;
    Primitive plane(&stage.scene);
    plane.createPlane(3.0f, 3.0f);
    plane.setMaterial(materialOfFile(path));
    Light spot(&stage.scene);
    spot.setType(LightType::SPOT);
    spot.setPosition(0.0f, 2.0f, 0.0f);
    spot.setDirection(0.0f, -1.0f, 0.0f);
    spot.setRange(10.0f);
    spot.setIntensity(4.0f);
    spot.setSpotMask(path);

    const auto masked = [&spot](){ return spot.getComponent<LightComponent>().spotMaskReady; };
    const bool drawn = GpuEnvironment::runFrames([&](){
        std::shared_ptr<TextureRender> render = TexturePool::getKept(path);
        return stage.scene.getSystem<RenderSystem>()->isAllLoaded() && TextureDataPool::getLoadingCount() == 0 &&
               masked() && render && render->getLevelCount() == 9;
    }, 600);
    ASSERT_TRUE(drawn) << "the plane and the mask never showed the whole image; loads: " << loads->load() << "; "
                       << TextureDataPool::describeLoading(4, false);
    // the plane drew the tail and then the rest: the replacement the case is about
    ASSERT_GE(TexturePool::getKept(path)->getRevision(), 1u) << "the load was not progressive: the case shows nothing";
    const int settled = loads->load();
    EXPECT_LE(settled, 2) << "the first load, and one more at most when the mask came before the plane's upload";
    int loading = 0;
    for (int frame = 0; frame < 60; frame++){
        Engine::systemDraw();
        loading += TextureDataPool::getLoadingCount() > 0 ? 1 : 0;
    }
    EXPECT_EQ(loads->load(), settled) << "the image kept loading again: " << (loads->load() - settled) << " loads in 60 frames";
    EXPECT_EQ(loading, 0) << "frames with a load of it";
    EXPECT_TRUE(masked());

    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace TextureRebindGpuTest_cpp
