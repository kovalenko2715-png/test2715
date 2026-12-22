// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What each content bundle holds (docs/specs/content-bundles.md R2 to R6, R13, R14, R48, AC2, AC16):
// an arcade with a menu and two minigames that share scripts and textures, written from scratch
// and loaded headless as the CLI loads a project.

#include "Project.h"
#include "bundle/BundleClosure.h"
#include "bundle/BundleExport.h"
#include "render/Render.h"
#include "support/EditorTestSupport.h"
#include "support/ExporterTestAccess.h"

#include "TempDir.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace BundleClosureTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    constexpr uint32_t MENU = 101, GAME_A = 201, GAME_A_HUD = 202, GAME_B = 301, CREDITS = 401, BROKEN = 501;

    const char* const ENEMY_GUID = "e1e1e1e1e1e1e1e1e1e1e1e1e1e10001";
    const char* const WHEEL_GUID = "f2f2f2f2f2f2f2f2f2f2f2f2f2f20002";
    const char* const BULLET_GUID = "b1b1b1b1b1b1b1b1b1b1b1b1b1b10003";
    const char* const PICKUP_GUID = "c1c1c1c1c1c1c1c1c1c1c1c1c1c10004";

    std::string sceneFile(uint32_t id, const std::string& name, const std::string& rest) {
        return "id: " + std::to_string(id) + "\nname: " + name + "\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\n" + rest;
    }

    // one GameObject running a Lua script, with the properties given (YAML list items, indented)
    std::string scriptEntity(const std::string& script, const std::string& properties) {
        return "entities:\n"
               "  - type: Entity\n"
               "    entity: 1001\n"
               "    name: Game\n"
               "    components:\n"
               "      transform:\n"
               "        position: [0, 0, 0]\n"
               "        rotation: [1, 0, 0, 0]\n"
               "        scale: [1, 1, 1]\n"
               "        visible: true\n"
               "      script:\n"
               "        scripts:\n"
               "          - type: lua\n"
               "            path: " + script + "\n"
               "            className: Game\n"
               "            enabled: true\n" +
               (properties.empty() ? std::string() : "            properties:\n" + properties);
    }

    std::string prefabFile(const std::string& guid, const std::string& name, const std::string& children) {
        return "type: Prefab\nversion: 3\nguid: " + guid + "\nnextEntity: 1010\nroot: 1001\nmembers:\n"
               "  - type: Entity\n"
               "    entity: 1001\n"
               "    name: " + name + "\n"
               "    components:\n"
               "      transform:\n"
               "        position: [0, 0, 0]\n"
               "        rotation: [1, 0, 0, 0]\n"
               "        scale: [1, 1, 1]\n"
               "        visible: true\n" + children;
    }

    std::string stringTable(const std::string& guid, const std::string& ns, const std::string& key) {
        return "{\"format\": \"jasperengine.stringtable\", \"version\": 1, \"guid\": \"" + guid + "\", \"namespace\": \"" + ns +
               "\", \"source_language\": \"en\", \"entries\": [{\"key\": \"" + key + "\", \"text\": \"Text\"}]}\n";
    }

    std::string translation(const std::string& guid, const std::string& ownerGuid, const std::string& ownerPath, const std::string& key) {
        return "{\"format\": \"jasperengine.translation\", \"version\": 1, \"guid\": \"" + guid + "\", \"owner\": {\"guid\": \"" + ownerGuid +
               "\", \"path\": \"" + ownerPath + "\"}, \"language\": \"de\", \"entries\": {\"" + key +
               "\": {\"text\": \"Text\", \"status\": \"translated\", \"source_hash\": \"00000000\"}}}\n";
    }

    std::vector<std::string> paths(const BundleContents& contents) {
        std::vector<std::string> out;
        for (const BundleContentFile& file : contents.files) out.push_back(file.path);
        return out;
    }

    // a file the bundle must hold; a failure, not a crash, when it does not
    const BundleContentFile& fileOf(const BundleContents& contents, const std::string& path) {
        static const BundleContentFile none;
        const BundleContentFile* file = contents.findFile(path);
        if (!file) ADD_FAILURE() << path << " is not in bundle " << contents.name;
        return file ? *file : none;
    }

    bool hasShaderType(const BundleContents& contents, ShaderType type) {
        return std::any_of(contents.shaderKeys.begin(), contents.shaderKeys.end(), [&](const ShaderKey& key) { return key.type == static_cast<uint16_t>(type); });
    }

    // Menu (start scene) and Credits stay in base; minigame A (with a child HUD scene) and B share
    // shared/util.lua, its require chain and a texture
    class BundleClosureTest : public ::testing::Test {
    protected:
        jasperengine::test::TempDir dir;
        std::unique_ptr<Project> project;

        virtual void prepare() {}

        void SetUp() override {
            dir.write("project.yaml",
                      "name: Arcade\nassetsDir: assets\nluaDir: scripts\nstartSceneId: 101\n"
                      "standalonePrefabs:\n  - path: prefabs/Pickup.prefab\n    guid: " + std::string(PICKUP_GUID) + "\n"
                      "scenes:\n  - filepath: Menu.scene\n  - filepath: GameA.scene\n  - filepath: GameAHud.scene\n"
                      "  - filepath: GameB.scene\n  - filepath: Credits.scene\n");
            dir.write("Menu.scene", sceneFile(MENU, "Menu", "shaderKeys:\n  - type: depth\n" + scriptEntity("menu/Menu.lua", "")));
            dir.write("GameA.scene", sceneFile(GAME_A, "GameA",
                "shaderKeys:\n  - type: points\n    properties: 4\n"
                "childScenes:\n  - id: 202\n    startActive: true\n"
                "prefabs:\n  - path: prefabs/EnemyA.prefab\n    guid: " + std::string(ENEMY_GUID) + "\n" +
                scriptEntity("games/a/GameA.lua",
                    "              - name: speed\n                displayName: Speed\n                type: Float\n                value: 2\n                defaultValue: 1\n"
                    "              - name: bullet\n                displayName: Bullet\n                type: Prefab\n                value:\n"
                    "                  guid: " + std::string(BULLET_GUID) + "\n                  path: prefabs/BulletA.prefab\n                defaultValue:\n                  {}\n")));
            dir.write("GameAHud.scene", sceneFile(GAME_A_HUD, "GameAHud", ""));
            // String properties naming a module the script requires and a file it loads (JasperArcade's minigame
            // shell: config: b.BConfig), and one naming nothing
            dir.write("GameB.scene", sceneFile(GAME_B, "GameB", "shaderKeys:\n  - type: blit\n" + scriptEntity("games/b/GameB.lua",
                "              - name: config\n                displayName: Config\n                type: String\n                value: games.b.BConfig\n"
                "                defaultValue: \"\"\n"
                "              - name: panel\n                displayName: Panel\n                type: String\n                value: \"ui/b_panel.html\"\n"
                "                defaultValue: \"\"\n"
                "              - name: title\n                displayName: Title\n                type: String\n                value: Back Man\n"
                "                defaultValue: \"\"\n")));
            dir.write("Credits.scene", sceneFile(CREDITS, "Credits", ""));

            dir.write("prefabs/EnemyA.prefab", prefabFile(ENEMY_GUID, "EnemyA",
                "    children:\n"
                "      - type: Entity\n"
                "        entity: 1002\n"
                "        name: Wheel\n"
                "        components:\n"
                "          prefab: {name: Wheel, path: prefabs/Wheel.prefab, guid: " + std::string(WHEEL_GUID) + "}\n"
                "          transform:\n"
                "            position: [0, 0, 0]\n"
                "            rotation: [1, 0, 0, 0]\n"
                "            scale: [1, 1, 1]\n"
                "            visible: true\n"));
            dir.write("prefabs/Wheel.prefab", prefabFile(WHEEL_GUID, "Wheel", ""));
            dir.write("prefabs/BulletA.prefab", prefabFile(BULLET_GUID, "BulletA", ""));
            dir.write("prefabs/Pickup.prefab", prefabFile(PICKUP_GUID, "Pickup", ""));

            dir.write("scripts/main.lua", "local Save = require(\"shared.save\")\n");
            dir.write("scripts/shared/save.lua", "return {}\n");
            dir.write("scripts/menu/Menu.lua", "local bg = Texture(\"textures/menu_bg.png\")\nlocal title = Localization.get(\"menu.title\")\nreturn {}\n");
            dir.write("scripts/games/a/GameA.lua",
                      "local Util = require(\"shared.util\")\n"
                      "local GameA = {}\n"
                      "local shared = Texture(\"/textures/shared.png\")\n"
                      "local title = Localization.get(\"game_a.title\")\n"
                      "local hud = \"asset://ui/a_hud.html\"\n"
                      "local levels = \"data/a_levels.json\"\n"
                      "function GameA.hat(name) return \"Sprites/Hats/\" .. name .. \".png\" end\n"
                      // module names kept as data, required by a key known at run time (JasperArcade's DuoObjects.TYPES)
                      "local TYPES = { spawn = \"games.a.spawn\", none = \"games.a.missing\" }\n"
                      "function GameA.make(kind) return require(TYPES[kind]) end\n"
                      "return GameA\n");
            dir.write("scripts/games/a/spawn.lua", "return {}\n");
            dir.write("scripts/games/b/GameB.lua",
                      "local Util = require(\"shared.util\")\n"
                      "local tex = \"textures/shared.png\"\n"
                      "local only = \"/textures/b_only.png\"\n"
                      "local config = \"games/b/b_config.json\"\n"
                      "local data = \"lua://games/b/b_data.json\"\n"
                      "local level = \"/data/b_level.json\"\n"
                      "return {}\n");
            dir.write("scripts/shared/util.lua",
                      "local Deep = require(\"shared.deep\")\n"
                      "local M = {}\n"
                      "function M.join(dir, file, other)\n"
                      "    local p = dir .. \"/\" .. file; local q = dir .. \"/\" .. other\n"
                      "    return p, q\n"
                      "end\n"
                      "function M.icon(name) return name .. \".png\" end\n"
                      "return M\n");
            // the second place the runtime's loader looks: <lua>/lua/<module>.lua
            dir.write("scripts/lua/shared/deep.lua", "return {}\n");
            dir.write("scripts/games/b/b_config.json", "{}\n");
            dir.write("scripts/games/b/BConfig.lua", "return {}\n");
            dir.write("assets/ui/b_panel.html", "<html><body></body></html>\n");
            dir.write("scripts/games/b/b_data.json", "{}\n");

            for (const char* texture : {"shared", "menu_bg", "b_only", "hud", "from_json", "unused"}) {
                dir.write(std::string("assets/textures/") + texture + ".png", "png");
            }
            dir.write("assets/Sprites/Hats/red.png", "png");
            dir.write("assets/Sprites/Hats/blue.png", "png");
            dir.write("assets/Sprites/Hats/sub/green.png", "png");
            dir.write("assets/extra/b/x.png", "png");
            dir.write("assets/extra/b/secret.png", "png");
            dir.write("assets/ui/a_hud.html", "<html><body><p data-l10n-id=\"hud.score\"></p><img src=\"../textures/hud.png\"></body></html>\n");
            dir.write("assets/data/a_levels.json", "{\"tex\": \"textures/from_json.png\"}\n");
            dir.write("assets/data/unused.json", "{}\n");
            dir.write("assets/data/b_level.json", "{}\n");
            dir.write("assets/input/game.inputactions", "{}\n");
            // files of no asset type, which a build copies (JasperArcade: an OBJ's .mtl, a README beside a game's data)
            dir.write("assets/models/flag.mtl", "newmtl flag\n");
            dir.write("scripts/games/b/notes.md", "# notes\n");
            dir.write("assets/extra/b/level.dat", "dat");

            const std::string tables[][3] = {{"menu", "title", "a0a0a0a0a0a0a0a0a0a0a0a0a0a00001"},
                                             {"game_a", "title", "a0a0a0a0a0a0a0a0a0a0a0a0a0a00002"},
                                             {"hud", "score", "a0a0a0a0a0a0a0a0a0a0a0a0a0a00003"},
                                             {"game_b", "title", "a0a0a0a0a0a0a0a0a0a0a0a0a0a00004"}};
            for (const auto& table : tables) {
                const std::string owner = "assets/l10n/" + table[0] + ".stringtable";
                dir.write(owner, stringTable(table[2], table[0], table[1]));
            }
            dir.write("assets/l10n/menu.de.translation", translation("a1a1a1a1a1a1a1a1a1a1a1a1a1a10001", tables[0][2], "assets/l10n/menu.stringtable", "title"));
            dir.write("assets/l10n/game_a.de.translation", translation("a1a1a1a1a1a1a1a1a1a1a1a1a1a10002", tables[1][2], "assets/l10n/game_a.stringtable", "title"));

            prepare();
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            project->setInputActionsAsset("assets/input/game.inputactions");
            project->getAssetIndex().waitUntilReady();
        }
        void TearDown() override {
            if (project) editor::test::closeProject(*project);
            project.reset();
        }

        BundleClosureInput input() const {
            BundleClosureInput in;
            in.bundles = {{"minigame-a", {GAME_A}, {}}, {"minigame-b", {GAME_B}, {"assets/extra/b/**"}}};
            in.sceneStringTables = [](uint32_t sceneId) {
                if (sceneId == MENU) return std::vector<AssetRef>{AssetRef("l10n/menu.stringtable")};
                if (sceneId == GAME_B) return std::vector<AssetRef>{AssetRef("l10n/game_b.stringtable")};
                return std::vector<AssetRef>();
            };
            return in;
        }
    };

    class BundleMusicTest : public BundleClosureTest {
    protected:
        void prepare() override {
            dir.write("scripts/shared/save.lua",
                      "local MUSIC = 'Audio/Music/'\n"
                      "return { MUSIC .. 'Menu/Main.ogg', MUSIC .. 'Menu/Main2.ogg' }\n");
            dir.write("assets/Audio/Music/Menu/Main.ogg", "main");
            dir.write("assets/Audio/Music/Menu/Main2.ogg", "second");
            dir.write("assets/Audio/Music/Bonus.ogg", "bonus");
        }
    };

    // a scene whose prefab list names a prefab the project does not have
    class BundleClosureBrokenTest : public BundleClosureTest {
    protected:
        void prepare() override {
            std::string yaml = dir.read("project.yaml");
            yaml += "  - filepath: Broken.scene\n";
            dir.write("project.yaml", yaml);
            dir.write("Broken.scene", sceneFile(BROKEN, "Broken", "prefabs:\n  - path: prefabs/Gone.prefab\n    guid: 9d9d9d9d9d9d9d9d9d9d9d9d9d9d0009\n"));
        }
    };

}

// AC2: each bundle holds exactly its closure; a shared file is in both and says so
TEST_F(BundleClosureTest, EachBundleHoldsExactlyWhatItsScenesReach) {
    const BundleClosure closure = computeBundleClosure(*project, input());
    ASSERT_EQ(closure.bundles.size(), 3u);
    EXPECT_EQ(closure.bundles[0].name, "base");
    EXPECT_EQ(closure.bundles[1].name, "minigame-a");
    EXPECT_EQ(closure.bundles[2].name, "minigame-b");
    EXPECT_FALSE(closure.hasErrors());

    const BundleContents* a = closure.find("minigame-a");
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(paths(*a), (std::vector<std::string>{
        "GameA.scene", "GameAHud.scene",
        "assets/Sprites/Hats/blue.png", "assets/Sprites/Hats/red.png",
        "assets/data/a_levels.json", "assets/input/game.inputactions",
        "assets/l10n/game_a.de.translation", "assets/l10n/game_a.stringtable", "assets/l10n/hud.stringtable",
        "assets/textures/from_json.png", "assets/textures/hud.png", "assets/textures/shared.png",
        "assets/ui/a_hud.html",
        "prefabs/BulletA.prefab", "prefabs/EnemyA.prefab", "prefabs/Wheel.prefab",
        "scripts/games/a/GameA.lua", "scripts/games/a/spawn.lua", "scripts/lua/shared/deep.lua", "scripts/shared/util.lua"}));

    const BundleContents* b = closure.find("minigame-b");
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(paths(*b), (std::vector<std::string>{
        "GameB.scene",
        "assets/data/b_level.json", "assets/extra/b/level.dat", "assets/extra/b/secret.png", "assets/extra/b/x.png", "assets/input/game.inputactions",
        "assets/l10n/game_b.stringtable",
        "assets/textures/b_only.png", "assets/textures/shared.png", "assets/ui/b_panel.html",
        "scripts/games/b/BConfig.lua", "scripts/games/b/GameB.lua", "scripts/games/b/b_config.json", "scripts/games/b/b_data.json",
        "scripts/lua/shared/deep.lua", "scripts/shared/util.lua"}));

    // R3: shared files are in both bundles, each naming the other
    const BundleContentFile* shared = a->findFile("assets/textures/shared.png");
    ASSERT_NE(shared, nullptr);
    EXPECT_EQ(shared->alsoIn, std::vector<std::string>{"minigame-b"});
    // the dependency index's: a texture a script names from the assets root
    EXPECT_EQ(shared->reason.kind, "ui_image");
    EXPECT_EQ(shared->reason.via, "scripts/games/a/GameA.lua");
    EXPECT_EQ(shared->reason.line, 3u);
    EXPECT_EQ(fileOf(*b, "scripts/shared/util.lua").alsoIn, std::vector<std::string>{"minigame-a"});
    EXPECT_EQ(fileOf(*a, "scripts/games/a/spawn.lua").reason.field, "games.a.spawn");
    // a String property of a script names a module (require) or a file the script loads
    const BundleContentFile& config = fileOf(*b, "scripts/games/b/BConfig.lua");
    EXPECT_EQ(config.reason.kind, "script_property");
    EXPECT_EQ(config.reason.via, "GameB.scene");
    EXPECT_EQ(config.reason.field, "config: games.b.BConfig");
    EXPECT_EQ(fileOf(*b, "assets/ui/b_panel.html").reason.field, "panel: ui/b_panel.html");
    EXPECT_TRUE(fileOf(*a, "GameA.scene").alsoIn.empty());
    // the settings' files travel in every bundle (R9)
    const BundleContents* base = closure.find("base");
    ASSERT_NE(base, nullptr);
    const BundleContentFile* actions = base->findFile("assets/input/game.inputactions");
    ASSERT_NE(actions, nullptr);
    EXPECT_EQ(actions->alsoIn, (std::vector<std::string>{"minigame-a", "minigame-b"}));
    EXPECT_EQ(actions->reason.kind, BundleReasonKind::ProjectSetting);

    // base: the start scene, the scene no bundle names, main.lua and its chain, the standalone prefab
    EXPECT_EQ(base->scenes, (std::vector<uint32_t>{MENU, CREDITS}));
    for (const char* file : {"Menu.scene", "Credits.scene", "scripts/main.lua", "scripts/shared/save.lua", "scripts/menu/Menu.lua",
                             "assets/textures/menu_bg.png", "prefabs/Pickup.prefab"}) {
        EXPECT_NE(base->findFile(file), nullptr) << file;
    }
    for (const char* file : {"GameA.scene", "GameAHud.scene", "GameB.scene", "scripts/shared/util.lua", "assets/textures/shared.png"}) {
        EXPECT_EQ(base->findFile(file), nullptr) << file;
    }
    EXPECT_EQ(fileOf(*base, "scripts/main.lua").reason.field, "main.lua");
    EXPECT_EQ(base->prefabs, (std::vector<BundlePrefab>{{PICKUP_GUID, "prefabs/Pickup.prefab"}}));
}

// R6: what no bundle reaches follows Asset Stripping; Exclude From Build wins in every bundle
TEST_F(BundleClosureTest, UnreachedFilesFollowAssetStripping) {
    BundleClosureInput in = input();
    in.stripping = AssetStrippingSettings();
    const BundleClosure shipAll = computeBundleClosure(*project, in);
    const BundleContents& base = *shipAll.find("base");
    ASSERT_NE(base.findFile("assets/textures/unused.png"), nullptr);
    EXPECT_EQ(fileOf(base, "assets/textures/unused.png").reason.kind, BundleReasonKind::ShipAll);
    EXPECT_NE(base.findFile("assets/Sprites/Hats/sub/green.png"), nullptr) << "a pattern's '*' stays in one folder";
    EXPECT_EQ(shipAll.find("minigame-a")->findFile("assets/textures/unused.png"), nullptr);
    EXPECT_EQ(shipAll.find("minigame-a")->findFile("assets/Sprites/Hats/sub/green.png"), nullptr);
    EXPECT_EQ(base.findFile("assets/textures/shared.png"), nullptr) << "reached by a bundle: not base's under Ship All";

    in.stripping->mode = AssetStrippingMode::ReferencedOnly;
    const BundleClosure referencedOnly = computeBundleClosure(*project, in);
    const BundleContents& strippedBase = *referencedOnly.find("base");
    EXPECT_EQ(strippedBase.findFile("assets/textures/unused.png"), nullptr);
    // a type Referenced Only never strips still ships, from base
    ASSERT_NE(strippedBase.findFile("assets/data/unused.json"), nullptr);
    EXPECT_EQ(fileOf(strippedBase, "assets/data/unused.json").reason.kind, BundleReasonKind::NotStrippable);
    // a file of no asset type ships as a build without bundles ships it: from base, whatever the mode
    for (const char* file : {"assets/models/flag.mtl", "scripts/games/b/notes.md"}) {
        EXPECT_EQ(fileOf(base, file).reason.kind, BundleReasonKind::ShipAll) << file;
        EXPECT_EQ(fileOf(strippedBase, file).reason.kind, BundleReasonKind::NotStrippable) << file;
    }
    EXPECT_EQ(paths(*referencedOnly.find("minigame-a")), paths(*shipAll.find("minigame-a")));
}

TEST_F(BundleMusicTest, ReferencedOnlyCopiesTheMusicEachBundleReachesWithoutReplanningTheProject) {
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(settings);
    BundleClosureInput in = input();
    in.luaPaths = &bundles::luaPathsOf;
    in.bundles.front().extraPaths = {"assets/Audio/Music/Bonus.ogg"};
    BundlePlan plan;
    plan.closure = computeBundleClosure(*project, in);
    const auto base = std::make_shared<const BundleCook>(bundles::cookOf(plan, {"base"}, true));
    const auto game = std::make_shared<const BundleCook>(bundles::cookOf(plan, {"minigame-a"}, true));
    ASSERT_TRUE(base->files.count("assets/Audio/Music/Menu/Main.ogg"));
    ASSERT_TRUE(base->files.count("assets/Audio/Music/Menu/Main2.ogg"));
    ASSERT_TRUE(game->files.count("assets/Audio/Music/Bonus.ogg"));

    int reads = 0;
    project->getAssetIndex().setOverlayProvider([&](auto&) { ++reads; });
    jasperengine::test::TempDir out;
    Exporter exporter;
    std::string error;
    EXPECT_TRUE(ExporterTestAccess::copyAssets(exporter, project.get(), out.path() / "base", error, base)) << error;
    EXPECT_TRUE(ExporterTestAccess::copyAssets(exporter, project.get(), out.path() / "game", error, game)) << error;
    project->getAssetIndex().setOverlayProvider({});
    EXPECT_EQ(reads, 0);
    EXPECT_EQ(out.read("base/project/assets/Audio/Music/Menu/Main.ogg"), "main");
    EXPECT_EQ(out.read("base/project/assets/Audio/Music/Menu/Main2.ogg"), "second");
    EXPECT_EQ(out.read("game/project/assets/Audio/Music/Bonus.ogg"), "bonus");
    EXPECT_FALSE(std::filesystem::exists(out.path() / "base/project/assets/Audio/Music/Bonus.ogg"));
    EXPECT_FALSE(std::filesystem::exists(out.path() / "game/project/assets/Audio/Music/Menu/Main.ogg"));
}

TEST_F(BundleClosureTest, ExcludeFromBuildWinsAndANeededFileIsAnError) {
    BundleClosureInput in = input();
    AssetStrippingSettings stripping;
    stripping.exclude = {"assets/textures/hud.png", "assets/extra/b/secret.png", "assets/textures/unused.png"};
    in.stripping = stripping;
    const BundleClosure closure = computeBundleClosure(*project, in);
    const BundleContents& a = *closure.find("minigame-a");
    const BundleContents& b = *closure.find("minigame-b");
    EXPECT_EQ(a.findFile("assets/textures/hud.png"), nullptr);
    EXPECT_EQ(closure.find("base")->findFile("assets/textures/unused.png"), nullptr);
    // an Extra Path's match is left out quietly; the UI document's image is needed
    EXPECT_EQ(b.findFile("assets/extra/b/secret.png"), nullptr);
    EXPECT_NE(b.findFile("assets/extra/b/x.png"), nullptr);
    EXPECT_TRUE(b.errors.empty());
    ASSERT_EQ(a.errors.size(), 1u);
    EXPECT_EQ(a.errors[0].code, "E-BUNDLE-EXCLUDED");
    EXPECT_EQ(a.errors[0].file, "assets/textures/hud.png");
    EXPECT_NE(a.errors[0].message.find("assets/ui/a_hud.html"), std::string::npos) << a.errors[0].message;
    EXPECT_NE(a.errors[0].message.find("Exclude From Build"), std::string::npos) << a.errors[0].message;
}

TEST_F(BundleClosureTest, ChildScenesPrefabsAndScriptProperties) {
    const BundleClosure closure = computeBundleClosure(*project, input());
    const BundleContents& a = *closure.find("minigame-a");
    EXPECT_EQ(a.scenes, std::vector<uint32_t>{GAME_A});
    EXPECT_EQ(a.involvedScenes, (std::vector<uint32_t>{GAME_A, GAME_A_HUD}));
    const BundleContentFile* hud = a.findFile("GameAHud.scene");
    ASSERT_NE(hud, nullptr);
    EXPECT_EQ(hud->reason.kind, "child_scene");
    EXPECT_EQ(hud->reason.via, "GameA.scene");
    // the scene's list, its script's Prefab property, and the prefab EnemyA nests
    EXPECT_EQ(a.prefabs, (std::vector<BundlePrefab>{{BULLET_GUID, "prefabs/BulletA.prefab"}, {ENEMY_GUID, "prefabs/EnemyA.prefab"},
                                                    {WHEEL_GUID, "prefabs/Wheel.prefab"}}));
    EXPECT_EQ(fileOf(a, "prefabs/Wheel.prefab").reason.via, "prefabs/EnemyA.prefab");
    EXPECT_EQ(a.scripts, (std::vector<BundleScript>{{"scripts/games/a/GameA.lua", {{"bullet", "Prefab"}, {"speed", "Float"}}}}));
    EXPECT_TRUE(closure.find("minigame-b")->prefabs.empty());
}

TEST_F(BundleClosureTest, RequireChainsLiteralsAndPatterns) {
    const BundleClosure closure = computeBundleClosure(*project, input());
    const BundleContents& a = *closure.find("minigame-a");
    const BundleContents& b = *closure.find("minigame-b");
    EXPECT_EQ(a.luaFiles, (std::vector<std::string>{"scripts/games/a/GameA.lua", "scripts/games/a/spawn.lua", "scripts/lua/shared/deep.lua",
                                                    "scripts/shared/util.lua"}));
    const BundleContentFile* deep = a.findFile("scripts/lua/shared/deep.lua");
    ASSERT_NE(deep, nullptr);
    EXPECT_EQ(deep->reason.kind, "lua_require");
    EXPECT_EQ(deep->reason.via, "scripts/shared/util.lua");
    EXPECT_EQ(deep->reason.line, 1u);
    // asset:// and its UI document's image; a data file's literal; a pattern
    EXPECT_EQ(fileOf(a, "assets/ui/a_hud.html").reason.field, "asset://ui/a_hud.html");
    EXPECT_EQ(fileOf(a, "assets/textures/hud.png").reason.kind, "ui_image");
    EXPECT_EQ(fileOf(a, "assets/textures/from_json.png").reason.via, "assets/data/a_levels.json");
    const BundleContentFile* hat = a.findFile("assets/Sprites/Hats/red.png");
    ASSERT_NE(hat, nullptr);
    EXPECT_EQ(hat->reason.kind, BundleReasonKind::Pattern);
    EXPECT_EQ(hat->reason.field, "Sprites/Hats/*.png");
    EXPECT_EQ(hat->reason.line, 7u);
    // the assets-relative, leading-slash, Lua-root and lua:// forms
    EXPECT_EQ(fileOf(b, "assets/textures/shared.png").reason.field, "textures/shared.png");
    EXPECT_EQ(fileOf(b, "assets/data/b_level.json").reason.field, "/data/b_level.json");
    EXPECT_EQ(fileOf(b, "scripts/games/b/b_config.json").reason.field, "games/b/b_config.json");
    EXPECT_EQ(fileOf(b, "scripts/games/b/b_data.json").reason.field, "lua://games/b/b_data.json");
    EXPECT_EQ(fileOf(b, "assets/extra/b/x.png").reason.kind, BundleReasonKind::ExtraPath);
    EXPECT_EQ(fileOf(b, "assets/extra/b/x.png").reason.field, "assets/extra/b/**");
}

// R5: a path no pattern bounds warns once per place, in every bundle that holds the script
TEST_F(BundleClosureTest, UnresolvedPathWarnsOncePerPlace) {
    const BundleClosure closure = computeBundleClosure(*project, input());
    for (const char* name : {"minigame-a", "minigame-b"}) {
        const BundleContents& contents = *closure.find(name);
        ASSERT_EQ(contents.warnings.size(), 2u) << name;
        for (const BundleDiagnostic& warning : contents.warnings) {
            EXPECT_EQ(warning.code, "W-BUNDLE-PATH-UNRESOLVED");
            EXPECT_EQ(warning.file, "scripts/shared/util.lua");
        }
        EXPECT_EQ(contents.warnings[0].line, 4u);
        EXPECT_EQ(contents.warnings[1].line, 7u);
    }
    EXPECT_TRUE(closure.find("base")->warnings.empty());
}

// R48, AC16: a bundle holds the tables its scenes list and those its documents and scripts name,
// with their translations, and no other
TEST_F(BundleClosureTest, StringTablesListedAndNamedByKey) {
    const BundleClosure closure = computeBundleClosure(*project, input());
    auto namespaces = [](const BundleContents& contents) {
        std::vector<std::string> out;
        for (const BundleStringTable& table : contents.stringTables) out.push_back(table.ns);
        return out;
    };
    const BundleContents& a = *closure.find("minigame-a");
    ASSERT_EQ(namespaces(a), (std::vector<std::string>{"game_a", "hud"}));
    EXPECT_EQ(a.stringTables[0].translations, std::vector<std::string>{"assets/l10n/game_a.de.translation"});
    EXPECT_EQ(a.stringTables[0].reason.via, "scripts/games/a/GameA.lua");
    EXPECT_EQ(a.stringTables[1].reason.via, "assets/ui/a_hud.html");
    EXPECT_EQ(a.stringTables[1].reason.field, "hud.score");
    EXPECT_EQ(a.findFile("assets/l10n/menu.stringtable"), nullptr) << "the menu's texts stay out of a minigame";
    ASSERT_EQ(namespaces(*closure.find("minigame-b")), std::vector<std::string>{"game_b"});
    EXPECT_EQ(closure.find("minigame-b")->stringTables[0].reason.field, "stringTables");
    const BundleContents& base = *closure.find("base");
    EXPECT_EQ(namespaces(base), std::vector<std::string>{"menu"});
    EXPECT_NE(base.findFile("assets/l10n/menu.de.translation"), nullptr);
}

TEST_F(BundleClosureTest, ShaderKeysAreTheBundleScenes) {
    const BundleClosure closure = computeBundleClosure(*project, input());
    const BundleContents& base = *closure.find("base");
    const BundleContents& a = *closure.find("minigame-a");
    const BundleContents& b = *closure.find("minigame-b");
    EXPECT_TRUE(hasShaderType(a, ShaderType::POINTS));
    EXPECT_FALSE(hasShaderType(a, ShaderType::DEPTH));
    EXPECT_FALSE(hasShaderType(a, ShaderType::BLIT));
    EXPECT_TRUE(hasShaderType(b, ShaderType::BLIT));
    EXPECT_FALSE(hasShaderType(b, ShaderType::POINTS));
    EXPECT_TRUE(hasShaderType(base, ShaderType::DEPTH));
    EXPECT_FALSE(hasShaderType(base, ShaderType::POINTS));
    // what every build ships is base's alone
    EXPECT_TRUE(hasShaderType(base, ShaderType::HTMLUI_POST));
    EXPECT_FALSE(hasShaderType(a, ShaderType::HTMLUI_POST));
}

// R14: each cause fails with its fix
TEST_F(BundleClosureTest, SceneChecks) {
    project->getScene(CREDITS)->inBuild = false;
    BundleClosureInput in = input();
    in.bundles = {{"one", {GAME_A}, {}}, {"two", {GAME_A, GAME_B}, {}}, {"three", {CREDITS}, {}}, {"four", {MENU}, {}},
                  {"base", {GAME_B}, {}}, {"Bad Name", {GAME_B}, {}}};
    const BundleClosure closure = computeBundleClosure(*project, in);
    ASSERT_EQ(closure.errors.size(), 2u);
    for (const BundleDiagnostic& error : closure.errors) EXPECT_EQ(error.code, "E-BUNDLE-NAME");
    EXPECT_EQ(closure.find("Bad Name"), nullptr);
    for (const char* name : {"one", "two"}) {
        const BundleContents& contents = *closure.find(name);
        ASSERT_EQ(contents.errors.size(), 1u) << name;
        EXPECT_EQ(contents.errors[0].code, "E-BUNDLE-SCENE-TWICE");
        EXPECT_NE(contents.errors[0].message.find("'one', 'two'"), std::string::npos) << contents.errors[0].message;
    }
    ASSERT_EQ(closure.find("three")->errors.size(), 1u);
    EXPECT_EQ(closure.find("three")->errors[0].code, "E-BUNDLE-SCENE-NOT-IN-BUILD");
    EXPECT_NE(closure.find("three")->errors[0].message.find("Scenes In Build"), std::string::npos);
    ASSERT_EQ(closure.find("four")->errors.size(), 1u);
    EXPECT_EQ(closure.find("four")->errors[0].code, "E-BUNDLE-START-SCENE");
    EXPECT_EQ(closure.find("base")->scenes, std::vector<uint32_t>{MENU});
}

TEST_F(BundleClosureBrokenTest, MissingReferenceOfABundleSceneIsAnError) {
    BundleClosureInput in = input();
    in.bundles.push_back({"broken", {BROKEN}, {}});
    const BundleClosure closure = computeBundleClosure(*project, in);
    const BundleContents& broken = *closure.find("broken");
    ASSERT_EQ(broken.errors.size(), 1u);
    EXPECT_EQ(broken.errors[0].code, "E-BUNDLE-MISSING-ASSET");
    EXPECT_EQ(broken.errors[0].file, "Broken.scene");
    EXPECT_NE(broken.errors[0].message.find("prefabs/Gone.prefab"), std::string::npos) << broken.errors[0].message;
    EXPECT_TRUE(closure.find("minigame-a")->errors.empty());
}

TEST_F(BundleClosureTest, DeterministicUnderShuffledInputs) {
    const BundleClosure first = computeBundleClosure(*project, input());
    BundleClosureInput shuffled = input();
    std::reverse(shuffled.bundles.begin(), shuffled.bundles.end());
    shuffled.bundles[0].extraPaths = {"assets/extra/b/x.png", "assets/extra/b/**"};
    BundleClosureInput original = input();
    original.bundles[1].extraPaths = {"assets/extra/b/**", "assets/extra/b/x.png"};
    shuffled.bundles.push_back({"two-scenes", {GAME_B, CREDITS}, {}});
    original.bundles.insert(original.bundles.begin(), BundleSpec{"two-scenes", {CREDITS, GAME_B}, {}});
    EXPECT_EQ(computeBundleClosure(*project, original), computeBundleClosure(*project, shuffled));
    EXPECT_EQ(computeBundleClosure(*project, input()), first) << "the same project gives the same result";
}

namespace {

    // many scenes, scripts and textures: the cost of the closure itself (the project is loaded once)
    class BundleClosureSyntheticTest : public BundleClosureTest {
    protected:
        static constexpr int SCENES = 8, SCRIPTS = 160, TEXTURES = 480;
        void prepare() override {
            std::string yaml = dir.read("project.yaml");
            for (int s = 0; s < SCENES; s++) {
                const std::string name = "Synth" + std::to_string(s);
                yaml += "  - filepath: " + name + ".scene\n";
                dir.write(name + ".scene", sceneFile(1000 + s, name, scriptEntity("synth/s" + std::to_string(s * (SCRIPTS / SCENES)) + ".lua", "")));
            }
            dir.write("project.yaml", yaml);
            for (int i = 0; i < SCRIPTS; i++) {
                std::string lua;
                // a chain of requires within each scene's share of the scripts, a literal each, a pattern
                if ((i + 1) % (SCRIPTS / SCENES) != 0) lua += "local Next = require(\"synth.s" + std::to_string(i + 1) + "\")\n";
                for (int t = 0; t < 3; t++) lua += "local t" + std::to_string(t) + " = \"synth/tex" + std::to_string((i * 3 + t) % TEXTURES) + ".png\"\n";
                lua += "local function icon(n) return \"synth/icons/\" .. n .. \".png\" end\nreturn {}\n";
                dir.write("scripts/synth/s" + std::to_string(i) + ".lua", lua);
            }
            for (int t = 0; t < TEXTURES; t++) dir.write("assets/synth/tex" + std::to_string(t) + ".png", "png");
            for (int t = 0; t < 20; t++) dir.write("assets/synth/icons/i" + std::to_string(t) + ".png", "png");
        }
    };

}

TEST_F(BundleClosureSyntheticTest, SyntheticProjectWithinBudget) {
    BundleClosureInput in = input();
    for (int s = 0; s < SCENES; s += 2) in.bundles.push_back({"synth-" + std::to_string(s), {1000u + s, 1000u + s + 1}, {}});
    // what the Bundles panel asks for: no shader keys
    in.shaderKeys = false;
    double ms = 1e9;
    BundleClosure closure;
    for (int run = 0; run < 3; run++) {
        const auto start = std::chrono::steady_clock::now();
        closure = computeBundleClosure(*project, in);
        ms = std::min(ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    size_t files = 0;
    for (const BundleContents& contents : closure.bundles) files += contents.files.size();
    std::printf("[ PERF ] bundle closure of 7 bundles, %d scripts, %d textures (%zu bundle files), no shader keys: %.2f ms (budget 150 ms)\n",
                SCRIPTS, TEXTURES, files, ms);
    // the shader keys an export adds: the existing scene key collection, reported, not budgeted here
    in.shaderKeys = true;
    const auto start = std::chrono::steady_clock::now();
    const BundleClosure withKeys = computeBundleClosure(*project, in);
    std::printf("[ PERF ] the same with shader keys: %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    EXPECT_TRUE(closure.find("base")->shaderKeys.empty());
    EXPECT_FALSE(withKeys.find("base")->shaderKeys.empty());
    EXPECT_EQ(paths(*withKeys.find("synth-0")), paths(*closure.find("synth-0")));
    const BundleContents& first = *closure.find("synth-0");
    // two scenes' chains of 20 scripts, 3 textures each, and the 20 icons their pattern matches
    EXPECT_EQ(first.luaFiles.size(), 40u);
    EXPECT_NE(first.findFile("assets/synth/icons/i7.png"), nullptr);
    EXPECT_NE(first.findFile("assets/synth/tex119.png"), nullptr);
    EXPECT_EQ(first.findFile("assets/synth/tex120.png"), nullptr);
    if (editor::test::perfSlack() > 0.0) { EXPECT_LE(ms, 150.0 * editor::test::perfSlack()); }
}

}  // namespace BundleClosureTest_cpp
