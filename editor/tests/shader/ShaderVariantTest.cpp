// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S52's variant bits (docs/specs/S52-sprite-instancing.md R25, AC10): 'Sfx', 'Sfr' and 'Spv' exist
// only for the variants that need them. A project without a Pixel Perfect Camera and without an
// instance= feature exports none of them; a snapping scene's Sprites ship their 'Pxs' + 'Spv' twin;
// a library:sprite FLASH / OUTLINE Sprite ships 'Sfx' and 'Sfr'. Each such variant compiles for
// every backend an export targets (GL 3.3, GLES3/WebGL2, Metal, D3D11, Vulkan) within its budget.

#include "shader/ShaderVariantCollector.h"

#include "Scene.h"
#include "SceneSettings.h"
#include "component/FogComponent.h"
#include "component/MeshComponent.h"
#include "component/TextComponent.h"
#include "component/TextEffectComponent.h"
#include "component/TextMeshComponent.h"
#include "component/Transform.h"
#include "component/UIComponent.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "object/PixelPerfectCamera.h"
#include "object/Sprite.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace ShaderVariantTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const uint64_t kSfx = ShaderPool::getSpriteBatchProperty(ShaderType::MESH, ShaderPool::SpriteBatchInput::FX);
    const uint64_t kSfr = ShaderPool::getSpriteBatchProperty(ShaderType::MESH, ShaderPool::SpriteBatchInput::FRAME_RECT);
    const uint64_t kSpv = ShaderPool::getSpriteBatchProperty(ShaderType::MESH, ShaderPool::SpriteBatchInput::SNAP_PIVOT);
    const uint64_t kDepthSpv = ShaderPool::getSpriteBatchProperty(ShaderType::DEPTH, ShaderPool::SpriteBatchInput::SNAP_PIVOT);

    class ShaderVariantTest : public ::testing::Test {
    protected:
        static void SetUpTestSuite(){
            editor::test::ensureEngine();
        }

        // the scene's export keys, after MeshSystem built its sprites (or, `drawn` false, as a
        // scene just loaded for an export has them)
        std::set<ShaderKey> collect(Scene& scene, bool drawn = true){
            if (drawn)
                scene.getSystem<MeshSystem>()->update(0.0);
            ShaderVariantContent content;
            content.registry = &scene;
            content.entities = scene.getEntityList();
            std::set<ShaderKey> keys;
            ShaderVariantCollector::collectScene(&scene, content, {}, keys);
            return keys;
        }

        static size_t withBits(const std::set<ShaderKey>& keys, ShaderType type, uint64_t bits){
            size_t count = 0;
            for (ShaderKey key : keys){
                if (ShaderPool::getShaderTypeFromKey(key) == type && (ShaderPool::getPropertiesFromKey(key) & bits))
                    count++;
            }
            return count;
        }

        static std::string names(const std::set<ShaderKey>& keys){
            std::string text;
            for (ShaderKey key : keys)
                text += " " + ShaderPool::getShaderStr(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key), 0);
            return text;
        }
    };

}

// S107 D1a T7: a Text Mesh draws its vector font from a distance field, outline or not: a closed
// scene with one ships the 'Ftx' + 'Sdf' UI variant; the same plain Text in a canvas does not
TEST_F(ShaderVariantTest, TextMeshShipsItsDistanceFieldVariant){
    const uint64_t sdf = ShaderPool::getUIProperties(false, true, false, false, true);
    auto keysWith = [this](bool textMesh){
        Scene scene;
        const Entity entity = scene.createEntity();
        scene.addComponent<Transform>(entity, Transform());
        scene.addComponent<UIComponent>(entity, UIComponent());
        TextComponent text;
        text.text = "Sign";
        scene.addComponent<TextComponent>(entity, text);
        if (textMesh)
            scene.addComponent<TextMeshComponent>(entity, TextMeshComponent());
        return collect(scene, false);
    };
    const std::set<ShaderKey> world = keysWith(true);
    EXPECT_TRUE(world.count(ShaderPool::getShaderKey(ShaderType::UI, sdf))) << names(world);
    const std::set<ShaderKey> canvas = keysWith(false);
    EXPECT_FALSE(canvas.count(ShaderPool::getShaderKey(ShaderType::UI, sdf))) << names(canvas);
}

// S107 AC10: the UI keys a closed scene exports without a Text Mesh are the ones it exported before
// the Text Mesh's fog and post colour bits, in a fogged scene with the post-processing colour off
// and on (the collector adds the post colour bit of every type but MESH and UI itself): every
// kind of canvas element, a library UI shader among them. The list was generated on the commit
// S107 step 2b started from (ac6c3a9d0a) with
//   JASPER_ZERO_COST_UPDATE=1 UNIT_SUITE=editor UNIT_TEST_ARGS=--gtest_filter=ShaderVariantTest.UIKeysUnchangedWithoutTextMesh tools/build.sh unit-tests
TEST_F(ShaderVariantTest, UIKeysUnchangedWithoutTextMesh){
    const std::filesystem::path listPath = std::filesystem::path(JASPER_TEST_FIXTURES_DIR) / "shader" / "ui_variant_keys.txt";
    std::set<std::string> current;
    for (const bool postColor : {false, true}){
        Scene scene;
        const Entity fog = scene.createEntity();
        scene.addComponent<FogComponent>(fog, FogComponent());
        if (postColor){
            PostProcessingSettings settings = scene.getPostProcessing();
            settings.tonemap = TonemapMode::ACES;
            scene.setPostProcessing(settings);
        }
        auto element = [&](const ShaderRef& shader){
            const Entity entity = scene.createEntity();
            scene.addComponent<Transform>(entity, Transform());
            UIComponent ui;
            ui.customShader = shader;
            scene.addComponent<UIComponent>(entity, ui);
            return entity;
        };
        auto text = [&](float outline, bool shadow, bool effect){
            const Entity entity = element(ShaderRef());
            TextComponent component;
            component.text = "Label";
            component.outlineWidth = outline;
            component.shadowEnabled = shadow;
            scene.addComponent<TextComponent>(entity, component);
            if (effect)
                scene.addComponent<TextEffectComponent>(entity, TextEffectComponent());
        };
        element(ShaderRef());
        element(ShaderRef("library:ui_fx"));
        text(0.0f, false, false);
        text(2.0f, false, false);
        text(0.0f, true, true);
        text(0.0f, false, true);
        for (ShaderKey key : collect(scene, false)){
            if (ShaderPool::getShaderTypeFromKey(key) != ShaderType::UI)
                continue;
            const uint16_t customId = ShaderPool::getCustomIdFromKey(key);
            current.insert(std::string(postColor ? "post " : "plain ") +
                           ShaderPool::getShaderStr(ShaderType::UI, ShaderPool::getPropertiesFromKey(key), 0) +
                           (customId ? " " + ShaderPool::getCustomShaderName(customId) : std::string()));
        }
    }
    ASSERT_FALSE(current.empty());

    const char* update = std::getenv("JASPER_ZERO_COST_UPDATE");
    if (update && std::string(update) == "1"){
        std::ofstream file(listPath, std::ios::trunc);
        ASSERT_TRUE(file.good()) << "cannot write " << listPath;
        file << "# UI keys of a fogged closed scene without a Text Mesh: <post colour state> <variant> [custom shader].\n";
        file << "# Generated by ShaderVariantTest.UIKeysUnchangedWithoutTextMesh with JASPER_ZERO_COST_UPDATE=1.\n";
        for (const std::string& line : current)
            file << line << "\n";
        return;
    }

    std::set<std::string> expected;
    std::ifstream file(listPath);
    std::string line;
    while (std::getline(file, line)){
        if (!line.empty() && line[0] != '#')
            expected.insert(line);
    }
    ASSERT_FALSE(expected.empty()) << "no key list at " << listPath;
    for (const std::string& key : current)
        EXPECT_TRUE(expected.count(key)) << "exported now, not before: " << key;
    for (const std::string& key : expected)
        EXPECT_TRUE(current.count(key)) << "exported before, not now: " << key;
}

// S107 R17, AC10: in a fogged scene with the post-processing colour, a closed scene with a Text Mesh
// ships its distance field fogged and graded ('Wld' 'Pcl'), also before its atlas exists; a canvas
// Text beside it gets neither, and a scene with only canvas UI ships no UI key with them. (The bits
// are named, so the test builds on a tree without them and fails there.)
TEST_F(ShaderVariantTest, TextMeshCollectsWorldVariants){
    auto uiBits = [](const std::string& names){
        ShaderKey key;
        return ShaderPool::parseShaderStr("ui_" + names, key) ? ShaderPool::getPropertiesFromKey(key) : uint64_t(0);
    };
    const uint64_t fogBit = uiBits("Wld");
    const uint64_t postBit = uiBits("Pcl");
    ASSERT_NE(fogBit, 0u) << "no UI 'Wld' bit";
    ASSERT_NE(postBit, 0u) << "no UI 'Pcl' bit";
    auto keysWith = [this](bool textMesh, bool canvasText, bool receiveFog = true, bool sceneFog = true){
        Scene scene;
        if (sceneFog){
            const Entity fog = scene.createEntity();
            scene.addComponent<FogComponent>(fog, FogComponent());
        }
        PostProcessingSettings settings = scene.getPostProcessing();
        settings.tonemap = TonemapMode::ACES;
        scene.setPostProcessing(settings);
        auto text = [&](){
            const Entity entity = scene.createEntity();
            scene.addComponent<Transform>(entity, Transform());
            scene.addComponent<UIComponent>(entity, UIComponent());
            TextComponent component;
            component.text = "Sign";
            scene.addComponent<TextComponent>(entity, component);
            return entity;
        };
        if (textMesh){
            TextMeshComponent component;
            component.receiveFog = receiveFog;
            scene.addComponent<TextMeshComponent>(text(), component);
        }
        if (canvasText)
            text();
        return collect(scene, false);
    };
    const uint64_t sdf = ShaderPool::getUIProperties(false, true, false, false, true);
    const uint64_t plain = ShaderPool::getUIProperties(false, false, false, true);

    const std::set<ShaderKey> world = keysWith(true, true);
    EXPECT_TRUE(world.count(ShaderPool::getShaderKey(ShaderType::UI, sdf | fogBit | postBit))) << names(world);
    EXPECT_TRUE(world.count(ShaderPool::getShaderKey(ShaderType::UI, plain | fogBit | postBit))) << "before its atlas:" << names(world);
    // the canvas Text keeps its own key (that it takes neither bit is the canvas-only case below:
    // beside a Text Mesh, its key with the post colour bit is the Text Mesh's unfogged one)
    EXPECT_TRUE(world.count(ShaderPool::getShaderKey(ShaderType::UI, ShaderPool::getUIProperties(false, true, false, false)))) << names(world);

    // saved with Receive Fog on: its fogged keys, and the unfogged ones a clip or a script turning
    // it off finds in an export (#1421)
    const std::set<ShaderKey> fogged = keysWith(true, false);
    EXPECT_TRUE(fogged.count(ShaderPool::getShaderKey(ShaderType::UI, sdf | fogBit | postBit))) << names(fogged);
    EXPECT_TRUE(fogged.count(ShaderPool::getShaderKey(ShaderType::UI, sdf | postBit))) << names(fogged);
    EXPECT_TRUE(fogged.count(ShaderPool::getShaderKey(ShaderType::UI, plain | postBit))) << names(fogged);
    // saved with Receive Fog off: its own unfogged keys, and the fogged ones a clip or a script
    // turning it on finds in an export (#1421)
    const std::set<ShaderKey> unfogged = keysWith(true, false, false);
    EXPECT_TRUE(unfogged.count(ShaderPool::getShaderKey(ShaderType::UI, sdf | postBit))) << names(unfogged);
    EXPECT_TRUE(unfogged.count(ShaderPool::getShaderKey(ShaderType::UI, sdf | fogBit | postBit))) << names(unfogged);
    EXPECT_TRUE(unfogged.count(ShaderPool::getShaderKey(ShaderType::UI, plain | fogBit | postBit))) << names(unfogged);
    // a scene without fog has no fogged key to give
    const std::set<ShaderKey> fogless = keysWith(true, false, true, false);
    EXPECT_EQ(withBits(fogless, ShaderType::UI, fogBit), 0u) << names(fogless);
    EXPECT_TRUE(fogless.count(ShaderPool::getShaderKey(ShaderType::UI, sdf | postBit))) << names(fogless);

    const std::set<ShaderKey> canvas = keysWith(false, true);
    EXPECT_EQ(withBits(canvas, ShaderType::UI, fogBit | postBit), 0u) << names(canvas);
    ASSERT_GT(canvas.size(), 0u);
}

TEST_F(ShaderVariantTest, S52BitsOnlyWhenUsed){
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    Sprite plain(&scene);
    plain.setSize(16, 16);
    Sprite tinted(&scene);
    tinted.setSize(16, 16);
    MeshComponent& mesh = tinted.getComponent<MeshComponent>();
    mesh.submeshes[0].material.shader = "library:sprite";
    mesh.submeshes[0].material.shaderFeatures = {"GRAYSCALE"};
    const std::set<ShaderKey> keys = collect(scene);
    EXPECT_EQ(withBits(keys, ShaderType::MESH, kSfx | kSfr | kSpv), 0u) << names(keys);
    EXPECT_EQ(withBits(keys, ShaderType::DEPTH, kDepthSpv), 0u) << names(keys);
    EXPECT_EQ(plain.getComponent<MeshComponent>().batchAttributes, 0u);
    EXPECT_EQ(mesh.batchAttributes, 0u) << "GRAYSCALE reads no FX slot and no frame rect";
}

TEST_F(ShaderVariantTest, S52BitsForTheFeaturesThatReadThem){
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    Sprite flash(&scene);
    flash.setSize(16, 16);
    MeshComponent& mesh = flash.getComponent<MeshComponent>();
    mesh.submeshes[0].material.shader = "library:sprite";
    mesh.submeshes[0].material.shaderFeatures = {"FLASH", "OUTLINE"};
    const std::set<ShaderKey> keys = collect(scene);
    EXPECT_EQ(mesh.batchAttributes, MeshBatchAttribute_SpriteFx | MeshBatchAttribute_FrameRect);
    EXPECT_NE(mesh.buffer.getAttribute(AttributeType::SPRITEFX), nullptr);
    EXPECT_NE(mesh.buffer.getAttribute(AttributeType::FRAMERECT), nullptr);
    EXPECT_GT(withBits(keys, ShaderType::MESH, kSfx), 0u) << names(keys);
    EXPECT_GT(withBits(keys, ShaderType::MESH, kSfr), 0u) << names(keys);
    EXPECT_EQ(withBits(keys, ShaderType::MESH, kSpv), 0u) << "no Pixel Perfect Camera, no snap pivot:" << names(keys);
}

// the export's list does not depend on a draw: a scene loaded and never updated lists the same
// 'Sfx' / 'Sfr' keys (MeshSystem::spriteBatchAttributes from the material, not the mesh's fields)
TEST_F(ShaderVariantTest, S52BitsWithoutADraw){
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    Sprite flash(&scene);
    flash.setSize(16, 16);
    MeshComponent& mesh = flash.getComponent<MeshComponent>();
    mesh.submeshes[0].material.shader = "library:sprite";
    mesh.submeshes[0].material.shaderFeatures = {"FLASH", "OUTLINE"};
    const std::set<ShaderKey> loaded = collect(scene, false);
    EXPECT_EQ(mesh.batchAttributes, 0u) << "nothing drew it";
    EXPECT_GT(withBits(loaded, ShaderType::MESH, kSfx), 0u) << names(loaded);
    EXPECT_GT(withBits(loaded, ShaderType::MESH, kSfr), 0u) << names(loaded);
}

TEST_F(ShaderVariantTest, SnappingScenesShipTheSnapPivotTwin){
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    PixelPerfectCamera ppc(&scene, camera.getEntity());
    Sprite sprite(&scene);
    sprite.setSize(16, 16);
    const std::set<ShaderKey> keys = collect(scene);
    const uint64_t pixelSnap = ShaderPool::getPixelSnapProperty(ShaderType::MESH);
    size_t twins = 0;
    for (ShaderKey key : keys){
        const uint64_t p = ShaderPool::getPropertiesFromKey(key);
        if (ShaderPool::getShaderTypeFromKey(key) == ShaderType::MESH && (p & pixelSnap) && (p & kSpv))
            twins++;
    }
    EXPECT_GT(twins, 0u) << names(keys);
}

// R24: the new inputs compile everywhere: the built-in sprite with 'Pxs' + 'Spv' (colour and depth),
// library:sprite with FLASH, OUTLINE, PALETTE_SWAP and 'Sfx' + 'Sfr' + 'Pxs' + 'Spv', and their
// instanced forms (a Sprite Batch: 'Ist' + 'Sfx', i_spriteFx; 'Ist' + 'Spv', i_snapPivot)
// #362: Light State On without a Light draws a library shader's lit mode unlit, and a script may
// add a Light: the export ships both the unlit variant and the lit one
TEST_F(ShaderVariantTest, LightStateOnWithoutALightShipsUnlitAndLit){
    Scene scene;
    scene.setLightState(LightState::ON);
    Primitive plane(&scene);
    plane.createPlane(2.0f, 2.0f);
    scene.getComponent<MeshComponent>(plane.getEntity()).submeshes[0].material.shader = "library:simple_lit";
    const std::set<ShaderKey> keys = collect(scene, false);
    size_t unlit = 0;
    size_t lit = 0;
    for (ShaderKey key : keys){
        if (ShaderPool::getShaderTypeFromKey(key) != ShaderType::MESH || key.customId == 0)
            continue;
        const uint64_t properties = ShaderPool::getPropertiesFromKey(key);
        if (properties & shaderPropertyBit(0))
            unlit++;
        if (properties & shaderPropertyBit(3))
            lit++;
    }
    EXPECT_GT(unlit, 0u) << "no unlit variant of library:simple_lit:" << names(keys);
    EXPECT_GT(lit, 0u) << "no lit variant of library:simple_lit:" << names(keys);
}

TEST_F(ShaderVariantTest, S52VariantsCompileForEveryBackend){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    // unlit, uv1, vertex colour 4, texture rect: a sprite
    const uint64_t sprite = shaderPropertyBit(0) | shaderPropertyBit(1) | shaderPropertyBit(10) | shaderPropertyBit(11);
    const uint64_t pixelSnap = ShaderPool::getPixelSnapProperty(ShaderType::MESH);
    const uint64_t instancing = shaderPropertyBit(18);
    const std::string library = "library:sprite#FLASH,OUTLINE,PALETTE_SWAP";
    const CustomShaderSources sources = ShaderVariantCompiler::resolveCustomShaderSources(library,
        [](const std::string&, std::string&){ return false; }, ShaderType::MESH);
    ASSERT_TRUE(sources.valid) << sources.error;
    const uint16_t libraryId = ShaderPool::registerCustomShader(library);
    struct Variant { ShaderType type; uint64_t properties; uint16_t id; const CustomShaderSources* sources; };
    const Variant variants[] = {
        {ShaderType::MESH, sprite | pixelSnap | kSpv, 0, nullptr},
        {ShaderType::DEPTH, ShaderPool::getPixelSnapProperty(ShaderType::DEPTH) | kDepthSpv, 0, nullptr},
        {ShaderType::MESH, sprite | kSfx | kSfr | pixelSnap | kSpv, libraryId, &sources},
        {ShaderType::MESH, sprite | instancing | kSfx | pixelSnap, libraryId, &sources},
        {ShaderType::MESH, sprite | instancing | pixelSnap, 0, nullptr},
        {ShaderType::MESH, sprite | instancing | pixelSnap | kSpv, 0, nullptr},
        {ShaderType::MESH, sprite | instancing | kSfx | pixelSnap | kSpv, libraryId, &sources},
    };
    for (ShaderBackend backend : ShaderPool::getShaderBackends()){
        for (const Variant& variant : variants){
            const ShaderKey key = ShaderPool::getShaderKey(variant.type, variant.properties, variant.id);
            const std::string name = ShaderPool::getShaderStr(variant.type, variant.properties, 0) + (variant.id ? " " + library : std::string()) +
                                     " (" + ShaderPool::getShaderLangStr(backend) + ")";
            ShaderData data;
            std::string error, log;
            ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, variant.sources, data, &error, &log)) << name << ": " << error << "\n" << log;
            EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "") << name;
            if ((variant.properties & (variant.type == ShaderType::DEPTH ? kDepthSpv : kSpv)) && !(variant.properties & instancing)){
                EXPECT_GE(data.getAttrIndex(AttributeType::SNAPPIVOT), 0) << name << " reads no a_snapPivot";
            }
            if (variant.type == ShaderType::MESH && (variant.properties & kSpv) && (variant.properties & instancing)){
                EXPECT_GE(data.getAttrIndex(AttributeType::INSTANCESNAPPIVOT), 0) << name << " reads no i_snapPivot";
            }
            if ((variant.properties & kSfx) && !(variant.properties & instancing)){
                EXPECT_GE(data.getAttrIndex(AttributeType::SPRITEFX), 0) << name << " reads no a_spriteFx";
            }
            if ((variant.properties & kSfx) && (variant.properties & instancing)){
                EXPECT_GE(data.getAttrIndex(AttributeType::INSTANCESPRITEFX), 0) << name << " reads no i_spriteFx";
            }
            if (variant.properties & kSfr){
                EXPECT_GE(data.getAttrIndex(AttributeType::FRAMERECT), 0) << name << " reads no a_frameRect";
            }
        }
    }
}

// what a stage binds, to name the difference when a view variant's bindings differ from its base's
std::string describeBindings(const ShaderData& data){
    std::string out;
    for (const ShaderStage& stage : data.stages){
        out += (stage.type == ShaderStageType::VERTEX) ? "  vs:" : "  fs:";
        for (const ShaderAttr& attr : stage.attributes)
            out += " attr " + attr.name + "@" + std::to_string(attr.location);
        for (const ShaderUniformBlock& block : stage.uniformblocks)
            out += " ub " + block.name + "@" + std::to_string(block.slot) + "/" + std::to_string(block.binding) + "(" + std::to_string(block.sizeBytes) + ")";
        for (const ShaderTexture& texture : stage.textures)
            out += " tex " + texture.name + "@" + std::to_string(texture.slot);
        for (const ShaderSampler& sampler : stage.samplers)
            out += " smp " + sampler.name + "@" + std::to_string(sampler.slot);
        for (const ShaderTextureSamplerPair& pair : stage.textureSamplerPairs)
            out += " pair " + pair.name + "@" + std::to_string(pair.slot);
        out += "\n";
    }
    return out;
}

// scene-rendering-controls R29, D8: the material channel Draw Modes' view of a variant ('Mcv', the
// channel in 56-59) compiles on every backend with its base's bindings (RenderSystem draws it on the
// base's pipeline bindings); the built-in Lit writes the channel, a library shader the stand-in
TEST_F(ShaderVariantTest, MaterialChannelViewKeepsTheBaseBindings){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    EXPECT_EQ(ShaderPool::getMaterialChannelViewProperties(8), shaderPropertyBit(63) | (uint64_t(8) << 56));
    EXPECT_EQ(ShaderPool::getMaterialChannel(ShaderPool::getMaterialChannelViewProperties(7)), 7);
    EXPECT_EQ(ShaderPool::getMaterialChannel(ShaderPool::getVertexColorViewProperties(4)), -1) << "the Vertex Color view is not one";
    EXPECT_EQ(ShaderPool::getShaderPropertyName(ShaderType::MESH, 63, true), "Mcv");

    const std::string library = "library:sprite";
    const CustomShaderSources sources = ShaderVariantCompiler::resolveCustomShaderSources(library,
        [](const std::string&, std::string&){ return false; }, ShaderType::MESH);
    ASSERT_TRUE(sources.valid) << sources.error;
    const uint16_t libraryId = ShaderPool::registerCustomShader(library);
    EXPECT_TRUE(ShaderVariantCompiler::hasMaterialChannelHook(nullptr)) << "mesh.frag carries the hook";
    EXPECT_FALSE(ShaderVariantCompiler::hasMaterialChannelHook(&sources)) << "a library shader draws the stand-in";
    CustomShaderSources fork;
    fork.valid = true;
    fork.fragFile = "shaders/myLit.frag";
    fork.files[fork.fragFile] = ShaderVariantCompiler::getLibrarySources().at("mesh.frag");
    EXPECT_TRUE(ShaderVariantCompiler::hasMaterialChannelHook(&fork)) << "a fork of mesh.frag keeps it";

    // lit: uv1, pixel lights, normals, a normal map and tangents; unlit: a sprite (uv1, vertex colour 4)
    const uint64_t lit = shaderPropertyBit(1) | shaderPropertyBit(3) | shaderPropertyBit(6) | shaderPropertyBit(7) | shaderPropertyBit(8);
    const uint64_t unlit = shaderPropertyBit(0) | shaderPropertyBit(1) | shaderPropertyBit(10);
    // (the channels that read most: Normals the normal map, Mipmaps the derivatives and textureSize,
    // Unlit the emission; the stand-in is one for every channel)
    struct Base { uint64_t properties; uint16_t id; const CustomShaderSources* sources; std::vector<int> channels; };
    const Base bases[] = {{lit, 0, nullptr, {2, 7}}, {unlit, 0, nullptr, {0, 7}}, {unlit, libraryId, &sources, {1}}};
    for (ShaderBackend backend : ShaderPool::getShaderBackends()){
        for (const Base& base : bases){
            ShaderData baseData;
            std::string error, log;
            ASSERT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, base.properties, base.id), backend, base.sources,
                                                       baseData, &error, &log)) << error << "\n" << log;
            for (int channel : base.channels){
                const uint64_t properties = base.properties | ShaderPool::getMaterialChannelViewProperties(channel);
                const std::string name = ShaderPool::getShaderStr(ShaderType::MESH, properties, 0) + (base.id ? " " + library : std::string()) +
                                         " (" + ShaderPool::getShaderLangStr(backend) + ")";
                ShaderData view;
                ASSERT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::MESH, properties, base.id), backend, base.sources,
                                                           view, &error, &log)) << name << ": " << error << "\n" << log;
                EXPECT_TRUE(RenderSystem::sameLodFadeBindings(baseData, view)) << name << " binds other slots than its base\nbase:\n"
                                                                                << describeBindings(baseData) << "view:\n" << describeBindings(view);
                EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(view), "") << name;
            }
        }
    }

    // the stand-in only where the hook is missing (the preprocessed source spells its colour out)
    std::string vertex, fragment, error;
    const uint64_t view = ShaderPool::getMaterialChannelViewProperties(1);
    ASSERT_TRUE(ShaderVariantCompiler::preprocess(ShaderPool::getShaderKey(ShaderType::MESH, lit | view, 0), ShaderBackend::GLCore, nullptr,
                                                  vertex, fragment, &error)) << error;
    EXPECT_EQ(fragment.find("0.25, 0.28, 0.33"), std::string::npos) << "the built-in Lit writes the channel";
    ASSERT_TRUE(ShaderVariantCompiler::preprocess(ShaderPool::getShaderKey(ShaderType::MESH, unlit | view, libraryId), ShaderBackend::GLCore, &sources,
                                                  vertex, fragment, &error)) << error;
    EXPECT_NE(fragment.find("0.25, 0.28, 0.33"), std::string::npos) << "library:sprite draws the stand-in";
}

}  // namespace ShaderVariantTest_cpp
