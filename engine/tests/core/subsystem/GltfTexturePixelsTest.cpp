// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The pixels of a glTF model's embedded image go once a GPU texture is made of them
// (setReleaseDataAfterLoad). A Texture of that image that makes its GPU texture later (its pool
// entry gone with its last holder, another sampler) had no pixels to make it of and drew white
// for good. It makes them again from the model's decoded image.

#include "Engine.h"
#include "Scene.h"
#include "object/Model.h"
#include "pool/TextureDataPool.h"
#include "texture/CookedTextures.h"
#include "subsystem/MeshSystem.h"

#include "TempDir.h"
#include "TestPack.h"
#include "TestSystem.h"
#include "support/JobsTestUtil.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace GltfTexturePixelsTest_cpp {

using namespace jasperengine;

namespace {

    TextureLoadResult loadUntilDone(Texture& texture){
        testsupport::SingleBackgroundSlot background;
        TextureLoadResult result = texture.load();
        if (result.state != ResourceLoadState::Loading) return result;
        background.drain(jobs::GateClass::Heavy);
        return texture.load();
    }

}

TEST(GltfTexturePixels, AnEmbeddedImageMakesItsPixelsAgainOnceReleased){
    Scene scene;
    Model model(&scene);
    const Entity entity = model.getEntity();
    std::shared_ptr<MeshSystem> meshSystem = scene.getSystem<MeshSystem>();
    ASSERT_TRUE(meshSystem->loadGLTF(entity, JASPER_TEST_REPO_DIR "/engine/tests/render/assets/khronos/SpecularTest/glTF-Binary/SpecularTest.glb",
                                     false, false, false));

    // the label plates' base colour: the model's one base colour texture (embedded)
    Texture* found = nullptr;
    auto meshes = scene.getComponentArray<MeshComponent>();
    for (size_t i = 0; i < meshes->size() && !found; i++){
        MeshComponent& mesh = meshes->getComponentFromIndex(i);
        for (unsigned int s = 0; s < mesh.numSubmeshes && !found; s++){
            Texture& texture = mesh.submeshes[s].material.baseColorTexture;
            if (!texture.getId().empty()) found = &texture;
        }
    }
    ASSERT_NE(found, nullptr) << "a submesh with the embedded base colour texture";
    Texture texture = *found;
    ASSERT_EQ(texture.load().state, ResourceLoadState::Finished);
    const std::string id = texture.getId();
    const unsigned int width = texture.getWidth();

    // what the cleanup after a GPU upload does to the pooled copy
    std::shared_ptr<std::array<TextureData, 6>> pooled = TextureDataPool::get(id);
    ASSERT_TRUE(pooled && pooled->at(0).getData());
    pooled->at(0).releaseImageData();

    // a Texture of the image making its own GPU texture now: its pixels again, from the model
    Texture later = texture;
    TextureLoadResult result = loadUntilDone(later);
    ASSERT_EQ(result.state, ResourceLoadState::Finished) << "state " << (int)result.state << ": no pixels to make a GPU texture of";
    ASSERT_TRUE(later.hasData());
    EXPECT_NE(later.getData().getData(), nullptr);
    EXPECT_EQ(later.getWidth(), width);
}

// The editor's Project window makes a thumbnail of a model file that appears or changes: a
// preview of the model at 256 px (MeshSystem::setImageDecodeMaxDimension), loaded on the
// thumbnail strand while a scene may be loading the same file (BF15). It keyed its images as the
// scene's model does, so the two shared one pooled image: the preview's GPU upload freed the
// scene's pixels, its generator (bound to the preview's model, gone with the preview) replaced
// the scene's, and a scene mesh that made its GPU texture after that drew white for good.
namespace {
    const char* const SPECULAR_TEST = JASPER_TEST_REPO_DIR "/engine/tests/render/assets/khronos/SpecularTest/glTF-Binary/SpecularTest.glb";

    // the label plates' base colour: the model's one base colour texture (embedded)
    Texture* labelsTexture(Scene& scene){
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++){
            MeshComponent& mesh = meshes->getComponentFromIndex(i);
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
                Texture& texture = mesh.submeshes[s].material.baseColorTexture;
                if (!texture.getId().empty()) return &texture;
            }
        }
        return nullptr;
    }

    // a thumbnail's preview of the model, as ProjectWindow makes it: loaded at 256 px; `upload`
    // does what its GPU upload does to its image (frees the pooled pixels), then it goes
    void previewModel(bool upload, std::string& previewId){
        auto preview = std::make_unique<Scene>();
        Model model(preview.get());
        MeshSystem::setImageDecodeMaxDimension(256);
        const bool loaded = model.loadModel(SPECULAR_TEST);
        MeshSystem::setImageDecodeMaxDimension(0);
        ASSERT_TRUE(loaded);
        Texture* texture = labelsTexture(*preview);
        ASSERT_NE(texture, nullptr);
        previewId = texture->getId();
        if (upload){
            std::shared_ptr<std::array<TextureData, 6>> pooled = TextureDataPool::get(previewId);
            ASSERT_TRUE(pooled && pooled->at(0).getData());
            pooled->at(0).releaseImageData();
        }
        // what RenderSystem::destroyMesh does to the preview's textures when it goes
        texture->destroy();
    }
}

// the preview loads while the scene's mesh has not made its GPU texture yet
TEST(GltfTexturePixels, APreviewOfTheModelLeavesTheSceneItsImage){
    Scene scene;
    Model model(&scene);
    std::shared_ptr<MeshSystem> meshSystem = scene.getSystem<MeshSystem>();
    ASSERT_TRUE(meshSystem->loadGLTF(model.getEntity(), SPECULAR_TEST, false, false, false));
    Texture* labels = labelsTexture(scene);
    ASSERT_NE(labels, nullptr);
    const unsigned int width = labels->getWidth();
    ASSERT_EQ(width, 512u);

    std::string previewId;
    previewModel(true, previewId);
    ASSERT_FALSE(HasFatalFailure());

    // the scene's mesh makes its GPU texture now: the image's pixels, at full size
    TextureLoadResult result = loadUntilDone(*labels);
    ASSERT_EQ(result.state, ResourceLoadState::Finished) << "state " << (int)result.state << ": the scene's image has no pixels after the preview (id " << previewId << ")";
    ASSERT_TRUE(labels->hasData());
    EXPECT_NE(labels->getData().getData(), nullptr);
    EXPECT_EQ(labels->getData().getWidth(), (int)width);
}

// the preview loads after the scene's mesh made its GPU texture (its pixels freed then), and
// the scene's mesh makes it again later (another sampler, a GPU texture remade)
TEST(GltfTexturePixels, APreviewOfTheModelDoesNotReplaceTheScenesImage){
    Scene scene;
    Model model(&scene);
    std::shared_ptr<MeshSystem> meshSystem = scene.getSystem<MeshSystem>();
    ASSERT_TRUE(meshSystem->loadGLTF(model.getEntity(), SPECULAR_TEST, false, false, false));
    Texture* labels = labelsTexture(scene);
    ASSERT_NE(labels, nullptr);
    ASSERT_EQ(loadUntilDone(*labels).state, ResourceLoadState::Finished);
    const unsigned int width = labels->getWidth();
    // what the cleanup after the scene's GPU upload does
    labels->getData().releaseImageData();

    std::string previewId;
    previewModel(false, previewId);
    ASSERT_FALSE(HasFatalFailure());

    Texture again = *labels;
    TextureLoadResult result = loadUntilDone(again);
    ASSERT_EQ(result.state, ResourceLoadState::Finished) << "state " << (int)result.state << ": no pixels for the scene's image after the preview (id " << previewId << ")";
    ASSERT_TRUE(again.hasData());
    EXPECT_NE(again.getData().getData(), nullptr);
    EXPECT_EQ(again.getData().getWidth(), (int)width) << "the scene's image is the preview's";
}

// A glTF sampler may leave out its filters (the FBX import's samplers carry only the wrap modes):
// the texture then samples with the default filter, as one without a sampler does, not NEAREST
// (#606). A filter the sampler names is kept.
namespace {
    const char* const FILTERLESS_SAMPLER_GLTF = R"({
        "asset": {"version": "2.0"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [
            {"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2, "material": 0},
            {"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2, "material": 1}]}],
        "materials": [
            {"name": "Unset", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}},
            {"name": "Nearest", "pbrMetallicRoughness": {"baseColorTexture": {"index": 1}}}],
        "textures": [{"source": 0, "sampler": 0}, {"source": 0, "sampler": 1}],
        "samplers": [{"wrapS": 33071, "wrapT": 33071}, {"magFilter": 9728, "minFilter": 9728}],
        "images": [{"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGM4kWL0HwAFtAJeHzr7ywAAAABJRU5ErkJggg=="}],
        "buffers": [{"byteLength": 68, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAABAAIAAAA="}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 24},
                        {"buffer": 0, "byteOffset": 60, "byteLength": 6}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
            {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"},
            {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"}]
    })";

    // FILTERLESS_SAMPLER_GLTF's image, as a file of its own
    const unsigned char ONE_PIXEL_PNG[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9c, 0x63, 0x38, 0x91, 0x62, 0xf4, 0x1f, 0x00, 0x05, 0xb4, 0x02, 0x5e, 0x1f, 0x3a, 0xfb, 0xcb, 0x00, 0x00,
        0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    // FILTERLESS_SAMPLER_GLTF with its image in "external.png" beside it
    std::string externalImageGltf(){
        std::string gltf = FILTERLESS_SAMPLER_GLTF;
        const std::string dataUri = "\"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGM4kWL0HwAFtAJeHzr7ywAAAABJRU5ErkJggg==\"";
        const size_t at = gltf.find(dataUri);
        EXPECT_NE(at, std::string::npos);
        if (at != std::string::npos)
            gltf.replace(at, dataUri.size(), "\"external.png\"");
        return gltf;
    }

    // the base colour textures of the scene's submeshes, in primitive order
    std::vector<Texture> baseColorsOfSubmeshes(Scene& scene){
        std::vector<Texture> textures;
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++){
            MeshComponent& mesh = meshes->getComponentFromIndex(i);
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++)
                textures.push_back(mesh.submeshes[s].material.baseColorTexture);
        }
        return textures;
    }
}

TEST(GltfTexturePixels, ASamplerWithoutFiltersKeepsTheDefaultFilter){
    test::TempDir dir;
    const std::string path = dir.write("filterless.gltf", FILTERLESS_SAMPLER_GLTF).string();
    for (const TextureFilter defaultFilter : {TextureFilter::LINEAR, TextureFilter::NEAREST}){
        Engine::setDefaultTextureFilter(defaultFilter);
        Scene scene;
        Model model(&scene);
        std::shared_ptr<MeshSystem> meshSystem = scene.getSystem<MeshSystem>();
        ASSERT_TRUE(meshSystem->loadGLTF(model.getEntity(), path, false, false, false));
        const std::vector<Texture> textures = baseColorsOfSubmeshes(scene);
        ASSERT_EQ(textures.size(), 2u);
        // (the submeshes need not keep the primitives' order) the filter-less sampler is the one
        // that names a clamp: the wrap modes it names are kept
        const bool firstUnset = textures[0].getWrapU() == TextureWrap::CLAMP_TO_EDGE;
        const Texture& unset = textures[firstUnset ? 0 : 1];
        const Texture& nearest = textures[firstUnset ? 1 : 0];
        ASSERT_EQ(unset.getWrapU(), TextureWrap::CLAMP_TO_EDGE);
        ASSERT_EQ(nearest.getWrapU(), TextureWrap::REPEAT);
        ASSERT_FALSE(unset.getId().empty());
        EXPECT_EQ(unset.getMinFilter(), defaultFilter);
        EXPECT_EQ(unset.getMagFilter(), defaultFilter);
        EXPECT_EQ(nearest.getMinFilter(), TextureFilter::NEAREST);
        EXPECT_EQ(nearest.getMagFilter(), TextureFilter::NEAREST);
    }
    Engine::setDefaultTextureFilter(TextureFilter::LINEAR);
}

// An external image of a glTF in the assets directory is its path whether its cook has finished or
// not: a scene saved while the editor's cook of it was still pending wrote the image as the model's
// embedded data (source: id) and a later save its path (source: path), so the file depended on the
// cook's timing (test_golden_resave_pbr_extended_export). The cook is held by the cook cache's
// provider, as the editor's answers before the cook is done.
TEST(GltfTexturePixels, AnExternalImageIsItsPathCookedOrNot){
    test::TempDir dir;
    dir.write("models/external.png", std::string(reinterpret_cast<const char*>(ONE_PIXEL_PNG), sizeof(ONE_PIXEL_PNG)));
    const std::string path = dir.write("models/external.gltf", externalImageGltf()).string();
    test::TestSystem::get().setAssetPath(dir.str());

    auto load = [&](bool cooked) {
        CookedTextures::setProvider([cooked](const std::string& assetPath, CookedTextureEntry& out){
            if (!cooked || assetPath != "models/external.png") return false;
            out = CookedTextureEntry();
            out.width = out.height = 1;
            out.format = "RGBA8";
            return true;
        }, CookedTextures::activeFamily());
        Scene scene;
        Model model(&scene);
        std::shared_ptr<MeshSystem> meshSystem = scene.getSystem<MeshSystem>();
        EXPECT_TRUE(meshSystem->loadGLTF(model.getEntity(), path, false, false, false));
        return baseColorsOfSubmeshes(scene);
    };
    const std::vector<Texture> pending = load(false);
    const std::vector<Texture> cooked = load(true);
    CookedTextures::setProvider(nullptr, CookedTextures::defaultFamily());
    test::TestSystem::get().setAssetPath("");

    ASSERT_EQ(pending.size(), 2u);
    ASSERT_EQ(cooked.size(), 2u);
    for (size_t i = 0; i < 2; i++){
        EXPECT_EQ(pending[i].getPath(0), "models/external.png") << "cook pending: submesh " << i;
        EXPECT_EQ(cooked[i].getPath(0), "models/external.png") << "cooked: submesh " << i;
        EXPECT_TRUE(pending[i] == cooked[i]) << "the same texture either way: submesh " << i << ": '" << pending[i].getId() << "' vs '"
                                             << cooked[i].getId() << "'";
    }
}

// A model and its external image a mounted pack alone holds (a content bundle's, content bundles
// AC9): the image is the model's texture by its path, as a loose one is, not the decoded copy
// (MeshSystem looked for the image on disk only)
TEST(GltfTexturePixels, AnExternalImageOfAMountedPackIsItsPath){
    testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{
        {"assets/packonly/models/external.png", std::string(reinterpret_cast<const char*>(ONE_PIXEL_PNG), sizeof(ONE_PIXEL_PNG))},
        {"assets/packonly/models/external.gltf", externalImageGltf()}});
    std::vector<Texture> textures;
    {
        Scene scene;
        Model model(&scene);
        std::shared_ptr<MeshSystem> meshSystem = scene.getSystem<MeshSystem>();
        ASSERT_TRUE(meshSystem->loadGLTF(model.getEntity(), "packonly/models/external.gltf", false, false, false));
        textures = baseColorsOfSubmeshes(scene);
    }
    ASSERT_EQ(textures.size(), 2u);
    for (size_t i = 0; i < textures.size(); i++)
        EXPECT_EQ(textures[i].getPath(0), "packonly/models/external.png") << "submesh " << i << ": '" << textures[i].getId() << "'";
}

}  // namespace GltfTexturePixelsTest_cpp
