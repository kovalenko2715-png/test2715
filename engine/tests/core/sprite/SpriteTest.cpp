// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S94 F29, F30 (AC30, AC29's geometry): a Sprite's Size sets its quad's world size in every draw
// mode (a legacy quad, a sheet frame, a sheet frame Sliced with its corners unscaled), the pivot at
// the same fraction of it; Flip X mirrors the quad about the pivot with its texels, the vertices
// still left to right (the triangles keep their winding) and the tangent turned. A sheet the pool
// read before the editor's sheet provider came (#1015) is read again through it: the sprite draws
// its saved frame. No GPU: the MeshSystem builds the buffers.

#include "Engine.h"
#include "Scene.h"
#include "asset/ImportedAssets.h"
#include "io/AtomicFile.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "object/Camera.h"
#include "object/Sprite.h"
#include "serialization/RuntimeFields.h"
#include "sprite/SpriteSheet.h"
#include "sprite/SpriteSheetIO.h"
#include "sprite/SpriteSheetPool.h"
#include "sprite/SpriteSheetSources.h"
#include "subsystem/MeshSystem.h"
#include "texture/TextureData.h"

#include "ImageCompare.h"
#include "LogCapture.h"
#include "TestSystem.h"
#include "TestTempDir.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace SpriteTest_cpp {

using namespace jasperengine;

namespace {

    const std::vector<uint8_t>& spriteTestPixels(){
        static const std::vector<uint8_t> pixels(16 * 8 * 4, 255);
        return pixels;
    }

    TextureData spriteTestTexture(){
        return TextureData(16, 8, 16 * 8 * 4, ColorFormat::RGBA, 4, (void*)spriteTestPixels().data());
    }

    // another image, 32 x 4: what a texture swap gives a sprite (#1006)
    TextureData spriteWideTexture(){
        static const std::vector<uint8_t> pixels(32 * 4 * 4, 255);
        return TextureData(32, 4, 32 * 4 * 4, ColorFormat::RGBA, 4, (void*)pixels.data());
    }

    // a sheet of one 16 x 8 frame at 16 pixels per unit, bordered 4 pixels all round
    const std::string& bordered(){
        static const std::string path = "s94-sprite-test://bordered";
        static bool registered = false;
        if (!registered){
            registered = true;
            SpriteSheetData data;
            data.pixelsPerUnit = 16.0f;
            data.pages.push_back({"s94|sprite|page", 16, 8});
            SpriteFrame frame;
            frame.name = "f0";
            frame.rect = Rect(0.0f, 0.0f, 16.0f, 8.0f);
            frame.sourceSize = Vector2(16.0f, 8.0f);
            frame.border = Vector4(4.0f, 2.0f, 4.0f, 2.0f);
            data.frames.push_back(frame);
            auto sheet = std::make_shared<const SpriteSheetData>(data);
            SpriteSheetPool::registerSource([](const std::string& p){ return p == path; }, [sheet](const std::string&){ return sheet; });
        }
        return path;
    }

    struct SpriteScene {
        Scene scene;
        Camera camera{&scene};
        std::unique_ptr<Sprite> sprite;

        SpriteScene(){
            camera.setType(CameraType::CAMERA_ORTHO);
            camera.activate();
            sprite = std::make_unique<Sprite>(&scene);
        }

        void legacy(PivotPreset pivot){
            sprite->setTexture("s94|sprite|white", spriteTestTexture());
            sprite->setSize(16, 8);
            sprite->setPivotPreset(pivot);
        }

        Texture& page(){
            return scene.getComponent<MeshComponent>(sprite->getEntity()).submeshes[0].material.baseColorTexture;
        }

        Rect textureRect(){
            return scene.getComponent<MeshComponent>(sprite->getEntity()).submeshes[0].textureRect;
        }

        void sheet(SpriteDrawMode mode){
            sprite->setSheet(bordered());
            sprite->setFrame(0);
            sprite->setPivotPreset(PivotPreset::BOTTOM_LEFT);
            sprite->setDrawMode(mode);
        }

        const MeshComponent& build(){
            scene.getSystem<MeshSystem>()->update(0);
            return scene.getComponent<MeshComponent>(sprite->getEntity());
        }

        std::vector<float> column(AttributeType type, int lane){
            build();
            Buffer& buffer = scene.getComponent<MeshComponent>(sprite->getEntity()).buffer;
            Attribute* attribute = buffer.getAttribute(type);
            std::vector<float> out;
            for (unsigned int i = 0; attribute && i < attribute->getCount(); i++){
                if (type == AttributeType::TEXCOORD1){
                    const Vector2 v = buffer.getVector2(attribute, i);
                    out.push_back(lane == 0 ? v.x : v.y);
                }else if (type == AttributeType::TANGENT){
                    const Vector4 v = buffer.getVector4(attribute, i);
                    out.push_back(lane == 0 ? v.x : v.w);
                }else{
                    const Vector3 v = buffer.getVector3(attribute, i);
                    out.push_back(lane == 0 ? v.x : v.y);
                }
            }
            return out;
        }

        // the lattice's distinct x positions, left to right
        std::vector<float> columns(){
            std::vector<float> xs = column(AttributeType::POSITION, 0);
            std::sort(xs.begin(), xs.end());
            xs.erase(std::unique(xs.begin(), xs.end(), [](float a, float b){ return std::abs(a - b) < 1e-5f; }), xs.end());
            return xs;
        }
    };

    void expectBounds(const AABB& box, float x0, float y0, float x1, float y1){
        EXPECT_NEAR(box.getMinimum().x, x0, 1e-5f);
        EXPECT_NEAR(box.getMinimum().y, y0, 1e-5f);
        EXPECT_NEAR(box.getMaximum().x, x1, 1e-5f);
        EXPECT_NEAR(box.getMaximum().y, y1, 1e-5f);
    }

    // #1016: a sheet whose import has not finished (an .aseprite file's background job): the pool
    // has none until arrive() (the import landing invalidates the path, as the editor's importers
    // do). Its frames f0..fn-1 are 8 x 8 cells of one page, and tag "walk" covers frames 1..2
    struct LateSheet {
        std::string path;
        std::string pageTexture;
        std::shared_ptr<std::atomic<bool>> ready;

        void arrive() const{
            ready->store(true);
            SpriteSheetPool::invalidate(path);
        }
    };

    LateSheet lateSheet(const std::string& name, const std::string& framePrefix, int frameCount){
        LateSheet late;
        late.path = "s1016-sprite-test://" + name;
        late.pageTexture = "s1016|sprite|" + name;
        late.ready = std::make_shared<std::atomic<bool>>(false);
        SpriteSheetData data;
        data.pages.push_back({late.pageTexture, 8 * frameCount, 8});
        for (int i = 0; i < frameCount; i++){
            SpriteFrame frame;
            frame.name = framePrefix + std::to_string(i);
            frame.rect = Rect(8.0f * (float)i, 0.0f, 8.0f, 8.0f);
            frame.sourceSize = Vector2(8.0f, 8.0f);
            data.frames.push_back(frame);
        }
        SpriteTag walk;
        walk.name = "walk";
        walk.from = 1;
        walk.to = std::min(2, frameCount - 1);
        data.tags.push_back(walk);
        auto sheet = std::make_shared<const SpriteSheetData>(data);
        std::shared_ptr<std::atomic<bool>> ready = late.ready;
        const std::string path = late.path;
        SpriteSheetPool::registerSource([path](const std::string& p){ return p == path; },
                                        [sheet, ready](const std::string&) -> std::shared_ptr<const SpriteSheetData> {
                                            return ready->load() ? sheet : nullptr;
                                        });
        return late;
    }

    // a sheet that never loads (no source gives one: a broken import)
    std::string brokenSheet(const std::string& name){
        const std::string path = "s1016-sprite-test://" + name;
        SpriteSheetPool::registerSource([path](const std::string& p){ return p == path; },
                                        [](const std::string&) -> std::shared_ptr<const SpriteSheetData> { return nullptr; });
        return path;
    }

    // the component as the cook writes it (what an export or a saved copy holds), read back into
    // `copy`: the entity it went to
    Entity cookedCopy(Scene& scene, Entity entity, Scene& copy){
        const cook::ComponentTable* table = cook::findComponentTableByName("SpriteComponent");
        EXPECT_NE(table, nullptr);
        const Entity to = copy.createEntity();
        if (!table){
            return to;
        }
        cook::StringTable strings;
        cook::Writer writer(strings, [](Entity e) { return static_cast<uint32_t>(e); });
        cook::WriteContext writeContext;
        writeContext.registry = &scene;
        writeContext.entity = entity;
        cook::writeComponent(writer, *table, &scene.getComponent<SpriteComponent>(entity), writeContext);
        cook::Reader reader(std::span<const uint8_t>(writer.data().data(), writer.data().size()), strings.strings(),
                            [](uint32_t id) { return static_cast<Entity>(id); });
        cook::LoadContext loadContext;
        loadContext.registry = &copy;
        loadContext.scene = &copy;
        loadContext.entity = to;
        EXPECT_TRUE(cook::readComponent(reader, loadContext));
        EXPECT_FALSE(reader.failed()) << reader.error();
        return to;
    }

    // a sheet that holds one frame (a wrong or short sheet: #1015's fallback, a reimport under way)
    // until mend(), then its frames walk_0..walk_4 (8 x 8 cells of one page)
    struct ShortSheet {
        std::string path;
        std::shared_ptr<std::atomic<bool>> mended;

        void mend() const{
            mended->store(true);
            SpriteSheetPool::invalidate(path);
        }
    };

    ShortSheet shortSheet(const std::string& name){
        ShortSheet sheet;
        sheet.path = "s1016-sprite-test://" + name;
        sheet.mended = std::make_shared<std::atomic<bool>>(false);
        SpriteSheetData whole;
        whole.pages.push_back({"s1016|sprite|" + name, 40, 8});
        for (int i = 0; i < 5; i++){
            SpriteFrame frame;
            frame.name = "walk_" + std::to_string(i);
            frame.rect = Rect(8.0f * (float)i, 0.0f, 8.0f, 8.0f);
            frame.sourceSize = Vector2(8.0f, 8.0f);
            whole.frames.push_back(frame);
        }
        SpriteSheetData single;
        single.pages.push_back({"s1016|sprite|" + name, 40, 8});
        SpriteFrame stem;
        stem.name = name;
        stem.rect = Rect(0.0f, 0.0f, 40.0f, 8.0f);
        stem.sourceSize = Vector2(40.0f, 8.0f);
        single.frames.push_back(stem);
        auto wholeData = std::make_shared<const SpriteSheetData>(whole);
        auto singleData = std::make_shared<const SpriteSheetData>(single);
        std::shared_ptr<std::atomic<bool>> mended = sheet.mended;
        const std::string path = sheet.path;
        SpriteSheetPool::registerSource([path](const std::string& p){ return p == path; },
                                        [wholeData, singleData, mended](const std::string&) -> std::shared_ptr<const SpriteSheetData> {
                                            return mended->load() ? wholeData : singleData;
                                        });
        return sheet;
    }

    // the texture rect a sprite shows for `frame` of a loaded sheet
    Rect frameRectOf(const LateSheet& late, const std::string& frame){
        SpriteScene reference;
        reference.sprite->setSheet(late.path);
        reference.sprite->setFrame(frame);
        reference.build();
        return reference.textureRect();
    }

    void expectRect(const Rect& a, const Rect& b){
        EXPECT_FLOAT_EQ(a.getX(), b.getX());
        EXPECT_FLOAT_EQ(a.getY(), b.getY());
        EXPECT_FLOAT_EQ(a.getWidth(), b.getWidth());
        EXPECT_FLOAT_EQ(a.getHeight(), b.getHeight());
    }

}

TEST(SpriteTest, SizeSetsWorldQuad){
    {
        SCOPED_TRACE("legacy Simple");
        SpriteScene s;
        s.legacy(PivotPreset::BOTTOM_LEFT);
        expectBounds(s.build().aabb, 0.0f, 0.0f, 16.0f, 8.0f);
        s.sprite->setQuadSize(Vector2(1.5f, 0.75f));
        expectBounds(s.build().aabb, 0.0f, 0.0f, 1.5f, 0.75f);
        EXPECT_EQ(s.sprite->getWorldSize(), Vector2(1.5f, 0.75f));
        // the pivot at the same fraction of the Size
        s.sprite->setPivotPreset(PivotPreset::CENTER);
        expectBounds(s.build().aabb, -0.75f, -0.375f, 0.75f, 0.375f);
        // an axis at 0 keeps its pixels over the Pixels Per Unit
        s.sprite->setQuadSize(Vector2(1.5f, 0.0f));
        expectBounds(s.build().aabb, -0.75f, -4.0f, 0.75f, 4.0f);
    }
    {
        SCOPED_TRACE("sheet Simple");
        SpriteScene s;
        s.sheet(SpriteDrawMode::SIMPLE);
        expectBounds(s.build().aabb, 0.0f, 0.0f, 1.0f, 0.5f);
        s.sprite->setQuadSize(Vector2(1.5f, 0.75f));
        expectBounds(s.build().aabb, 0.0f, 0.0f, 1.5f, 0.75f);
    }
    {
        SCOPED_TRACE("sheet Sliced");
        SpriteScene s;
        s.sheet(SpriteDrawMode::SLICED);
        s.sprite->setQuadSize(Vector2(1.5f, 0.75f));
        expectBounds(s.build().aabb, 0.0f, 0.0f, 1.5f, 0.75f);
        // the corners keep their 4 pixels at 16 per unit
        const std::vector<float> xs = s.columns();
        ASSERT_EQ(xs.size(), 4u);
        EXPECT_NEAR(xs[1] - xs[0], 0.25f, 1e-5f);
        EXPECT_NEAR(xs[3] - xs[2], 0.25f, 1e-5f);
    }
    // a negative Size is refused
    SpriteScene s;
    s.legacy(PivotPreset::BOTTOM_LEFT);
    s.sprite->setQuadSize(Vector2(-1.0f, 1.0f));
    EXPECT_EQ(s.sprite->getQuadSize(), Vector2(0.0f, 0.0f));
}

TEST(SpriteTest, FlipXMirrorsAboutThePivot){
    SpriteScene s;
    s.legacy(PivotPreset::BOTTOM_LEFT);
    const std::vector<float> xs = s.column(AttributeType::POSITION, 0);
    const std::vector<float> us = s.column(AttributeType::TEXCOORD1, 0);
    const std::vector<uint16_t> indices = [&](){
        const MeshComponent& mesh = s.build();
        const uint16_t* data = (const uint16_t*)mesh.indices.getData();
        return std::vector<uint16_t>(data, data + mesh.indices.getCount());
    }();

    s.sprite->setFlipX(true);
    expectBounds(s.build().aabb, -16.0f, 0.0f, 0.0f, 8.0f);
    const std::vector<float> flippedX = s.column(AttributeType::POSITION, 0);
    const std::vector<float> flippedU = s.column(AttributeType::TEXCOORD1, 0);
    ASSERT_EQ(flippedX.size(), xs.size());
    for (size_t i = 0; i < xs.size(); i++){
        // each vertex keeps its side (left stays left: the same winding), mirrored about x 0, with
        // the texels of the other side
        EXPECT_FLOAT_EQ(flippedX[i], xs[i] - 16.0f);
        EXPECT_FLOAT_EQ(flippedU[i], 1.0f - us[i]);
    }
    const MeshComponent& mesh = s.build();
    const uint16_t* data = (const uint16_t*)mesh.indices.getData();
    EXPECT_EQ(std::vector<uint16_t>(data, data + mesh.indices.getCount()), indices);
    // u runs along -X: the tangent turns, the handedness with it (the bitangent still up the image)
    for (float x : s.column(AttributeType::TANGENT, 0)) EXPECT_FLOAT_EQ(x, -1.0f);

    SpriteScene sliced;
    sliced.sheet(SpriteDrawMode::SLICED);
    sliced.sprite->setQuadSize(Vector2(1.5f, 0.75f));
    sliced.sprite->setFlipX(true);
    expectBounds(sliced.build().aabb, -1.5f, 0.0f, 0.0f, 0.75f);
    const std::vector<float> columns = sliced.columns();
    ASSERT_EQ(columns.size(), 4u);
    EXPECT_NEAR(columns[1] - columns[0], 0.25f, 1e-5f);
}

// #414: an inline-frame Sprite's frame and frameName read the frame it draws (they read the sheet
// fields, always 0 and "" for it)
TEST(SpriteTest, InlineFrameReadsBackTheFrameShown){
    SpriteScene s;
    s.sprite->setTexture("s94|sprite|white", spriteTestTexture());
    s.sprite->addFrame("left", 0.0f, 0.0f, 8.0f, 8.0f);
    s.sprite->addFrame("right", 8.0f, 0.0f, 8.0f, 4.0f);
    s.sprite->setFrame(1);
    EXPECT_EQ(s.sprite->getFrameIndex(), 1);
    EXPECT_EQ(s.sprite->getFrameName(), "right");
    s.build();
    EXPECT_EQ(s.sprite->getFrameIndex(), 1);
    s.sprite->setFrame("left");
    EXPECT_EQ(s.sprite->getFrameIndex(), 0);
    EXPECT_EQ(s.sprite->getFrameName(), "left");
    // a rect that is none of its frames
    s.sprite->setTextureRect(Rect(0.0f, 0.0f, 1.0f, 1.0f));
    EXPECT_EQ(s.sprite->getFrameIndex(), -1);
    EXPECT_EQ(s.sprite->getFrameName(), "");
}

// #549: an inline-frame Sprite at 0 x 0 is the size of the frame it shows and follows each frame
// (it took the whole texture's size and kept it); a size set by hand stays
TEST(SpriteTest, InlineSpriteAtZeroSizeFollowsItsFrame){
    SpriteScene s;
    s.sprite->setTexture("s94|sprite|white", spriteTestTexture());
    s.sprite->addFrame("square", 0.0f, 0.0f, 8.0f, 8.0f);
    s.sprite->addFrame("strip", 8.0f, 0.0f, 8.0f, 2.0f);
    s.sprite->setFrame(0);
    expectBounds(s.build().aabb, 0.0f, 0.0f, 8.0f, 8.0f);
    EXPECT_EQ(s.sprite->getWidth(), 8u);
    EXPECT_EQ(s.sprite->getHeight(), 8u);
    s.sprite->setFrame(1);
    expectBounds(s.build().aabb, 0.0f, 0.0f, 8.0f, 2.0f);
    EXPECT_EQ(s.sprite->getHeight(), 2u);
    // #1006: the size it took is runtime only: width and height keep the 0 they save
    EXPECT_EQ(s.scene.getComponent<SpriteComponent>(s.sprite->getEntity()).width, 0u);
    EXPECT_EQ(s.scene.getComponent<SpriteComponent>(s.sprite->getEntity()).height, 0u);

    // set by hand: kept across frames
    s.sprite->setSize(4, 4);
    s.sprite->setFrame(0);
    expectBounds(s.build().aabb, 0.0f, 0.0f, 4.0f, 4.0f);
    // back to 0 x 0: the frame's size again
    s.sprite->setSize(0, 0);
    s.sprite->setFrame(1);
    expectBounds(s.build().aabb, 0.0f, 0.0f, 8.0f, 2.0f);

    // without frames, 0 x 0 is still the whole texture
    SpriteScene whole;
    whole.sprite->setTexture("s94|sprite|white", spriteTestTexture());
    expectBounds(whole.build().aabb, 0.0f, 0.0f, 16.0f, 8.0f);
}

// #1006: a native sprite (width and height 0, Unity's Simple sprite) takes the size of each texture
// it is given, as a SpriteRenderer.sprite swap does; a size set by hand keeps the stretch (old games
// draw as they did), even one equal to the native size; an axis at 0 alone is native
TEST(SpriteTest, NativeSpriteFollowsATextureSwap){
    SpriteScene s;
    s.sprite->setTexture("s94|sprite|white", spriteTestTexture());
    expectBounds(s.build().aabb, 0.0f, 0.0f, 16.0f, 8.0f);
    s.sprite->setTexture("s94|sprite|wide", spriteWideTexture());
    expectBounds(s.build().aabb, 0.0f, 0.0f, 32.0f, 4.0f);
    EXPECT_EQ(s.sprite->getWidth(), 32u);
    EXPECT_EQ(s.sprite->getHeight(), 4u);

    // set by hand, the very size it took: its own from then on
    s.sprite->setSize(32, 4);
    s.sprite->setTexture("s94|sprite|white", spriteTestTexture());
    expectBounds(s.build().aabb, 0.0f, 0.0f, 32.0f, 4.0f);

    // one axis at 0: that axis follows the texture
    s.sprite->setSize(20, 0);
    expectBounds(s.build().aabb, 0.0f, 0.0f, 20.0f, 8.0f);
    s.sprite->setTexture("s94|sprite|wide", spriteWideTexture());
    expectBounds(s.build().aabb, 0.0f, 0.0f, 20.0f, 4.0f);

    // native again: the pivot at the same place of the new size
    s.sprite->setSize(0, 0);
    s.sprite->setPivotPreset(PivotPreset::CENTER);
    expectBounds(s.build().aabb, -16.0f, -2.0f, 16.0f, 2.0f);
    s.sprite->setTexture("s94|sprite|white", spriteTestTexture());
    expectBounds(s.build().aabb, -8.0f, -4.0f, 8.0f, 4.0f);
}

// #371: Sprite.flipY is Unity's Flip Y: the image upside down on a world camera too (it set the
// orientation flag, already true there, so true showed nothing)
TEST(SpriteTest, FlipYDrawsTheImageUpsideDown){
    SpriteScene s;
    s.legacy(PivotPreset::BOTTOM_LEFT);
    const std::vector<float> ys = s.column(AttributeType::POSITION, 1);
    const std::vector<float> vs = s.column(AttributeType::TEXCOORD1, 1);
    EXPECT_FALSE(s.sprite->isFlipY());

    s.sprite->setFlipY(true);
    EXPECT_TRUE(s.sprite->isFlipY());
    const std::vector<float> flippedY = s.column(AttributeType::POSITION, 1);
    const std::vector<float> flippedV = s.column(AttributeType::TEXCOORD1, 1);
    ASSERT_EQ(flippedV.size(), vs.size());
    ASSERT_FALSE(vs.empty());
    for (size_t i = 0; i < vs.size(); i++){
        // the quad stays, each vertex takes the texels of the other edge
        EXPECT_FLOAT_EQ(flippedY[i], ys[i]);
        EXPECT_FLOAT_EQ(flippedV[i], 1.0f - vs[i]);
    }
    // the orientation keeps following the camera
    EXPECT_TRUE(s.scene.getComponent<SpriteComponent>(s.sprite->getEntity()).automaticFlipY);

    s.sprite->setFlipY(false);
    EXPECT_EQ(s.column(AttributeType::TEXCOORD1, 1), vs);
}

// #1016: a sheet set and a frame chosen by name in one step: the frame is the new sheet's, once it
// has loaded; until then the previous image is drawn (its page and its frame), never the old
// sheet's frame on the new page nor another frame of the new sheet
TEST(SpriteTest, FrameChosenRightAfterASheetChangeAppliesToTheNewSheet){
    const LateSheet before = lateSheet("before", "a", 2);
    const LateSheet after = lateSheet("after", "b", 3);
    before.arrive();
    test::LogCapture log;
    SpriteScene s;
    s.sprite->setSheet(before.path);
    s.sprite->setFrame("a1");
    s.build();
    const Rect shown = s.textureRect();
    ASSERT_EQ(s.page().getPath(), before.pageTexture);

    s.sprite->setSheet(after.path);
    s.sprite->setFrame("b2");
    EXPECT_EQ(s.sprite->getFrameName(), "b2");
    s.build();
    s.build();
    EXPECT_EQ(s.page().getPath(), before.pageTexture) << "the previous image until the new sheet is there";
    expectRect(s.textureRect(), shown);

    after.arrive();
    s.build();
    EXPECT_EQ(s.page().getPath(), after.pageTexture);
    EXPECT_EQ(s.sprite->getFrameIndex(), 2);
    EXPECT_EQ(s.sprite->getFrameName(), "b2");
    expectRect(s.textureRect(), frameRectOf(after, "b2"));
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 0u) << log.describeErrors();
}

// #1016: a frame the new sheet really lacks is one error naming the frame and the sheet, once the
// sheet has loaded (not while it loads); the sprite shows the sheet's first frame
TEST(SpriteTest, FrameMissingFromTheNewSheetIsOneErrorOnceItLoads){
    const LateSheet late = lateSheet("missing", "m", 2);
    test::LogCapture log;
    SpriteScene s;
    s.sprite->setSheet(late.path);
    s.sprite->setFrame("nope");
    s.build();
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 0u) << log.describeErrors();
    late.arrive();
    s.build();
    s.build();
    const auto errors = log.entries(D_LOG_ERROR, "nonexistent sprite frame");
    ASSERT_EQ(errors.size(), 1u) << log.describeErrors();
    EXPECT_NE(errors[0].message.find("nope"), std::string::npos) << errors[0].message;
    EXPECT_NE(errors[0].message.find(late.path), std::string::npos) << errors[0].message;
    EXPECT_EQ(s.sprite->getFrameIndex(), 0);
    EXPECT_EQ(s.page().getPath(), late.pageTexture);
}

// #1016: an index and a tag chosen right after a sheet change apply to the new sheet once it has
// loaded; an index past its frames is one error naming the sheet
TEST(SpriteTest, IndexAndTagChosenRightAfterASheetChangeWaitForIt){
    {
        SCOPED_TRACE("index");
        const LateSheet late = lateSheet("index", "i", 3);
        SpriteScene s;
        s.sprite->setSheet(late.path);
        s.sprite->setFrame(2);
        s.build();
        late.arrive();
        s.build();
        EXPECT_EQ(s.sprite->getFrameIndex(), 2);
        EXPECT_EQ(s.sprite->getFrameName(), "i2");
        expectRect(s.textureRect(), frameRectOf(late, "i2"));
    }
    {
        SCOPED_TRACE("index past the frames");
        const LateSheet late = lateSheet("index-past", "p", 2);
        test::LogCapture log;
        SpriteScene s;
        s.sprite->setSheet(late.path);
        s.sprite->setFrame(5);
        s.build();
        late.arrive();
        for (int i = 0; i < 100; i++){
            s.build();
        }
        // one line for the sheet, not one per update; the index chosen is kept (the last frame drawn)
        const auto errors = log.entries(D_LOG_ERROR, "invalid sprite frame");
        ASSERT_EQ(errors.size(), 1u) << log.describeErrors();
        EXPECT_NE(errors[0].message.find(late.path), std::string::npos) << errors[0].message;
        EXPECT_EQ(s.sprite->getFrameIndex(), 5);
        expectRect(s.textureRect(), frameRectOf(late, "p1"));
    }
    {
        SCOPED_TRACE("tag");
        const LateSheet late = lateSheet("tag", "t", 3);
        test::LogCapture log;
        SpriteScene s;
        s.sprite->setSheet(late.path);
        s.sprite->playTag("walk");
        EXPECT_TRUE(s.sprite->isTagPlaying());
        s.build();
        late.arrive();
        s.build();
        EXPECT_EQ(s.sprite->getTag(), "walk");
        EXPECT_TRUE(s.sprite->isTagPlaying());
        EXPECT_EQ(s.sprite->getFrameIndex(), 1);
        EXPECT_EQ(log.count(D_LOG_ERROR, "playTag"), 0u) << log.describeErrors();
    }
}

// #1016: sheets swapped quickly, each with its frame: the last sheet and its frame win, whichever
// loads first
TEST(SpriteTest, RapidSheetSwapsKeepTheLastSheetAndFrame){
    const LateSheet first = lateSheet("swap-first", "c", 2);
    const LateSheet last = lateSheet("swap-last", "d", 2);
    test::LogCapture log;
    SpriteScene s;
    s.sprite->setSheet(first.path);
    s.sprite->setFrame("c1");
    s.sprite->setSheet(last.path);
    s.sprite->setFrame("d1");
    first.arrive();
    s.build();
    EXPECT_NE(s.page().getPath(), first.pageTexture) << "a sheet set before the last one is never drawn";
    last.arrive();
    s.build();
    EXPECT_EQ(s.page().getPath(), last.pageTexture);
    EXPECT_EQ(s.sprite->getFrameName(), "d1");
    EXPECT_EQ(s.sprite->getFrameIndex(), 1);
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 0u) << log.describeErrors();
}


// #1016: a frame chosen for a sheet that fails to load: the pool's one error naming the sheet, no
// frame error and nothing logged again frame after frame; the next sheet set drops the request
TEST(SpriteTest, FrameChosenForASheetThatFailsIsOneErrorAndDropsWithTheNextSheet){
    const std::string broken = brokenSheet("broken");
    const LateSheet next = lateSheet("after-broken", "n", 2);
    next.arrive();
    test::LogCapture log;
    SpriteScene s;
    s.sprite->setSheet(broken);
    s.sprite->setFrame("x1");
    for (int i = 0; i < 5; i++){
        s.build();
    }
    EXPECT_EQ(log.errors().size(), 1u) << log.describeErrors();
    EXPECT_EQ(log.count(D_LOG_ERROR, broken), 1u) << log.describeErrors();
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 0u) << log.describeErrors();
    s.sprite->setSheet(next.path);
    s.build();
    EXPECT_EQ(s.sprite->getFrameIndex(), 0);
    EXPECT_EQ(s.sprite->getFrameName(), "n0");
    EXPECT_EQ(log.errors().size(), 1u) << log.describeErrors();
}

// #1016: a pending frame and tag are runtime only: a cooked copy keeps the frame by its name (as a
// saved sprite is found again by its frame name) and starts no tag
TEST(SpriteTest, PendingFrameAndTagAreNotSaved){
    const LateSheet late = lateSheet("cooked", "k", 3);
    SpriteScene s;
    s.sprite->setSheet(late.path);
    s.sprite->setFrame("k2");
    s.sprite->playTag("walk");
    Scene copy;
    const Entity entity = cookedCopy(s.scene, s.sprite->getEntity(), copy);
    Sprite read(&copy, entity);
    EXPECT_EQ(read.getSheet(), late.path);
    EXPECT_EQ(read.getFrameName(), "k2");
    EXPECT_FALSE(read.isTagPlaying());
}


// a sprite drawn from a sheet that lacks its authored frame (#1015's one-frame fallback, a sheet
// reimported shorter) keeps the authored frame and name: one error naming both, the clamped frame
// drawn, nothing lost in what is saved; the right sheet arriving shows the frame, with no new error
TEST(SpriteTest, ASheetLackingTheAuthoredFrameKeepsItUntilTheRightSheetArrives){
    const ShortSheet sheet = shortSheet("authored");
    test::LogCapture log;
    SpriteScene s;
    // as a scene decodes it
    SpriteComponent& authored = s.scene.getComponent<SpriteComponent>(s.sprite->getEntity());
    authored.sheet = sheet.path;
    authored.frame = 3;
    authored.frameName = "walk_3";
    // 100 updates in that state: one line, not one per update
    for (int i = 0; i < 100; i++){
        s.build();
    }
    const auto errors = log.entries(D_LOG_ERROR, "sprite frame");
    ASSERT_EQ(errors.size(), 1u) << log.describeErrors();
    EXPECT_NE(errors[0].message.find("walk_3"), std::string::npos) << errors[0].message;
    EXPECT_NE(errors[0].message.find(sheet.path), std::string::npos) << errors[0].message;
    const SpriteComponent& kept = s.scene.getComponent<SpriteComponent>(s.sprite->getEntity());
    EXPECT_EQ(kept.frame, 3);
    EXPECT_EQ(kept.frameName, "walk_3");
    EXPECT_EQ(s.sprite->getFrameName(), "walk_3");
    {
        SCOPED_TRACE("saved");
        Scene copy;
        const Entity entity = cookedCopy(s.scene, s.sprite->getEntity(), copy);
        const SpriteComponent& saved = copy.getComponent<SpriteComponent>(entity);
        EXPECT_EQ(saved.frame, 3);
        EXPECT_EQ(saved.frameName, "walk_3");
        EXPECT_EQ(saved.sheet.path, sheet.path);
    }

    sheet.mend();
    s.build();
    EXPECT_EQ(s.sprite->getFrameIndex(), 3);
    EXPECT_EQ(s.sprite->getFrameName(), "walk_3");
    SpriteScene reference;
    reference.sprite->setSheet(sheet.path);
    reference.sprite->setFrame("walk_3");
    reference.build();
    expectRect(s.textureRect(), reference.textureRect());
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 1u) << log.describeErrors();
}


// a deserialized index (no frame name) past the frames of a sheet short for now: kept, the last
// frame drawn, one line for 100 updates; the full sheet shows that index
TEST(SpriteTest, ASheetTooShortForTheAuthoredIndexKeepsItUntilTheRightSheetArrives){
    const ShortSheet sheet = shortSheet("authored-index");
    test::LogCapture log;
    SpriteScene s;
    SpriteComponent& authored = s.scene.getComponent<SpriteComponent>(s.sprite->getEntity());
    authored.sheet = sheet.path;
    authored.frame = 3;
    for (int i = 0; i < 100; i++){
        s.build();
    }
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 1u) << log.describeErrors();
    EXPECT_EQ(s.scene.getComponent<SpriteComponent>(s.sprite->getEntity()).frame, 3);
    EXPECT_EQ(s.sprite->getFrameIndex(), 3);
    {
        SCOPED_TRACE("saved");
        Scene copy;
        const Entity entity = cookedCopy(s.scene, s.sprite->getEntity(), copy);
        EXPECT_EQ(copy.getComponent<SpriteComponent>(entity).frame, 3);
    }
    sheet.mend();
    s.build();
    EXPECT_EQ(s.sprite->getFrameIndex(), 3);
    EXPECT_EQ(s.sprite->getFrameName(), "walk_3");
    EXPECT_EQ(log.count(D_LOG_ERROR, "sprite frame"), 1u) << log.describeErrors();
}

// a script stepping the frame past the end of a loaded sheet (sprite.frame = sprite.frame + 1)
// reads the last frame back, with main's error for each refused set and nothing kept unresolved
TEST(SpriteTest, SteppingAnIndexPastALoadedSheetStopsAtItsLastFrame){
    const LateSheet late = lateSheet("step", "s", 3);
    late.arrive();
    test::LogCapture log;
    SpriteScene s;
    s.sprite->setSheet(late.path);
    s.build();
    for (int i = 0; i < 5; i++){
        s.sprite->setFrame(s.sprite->getFrameIndex() + 1);
        s.build();
    }
    EXPECT_EQ(s.sprite->getFrameIndex(), 2);
    EXPECT_EQ(s.sprite->getFrameName(), "s2");
    const auto errors = log.entries(D_LOG_ERROR, "Cannot use invalid sprite frame: 3 (" + late.path + " has 3 frames)");
    EXPECT_EQ(errors.size(), 3u) << log.describeErrors();
    EXPECT_EQ(log.errors().size(), 3u) << log.describeErrors();
}

// #1015: a scene's load reads a sprite's sheet before the editor's sheet provider is installed
// (the texture's single frame); with the provider the sprite draws the frame its saved name
// names, its rect in the page, and keeps the name
TEST(SpriteTest, SheetReadBeforeTheProviderDrawsTheSavedFrame){
    jasperengine::test::TestTempDir dir("sprite-late-provider");
    jasperengine::test::TestSystem::get().setAssetPath(dir.path().string());
    std::filesystem::create_directories(dir.path() / "sprites");
    ASSERT_TRUE(jasperengine::test::writePng((dir.path() / "sprites" / "strip.png").string(), std::vector<uint8_t>(32 * 8 * 4, 255), 32, 8));
    const std::string texture = "sprites/strip.png";
    SpriteSheetData strip;
    strip.source = texture;
    strip.pages.push_back({texture, 32, 8});
    for (int i = 0; i < 4; i++){
        SpriteFrame frame;
        frame.name = "strip_" + std::to_string(i);
        frame.rect = Rect(static_cast<float>(i * 8), 0.0f, 8.0f, 8.0f);
        frame.key = SpriteSheetSources::frameTextureKey(frame.rect);
        frame.sourceSize = Vector2(8.0f, 8.0f);
        frame.pivot = Vector2(4.0f, 4.0f);
        strip.frames.push_back(frame);
    }
    const std::filesystem::path record = dir.path() / "strip.json";
    io::AtomicWriteOptions options;
    options.durability = io::Durability::Cache;
    ASSERT_TRUE(io::writeFileAtomic(record, writeSheet(strip), options).ok());
    SpriteSheetPool::invalidate(texture);

    SpriteScene s;
    s.sprite->setSheet(texture);
    // what the scene's decode leaves: the saved frame and its name, the name to resolve; and the
    // load report's check, which reads the sheet (StreamComponents)
    SpriteComponent& sprite = s.scene.getComponent<SpriteComponent>(s.sprite->getEntity());
    sprite.frame = 2;
    sprite.frameName = "strip_2";
    sprite.resolveFrameName = true;
    std::shared_ptr<const SpriteSheetData> single = SpriteSheetPool::get(texture);
    ASSERT_TRUE(single);
    ASSERT_EQ(single->frameCount(), 1);

    // the editor attaches: its provider answers the texture's sheet
    const std::string reference = ImportedAssets::reference(texture, "sheet");
    ImportedAssets::setSheetProvider([&](const std::string& ref, std::string& out){
        if (ref != reference) return false;
        out = record.string();
        return true;
    });
    const MeshComponent& mesh = s.build();
    ImportedAssets::setSheetProvider(nullptr);
    ASSERT_TRUE(sprite.sheetData);
    EXPECT_EQ(sprite.sheetData->frameCount(), 4);
    EXPECT_EQ(sprite.frame, 2);
    EXPECT_EQ(sprite.frameName, "strip_2");
    Rect rect = mesh.submeshes[0].textureRect;
    EXPECT_NEAR(rect.getX(), 0.5f, 1e-5f);
    EXPECT_NEAR(rect.getY(), 0.0f, 1e-5f);
    EXPECT_NEAR(rect.getWidth(), 0.25f, 1e-5f);
    EXPECT_NEAR(rect.getHeight(), 1.0f, 1e-5f);
    EXPECT_EQ(mesh.submeshes[0].material.baseColorTexture.getPath(), texture);
    SpriteSheetPool::invalidate(texture);
    jasperengine::test::TestSystem::get().setAssetPath("");
}

}  // namespace SpriteTest_cpp
