// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Texture sheets (docs/specs/S45-sprite-atlas.md AC11, R10, R11, §6.4): the meta form of a
// texture's Sprite Mode round-trips; a grid with offset, spacing and skipped empty cells and
// multiple frames with pivots and borders build their frames from the texture's pixels;
// "coin@16x16.png" is a grid without any meta write, a size that does not divide the image warns
// with the leftover pixels; a newer meta version is read-only; the MCP form validates; Aseprite's
// json-hash and json-array data fill the frames (Slice... > From JSON). A scene the project's
// load opens (a workspace tab) reads its sprites' texture sheets through the import cache, and
// keeps their saved frames (#1015).

#include "SpriteAtlasTestSupport.h"
#include "sprite/SpriteMigration.h"
#include "support/EditorTestSupport.h"

#include "Project.h"
#include "Scene.h"
#include "Workspace.h"
#include "io/AtomicFile.h"
#include "component/SpriteComponent.h"
#include "sprite/SpriteSheetPool.h"
#include "subsystem/MeshSystem.h"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

namespace SpriteSheetBuilderTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::sprite;
using namespace jasperengine::editor::sprite::test;
using jasperengine::editor::pixelart::IntRect;
using jasperengine::editor::pixelart::PixelImage;

TEST(SpriteSheetBuilder, MetaFormRoundTrips) {
    TextureSheetSettings grid;
    grid.mode = TextureSpriteMode::GRID;
    grid.grid = {16, 16, 2, 1, 1, 1, 0, true, "coin_"};
    grid.pivotPreset = PivotPreset::BOTTOM_CENTER;
    TextureSheetSettings multiple;
    multiple.mode = TextureSpriteMode::MULTIPLE;
    TextureSheetFrame f;
    f.name = "idle_0";
    f.rect = Rect(0, 0, 16, 16);
    f.hasPivot = true;
    f.pivot = Vector2(8, 16);
    f.border = Vector4(1, 2, 3, 4);
    multiple.frames = {f};
    multiple.customPivot = true;
    multiple.pivotNormalized = Vector2(0.5f, 0.25f);
    for (const TextureSheetSettings& s : {grid, multiple}) {
        const YAML::Node node = sheetSettingsToYaml(s);
        EXPECT_EQ(node["version"].as<int>(), 1);
        TextureSheetSettings back;
        std::vector<editor::pixelart::PixelProblem> problems;
        ASSERT_TRUE(sheetSettingsFromYaml(YAML::Load(YAML::Dump(node)), back, problems));
        EXPECT_TRUE(problems.empty());
        EXPECT_TRUE(back == s) << YAML::Dump(node);
        // and the MCP form
        TextureSheetSettings fromJson;
        ASSERT_TRUE(sheetSettingsFromJson(sheetSettingsToJson(s), TextureSheetSettings(), fromJson, problems));
        EXPECT_TRUE(fromJson == s);
    }
    // a newer version: read-only
    YAML::Node newer = sheetSettingsToYaml(grid);
    newer["version"] = 2;
    TextureSheetSettings out;
    std::vector<editor::pixelart::PixelProblem> problems;
    EXPECT_FALSE(sheetSettingsFromYaml(newer, out, problems));
    ASSERT_FALSE(problems.empty());
    EXPECT_EQ(problems[0].field, "spriteSheet.version");
    // the MCP form names what is wrong
    problems.clear();
    EXPECT_FALSE(sheetSettingsFromJson(nlohmann::json{{"mode", "grid"}, {"grid", {{"cell", {0, 16}}}}}, TextureSheetSettings(), out, problems));
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_EQ(problems[0].field, "grid.cell");
}

TEST(SpriteSheetBuilder, GridAndMultipleFromTheTexturesPixels) {
    editor::test::ensureEngine();
    ScratchDir dir("texture-sheets");
    // 3 x 2 cells of 8 x 8 at (2, 1), spacing 1; cell (2, 1) transparent
    PixelImage image(2 + 3 * 8 + 2 + 3, 1 + 2 * 8 + 1);
    for (int r = 0; r < 2; r++) {
        for (int c = 0; c < 3; c++) {
            if (r == 1 && c == 2) continue;
            image.blit(memberImage(8, 8, IntRect{1, 1, 6, 6}, r * 3 + c), 2 + c * 9, 1 + r * 9);
        }
    }
    const std::filesystem::path file = dir.assets() / "hero.png";
    ASSERT_TRUE(image.savePng(file));
    TextureSheetSettings grid;
    grid.mode = TextureSpriteMode::GRID;
    grid.grid = {8, 8, 2, 1, 1, 1, 0, true, "hero_"};
    writeSpriteMode(file, grid);
    const TextureSheetInfo info = textureSheetSettings(file);
    EXPECT_EQ(info.source, TextureSheetInfo::Source::Meta);
    ASSERT_TRUE(info.isSheet());
    const TextureSheetBuild built = buildTextureSheet(file, "hero.png", info.settings);
    ASSERT_TRUE(built.ok);
    ASSERT_EQ(built.sheet.frames.size(), 5u);
    EXPECT_EQ(built.sheet.frames[4].name, "hero_4");
    Rect fifth = built.sheet.frames[4].rect;
    EXPECT_FALSE(fifth != Rect(11, 10, 8, 8));
    EXPECT_FALSE(built.warnings.empty()) << "3 pixels are left on the right";

    // multiple: explicit frames with pivots, the rest from the default pivot
    TextureSheetSettings multiple;
    multiple.mode = TextureSpriteMode::MULTIPLE;
    multiple.pivotPreset = PivotPreset::TOP_LEFT;
    TextureSheetFrame a;
    a.name = "a";
    a.rect = Rect(2, 1, 8, 8);
    a.hasPivot = true;
    a.pivot = Vector2(4, 8);
    TextureSheetFrame b;
    b.name = "b";
    b.rect = Rect(11, 1, 8, 8);
    multiple.frames = {a, b};
    writeSpriteMode(file, multiple);
    const TextureSheetBuild multi = buildTextureSheet(file, "hero.png", textureSheetSettings(file).settings);
    ASSERT_EQ(multi.sheet.frames.size(), 2u);
    EXPECT_EQ(multi.sheet.frames[0].pivot, Vector2(4, 8));
    EXPECT_EQ(multi.sheet.frames[1].pivot, Vector2(0, 0));
}

TEST(SpriteSheetBuilder, CellSizeFileNameNeedsNoMeta) {
    editor::test::ensureEngine();
    ScratchDir dir("cell-size");
    PixelImage image(16 * 3 + 5, 16);
    for (int c = 0; c < 3; c++) image.blit(memberImage(16, 16, IntRect{2, 2, 12, 12}, c), c * 16, 0);
    const std::filesystem::path file = dir.assets() / "coin@16x16.png";
    ASSERT_TRUE(image.savePng(file));
    const TextureSheetInfo info = textureSheetSettings(file);
    EXPECT_EQ(info.source, TextureSheetInfo::Source::FileName);
    EXPECT_EQ(info.cellWidth, 16);
    const TextureSheetBuild built = buildTextureSheet(file, "coin@16x16.png", info.settings);
    ASSERT_EQ(built.sheet.frames.size(), 3u);
    EXPECT_EQ(built.sheet.frames[0].name, "coin_0");
    EXPECT_EQ(built.sheet.frames[2].name, "coin_2");
    ASSERT_FALSE(built.warnings.empty());
    EXPECT_NE(built.warnings[0].find("leaves 5 pixel(s) on the right"), std::string::npos) << built.warnings[0];
    EXPECT_FALSE(std::filesystem::exists(editor::SetAssetMetaCmd::metaPathOf(file))) << "nothing is written to the meta";
}

TEST(SpriteSheetBuilder, FramesFromAsepriteJson) {
    const std::string hash = R"({"frames": {
        "hero 0.aseprite": {"frame": {"x": 0, "y": 0, "w": 16, "h": 24}, "duration": 100},
        "hero 1.aseprite": {"frame": {"x": 16, "y": 0, "w": 16, "h": 24}, "duration": 100},
        "hero 2.aseprite": {"frame": {"x": 32, "y": 0, "w": 15, "h": 24}, "duration": 100}},
      "meta": {"slices": [{"name": "nine", "keys": [{"frame": 1, "bounds": {"x": 0, "y": 0, "w": 16, "h": 24},
                                                    "center": {"x": 4, "y": 5, "w": 8, "h": 12}, "pivot": {"x": 8, "y": 24}}]}]}})";
    std::vector<TextureSheetFrame> frames;
    editor::pixelart::PixelProblem problem;
    ASSERT_TRUE(framesFromAsepriteJson(hash, frames, problem)) << problem.message;
    ASSERT_EQ(frames.size(), 3u);
    EXPECT_EQ(frames[0].name, "hero 0");
    EXPECT_EQ(frames[2].name, "hero 2");
    Rect third = frames[2].rect;
    EXPECT_FALSE(third != Rect(32, 0, 15, 24));
    EXPECT_EQ(frames[1].border, Vector4(4, 5, 4, 7));
    EXPECT_TRUE(frames[1].hasPivot);
    EXPECT_EQ(frames[1].pivot, Vector2(8, 24));

    const std::string array = R"({"frames": [{"filename": "a", "frame": {"x": 0, "y": 0, "w": 8, "h": 8}},
                                             {"filename": "b", "frame": {"x": 8, "y": 0, "w": 8, "h": 8}}]})";
    ASSERT_TRUE(framesFromAsepriteJson(array, frames, problem));
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[1].name, "b");
    EXPECT_FALSE(framesFromAsepriteJson("{\"nope\": 1}", frames, problem));
    EXPECT_EQ(problem.kind, "invalid_settings");
}

namespace {

    std::string fixtureText(const std::string& name) {
        std::ifstream in(std::filesystem::path(JASPER_TEST_FIXTURES_DIR) / "sprite" / "aseprite-json" / name, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

}

// R10 on Aseprite's own export (fixtures/sprite/aseprite-json, made by make_trimmed.lua with the
// Aseprite CLI: --sheet --data --trim --list-slices): a trimmed frame keeps its place in the
// untrimmed one; a slice's border is measured from the frame's edges (its bounds are not the
// frame); a slice key holds from its frame until the next key's
TEST(SpriteSheetBuilder, AsepriteTrimmedExportsAndSliceKeys) {
    for (const char* file : {"trimmed.json", "trimmed-array.json"}) {
        SCOPED_TRACE(file);
        std::vector<TextureSheetFrame> frames;
        editor::pixelart::PixelProblem problem;
        ASSERT_TRUE(framesFromAsepriteJson(fixtureText(file), frames, problem)) << problem.message;
        ASSERT_EQ(frames.size(), 3u);
        const int expected[3][6] = {{0, 0, 10, 8, 2, 3}, {10, 0, 12, 12, 9, 1}, {22, 0, 16, 9, 4, 6}};   // rect, offset
        for (size_t i = 0; i < 3; i++) {
            Rect r = frames[i].rect;
            EXPECT_FALSE(r != Rect(static_cast<float>(expected[i][0]), static_cast<float>(expected[i][1]), static_cast<float>(expected[i][2]),
                                   static_cast<float>(expected[i][3]))) << "frame " << i;
            EXPECT_TRUE(frames[i].trimmed());
            EXPECT_EQ(frames[i].sourceSize, Vector2(24, 16));
            EXPECT_EQ(frames[i].offset, Vector2(static_cast<float>(expected[i][4]), static_cast<float>(expected[i][5])));
            // bounds (1, 2, 20, 12), centre (3, 2, 12, 7) in the 24 x 16 frame: the key of frame 0 holds for all three
            EXPECT_EQ(frames[i].border, Vector4(4, 4, 8, 5)) << "frame " << i;
            EXPECT_TRUE(frames[i].hasPivot);
            EXPECT_EQ(frames[i].pivot, Vector2(11, 14));
        }
    }
    // a second key (Aseprite's UI writes one per keyframe): frames from it take its values
    nlohmann::json json = nlohmann::json::parse(fixtureText("trimmed.json"));
    json["meta"]["slices"][0]["keys"].push_back({{"frame", 2}, {"bounds", {{"x", 0}, {"y", 0}, {"w", 24}, {"h", 16}}},
                                                 {"center", {{"x", 5}, {"y", 5}, {"w", 14}, {"h", 6}}}});
    std::vector<TextureSheetFrame> frames;
    editor::pixelart::PixelProblem problem;
    ASSERT_TRUE(framesFromAsepriteJson(json.dump(), frames, problem)) << problem.message;
    EXPECT_EQ(frames[1].border, Vector4(4, 4, 8, 5)) << "frame 1: still the first key";
    EXPECT_EQ(frames[2].border, Vector4(5, 5, 5, 5)) << "frame 2: the second key";
    EXPECT_FALSE(frames[2].hasPivot) << "the second key has no pivot";

    // the trim reaches the sheet's frames, the meta and the MCP forms
    TextureSheetSettings settings;
    settings.mode = TextureSpriteMode::MULTIPLE;
    settings.frames = frames;
    const std::filesystem::path png = std::filesystem::path(JASPER_TEST_FIXTURES_DIR) / "sprite" / "aseprite-json" / "trimmed.png";
    const TextureSheetBuild built = buildTextureSheet(png, "trimmed.png", settings);
    ASSERT_TRUE(built.ok);
    ASSERT_EQ(built.sheet.frames.size(), 3u);
    EXPECT_EQ(built.sheet.frames[1].sourceSize, Vector2(24, 16));
    EXPECT_EQ(built.sheet.frames[1].offset, Vector2(9, 1));
    EXPECT_EQ(built.sheet.frames[0].pivot, Vector2(11, 14)) << "the pivot is in the untrimmed frame";
    std::vector<editor::pixelart::PixelProblem> problems;
    TextureSheetSettings fromYaml;
    ASSERT_TRUE(sheetSettingsFromYaml(YAML::Load(YAML::Dump(sheetSettingsToYaml(settings))), fromYaml, problems));
    EXPECT_TRUE(fromYaml == settings) << YAML::Dump(sheetSettingsToYaml(settings));
    TextureSheetSettings fromJson;
    ASSERT_TRUE(sheetSettingsFromJson(sheetSettingsToJson(settings), TextureSheetSettings(), fromJson, problems));
    EXPECT_TRUE(problems.empty()) << problems[0].message;
    EXPECT_TRUE(fromJson == settings) << sheetSettingsToJson(settings).dump();

    // packed: each trimmed frame goes back into its 24 x 16 source frame first
    ScratchDir dir("trimmed-member");
    const std::filesystem::path texture = dir.assets() / "anim" / "trimmed.png";
    std::filesystem::create_directories(texture.parent_path());
    std::filesystem::copy_file(png, texture);
    writeSpriteMode(texture, settings);
    AtlasMemberInput member;
    member.path = "anim/trimmed.png";
    member.absolute = texture;
    member.kind = "texture";
    member.stamp = "trimmed";
    AtlasBuildInput input = atlasInput(dir, {member});
    std::shared_ptr<AtlasBuildResult> r = SpriteAtlasBuilder::get().build(input);
    ASSERT_TRUE(r->ok) << r->error.message;
    ASSERT_EQ(r->frames.size(), 3u);
    for (const AtlasFrameRow& f : r->frames) {
        EXPECT_EQ(f.sourceSize, (editor::pixelart::IntSize{24, 16})) << f.name;
    }
    // (bordered frames are never trimmed by the packer: the whole source frame is packed, R6)
    EXPECT_EQ(r->frames[1].rect.w, 24);
    EXPECT_EQ(r->frames[1].rect.h, 16);
    // without borders the packer trims them again: to the same boxes, at the same offsets
    for (TextureSheetFrame& f : settings.frames) {
        f.border = Vector4(0, 0, 0, 0);
        f.hasPivot = false;
    }
    writeSpriteMode(texture, settings);
    input.members[0].stamp = "trimmed-no-border";
    input.outDir = dir.root / "no-border";
    std::shared_ptr<AtlasBuildResult> trimmed = SpriteAtlasBuilder::get().build(input);
    ASSERT_TRUE(trimmed->ok) << trimmed->error.message;
    const int offsets[3][4] = {{2, 3, 10, 8}, {9, 1, 12, 12}, {4, 6, 16, 9}};
    for (size_t i = 0; i < 3; i++) {
        EXPECT_EQ(trimmed->frames[i].offset.x, offsets[i][0]) << i;
        EXPECT_EQ(trimmed->frames[i].offset.y, offsets[i][1]) << i;
        EXPECT_EQ(trimmed->frames[i].rect.w, offsets[i][2]) << i;
        EXPECT_EQ(trimmed->frames[i].rect.h, offsets[i][3]) << i;
    }
}

// #547: frames cut from a texture that has frames join them (set_sprite_frames {frames}): the
// frames another sprite shows keep their indices; a rect the sheet has is that frame, a name it has
// takes the new rect in place, unnamed new frames get the first free "frame_<n>"
TEST(SpriteSheetBuilder, CutFramesJoinTheTexturesFrames) {
    TextureSheetSettings existing;
    existing.mode = TextureSpriteMode::MULTIPLE;
    for (int i = 0; i < 3; i++) {
        TextureSheetFrame f;
        f.name = i == 2 ? "frame_0" : "awita " + std::to_string(i);
        f.rect = Rect(i * 16.0f, 0, 16, 16);
        f.border = Vector4(1, 1, 1, 1);
        existing.frames.push_back(f);
    }
    const std::vector<SpriteFrameData> cut = {
        {"gem", Rect(96, 48, 16, 16)},          // new, named
        {"", Rect(16, 0, 16, 16)},              // a rect the sheet has
        {"awita 0", Rect(0, 16, 16, 16)},       // a name the sheet has: cut again
        {"", Rect(112, 48, 16, 16)},            // new, unnamed ("frame_0" is taken)
    };
    const SheetMerge merged = mergeSheetFrames(existing, cut, "frame_");
    auto sameRect = [](Rect a, const Rect& b) { return a == b; };
    ASSERT_EQ(merged.sheet.frames.size(), 5u);
    EXPECT_EQ(merged.indices, (std::vector<int>{3, 1, 0, 4}));
    EXPECT_EQ(merged.added, 2);
    EXPECT_EQ(merged.changed, 1);
    EXPECT_EQ(merged.kept, 1);
    // the frames nobody cut again are as they were, where they were
    EXPECT_TRUE(merged.sheet.frames[1].name == "awita 1" && merged.sheet.frames[1].border == Vector4(1, 1, 1, 1));
    EXPECT_TRUE(merged.sheet.frames[2].name == "frame_0" && sameRect(merged.sheet.frames[2].rect, Rect(32, 0, 16, 16)));
    EXPECT_TRUE(sameRect(merged.sheet.frames[0].rect, Rect(0, 16, 16, 16)) && merged.sheet.frames[0].border == Vector4());
    EXPECT_EQ(merged.sheet.frames[3].name, "gem");
    EXPECT_EQ(merged.sheet.frames[4].name, "frame_1");
}

// #1015: a scene open as a workspace tab loads with the project, before the main loop attaches
// the import queues: its sprites read their texture's sheet through the import cache (not the
// texture's single frame), the load reports nothing about their frames, and the frames drawn and
// written back are the saved ones
TEST(SpriteSheetBuilder, ATabSceneLoadsItsSpritesSheetFrames) {
    editor::test::ensureEngine();
    ScratchDir dir("tab-scene-sheets");
    const std::filesystem::path root = dir.root / "Game";
    std::filesystem::copy(std::filesystem::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/pixel-art-bad", root, std::filesystem::copy_options::recursive);
    PixelImage strip(32, 8);
    for (int i = 0; i < 4; i++) strip.blit(memberImage(8, 8, IntRect{1, 1, 6, 6}, i), i * 8, 0);
    ASSERT_TRUE(strip.savePng(root / "sprites" / "strip.png"));
    TextureSheetSettings settings;
    settings.mode = TextureSpriteMode::MULTIPLE;
    for (int i = 0; i < 4; i++) {
        TextureSheetFrame f;
        f.name = "strip_" + std::to_string(i);
        f.rect = Rect(static_cast<float>(i * 8), 0, 8, 8);
        settings.frames.push_back(f);
    }
    writeSpriteMode(root / "sprites" / "strip.png", settings);
    const std::string texture = "sprites/strip.png";

    // the Hero of scenes/Main.scene shows frame "strip_2", saved; the scene left open as a tab
    static std::unique_ptr<editor::Project> authoring, reopened;
    authoring = std::make_unique<editor::Project>();
    authoring->setSkipProjectLock(true);
    editor::test::useProjectPaths(authoring.get());
    ASSERT_TRUE(authoring->loadProject(root, false));
    auto mainScene = [](editor::Project& project) -> editor::SceneProject* {
        for (editor::SceneProject& scene : project.getScenes()) {
            if (scene.filepath.filename() == "Main.scene") return &scene;
        }
        return nullptr;
    };
    auto hero = [](editor::SceneProject& scene) -> SpriteComponent* {
        for (Entity entity : scene.entities) {
            if (scene.scene->getEntityName(entity) == "Hero") return scene.scene->findComponent<SpriteComponent>(entity);
        }
        return nullptr;
    };
    {
        editor::SceneProject* scene = mainScene(*authoring);
        ASSERT_TRUE(scene && scene->scene);
        SpriteComponent* sprite = hero(*scene);
        ASSERT_TRUE(sprite);
        sprite->sheet = AssetRef(texture);
        sprite->frame = 2;
        sprite->frameName = "strip_2";
        std::string error;
        ASSERT_TRUE(authoring->saveSceneNow(scene->id, {}, &error)) << error;
    }
    editor::test::closeProject(*authoring);
    const auto workspace = io::writeFileAtomic(editor::Workspace::getUserDirectory(root) / "workspace.yaml",
        "tabs:\n  - type: scene\n    filepath: scenes/Main.scene\n");
    ASSERT_TRUE(workspace.ok()) << workspace.message;
    SpriteSheetPool::invalidate(texture);

    reopened = std::make_unique<editor::Project>();
    reopened->setSkipProjectLock(true);
    editor::test::useProjectPaths(reopened.get());
    ASSERT_TRUE(reopened->loadProject(root, false));
    editor::SceneProject* scene = mainScene(*reopened);
    ASSERT_TRUE(scene && scene->scene) << "the tab opened the scene with the project";
    // what the load read for the sprite
    std::shared_ptr<const SpriteSheetData> sheet = SpriteSheetPool::find(texture);
    ASSERT_TRUE(sheet);
    EXPECT_EQ(sheet->frameCount(), 4);
    for (const editor::LoadIssue& issue : scene->loadReport.issues) {
        EXPECT_EQ(issue.message.find("has no frame"), std::string::npos) << issue.message;
    }
    // drawn: the saved frame, which a save writes back
    ASSERT_NE(scene->scene->getCamera(), NULL_ENTITY);
    scene->scene->getSystem<MeshSystem>()->update(0);
    SpriteComponent* sprite = hero(*scene);
    ASSERT_TRUE(sprite);
    EXPECT_EQ(sprite->frame, 2);
    EXPECT_EQ(sprite->frameName, "strip_2");
    std::string error;
    ASSERT_TRUE(reopened->saveSceneNow(scene->id, {}, &error)) << error;
    const YAML::Node saved = YAML::LoadFile((root / "scenes" / "Main.scene").string());
    bool found = false;
    for (const YAML::Node& entity : saved["entities"]) {
        if (entity["name"].as<std::string>("") != "Hero") continue;
        found = true;
        const YAML::Node node = entity["components"]["sprite"];
        EXPECT_EQ(node["frameName"].as<std::string>(""), "strip_2");
        EXPECT_EQ(node["frame"].as<int>(-1), 2);
    }
    EXPECT_TRUE(found);
    editor::test::closeProject(*reopened);
    SpriteSheetPool::invalidate(texture);
}

}  // namespace SpriteSheetBuilderTest_cpp
