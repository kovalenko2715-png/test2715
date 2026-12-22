// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S41 AC12 (R6): Pixels Per Unit. A sprite's and a tilemap's quads are their pixel sizes over
// their Pixels Per Unit (0: the project's); at PPU 0 and 1 the vertices are the pixel sizes, as
// before S41, and spriteWorldSize is what world-size readers use. A sheet Sprite (S44) takes its
// sheet's Pixels Per Unit unless it has its own. #1006: the drawn size of a native sprite is read
// before any build too (the editor's collider fits, bounds and rect tool), and Sprite.nativeSize
// turns it on and off.

#include "Engine.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "component/TilemapComponent.h"
#include "object/Camera.h"
#include "object/Sprite.h"
#include "object/Tilemap.h"
#include "sprite/SpriteSheet.h"
#include "sprite/SpriteSheetPool.h"
#include "subsystem/MeshSystem.h"
#include "texture/TextureData.h"

#include <gtest/gtest.h>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace SpritePpuTest_cpp {

using namespace jasperengine;

namespace {

    const std::vector<uint8_t>& ppuTestPixels(){
        static const std::vector<uint8_t> pixels(16 * 16 * 4, 255);
        return pixels;
    }

    TextureData ppuTestTexture(){
        return TextureData(16, 16, 16 * 16 * 4, ColorFormat::RGBA, 4, (void*)ppuTestPixels().data());
    }

    // restores the project's Pixels Per Unit whatever the test sets
    struct ProjectPixelsPerUnit {
        explicit ProjectPixelsPerUnit(int ppu){ Engine::setPixelsPerUnit(ppu); }
        ~ProjectPixelsPerUnit(){ Engine::setPixelsPerUnit(1); }
    };

    // the sprite's quad, built by its MeshSystem
    std::vector<uint8_t> spriteVertices(float spritePpu, int projectPpu, PivotPreset pivot, AABB* bounds = nullptr){
        ProjectPixelsPerUnit project(projectPpu);
        Scene scene;
        Camera camera(&scene);
        camera.setType(CameraType::CAMERA_ORTHO);
        camera.activate();
        Sprite sprite(&scene);
        sprite.setTexture("pixelart|ppu|white", ppuTestTexture());
        sprite.setSize(16, 16);
        sprite.setPivotPreset(pivot);
        sprite.setPixelsPerUnit(spritePpu);
        scene.getSystem<MeshSystem>()->update(0);
        const MeshComponent& mesh = scene.getComponent<MeshComponent>(sprite.getEntity());
        if (bounds)
            *bounds = mesh.aabb;
        return std::vector<uint8_t>(mesh.buffer.getData(), mesh.buffer.getData() + mesh.buffer.getSize());
    }

}

TEST(SpritePpuTest, QuadIsPixelsOverPixelsPerUnit){
    AABB bounds;
    // project PPU 16: a 16 x 16 sprite is one unit
    spriteVertices(0.0f, 16, PivotPreset::BOTTOM_LEFT, &bounds);
    EXPECT_FLOAT_EQ(bounds.getMinimum().x, 0.0f);
    EXPECT_FLOAT_EQ(bounds.getMaximum().x, 1.0f);
    EXPECT_FLOAT_EQ(bounds.getMaximum().y, 1.0f);
    // its own PPU 32 wins: half a unit
    spriteVertices(32.0f, 16, PivotPreset::BOTTOM_LEFT, &bounds);
    EXPECT_FLOAT_EQ(bounds.getMaximum().x, 0.5f);
    EXPECT_FLOAT_EQ(bounds.getMaximum().y, 0.5f);
    // the pivot is in the same units
    spriteVertices(16.0f, 1, PivotPreset::CENTER, &bounds);
    EXPECT_FLOAT_EQ(bounds.getMinimum().x, -0.5f);
    EXPECT_FLOAT_EQ(bounds.getMaximum().x, 0.5f);
}

// PPU 0 (the project's 1) and 1 give the vertices of before: the pixel sizes, byte for byte
TEST(SpritePpuTest, DefaultPixelsPerUnitKeepsTheVertices){
    const std::vector<uint8_t> unset = spriteVertices(0.0f, 1, PivotPreset::CENTER);
    const std::vector<uint8_t> one = spriteVertices(1.0f, 1, PivotPreset::CENTER);
    ASSERT_FALSE(unset.empty());
    EXPECT_EQ(unset, one);
    AABB bounds;
    spriteVertices(0.0f, 1, PivotPreset::CENTER, &bounds);
    EXPECT_FLOAT_EQ(bounds.getMinimum().x, -8.0f);
    EXPECT_FLOAT_EQ(bounds.getMaximum().x, 8.0f);
    EXPECT_FLOAT_EQ(bounds.getMinimum().y, -8.0f);
}

TEST(SpritePpuTest, WorldSize){
    SpriteComponent sprite;
    sprite.width = 16;
    sprite.height = 8;
    EXPECT_EQ(spriteWorldSize(sprite), Vector2(16.0f, 8.0f));
    {
        ProjectPixelsPerUnit project(16);
        EXPECT_EQ(spriteWorldSize(sprite), Vector2(1.0f, 0.5f));
        sprite.pixelsPerUnit = 32.0f;
        EXPECT_EQ(spriteWorldSize(sprite), Vector2(0.5f, 0.25f));
    }
    EXPECT_FLOAT_EQ(resolvePixelsPerUnit(0.0f), 1.0f);
    EXPECT_FLOAT_EQ(resolvePixelsPerUnit(4.0f), 4.0f);
    // the project's is clamped to 1..256
    Engine::setPixelsPerUnit(0);
    EXPECT_EQ(Engine::getPixelsPerUnit(), 1);
    Engine::setPixelsPerUnit(1000);
    EXPECT_EQ(Engine::getPixelsPerUnit(), 256);
    Engine::setPixelsPerUnit(1);
}

TEST(SpritePpuTest, TilemapQuadsArePixelsOverPixelsPerUnit){
    ProjectPixelsPerUnit project(16);
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    Tilemap tilemap(&scene);
    tilemap.setTexture("pixelart|ppu|white", ppuTestTexture());
    // its tileset is submesh 0 (a scene lists a tilemap's submeshes; addRect with a path adds one)
    scene.getComponent<MeshComponent>(tilemap.getEntity()).numSubmeshes = 1;
    tilemap.addRect(0, "tile", Rect(0, 0, 16, 16));
    tilemap.addTile(0, Vector2(0, 0), 16, 16);
    tilemap.addTile(0, Vector2(16, 0), 16, 16);
    const MeshComponent& mesh = scene.getComponent<MeshComponent>(tilemap.getEntity());
    const TilemapComponent& built = scene.getComponent<TilemapComponent>(tilemap.getEntity());
    // The tileset was supplied in memory, so the first mesh update has its dimensions.
    scene.getSystem<MeshSystem>()->update(0);
    ASSERT_FALSE(built.needUpdateTilemap) << "the tilemap never built";
    SCOPED_TRACE(::testing::Message() << "tiles " << built.numTiles << ", rects " << built.numTilesRect << ", rendered "
                 << built.renderedTiles << ", vertices " << mesh.buffer.getCount() << ", submeshes " << mesh.numSubmeshes
                 << ", texture " << mesh.submeshes[0].material.baseColorTexture.getWidth());
    EXPECT_FLOAT_EQ(mesh.aabb.getMaximum().x, 2.0f);
    EXPECT_FLOAT_EQ(mesh.aabb.getMaximum().y, 1.0f);
}

TEST(SpritePpuTest, SheetSpriteTakesItsOwnOverTheSheets){
    const std::string path = "pixelart-test://ppu-sheet";
    SpriteSheetData data;
    data.pixelsPerUnit = 16.0f;
    data.pages.push_back({"pixelart|ppu|sheet-page", 16, 16});
    SpriteFrame frame;
    frame.name = "f0";
    frame.rect = Rect(0.0f, 0.0f, 16.0f, 16.0f);
    frame.sourceSize = Vector2(16.0f, 16.0f);
    data.frames.push_back(frame);
    SpriteSlice slice;
    slice.name = "box";
    SpriteSliceKey key;
    key.bounds = Rect(0.0f, 0.0f, 16.0f, 16.0f);
    slice.keys.push_back(key);
    data.slices.push_back(slice);
    auto sheet = std::make_shared<const SpriteSheetData>(data);
    SpriteSheetPool::registerSource([path](const std::string& p){ return p == path; }, [sheet](const std::string&){ return sheet; });

    // the quad's and the slice "box"'s width (a collider's slice is in the quad's units)
    auto bounds = [&](float spritePpu, float& sliceWidth){
        Scene scene;
        Camera camera(&scene);
        camera.setType(CameraType::CAMERA_ORTHO);
        camera.activate();
        Sprite sprite(&scene);
        sprite.setSheet(path);
        sprite.setFrame(0);
        sprite.setPivotPreset(PivotPreset::BOTTOM_LEFT);
        sprite.setPixelsPerUnit(spritePpu);
        scene.getSystem<MeshSystem>()->update(0);
        Rect slice;
        sliceWidth = sprite.getSliceRect("box", slice) ? slice.getWidth() : -1.0f;
        return scene.getComponent<MeshComponent>(sprite.getEntity()).aabb;
    };
    float sliceWidth = 0.0f;
    // PPU 0: the sheet's 16, a 16 x 16 frame is one unit (the project's 1 is not used)
    AABB box = bounds(0.0f, sliceWidth);
    EXPECT_FLOAT_EQ(box.getMaximum().x, 1.0f);
    EXPECT_FLOAT_EQ(box.getMaximum().y, 1.0f);
    EXPECT_FLOAT_EQ(sliceWidth, 1.0f);
    // its own 32 wins: half a unit
    box = bounds(32.0f, sliceWidth);
    EXPECT_FLOAT_EQ(box.getMaximum().x, 0.5f);
    EXPECT_FLOAT_EQ(box.getMaximum().y, 0.5f);
    EXPECT_FLOAT_EQ(sliceWidth, 0.5f);
    SpriteSheetPool::invalidate(path);
}

// #1006: the size a sprite draws at, read before any build (a new sprite, an image just given): an
// explicit size as it is, a native one from its texture's frame or its sheet frame, over the right
// Pixels Per Unit; nothing to measure, no size
TEST(SpritePpuTest, DrawnSizeWithoutABuild){
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    {
        SCOPED_TRACE("legacy native");
        Sprite sprite(&scene);
        sprite.setTexture("pixelart|ppu|white", ppuTestTexture());
        sprite.setPivotPreset(PivotPreset::CENTER);
        const SpriteComponent& comp = scene.getComponent<SpriteComponent>(sprite.getEntity());
        const MeshComponent* mesh = scene.findComponent<MeshComponent>(sprite.getEntity());
        EXPECT_EQ(MeshSystem::spriteDrawnPixels(comp, mesh), Vector2(16.0f, 16.0f));
        Vector2 lo, hi;
        ASSERT_TRUE(MeshSystem::spriteLocalBounds(comp, mesh, lo, hi));
        EXPECT_EQ(lo, Vector2(-8.0f, -8.0f));
        EXPECT_EQ(hi, Vector2(8.0f, 8.0f));
        // a frame chosen: its size, built or not
        sprite.addFrame("strip", 0.0f, 0.0f, 8.0f, 2.0f);
        sprite.setFrame(0);
        EXPECT_EQ(MeshSystem::spriteDrawnPixels(comp, mesh), Vector2(8.0f, 2.0f));
        scene.getSystem<MeshSystem>()->update(0);
        EXPECT_EQ(MeshSystem::spriteDrawnPixels(comp, mesh), Vector2(8.0f, 2.0f));
        EXPECT_EQ(spriteWorldSize(comp), Vector2(8.0f, 2.0f));
        // set by hand: as it is
        sprite.setSize(5, 6);
        EXPECT_EQ(MeshSystem::spriteDrawnPixels(comp, mesh), Vector2(5.0f, 6.0f));
    }
    {
        SCOPED_TRACE("sheet native");
        const std::string path = "pixelart-test://drawn-sheet";
        SpriteSheetData data;
        data.pixelsPerUnit = 16.0f;
        data.pages.push_back({"pixelart|ppu|drawn-page", 16, 8});
        SpriteFrame frame;
        frame.name = "f0";
        frame.rect = Rect(0.0f, 0.0f, 16.0f, 8.0f);
        frame.sourceSize = Vector2(16.0f, 8.0f);
        data.frames.push_back(frame);
        auto sheet = std::make_shared<const SpriteSheetData>(data);
        SpriteSheetPool::registerSource([path](const std::string& p){ return p == path; }, [sheet](const std::string&){ return sheet; });
        Sprite sprite(&scene);
        sprite.setSheet(path);
        sprite.setFrame(0);
        sprite.setPivotPreset(PivotPreset::BOTTOM_LEFT);
        const SpriteComponent& comp = scene.getComponent<SpriteComponent>(sprite.getEntity());
        const MeshComponent* mesh = scene.findComponent<MeshComponent>(sprite.getEntity());
        // 16 x 8 pixels at the sheet's 16 per unit
        EXPECT_EQ(MeshSystem::spriteDrawnPixels(comp, mesh), Vector2(16.0f, 8.0f));
        EXPECT_EQ(MeshSystem::spriteDrawnWorldSize(comp, mesh), Vector2(1.0f, 0.5f));
        scene.getSystem<MeshSystem>()->update(0);
        EXPECT_FLOAT_EQ(mesh->aabb.getMaximum().x, 1.0f);
        EXPECT_FLOAT_EQ(mesh->aabb.getMaximum().y, 0.5f);
        EXPECT_EQ(spriteWorldSize(comp), Vector2(1.0f, 0.5f));
        Vector2 lo, hi;
        ASSERT_TRUE(MeshSystem::spriteLocalBounds(comp, mesh, lo, hi));
        EXPECT_EQ(lo, Vector2(0.0f, 0.0f));
        EXPECT_EQ(hi, Vector2(1.0f, 0.5f));
        SpriteSheetPool::invalidate(path);
    }
    Sprite empty(&scene);
    const SpriteComponent& comp = scene.getComponent<SpriteComponent>(empty.getEntity());
    const MeshComponent* mesh = scene.findComponent<MeshComponent>(empty.getEntity());
    Vector2 lo, hi;
    EXPECT_EQ(MeshSystem::spriteDrawnPixels(comp, mesh), Vector2(0.0f, 0.0f));
    EXPECT_FALSE(MeshSystem::spriteLocalBounds(comp, mesh, lo, hi));
}

// #1006: Sprite.nativeSize (Lua's too): true is width and height 0, following each texture; false
// keeps the size drawn now as the sprite's own, though it equals the native size
TEST(SpritePpuTest, NativeSizeTurnsOnAndOff){
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    camera.activate();
    Sprite sprite(&scene);
    sprite.setTexture("pixelart|ppu|white", ppuTestTexture());
    scene.getSystem<MeshSystem>()->update(0);
    EXPECT_TRUE(sprite.isNativeSize());
    sprite.setNativeSize(false);
    EXPECT_FALSE(sprite.isNativeSize());
    EXPECT_EQ(scene.getComponent<SpriteComponent>(sprite.getEntity()).width, 16u);
    EXPECT_EQ(scene.getComponent<SpriteComponent>(sprite.getEntity()).height, 16u);
    sprite.setNativeSize(true);
    EXPECT_TRUE(sprite.isNativeSize());
    EXPECT_EQ(scene.getComponent<SpriteComponent>(sprite.getEntity()).width, 0u);
    EXPECT_EQ(sprite.getWidth(), 16u);
}

}  // namespace SpritePpuTest_cpp
