// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Visual Effects' GPU services (engine/core/vfx/VfxRender.h; docs/specs/VFX-visual-effects.md
// R14, R18-R20, R34, R50, R53, R57, AC8, AC11, AC19, AC22) on the headless device, through an
// entity-free queue item a test owner draws in: a ring of library:vfx_surface with a ramp and a
// pattern; additive 0, 0.5 and 1 on one pipeline over grey; a hand-made library:vfx_ribbon strip;
// library:vfx_card's chroma and luma keys; an occluder that hides a surface and writes no colour;
// the screen pass drawn only while something is live (one draw, and one frame copy for an Impact
// Frame); each overlay kind in its ink; and nothing at all for a scene without an effect. The
// overlay caps and the requests' lifetime are CPU tests of the collector. Goldens: glcore, matched
// on Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "pool/ShaderPool.h"
#include "subsystem/RenderSystem.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "vfx/VfxRender.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace VfxRenderGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    constexpr int VIEW = 128;

    // an owner of one effect instance: one queue item, its layers drawn by `draw`
    class TestEffect : public vfx::VfxQueueSource, public vfx::VfxDrawable {
    public:
        std::vector<vfx::VfxQueueItem> items;
        std::function<void(vfx::VfxDrawContext&)> draw;
        int drawCalls = 0;

        void show(bool visible){
            items.clear();
            if (visible){
                vfx::VfxQueueItem item;
                item.drawable = this;
                items.push_back(item);
            }
        }

        const std::vector<vfx::VfxQueueItem>& vfxQueueItems() const override{
            return items;
        }

        bool mayDrawImpactFrames() const override{
            return true;
        }

        void drawVfx(vfx::VfxDrawContext& context) override{
            drawCalls++;
            if (draw)
                draw(context);
        }
    };

    std::vector<uint8_t> readTarget(){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        return rgba;
    }

    // a pixel at world (x, y): one world unit per pixel, the view centred on the origin
    const uint8_t* pixelAt(const std::vector<uint8_t>& rgba, float x, float y){
        const int column = std::min(std::max((int)std::floor(x + VIEW * 0.5f), 0), VIEW - 1);
        const int row = std::min(std::max((int)std::floor(VIEW * 0.5f - y), 0), VIEW - 1);
        return &rgba[((size_t)row * VIEW + (size_t)column) * 4];
    }

    // pixels whose colour is not the background's
    size_t countChanged(const std::vector<uint8_t>& rgba, const uint8_t background[3]){
        size_t changed = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if (std::abs(rgba[i] - background[0]) > 12 || std::abs(rgba[i + 1] - background[1]) > 12 || std::abs(rgba[i + 2] - background[2]) > 12)
                changed++;
        }
        return changed;
    }

    // pixels whose red channel dominates (an overlay inked red)
    size_t countRed(const std::vector<uint8_t>& rgba){
        size_t red = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4){
            if (rgba[i] > 120 && rgba[i + 1] < 80 && rgba[i + 2] < 80)
                red++;
        }
        return red;
    }

    // a ring in the XY plane facing the camera: u around, v from inner (0) to outer (1)
    std::shared_ptr<vfx::SurfaceGeometry> makeRing(float inner, float outer, int segments){
        std::vector<vfx::SurfaceVertex> vertices;
        std::vector<uint32_t> indices;
        for (int i = 0; i <= segments; i++){
            const float u = (float)i / (float)segments;
            const float angle = u * 6.28318530718f;
            for (int side = 0; side < 2; side++){
                const float radius = side ? outer : inner;
                vertices.push_back({Vector3(std::cos(angle) * radius, std::sin(angle) * radius, 0.0f), Vector3(0.0f, 0.0f, 1.0f),
                                    Vector2(u, (float)side)});
            }
        }
        for (int i = 0; i < segments; i++){
            const uint32_t a = (uint32_t)(2 * i);
            indices.insert(indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
        }
        std::shared_ptr<vfx::SurfaceGeometry> geometry = std::make_shared<vfx::SurfaceGeometry>();
        geometry->set(vertices, indices);
        return geometry;
    }

    std::shared_ptr<vfx::SurfaceGeometry> makeQuad(){
        std::vector<vfx::SurfaceVertex> vertices;
        std::vector<uint32_t> indices;
        vfx::SurfaceGeometry::buildQuad(vertices, indices);
        std::shared_ptr<vfx::SurfaceGeometry> geometry = std::make_shared<vfx::SurfaceGeometry>();
        geometry->set(vertices, indices);
        return geometry;
    }

    // a quad of width x height at (x, y, z)
    Matrix4 quadModel(float x, float y, float z, float width, float height){
        return Matrix4::translateMatrix(Vector3(x, y, z)) * Matrix4::scaleMatrix(Vector3(width, height, 1.0f));
    }

    // every row the same colour (64 x rows RGBA8)
    void fillRamp(vfx::RampTexture& atlas, int rows, uint8_t r, uint8_t g, uint8_t b){
        std::vector<uint8_t> pixels((size_t)rows * vfx::RampTexture::WIDTH * 4);
        for (size_t i = 0; i < pixels.size(); i += 4){
            pixels[i] = r;
            pixels[i + 1] = g;
            pixels[i + 2] = b;
            pixels[i + 3] = 255;
        }
        atlas.setPixels(rows, pixels.data());
    }

    // a surface that shows its ramp's colour whole: no pattern, nothing eroded, no fades, no boost
    vfx::SurfaceDraw solidSurface(vfx::RampTexture& atlas, const Matrix4& model, float additive){
        vfx::SurfaceDraw draw;
        draw.model = model;
        draw.surface.ramp = &atlas;
        draw.surface.cutoff = 0.0f;
        draw.surface.fill = 1.0f;
        draw.surface.edgeBoost = 0.0f;
        draw.surface.core = 0.0f;
        draw.surface.intensity = 1.0f;
        draw.surface.gradientSource = vfx::GradientSource::Life;
        draw.surface.additive = additive;
        draw.fadeStart = 0.0f;
        draw.fadeEnd = 0.0f;
        return draw;
    }

    class VfxGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        TestEffect effect;

        void SetUp() override{
            GpuEnvironment::setView(VIEW, VIEW, VIEW, VIEW, Scaling::STRETCH);
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            // one world unit is one pixel
            camera.setType(CameraType::CAMERA_ORTHO);
            camera.setOrtho(-64.0f, 64.0f, -64.0f, 64.0f, 1.0f, 300.0f);
            camera.setPosition(0.0f, 0.0f, 100.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
            vfx::ScreenCollector::instance().clear();
        }

        void TearDown() override{
            renderSystem()->setVfxQueueSource(nullptr);
            vfx::ScreenCollector::instance().clear();
            Engine::removeScene(&scene);
            GpuEnvironment::resetView();
        }

        RenderSystem* renderSystem(){
            return scene.getSystem<RenderSystem>().get();
        }

        // frames until `ready` (the layers' loads and shaders), then two more
        bool render(std::function<bool()> ready){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current, ready](){
                return current->getSystem<RenderSystem>()->isAllLoaded() && ready();
            });
        }

        // the effect drawn for the frames to settle, its owner's draw function each frame
        void attach(std::function<void(vfx::VfxDrawContext&)> draw){
            effect.draw = std::move(draw);
            effect.show(true);
            renderSystem()->setVfxQueueSource(&effect);
        }
    };

}

// AC11 (R57): a scene with no Visual Effect requests no vfx_* variant, makes no pattern texture,
// draws nothing more and has no screen pass. First in the file: no test before it asked for one
TEST_F(VfxGpu, UnusedCostsNothing){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    Primitive cube(&scene);
    cube.createBox(40.0f, 40.0f, 40.0f);
    cube.setColor(1.0f, 0.0f, 0.0f);
    ASSERT_TRUE(render([](){ return true; }));
    const uint32_t draws = Engine::getFrameStats().drawCalls;

    // the same frame with a source that has nothing this frame
    effect.show(false);
    renderSystem()->setVfxQueueSource(&effect);
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(Engine::getFrameStats().drawCalls, draws);
    EXPECT_EQ(effect.drawCalls, 0);
    renderSystem()->setVfxQueueSource(nullptr);

    EXPECT_EQ(vfx::PatternCache::size(), 0u);
    EXPECT_EQ(renderSystem()->getVfxScreenDraws(), 0u);
    EXPECT_EQ(renderSystem()->getVfxScreenCopies(), 0u);
    // no program of any kind was asked for (their keys interned here, nothing built)
    for (bool postColor : {false, true}){
        EXPECT_EQ(ShaderPool::getShaderState(vfx::shaderKeyOf(vfx::DrawKind::Surface, 0, postColor)), ResourceLoadState::NotStarted);
        EXPECT_EQ(ShaderPool::getShaderState(vfx::shaderKeyOf(vfx::DrawKind::Surface, vfx::SurfaceFeature_Pattern, postColor)), ResourceLoadState::NotStarted);
        EXPECT_EQ(ShaderPool::getShaderState(vfx::shaderKeyOf(vfx::DrawKind::Occluder, 0, postColor)), ResourceLoadState::NotStarted);
        EXPECT_EQ(ShaderPool::getShaderState(vfx::shaderKeyOf(vfx::DrawKind::Card, 0, postColor)), ResourceLoadState::NotStarted);
        EXPECT_EQ(ShaderPool::getShaderState(vfx::shaderKeyOf(vfx::DrawKind::Ribbon, 0, postColor)), ResourceLoadState::NotStarted);
    }
    for (uint32_t parts = 1; parts < 16u; parts++)
        EXPECT_EQ(ShaderPool::getShaderState(vfx::screenShaderKey(parts)), ResourceLoadState::NotStarted) << parts;
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R13, R14: a ring with a ramp and a pattern draws its eroded, gradient-mapped surface
TEST_F(VfxGpu, RingWithRampAndPatternDraws){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    std::vector<uint8_t> stripes(64 * 64);
    for (int y = 0; y < 64; y++){
        for (int x = 0; x < 64; x++)
            stripes[(size_t)y * 64 + (size_t)x] = (uint8_t)(((x / 8) % 2) ? 255 : 0);
    }
    std::shared_ptr<Texture> pattern = vfx::PatternCache::put("vfx-test-stripes",
        Texture("vfx-test-stripes", TextureData(64, 64, (unsigned int)stripes.size(), ColorFormat::RED, 1, stripes.data())));
    ASSERT_TRUE(pattern);

    // a ramp from blue to white
    vfx::RampTexture atlas;
    std::vector<uint8_t> ramp((size_t)vfx::RampTexture::WIDTH * 4);
    for (int i = 0; i < vfx::RampTexture::WIDTH; i++){
        const float t = (float)i / (float)(vfx::RampTexture::WIDTH - 1);
        ramp[(size_t)i * 4] = (uint8_t)(60.0f + 195.0f * t);
        ramp[(size_t)i * 4 + 1] = (uint8_t)(90.0f + 165.0f * t);
        ramp[(size_t)i * 4 + 2] = 255;
        ramp[(size_t)i * 4 + 3] = 255;
    }
    atlas.setPixels(1, ramp.data());

    vfx::SurfaceLayerGpu ring;
    ring.geometry = makeRing(20.0f, 50.0f, 64);
    bool drawn = false;
    attach([&](vfx::VfxDrawContext& context){
        vfx::SurfaceDraw draw;
        draw.surface.features = vfx::SurfaceFeature_Pattern;
        draw.surface.pattern = pattern.get();
        draw.surface.tiling = Vector2(8.0f, 1.0f);
        draw.surface.ramp = &atlas;
        draw.surface.intensity = 1.5f;
        drawn = context.drawSurface(ring, draw) || drawn;
    });
    ASSERT_TRUE(render([&](){ return drawn; }));
    const std::vector<uint8_t> rgba = readTarget();
    const uint8_t black[3] = {0, 0, 0};
    EXPECT_GT(countChanged(rgba, black), 1000u) << "the ring shows";
    EXPECT_LT(pixelAt(rgba, 0.0f, 0.0f)[2], 12) << "its hole is empty";
    EXPECT_GOLDEN("vfx_ring");
    // the texture pool keeps the pattern's pixels by id, and they are this test's
    pattern->destroy();
    vfx::PatternCache::clear();
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// AC8: Additive 0, 0.5 and 1 draw with one pipeline, over grey: 0 covers it, 1 adds to it, 0.5
// in between, the shader's (rgb a, a (1 - additive)) on ONE / ONE_MINUS_SRC_ALPHA
TEST_F(VfxGpu, AdditiveIsOneBlendState){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    scene.setBackgroundColor(0.5f, 0.5f, 0.5f, 1.0f);
    vfx::RampTexture atlas;
    fillRamp(atlas, 1, 200, 40, 40);
    vfx::SurfaceLayerGpu plane;
    plane.geometry = makeQuad();
    float additive = 0.0f;
    bool drawn = false;
    attach([&](vfx::VfxDrawContext& context){
        drawn = context.drawSurface(plane, solidSurface(atlas, quadModel(0.0f, 0.0f, 0.0f, 80.0f, 80.0f), additive)) || drawn;
    });
    ASSERT_TRUE(render([&](){ return drawn; }));

    const std::vector<uint8_t> first = readTarget();
    const int grey = pixelAt(first, -60.0f, 60.0f)[1];
    uint32_t pipeline = 0;
    int green[3] = {0, 0, 0};
    const float values[3] = {0.0f, 0.5f, 1.0f};
    for (int i = 0; i < 3; i++){
        additive = values[i];
        GpuEnvironment::drawFrames(2);
        const uint32_t applied = plane.render.getAppliedPipelineId();
        if (i == 0)
            pipeline = applied;
        EXPECT_NE(applied, 0u);
        EXPECT_EQ(applied, pipeline) << "additive " << values[i] << " changed the pipeline";
        green[i] = pixelAt(readTarget(), 0.0f, 0.0f)[1];
    }
    // green 40 over grey: replaced (40), half kept (grey / 2 + 40), added (grey + 40)
    EXPECT_NEAR(green[0], 40, 8);
    EXPECT_NEAR(green[1], grey / 2 + 40, 8);
    EXPECT_NEAR(green[2], std::min(grey + 40, 255), 8);
    EXPECT_LT(green[0], green[1]);
    EXPECT_LT(green[1], green[2]);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R12: a strip built by hand (already expanded: half width 0) draws across its window, the
// cross-section bright in the middle
TEST_F(VfxGpu, RibbonStripDraws){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    vfx::RampTexture atlas;
    fillRamp(atlas, 1, 255, 160, 40);
    vfx::RibbonLayerGpu ribbon;
    std::vector<LineRibbonVertex> vertices;
    std::vector<uint32_t> indices;
    const int segments = 16;
    for (int i = 0; i <= segments; i++){
        const float s = (float)i / (float)segments;
        for (int side = 0; side < 2; side++){
            LineRibbonVertex vertex = {};
            vertex.position = Vector3(-40.0f + 80.0f * s, side ? 10.0f : -10.0f, 0.0f);
            vertex.color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
            vertex.uv = Vector2(s, (float)side);
            vertices.push_back(vertex);
        }
    }
    for (int i = 0; i < segments; i++){
        const uint32_t a = (uint32_t)(2 * i);
        indices.insert(indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
    }
    ASSERT_TRUE(ribbon.setStrip(vertices, indices));
    bool drawn = false;
    attach([&](vfx::VfxDrawContext& context){
        vfx::RibbonDraw draw;
        draw.surface.ramp = &atlas;
        draw.surface.cutoff = 0.1f;
        draw.surface.intensity = 1.0f;
        draw.surface.core = 0.0f;
        drawn = context.drawRibbon(ribbon, draw) || drawn;
    });
    ASSERT_TRUE(render([&](){ return drawn && ribbon.loaded; }));
    const std::vector<uint8_t> rgba = readTarget();
    const uint8_t* middle = pixelAt(rgba, -20.0f, 0.0f);
    EXPECT_GT(middle[0], 150) << "the strip's middle shows";
    EXPECT_LT(pixelAt(rgba, -20.0f, 30.0f)[0], 10) << "nothing past its edge";
    EXPECT_LT(pixelAt(rgba, 55.0f, 0.0f)[0], 10) << "nothing past its end";
    EXPECT_GOLDEN("vfx_ribbon");
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R20: a chroma key cuts the texels near its colour, a luma key the dark ones
TEST_F(VfxGpu, CardKeysCutTheirTexels){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    // left green, right red
    uint8_t pixels[8] = {0, 255, 0, 255, 255, 0, 0, 255};
    Texture image("vfx-test-card", TextureData(2, 1, (unsigned int)sizeof(pixels), ColorFormat::RGBA, 4, pixels));
    image.setMinFilter(TextureFilter::NEAREST);
    image.setMagFilter(TextureFilter::NEAREST);
    vfx::SurfaceLayerGpu card;
    card.geometry = makeQuad();
    uint32_t features = vfx::CardFeature_ChromaKey;
    bool drawn = false;
    attach([&](vfx::VfxDrawContext& context){
        vfx::CardDraw draw;
        draw.features = features;
        draw.texture = &image;
        draw.model = quadModel(0.0f, 0.0f, 0.0f, 80.0f, 80.0f);
        draw.keyColor = Vector4(0.0f, 1.0f, 0.0f, 1.0f);
        draw.keyThreshold = features == vfx::CardFeature_LumaKey ? 0.5f : 0.4f;
        draw.keySoftness = 0.02f;
        drawn = context.drawCard(card, draw) || drawn;
    });
    ASSERT_TRUE(render([&](){ return drawn; }));
    std::vector<uint8_t> rgba = readTarget();
    const uint8_t* left = pixelAt(rgba, -20.0f, 0.0f);
    const uint8_t* right = pixelAt(rgba, 20.0f, 0.0f);
    EXPECT_LT(left[1], 20) << "chroma: the green half is cut";
    EXPECT_GT(right[0], 200) << "chroma: the red half stays";
    EXPECT_GOLDEN("vfx_card_chroma");

    features = vfx::CardFeature_LumaKey;
    drawn = false;
    ASSERT_TRUE(render([&](){ return drawn && card.features == vfx::CardFeature_LumaKey; }));
    rgba = readTarget();
    left = pixelAt(rgba, -20.0f, 0.0f);
    right = pixelAt(rgba, 20.0f, 0.0f);
    EXPECT_GT(left[1], 200) << "luma: the bright green half stays";
    EXPECT_LT(right[0], 20) << "luma: the darker red half is cut";
    EXPECT_GOLDEN("vfx_card_luma");
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R19: an occluder drawn first hides the surface behind it and writes no colour
TEST_F(VfxGpu, OccluderHidesTheSurfaceBehindIt){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    vfx::RampTexture atlas;
    fillRamp(atlas, 1, 255, 0, 0);
    vfx::SurfaceLayerGpu occluder;
    occluder.geometry = makeQuad();
    vfx::SurfaceLayerGpu plane;
    plane.geometry = makeQuad();
    bool withSurface = true;
    bool drawn = false;
    attach([&](vfx::VfxDrawContext& context){
        vfx::OccluderDraw hide;
        // the left half of the view, in front of the surface
        hide.model = quadModel(-32.0f, 0.0f, 10.0f, 64.0f, 128.0f);
        bool ok = context.drawOccluder(occluder, hide);
        if (withSurface)
            ok = context.drawSurface(plane, solidSurface(atlas, quadModel(0.0f, 0.0f, 0.0f, 100.0f, 100.0f), 0.0f)) && ok;
        drawn = ok || drawn;
    });
    ASSERT_TRUE(render([&](){ return drawn && occluder.loaded && plane.loaded; }));
    std::vector<uint8_t> rgba = readTarget();
    EXPECT_LT(pixelAt(rgba, -20.0f, 0.0f)[0], 10) << "hidden behind the occluder";
    EXPECT_GT(pixelAt(rgba, 20.0f, 0.0f)[0], 200) << "drawn beside it";
    EXPECT_GOLDEN("vfx_occluder");

    // the occluder alone leaves the frame as it was
    withSurface = false;
    GpuEnvironment::drawFrames(2);
    rgba = readTarget();
    const uint8_t black[3] = {0, 0, 0};
    EXPECT_EQ(countChanged(rgba, black), 0u) << "an occluder writes no colour";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// AC19 (R53): with nothing submitted the frame draws as without the screen pass; a Flash adds one
// draw; an Impact Frame one draw and one frame copy (its draw too); nothing again once it is over
TEST_F(VfxGpu, FlashCostsOnlyWhenLive){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    Primitive cube(&scene);
    cube.createBox(40.0f, 40.0f, 40.0f);
    cube.setColor(1.0f, 1.0f, 1.0f);
    enum class Mode { None, Flash, Impact };
    Mode mode = Mode::None;
    attach([&](vfx::VfxDrawContext&){
        if (mode == Mode::Flash){
            vfx::ScreenFlash flash;
            flash.flashColor = Vector4(0.5f, 0.5f, 0.5f, 1.0f);
            flash.flashAmount = 1.0f;
            vfx::ScreenCollector::instance().submitFlash(flash);
        }else if (mode == Mode::Impact){
            vfx::ScreenOverlay impact;
            impact.kind = vfx::OverlayKind::ImpactFrame;
            impact.color = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
            impact.color2 = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
            impact.threshold = 0.5f;
            impact.invert = false;
            vfx::ScreenCollector::instance().submitOverlay(impact);
        }
    });
    RenderSystem* system = renderSystem();
    ASSERT_TRUE(render([](){ return true; }));
    GpuEnvironment::drawFrames(1);
    const uint32_t baseline = Engine::getFrameStats().drawCalls;
    const std::vector<uint8_t> plain = readTarget();
    EXPECT_EQ(system->getVfxScreenDraws(), 0u);

    // a flash: one draw more, the frame brighter where it was black
    mode = Mode::Flash;
    ASSERT_TRUE(render([system](){ return system->getVfxScreenDraws() > 0; }));
    uint64_t draws = system->getVfxScreenDraws();
    uint64_t copies = system->getVfxScreenCopies();
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(system->getVfxScreenDraws(), draws + 1);
    EXPECT_EQ(system->getVfxScreenCopies(), copies);
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 1);
    EXPECT_GT(pixelAt(readTarget(), -60.0f, 60.0f)[0], 100) << "the flash adds its colour";
    EXPECT_GOLDEN("vfx_flash_add");

    // an Impact Frame: its draw and one copy of the frame; the white cube becomes Color 2 (red),
    // the black background Color (blue)
    mode = Mode::Impact;
    ASSERT_TRUE(render([system, copies](){ return system->getVfxScreenCopies() > copies; }));
    draws = system->getVfxScreenDraws();
    copies = system->getVfxScreenCopies();
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(system->getVfxScreenDraws(), draws + 1);
    EXPECT_EQ(system->getVfxScreenCopies(), copies + 1);
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline + 2) << "the screen draw and the copy's";
    const std::vector<uint8_t> impact = readTarget();
    EXPECT_GT(pixelAt(impact, 0.0f, 0.0f)[0], 200) << "the bright cube in Color 2";
    EXPECT_GT(pixelAt(impact, -60.0f, 60.0f)[2], 200) << "the dark background in Color";
    EXPECT_GOLDEN("vfx_impact_frame");

    // over: nothing more
    mode = Mode::None;
    GpuEnvironment::drawFrames(2);
    draws = system->getVfxScreenDraws();
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(system->getVfxScreenDraws(), draws);
    EXPECT_EQ(Engine::getFrameStats().drawCalls, baseline);
    EXPECT_TRUE(readTarget() == plain) << "the frame is the one without them";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R18, AC22: each overlay kind draws in its ink colour
TEST_F(VfxGpu, OverlayKindsDrawInTheirInk){
    JASPER_REQUIRE_GPU();
    const LogCapture log;
    struct KindCase {
        vfx::OverlayKind kind;
        const char* name;
    };
    const KindCase kinds[] = {
        {vfx::OverlayKind::FocusLines, "focus_lines"},
        {vfx::OverlayKind::SpeedLines, "speed_lines"},
        {vfx::OverlayKind::Sunburst, "sunburst"},
        {vfx::OverlayKind::Screentone, "screentone"},
        {vfx::OverlayKind::ImpactFrame, "impact_frame"},
    };
    vfx::OverlayKind current = vfx::OverlayKind::FocusLines;
    attach([&](vfx::VfxDrawContext&){
        vfx::ScreenOverlay overlay;
        overlay.kind = current;
        overlay.color = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
        // the Impact Frame's black frame is under the threshold: Color 2 with invert off
        overlay.color2 = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
        overlay.invert = false;
        overlay.density = 60.0f;
        overlay.thickness = 0.5f;
        overlay.innerRadius = 0.3f;
        overlay.skip = 0.0f;
        overlay.angle = 30.0f;
        overlay.dotSize = 2.0f;
        overlay.gradientRange = Vector2(0.0f, 1.0f);
        vfx::ScreenCollector::instance().submitOverlay(overlay);
    });
    RenderSystem* system = renderSystem();
    for (const KindCase& kind : kinds){
        SCOPED_TRACE(kind.name);
        current = kind.kind;
        const uint64_t before = system->getVfxScreenDraws();
        ASSERT_TRUE(render([system, before](){ return system->getVfxScreenDraws() > before; }));
        GpuEnvironment::drawFrames(1);
        EXPECT_GT(countRed(readTarget()), 400u) << "drawn in its ink";
        EXPECT_GOLDEN("vfx_overlay_" + std::string(kind.name));
    }
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R18, R34: four line overlays, one Screentone and one Impact Frame a frame, the strongest by
// opacity kept and the rest counted; the largest flash wins
TEST(VfxScreenCollector, CapsKeepTheStrongest){
    vfx::ScreenCollector& collector = vfx::ScreenCollector::instance();
    collector.clear();
    EXPECT_FALSE(collector.anyLive());
    for (float opacity : {0.2f, 0.9f, 0.5f, 0.1f, 0.7f, 0.3f}){
        vfx::ScreenOverlay lines;
        lines.kind = vfx::OverlayKind::SpeedLines;
        lines.opacity = opacity;
        collector.submitOverlay(lines);
    }
    ASSERT_EQ(collector.getLineCount(), 4);
    EXPECT_FLOAT_EQ(collector.getLine(0).opacity, 0.9f);
    EXPECT_FLOAT_EQ(collector.getLine(1).opacity, 0.7f);
    EXPECT_FLOAT_EQ(collector.getLine(2).opacity, 0.5f);
    EXPECT_FLOAT_EQ(collector.getLine(3).opacity, 0.3f);
    EXPECT_EQ(collector.getDropped(), 2u);

    for (float opacity : {0.4f, 0.8f, 0.6f}){
        vfx::ScreenOverlay tone;
        tone.kind = vfx::OverlayKind::Screentone;
        tone.opacity = opacity;
        collector.submitOverlay(tone);
        vfx::ScreenOverlay impact;
        impact.kind = vfx::OverlayKind::ImpactFrame;
        impact.opacity = opacity * 0.5f;
        collector.submitOverlay(impact);
    }
    ASSERT_NE(collector.getScreentone(), nullptr);
    EXPECT_FLOAT_EQ(collector.getScreentone()->opacity, 0.8f);
    ASSERT_NE(collector.getImpact(), nullptr);
    EXPECT_FLOAT_EQ(collector.getImpact()->opacity, 0.4f);
    EXPECT_EQ(collector.getDropped(), 6u);

    vfx::ScreenFlash small;
    small.flashAmount = 0.3f;
    vfx::ScreenFlash large;
    large.flashAmount = 0.6f;
    collector.submitFlash(small);
    collector.submitFlash(large);
    collector.submitFlash(small);
    ASSERT_NE(collector.getFlash(), nullptr);
    EXPECT_FLOAT_EQ(collector.getFlash()->flashAmount, 0.6f);
    EXPECT_EQ(collector.getDropped(), 8u);
    EXPECT_EQ(collector.features(), (uint32_t)(vfx::ScreenFeature_Flash | vfx::ScreenFeature_Impact | vfx::ScreenFeature_Lines |
                                               vfx::ScreenFeature_Tone));

    // nothing invisible is kept
    collector.clear();
    vfx::ScreenOverlay clear;
    clear.opacity = 0.0f;
    collector.submitOverlay(clear);
    vfx::ScreenFlash none;
    collector.submitFlash(none);
    EXPECT_FALSE(collector.anyLive());
    collector.clear();
}

// R34, R53: the requests last until the next frame that updates, so a held frame (MCP auto_pause,
// a recorder's hold) draws the picture it holds; an update that submits nothing ends them
TEST(VfxScreenCollector, HeldFramesKeepTheLastUpdatesRequests){
    vfx::ScreenCollector& collector = vfx::ScreenCollector::instance();
    collector.clear();
    vfx::ScreenFlash flash;
    flash.flashAmount = 0.5f;
    collector.submitFlash(flash);
    for (float opacity : {0.4f, 0.3f, 0.2f, 0.1f, 0.05f}){
        vfx::ScreenOverlay lines;
        lines.kind = vfx::OverlayKind::FocusLines;
        lines.opacity = opacity;
        collector.submitOverlay(lines);
    }
    ASSERT_TRUE(collector.anyLive());
    ASSERT_EQ(collector.getDropped(), 1u);

    Engine::setSimulationHeld(true);
    Engine::systemUpdate();
    Engine::systemUpdate();
    Engine::setSimulationHeld(false);
    EXPECT_TRUE(collector.anyLive()) << "held frames draw what the last update submitted";
    ASSERT_NE(collector.getFlash(), nullptr);
    EXPECT_FLOAT_EQ(collector.getFlash()->flashAmount, 0.5f);
    EXPECT_EQ(collector.getLineCount(), 4);
    EXPECT_EQ(collector.getDropped(), 1u);

    const uint64_t gameFrames = Engine::getGameFrames();
    Engine::systemUpdate();
    ASSERT_EQ(Engine::getGameFrames(), gameFrames + 1) << "the frame ran its update";
    EXPECT_FALSE(collector.anyLive()) << "an update with nothing live leaves nothing to draw";
    EXPECT_EQ(collector.getFlash(), nullptr);
    EXPECT_EQ(collector.getLineCount(), 0);
    EXPECT_EQ(collector.getDropped(), 0u);
    collector.clear();
}

}  // namespace VfxRenderGpuTest_cpp
