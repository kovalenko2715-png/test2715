// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Text Mesh drawn (docs/specs/S107-text-mesh.md R5-R9, AC4-AC8, AC12; D1a T1-T4): text
// in the world sorts with the transparent objects (a transparent quad behind it shows through its
// glyph gaps, one in front tints it, an opaque cube hides it), writes no depth (a transparent
// quad drawn after it, behind it, still shows in the gaps), stays sharp magnified (the 48 px
// distance field: a stem's edge ramp of at most 2 px), turns to the camera with the Transform's
// Billboard, is culled on its bounds, draws alone (one draw, two with an outline), is fogged and
// graded as the meshes around it, and costs nothing disabled. Goldens:
// engine/tests/core/golden/text_mesh_*.png (JASPER_TEST_UPDATE_GOLDEN=1 writes them on glcore).
// glcore and Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "SceneSettings.h"
#include "component/FogComponent.h"
#include "component/MeshComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/Transform.h"
#include "component/UIComponent.h"
#include "object/Camera.h"
#include "object/GameObject.h"
#include "object/Primitive.h"
#include "picking/PickTypes.h"
#include "picking/SceneBvh.h"
#include "pool/ShaderPool.h"
#include "render/DrawBatcher.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/UISystem.h"
#include "support/AllocationCounter.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace TextMeshGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    constexpr int TEXT_MESH_VIEW_W = 160;
    constexpr int TEXT_MESH_VIEW_H = 120;

    std::vector<uint8_t> readView(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        return rgba;
    }

    struct Pixel { int r, g, b; };

    Pixel pixelAt(const std::vector<uint8_t>& rgba, int x, int y){
        const size_t i = ((size_t)y * TEXT_MESH_VIEW_W + (size_t)x) * 4;
        return {rgba[i], rgba[i + 1], rgba[i + 2]};
    }

    bool isWhite(const Pixel& p){ return p.r > 220 && p.g > 220 && p.b > 220; }

    // a UI variant bit by its name ("Wld", "Pcl"); 0 on a tree without it
    uint64_t uiBit(const char* name){
        ShaderKey key;
        return ShaderPool::parseShaderStr(std::string("ui_") + name, key) ? ShaderPool::getPropertiesFromKey(key) : uint64_t(0);
    }

    int channelDifference(const Pixel& a, const Pixel& b){
        return std::max(std::abs(a.r - b.r), std::max(std::abs(a.g - b.g), std::abs(a.b - b.b)));
    }
    bool isBlack(const Pixel& p){ return p.r < 12 && p.g < 12 && p.b < 12; }

    // the pixels of a region (x0..x1, y0..y1, rows top first) that pass a test
    template<typename Test>
    int countIn(const std::vector<uint8_t>& rgba, int x0, int y0, int x1, int y1, Test test){
        int count = 0;
        for (int y = y0; y < y1; y++){
            for (int x = x0; x < x1; x++){
                if (test(pixelAt(rgba, x, y)))
                    count++;
            }
        }
        return count;
    }

    class TextMeshGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override{
            GpuEnvironment::setView(TEXT_MESH_VIEW_W, TEXT_MESH_VIEW_H, TEXT_MESH_VIEW_W, TEXT_MESH_VIEW_H, Scaling::STRETCH);
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPerspective(45.0f, (float)TEXT_MESH_VIEW_W / (float)TEXT_MESH_VIEW_H, 0.05f, 100.0f);
            camera.setPosition(0.0f, 0.0f, 4.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            GpuEnvironment::resetView();
        }

        // a Text Mesh as a scene or a script makes one: no RectTransform, centred on its origin
        Entity textMesh(const std::string& content, unsigned int fontSize, const Vector3& position){
            const Entity entity = scene.createEntity();
            Transform transform;
            transform.position = position;
            scene.addComponent<Transform>(entity, transform);
            scene.addComponent<UIComponent>(entity, {});
            TextComponent text;
            text.text = content;
            text.fontSize = fontSize;
            text.anchorHorizontal = TextAnchorHorizontal::CENTER;
            text.anchorVertical = TextAnchorVertical::MIDDLE;
            scene.addComponent<TextComponent>(entity, text);
            scene.addComponent<TextMeshComponent>(entity, {});
            return entity;
        }

        bool render(){
            Scene* current = &scene;
            const bool loaded = GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
            GpuEnvironment::drawFrames(2);
            return loaded;
        }

        // a fog over the whole view (an exponential one, or a Height fog round the text)
        Entity addFog(FogType type){
            const Entity entity = scene.createEntity();
            FogComponent fog;
            fog.type = type;
            fog.density = 0.25f;
            fog.color = Vector3(0.1f, 0.3f, 0.8f);
            fog.attenuationDistance = 6.0f;
            fog.baseHeight = 2.0f;
            fog.maximumHeight = 4.0f;
            scene.addComponent<FogComponent>(entity, fog);
            return entity;
        }

        // until the text draws with these variant bits (a change of the scene's fog or post colour
        // reaches it once its new variant is built)
        bool waitForBits(Entity entity, uint64_t bits, uint64_t mask){
            Scene* current = &scene;
            const bool reached = GpuEnvironment::runFrames([current, entity, bits, mask](){
                const UIComponent& ui = current->getComponent<UIComponent>(entity);
                return current->getSystem<RenderSystem>()->isAllLoaded() && ui.loaded && (ui.shaderProperties & mask) == bits;
            });
            GpuEnvironment::drawFrames(2);
            return reached;
        }

        uint32_t draws(){
            GpuEnvironment::drawFrames(1);
            return Engine::getFrameStats().drawCalls;
        }
    };

}

// R5, R6 (AC4; T1, T2): back quad (green, transparent), the text, front quad (blue, transparent,
// over the top half) and an opaque red cube over the right part. Far to near: the green shows in
// every glyph gap (no black left of the cube), the blue tints the text (no pure white above the
// middle), the cube hides it (no white, no green right of it). Then the back quad drawn after the
// text (its sort priority): the gaps still show it, as the text wrote no depth. Red: the UI path
// (hierarchy order before the transparent objects, depth write on) leaves black gaps
TEST_F(TextMeshGpu, DepthAndSorting){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    Primitive back(&scene);
    back.createBox(10.0f, 10.0f, 0.01f);
    back.setPosition(0.0f, 0.0f, -0.5f);
    back.setColor(0.0f, 1.0f, 0.0f, 0.5f);
    Primitive front(&scene);
    front.createBox(10.0f, 5.0f, 0.01f);
    front.setPosition(0.0f, 2.5f, 1.0f);
    front.setColor(0.0f, 0.0f, 1.0f, 0.5f);
    Primitive cube(&scene);
    cube.createBox(2.0f, 3.0f, 0.2f);
    cube.setPosition(1.6f, 0.0f, 0.5f);
    cube.setColor(1.0f, 0.0f, 0.0f);
    textMesh("HHHHHHH", 100, Vector3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(render());

    std::vector<uint8_t> rgba = readView();
    const int middle = TEXT_MESH_VIEW_H / 2;
    // the text's left part (left of the cube, below the front quad): white glyphs, green gaps
    const int textLeft = countIn(rgba, 0, middle + 2, 70, TEXT_MESH_VIEW_H, isWhite);
    EXPECT_GT(textLeft, 40) << "the text shows left of the cube";
    EXPECT_EQ(countIn(rgba, 0, 0, 70, TEXT_MESH_VIEW_H, isBlack), 0) << "a glyph gap hides the quad behind the text";
    // above the middle the front quad tints it
    EXPECT_EQ(countIn(rgba, 0, 0, TEXT_MESH_VIEW_W, middle - 2, isWhite), 0) << "the front quad is drawn after the text";
    EXPECT_GT(countIn(rgba, 0, 0, 70, middle - 2, [](const Pixel& p){ return p.r > 90 && p.b > 200; }), 20)
        << "the text shows through the front quad";
    // the cube hides it (its middle, clear of the front quad)
    const auto underCube = [](const Pixel& p){ return p.g > 60; };
    EXPECT_EQ(countIn(rgba, 128, middle + 2, 150, middle + 20, underCube), 0) << "the opaque cube is in front of the text and the quad";
    EXPECT_GOLDEN("text_mesh_depth_sorting");

    // drawn after the text though behind it: still in the gaps (no depth written there)
    scene.getComponent<MeshComponent>(back.getEntity()).transparentSortPriority = 1;
    scene.getComponent<MeshComponent>(front.getEntity()).transparentSortPriority = 2;
    ASSERT_TRUE(render());
    rgba = readView();
    EXPECT_EQ(countIn(rgba, 0, middle + 2, 70, TEXT_MESH_VIEW_H, isBlack), 0) << "the text wrote depth over its glyph boxes";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R4 (AC6): magnified about twelve times (Font Size 20, 0.2 m, 0.15 m from the eye), a stem's edge
// stays within 2 px (the 48 px distance field, antialiased over a screen pixel); minified to a
// pixel-wide stem the text still draws. Red: a bitmap atlas at the font size blurs over the magnification
TEST_F(TextMeshGpu, SharpWhenMagnified){
    JASPER_REQUIRE_GPU();
    textMesh("I", 20, Vector3(0.0f, 0.0f, 0.0f));
    camera.setPosition(0.0f, 0.0f, 0.15f);
    ASSERT_TRUE(render());
    std::vector<uint8_t> rgba = readView();
    const int row = TEXT_MESH_VIEW_H / 2;
    // the first edge from the left: dark to bright along the middle row
    int firstLit = -1, lastDark = -1, bright = 0;
    for (int x = 0; x < TEXT_MESH_VIEW_W; x++){
        const Pixel p = pixelAt(rgba, x, row);
        if (p.r < 25 && firstLit < 0)
            lastDark = x;
        if (p.r > 25 && firstLit < 0)
            firstLit = x;
        if (p.r > 230)
            bright++;
    }
    ASSERT_GE(firstLit, 0) << "the stem is in view";
    ASSERT_GE(bright, 12) << "magnified: the stem is at least 12 px wide";
    int ramp = 0;
    for (int x = lastDark + 1; x < TEXT_MESH_VIEW_W && pixelAt(rgba, x, row).r <= 230; x++)
        ramp++;
    EXPECT_LE(ramp, 2) << "the edge spreads over " << ramp << " px";
    EXPECT_GOLDEN("text_mesh_magnified");

    // minified (its stem about a pixel wide) it still draws
    camera.setPosition(0.0f, 0.0f, 2.5f);
    ASSERT_TRUE(render());
    rgba = readView();
    EXPECT_GT(countIn(rgba, 0, 0, TEXT_MESH_VIEW_W, TEXT_MESH_VIEW_H, [](const Pixel& p){ return p.r > 40; }), 0) << "minified it still draws";
}

// R3: y up in the world, read from the front: a "T" has its bar at the top of its ink, its stem
// at the bottom (an upside-down layout swaps them)
TEST_F(TextMeshGpu, UprightInTheWorld){
    JASPER_REQUIRE_GPU();
    textMesh("T", 100, Vector3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(render());
    const std::vector<uint8_t> rgba = readView();
    int top = -1, bottom = -1;
    for (int y = 0; y < TEXT_MESH_VIEW_H; y++){
        if (countIn(rgba, 0, y, TEXT_MESH_VIEW_W, y + 1, isWhite) > 0){
            if (top < 0) top = y;
            bottom = y;
        }
    }
    ASSERT_GE(top, 0) << "the T draws";
    ASSERT_GT(bottom - top, 10);
    const int bar = countIn(rgba, 0, top + 1, TEXT_MESH_VIEW_W, top + 2, isWhite);
    const int stem = countIn(rgba, 0, bottom - 1, TEXT_MESH_VIEW_W, bottom, isWhite);
    EXPECT_GT(bar, stem * 2) << "the bar (" << bar << " px) is at the top, the stem (" << stem << " px) below";
}

// R9 (AC7): with the Transform's Billboard it faces a camera 60 degrees to the side as it faces one
// in front; without, it shows about half its width
TEST_F(TextMeshGpu, BillboardFacesTheCamera){
    JASPER_REQUIRE_GPU();
    const Entity entity = textMesh("HELLO", 60, Vector3(0.0f, 0.0f, 0.0f));
    const auto lit = [this](){
        const std::vector<uint8_t> rgba = readView();
        return countIn(rgba, 0, 0, TEXT_MESH_VIEW_W, TEXT_MESH_VIEW_H, [](const Pixel& p){ return p.r > 128; });
    };
    ASSERT_TRUE(render());
    const int headOn = lit();
    ASSERT_GT(headOn, 100);

    const float angle = 60.0f * 3.14159265f / 180.0f;
    camera.setPosition(4.0f * std::sin(angle), 0.0f, 4.0f * std::cos(angle));
    ASSERT_TRUE(render());
    const int turnedAway = lit();
    EXPECT_LT(turnedAway, headOn * 0.7) << "without Billboard it is seen at 60 degrees";

    GameObject(&scene, entity).setBillboard(true);
    // (the setter leaves the Transform as it is: the next move turns it)
    scene.getComponent<Transform>(entity).needUpdate = true;
    ASSERT_TRUE(render());
    EXPECT_GT(lit(), headOn * 0.85) << "with Billboard it faces the camera";
    EXPECT_GOLDEN("text_mesh_billboard");
}

// R8 (AC5): a white Text Mesh and a white quad beside it at the same depth (unlit: the scene has no
// light) take the same colour within 2/255: in exponential fog, then also through ACES with
// exposure and a grade (the post-processing colour in the shaders), then in Height fog. The Fog
// and the post colour reach a Text Mesh drawn before them once its variant is built, and the
// shader warmup predicts that variant. Red: ui.frag's plain linearTosRGB keeps the text white
TEST_F(TextMeshGpu, FogAndPostColor){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    Primitive quad(&scene);
    quad.createBox(1.0f, 1.0f, 0.01f);
    quad.setPosition(-0.9f, 0.0f, -0.005f);
    quad.setColor(1.0f, 1.0f, 1.0f);
    const Entity text = textMesh("HH", 100, Vector3(0.9f, 0.0f, 0.0f));
    ASSERT_TRUE(render());
    const int quadX = 47, quadY = TEXT_MESH_VIEW_H / 2;

    // the glyphs' inner pixels: full white without fog
    std::vector<uint8_t> rgba = readView();
    std::vector<std::pair<int, int>> inner;
    for (int y = 0; y < TEXT_MESH_VIEW_H; y++){
        for (int x = TEXT_MESH_VIEW_W / 2 + 4; x < TEXT_MESH_VIEW_W; x++){
            const Pixel p = pixelAt(rgba, x, y);
            if (p.r >= 254 && p.g >= 254 && p.b >= 254)
                inner.push_back({x, y});
        }
    }
    ASSERT_GE(inner.size(), 10u) << "the glyphs have inner pixels";
    ASSERT_GE(pixelAt(rgba, quadX, quadY).r, 254) << "the quad is white without fog";

    const uint64_t fogBit = uiBit("Wld");
    const uint64_t postBit = uiBit("Pcl");
    const uint64_t worldBits = fogBit | postBit;
    // the text matches the quad wherever its glyphs are solid
    auto expectLikeTheQuad = [&](const char* label){
        rgba = readView();
        const Pixel reference = pixelAt(rgba, quadX, quadY);
        int worst = 0;
        Pixel worstPixel = reference;
        for (const auto& [x, y] : inner){
            const Pixel p = pixelAt(rgba, x, y);
            if (channelDifference(p, reference) > worst){
                worst = channelDifference(p, reference);
                worstPixel = p;
            }
        }
        EXPECT_LE(worst, 2) << label << ": quad (" << reference.r << ", " << reference.g << ", " << reference.b << "), text ("
                            << worstPixel.r << ", " << worstPixel.g << ", " << worstPixel.b << ")";
        return reference;
    };

    const Entity fog = addFog(FogType::EXPONENTIAL);
    EXPECT_TRUE(waitForBits(text, fogBit, worldBits)) << "the Fog reaches the Text Mesh";
    const Pixel fogged = expectLikeTheQuad("exponential fog");
    EXPECT_LT(fogged.r, 200) << "the fog tints the quad";

    PostProcessingSettings settings = scene.getPostProcessing();
    settings.tonemap = TonemapMode::ACES;
    settings.exposure = 0.5f;
    settings.saturation = 0.6f;
    scene.setPostProcessing(settings);
    EXPECT_TRUE(waitForBits(text, fogBit | postBit, worldBits)) << "the post colour reaches the Text Mesh";
    const Pixel graded = expectLikeTheQuad("exponential fog, ACES and a grade");
    EXPECT_GT(channelDifference(graded, fogged), 4) << "the post colour changes the quad";
    EXPECT_GOLDEN("text_mesh_fog_post");

    // the warmup predicts the variant it draws with
    std::vector<ShaderKey> keys;
    scene.getSystem<RenderSystem>()->getShaderVariants(text, keys);
    const UIComponent& ui = scene.getComponent<UIComponent>(text);
    EXPECT_NE(std::find(keys.begin(), keys.end(), ShaderPool::getShaderKey(ShaderType::UI, ui.shaderProperties, ui.customShaderId)), keys.end())
        << ShaderPool::getShaderStr(ShaderType::UI, ui.shaderProperties) << " is not predicted";

    scene.getComponent<FogComponent>(fog).type = FogType::HEIGHT;
    ASSERT_TRUE(render());
    expectLikeTheQuad("Height fog and the post colour");

    // without fog and post colour it goes back to the plain variant
    scene.destroyEntity(fog);
    scene.setPostProcessing(PostProcessingSettings());
    EXPECT_TRUE(waitForBits(text, 0, worldBits)) << "back to the plain variant";
    EXPECT_GE(pixelAt(readView(), inner.front().first, inner.front().second).r, 254);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R2, R8: with Receive Fog off the text keeps its colour in the fog (its variant has no 'Wld'); turned
// on, it is fogged once its variant is built
TEST_F(TextMeshGpu, ReceiveFogOff){
    JASPER_REQUIRE_GPU();
    const Entity text = textMesh("HH", 100, Vector3(0.0f, 0.0f, 0.0f));
    scene.getComponent<TextMeshComponent>(text).receiveFog = false;
    addFog(FogType::EXPONENTIAL);
    ASSERT_TRUE(render());
    const uint64_t fogBit = ShaderPool::getUIWorldFogProperty();
    EXPECT_EQ(scene.getComponent<UIComponent>(text).shaderProperties & fogBit, 0u);
    const auto brightest = [this](){
        const std::vector<uint8_t> rgba = readView();
        int best = 0;
        for (int y = 0; y < TEXT_MESH_VIEW_H; y++){
            for (int x = 0; x < TEXT_MESH_VIEW_W; x++)
                best = std::max(best, pixelAt(rgba, x, y).r);
        }
        return best;
    };
    EXPECT_GE(brightest(), 254) << "not fogged";

    scene.getComponent<TextMeshComponent>(text).receiveFog = true;
    EXPECT_TRUE(waitForBits(text, fogBit, fogBit));
    EXPECT_LT(brightest(), 200) << "fogged";
}

// Zero cost (AC11 for 2a): a scene without a Text Mesh queues none, draws what its own objects need,
// and its frames and UI updates allocate nothing more than with a disabled Text Mesh or one removed;
// the UI update's Text Mesh pass over no Text Mesh allocates nothing at all. Red: a Text Mesh that
// draws adds its queue entry and its draw
TEST_F(TextMeshGpu, NoTextMeshCostsNothing){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    cube.createBox(1.0f, 1.0f, 1.0f);
    cube.setColor(1.0f, 0.0f, 0.0f);
    Primitive glass(&scene);
    glass.createBox(3.0f, 3.0f, 0.01f);
    glass.setPosition(0.0f, 0.0f, 1.0f);
    glass.setColor(0.0f, 0.0f, 1.0f, 0.5f);
    // (in fog with the post-processing colour: a Text Mesh's fog and post colour add no draw or pass)
    addFog(FogType::EXPONENTIAL);
    PostProcessingSettings settings = scene.getPostProcessing();
    settings.tonemap = TonemapMode::ACES;
    scene.setPostProcessing(settings);
    struct Cost { uint32_t queued; uint32_t draws; uint64_t frameAllocations; uint64_t uiAllocations; };
    RenderSystem* renderSystem = scene.getSystem<RenderSystem>().get();
    UISystem* ui = scene.getSystem<UISystem>().get();
    auto cost = [&](){
        EXPECT_TRUE(render());
        GpuEnvironment::drawFrames(2);
        Cost c{renderSystem->getTextMeshesQueued(), Engine::getFrameStats().drawCalls, UINT64_MAX, UINT64_MAX};
        for (int i = 0; i < 5; i++){
            testsupport::ThreadAllocationCount frame;
            Engine::systemDraw();
            c.frameAllocations = std::min(c.frameAllocations, frame.count());
            testsupport::ThreadAllocationCount update;
            ui->update(0);
            c.uiAllocations = std::min(c.uiAllocations, update.count());
        }
        return c;
    };

    const Cost none = cost();
    EXPECT_EQ(none.queued, 0u) << "no Text Mesh, no queue entry";
    if (testsupport::countsAllocations()){
        EXPECT_EQ(none.uiAllocations, 0u) << "the UI update over no Text Mesh allocates nothing";
    }

    // a disabled one: the same queue, draws and allocations
    const Entity entity = textMesh("Sign", 40, Vector3(0.0f, 0.0f, 0.0f));
    scene.getComponent<TextMeshComponent>(entity).enabled = false;
    const Cost disabled = cost();
    EXPECT_EQ(disabled.queued, 0u);
    EXPECT_EQ(disabled.draws, none.draws);
    if (testsupport::countsAllocations()){
        EXPECT_LE(disabled.frameAllocations, none.frameAllocations);
        EXPECT_EQ(disabled.uiAllocations, 0u);
    }

    // enabled: one entry, one draw more
    scene.getComponent<TextMeshComponent>(entity).enabled = true;
    const Cost drawn = cost();
    EXPECT_EQ(drawn.queued, 1u);
    EXPECT_EQ(drawn.draws, none.draws + 1);

    // removed: back to the scene without one
    scene.destroyEntity(entity);
    const Cost removed = cost();
    EXPECT_EQ(removed.queued, 0u);
    EXPECT_EQ(removed.draws, none.draws);
    if (testsupport::countsAllocations()){
        EXPECT_LE(removed.frameAllocations, none.frameAllocations);
        EXPECT_EQ(removed.uiAllocations, 0u);
    }
    std::printf("[cost] no Text Mesh: %u draws, %llu allocations a frame, %llu a UI update\n", none.draws,
                (unsigned long long)none.frameAllocations, (unsigned long long)none.uiAllocations);
}

// R7, T4 (AC8): one draw of its own, none outside the frustum, disabled or absent; an outline is
// the two-layer draw; never in a UI batch
TEST_F(TextMeshGpu, DrawsAloneAndCulled){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(render());
    const uint32_t none = draws();

    const Entity entity = textMesh("Sign", 40, Vector3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(render());
    EXPECT_EQ(draws(), none + 1);
    EXPECT_EQ(scene.getSystem<RenderSystem>()->getBatchEligibility(entity), BatchBreak::INELIGIBLE_TEXT_MESH);

    TextComponent& text = scene.getComponent<TextComponent>(entity);
    text.outlineWidth = 2.0f;
    text.outlineColor = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    ASSERT_TRUE(render());
    EXPECT_EQ(draws(), none + 2) << "the outlines, then the faces";

    // behind the camera
    scene.getComponent<Transform>(entity).position = Vector3(0.0f, 0.0f, 10.0f);
    scene.getComponent<Transform>(entity).needUpdate = true;
    ASSERT_TRUE(render());
    EXPECT_EQ(draws(), none);

    scene.getComponent<Transform>(entity).position = Vector3(0.0f, 0.0f, 0.0f);
    scene.getComponent<Transform>(entity).needUpdate = true;
    scene.getComponent<TextMeshComponent>(entity).enabled = false;
    ASSERT_TRUE(render());
    EXPECT_EQ(draws(), none);
}

// R7, R20 (S107 PR 3): the Scene view picks a Text Mesh by its glyph bounds, in metres. A ray
// through its middle hits it, one beside its box (where a UI Text of the same Font Size, laid out
// in canvas pixels, would still reach) does not; after Pixels Per Unit halves, the text is twice as
// wide and that ray hits it too. A pin: picking reads the bounds PR 2a stores in metres
TEST_F(TextMeshGpu, PickedByItsGlyphBounds){
    JASPER_REQUIRE_GPU();
    const Entity entity = textMesh("Sign", 40, Vector3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(render());
    const float halfWidth = scene.getComponent<UIComponent>(entity).worldAABB.getHalfSize().x;
    ASSERT_GT(halfWidth, 0.05f);
    ASSERT_LT(halfWidth, 2.0f) << "the bounds are metres, not text units";

    // whether a ray down -Z at x, from in front of the text, meets it
    auto hits = [this, entity](float x){
        PickFilter filter;
        std::vector<PickHit> out;
        scene.getPickBvh().raycast(Vector3(x, 0.0f, 2.0f), Vector3(0.0f, 0.0f, -1.0f), 4.0f, filter, out, true);
        return std::any_of(out.begin(), out.end(), [entity](const PickHit& hit){ return hit.entity == entity; });
    };
    EXPECT_TRUE(hits(0.0f));
    const float beside = halfWidth * 1.5f;
    EXPECT_FALSE(hits(beside)) << "beside the box at x " << beside;

    scene.getComponent<TextMeshComponent>(entity).pixelsPerUnit = 50.0f;
    ASSERT_TRUE(render());
    EXPECT_TRUE(hits(beside)) << "twice as wide at half the Pixels Per Unit";
}

// D1a T6: the variant a Text Mesh loads (its vector font as a distance field, outline or not) is
// the one the prewarm predicts, so it never waits on a stand-in; no GPU needed
TEST(TextMeshVariants, PrewarmPredictsTheDistanceField){
    Scene scene;
    const Entity entity = scene.createEntity();
    scene.addComponent<Transform>(entity, {});
    UIComponent ui;
    ui.texture.setId("text-mesh-atlas");
    scene.addComponent<UIComponent>(entity, ui);
    scene.addComponent<TextComponent>(entity, {});
    std::vector<ShaderKey> keys;
    scene.getSystem<RenderSystem>()->getShaderVariants(entity, keys);
    const ShaderKey canvas = ShaderPool::getShaderKey(ShaderType::UI, ShaderPool::getUIProperties(false, true, false, false, false));
    const ShaderKey world = ShaderPool::getShaderKey(ShaderType::UI, ShaderPool::getUIProperties(false, true, false, false, true));
    EXPECT_NE(std::find(keys.begin(), keys.end(), canvas), keys.end()) << "a plain UI Text: its bitmap atlas";

    scene.addComponent<TextMeshComponent>(entity, {});
    keys.clear();
    scene.getSystem<RenderSystem>()->getShaderVariants(entity, keys);
    EXPECT_NE(std::find(keys.begin(), keys.end(), world), keys.end()) << "a Text Mesh: the distance field";
    EXPECT_EQ(std::find(keys.begin(), keys.end(), canvas), keys.end());
}

// AC12: 200 static Text Meshes of 30 characters: the UI update that keeps them (no layout, no
// upload) within 0.15 ms on the CI runner (perfSlack()), and their frame cost, one draw each
// (printed; mobile and web are measured by hand)
TEST(TextMeshBenchGpu, TwoHundredStatic){
    JASPER_REQUIRE_GPU();
    GpuEnvironment::setView(TEXT_MESH_VIEW_W, TEXT_MESH_VIEW_H, TEXT_MESH_VIEW_W, TEXT_MESH_VIEW_H, Scaling::STRETCH);
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_PERSPECTIVE);
    camera.setPosition(0.0f, 0.0f, 30.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    camera.activate();
    Engine::setScene(&scene);
    Scene* current = &scene;
    auto frameMs = [](){
        std::vector<double> times;
        for (int i = 0; i < 30; i++){
            const auto start = std::chrono::steady_clock::now();
            GpuEnvironment::drawFrames(1);
            times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::sort(times.begin(), times.end());
        return times[times.size() / 2];
    };
    ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
    const uint32_t emptyDraws = Engine::getFrameStats().drawCalls;
    const double emptyFrame = frameMs();

    for (int i = 0; i < 200; i++){
        const Entity entity = scene.createEntity();
        Transform transform;
        transform.position = Vector3((float)(i % 20) * 1.5f - 15.0f, (float)(i / 20) * 1.2f - 6.0f, 0.0f);
        scene.addComponent<Transform>(entity, transform);
        scene.addComponent<UIComponent>(entity, {});
        TextComponent text;
        text.text = "Price tag number " + std::to_string(1000000000000LL + i);
        scene.addComponent<TextComponent>(entity, text);
        scene.addComponent<TextMeshComponent>(entity, {});
    }
    ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }));
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(Engine::getFrameStats().drawCalls, emptyDraws + 200) << "one draw each";
    const double textFrame = frameMs();

    UISystem* ui = scene.getSystem<UISystem>().get();
    unsigned long builds = 0;
    auto texts = scene.getComponentArray<TextComponent>();
    for (size_t i = 0; i < texts->size(); i++)
        builds += texts->getComponentFromIndex(i).buildCount;
    std::vector<double> updates;
    for (int run = 0; run < 30; run++){
        const auto start = std::chrono::steady_clock::now();
        ui->update(0);
        updates.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    unsigned long after = 0;
    for (size_t i = 0; i < texts->size(); i++)
        after += texts->getComponentFromIndex(i).buildCount;
    EXPECT_EQ(after, builds) << "a static Text Mesh is not laid out again";
    std::sort(updates.begin(), updates.end());
    const double update = updates[updates.size() / 2];
    std::printf("[bench] Text Mesh, 200 static: UI update %.3f ms median (budget 0.15); frame %.3f ms against %.3f ms empty, %u draws\n",
                update, textFrame, emptyFrame, (unsigned)(Engine::getFrameStats().drawCalls - emptyDraws));
    if (testsupport::perfSlack() > 0.0){
        EXPECT_LE(update, 0.15 * testsupport::perfSlack());
    }
    Engine::removeScene(&scene);
    GpuEnvironment::resetView();
}

}  // namespace TextMeshGpuTest_cpp
