// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Inline frames and the Sliced key (docs/specs/S45-sprite-atlas.md AC8, R8, R20, R40): a legacy
// sprite with 300 inline frames loads and saves them all (no 128-frame cap), the generated scene
// code sizes the list before writing the rects, drawMode round-trips and is written only when
// not Simple (a file without it is Simple, and an editor without S45 keeps it as unknown data:
// the key is additive, no format bump). The version-bump migration test is S44's.

#include "support/EditorTestSupport.h"

#include "Stream.h"
#include "StreamMigrations.h"
#include "component/SpriteComponent.h"

#include <gtest/gtest.h>

namespace SpriteInlineFramesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    YAML::Node& spriteNode(YAML::Node& root) {
        static YAML::Node node;
        for (YAML::Node entity : root["entities"]) {
            if (entity["name"] && entity["name"].as<std::string>() == "Hero") {
                node.reset(entity["components"]["sprite"]);
                return node;
            }
        }
        return node;
    }

    Entity heroOf(const DecodedScene& decoded) {
        for (Entity e : decoded.scene->entities) {
            if (decoded.scene->scene->getEntityName(e) == "Hero") return e;
        }
        return NULL_ENTITY;
    }

}

TEST(SpriteInlineFrames, ThreeHundredFramesLoadAndSave) {
    YAML::Node root = YAML::Load(readText(fixture("migrations/scene-v7-sprites.scene")));
    YAML::Node& sprite = spriteNode(root);
    YAML::Node frames(YAML::NodeType::Sequence);
    for (int i = 0; i < 300; i++) {
        YAML::Node f;
        f["name"] = "f" + std::to_string(i);
        YAML::Node rect(YAML::NodeType::Sequence);
        rect.SetStyle(YAML::EmitterStyle::Flow);
        for (int v : {(i % 20) * 16, (i / 20) * 16, 16, 16}) rect.push_back(v);
        f["rect"] = rect;
        frames.push_back(f);
    }
    sprite["framesRect"] = frames;
    DecodedScene decoded = decodeSceneText(YAML::Dump(root));
    const Entity hero = heroOf(decoded);
    ASSERT_NE(hero, NULL_ENTITY);
    const SpriteComponent& component = decoded.scene->scene->getComponent<SpriteComponent>(hero);
    ASSERT_EQ(component.numFramesRect, 300u);
    EXPECT_EQ(component.framesRect[299].name, "f299");
    EXPECT_GE(component.framesRect.stored(), 300u);
    YAML::Node saved = encodeScene(decoded);
    YAML::Node& savedSprite = spriteNode(saved);
    ASSERT_TRUE(savedSprite["framesRect"]);
    EXPECT_EQ(savedSprite["framesRect"].size(), 300u);
    EXPECT_EQ(savedSprite["framesRect"][299]["name"].as<std::string>(), "f299");
}

TEST(SpriteInlineFrames, SlicedDrawModeIsAdditive) {
    YAML::Node root = YAML::Load(readText(fixture("migrations/scene-v7-sprites.scene")));
    root["formatVersion"] = StreamMigrations::currentVersion(DocumentKind::Scene);
    {
        // without the key: Simple, and saving writes none
        DecodedScene decoded = decodeSceneText(YAML::Dump(root));
        EXPECT_EQ(decoded.scene->scene->getComponent<SpriteComponent>(heroOf(decoded)).drawMode, SpriteDrawMode::SIMPLE);
        YAML::Node saved = encodeScene(decoded);
        EXPECT_FALSE(spriteNode(saved)["drawMode"]);
    }
    spriteNode(root)["drawMode"] = "sliced";
    DecodedScene decoded = decodeSceneText(YAML::Dump(root));
    EXPECT_EQ(decoded.report.dropped(), 0u);
    const Entity hero = heroOf(decoded);
    EXPECT_EQ(decoded.scene->scene->getComponent<SpriteComponent>(hero).drawMode, SpriteDrawMode::SLICED);
    YAML::Node saved = encodeScene(decoded);
    ASSERT_TRUE(spriteNode(saved)["drawMode"]);
    EXPECT_EQ(spriteNode(saved)["drawMode"].as<std::string>(), "sliced");
    // an optional key: the format version does not move for it
    EXPECT_EQ(saved["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));

    // an editor that does not know the key (S03): it stays as unknown data, written back as it was
    YAML::Node unknown = root;
    spriteNode(unknown)["drawMode"] = "sliced";
    spriteNode(unknown)["someFutureKey"] = 7;
    DecodedScene withFuture = decodeSceneText(YAML::Dump(unknown));
    YAML::Node again = encodeScene(withFuture);
    ASSERT_TRUE(spriteNode(again)["someFutureKey"]);
    EXPECT_EQ(spriteNode(again)["someFutureKey"].as<int>(), 7);
}

// #549, #1006: a legacy sprite sized by its frame saves 0 x 0, so it follows its frames again once
// loaded; a size set by hand saves as it is, even one equal to the native size it took (it saved 0
// and came back native). #371: Flip Y (mirrorY) is additive, written only when set.
TEST(SpriteInlineFrames, FrameSizeSavesAsZeroAndFlipYIsAdditive) {
    YAML::Node root = YAML::Load(readText(fixture("migrations/scene-v7-sprites.scene")));
    root["formatVersion"] = StreamMigrations::currentVersion(DocumentKind::Scene);
    DecodedScene decoded = decodeSceneText(YAML::Dump(root));
    SpriteComponent& sprite = decoded.scene->scene->getComponent<SpriteComponent>(heroOf(decoded));
    ASSERT_TRUE(sprite.sheet.empty());
    // what MeshSystem::createSprite leaves on a sprite at 0 x 0 showing a 26 x 48 frame
    sprite.width = 0;
    sprite.height = 0;
    sprite.autoWidth = 26;
    sprite.autoHeight = 48;
    {
        YAML::Node saved = encodeScene(decoded);
        EXPECT_EQ(spriteNode(saved)["width"].as<unsigned int>(), 0u);
        EXPECT_EQ(spriteNode(saved)["height"].as<unsigned int>(), 0u);
        EXPECT_FALSE(spriteNode(saved)["mirrorY"]);
    }
    // typed, the very size it took: explicit, across a save and a load
    sprite.width = 26;
    sprite.height = 48;
    {
        YAML::Node saved = encodeScene(decoded);
        EXPECT_EQ(spriteNode(saved)["width"].as<unsigned int>(), 26u);
        EXPECT_EQ(spriteNode(saved)["height"].as<unsigned int>(), 48u);
        DecodedScene loaded = decodeSceneText(YAML::Dump(saved));
        const SpriteComponent& back = loaded.scene->scene->getComponent<SpriteComponent>(heroOf(loaded));
        EXPECT_EQ(back.width, 26u);
        EXPECT_EQ(back.height, 48u);
    }
    sprite.width = 30;
    sprite.mirrorY = true;
    YAML::Node saved = encodeScene(decoded);
    EXPECT_EQ(spriteNode(saved)["width"].as<unsigned int>(), 30u);
    EXPECT_EQ(spriteNode(saved)["height"].as<unsigned int>(), 48u);
    ASSERT_TRUE(spriteNode(saved)["mirrorY"]);
    EXPECT_EQ(saved["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    DecodedScene loaded = decodeSceneText(YAML::Dump(saved));
    EXPECT_EQ(loaded.report.dropped(), 0u);
    EXPECT_TRUE(loaded.scene->scene->getComponent<SpriteComponent>(heroOf(loaded)).mirrorY);
}

// #1006: an older scene loads as it was saved and saves back the same: an explicit size and its
// pivot stay (no default of a new sprite reaches it), a 0 x 0 sprite stays native
TEST(SpriteInlineFrames, AnOldSceneKeepsItsSizesAndPivots) {
    YAML::Node root = YAML::Load(readText(fixture("migrations/scene-v7-sprites.scene")));
    root["formatVersion"] = StreamMigrations::currentVersion(DocumentKind::Scene);
    for (const unsigned int size : {16u, 0u}) {
        SCOPED_TRACE(size);
        YAML::Node source = YAML::Clone(root);
        spriteNode(source)["width"] = size;
        spriteNode(source)["height"] = size == 0 ? 0u : 24u;
        DecodedScene decoded = decodeSceneText(YAML::Dump(source));
        const SpriteComponent& sprite = decoded.scene->scene->getComponent<SpriteComponent>(heroOf(decoded));
        EXPECT_EQ(sprite.width, size);
        EXPECT_EQ(sprite.height, size == 0 ? 0u : 24u);
        EXPECT_EQ(sprite.pivotPreset, PivotPreset::BOTTOM_CENTER);
        YAML::Node saved = encodeScene(decoded);
        EXPECT_EQ(spriteNode(saved)["width"].as<unsigned int>(), size);
        EXPECT_EQ(spriteNode(saved)["height"].as<unsigned int>(), size == 0 ? 0u : 24u);
        EXPECT_EQ(spriteNode(saved)["pivotPreset"].as<std::string>(), "bottom_center");
    }
}

}  // namespace SpriteInlineFramesTest_cpp
