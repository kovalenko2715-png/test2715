// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What a build ships (docs/specs/S98-editor-tooling-gaps.md REQ-8 to REQ-12, REQ-50): the globs of
// Always Include and Exclude From Build, the string literals a Lua or C++ source holds, the closure
// Referenced Only keeps, the project.yaml keys (absent: Ship All Assets, nothing written) and the
// undo step of the window and the Project window.

#include "asset/FileOpsTestProject.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "asset/AssetIndex.h"
#include "asset/TextReferences.h"
#include "command/type/AssetStrippingSettingsCmd.h"
#include "cook/BuildReport.h"
#include "export/AssetStripping.h"
#include "asset/MissingAssetTracker.h"
#include "TestSystem.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>

namespace AssetStrippingTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(AssetStripping, GlobsMatchFilesFoldersAndWildcards) {
    EXPECT_TRUE(buildglob::matches("assets/ui/logo.png", "assets/ui/logo.png"));
    EXPECT_FALSE(buildglob::matches("assets/ui/logo.png", "assets/ui/logo.png.bak"));
    // a glob without wildcards names a folder's contents too
    EXPECT_TRUE(buildglob::matches("assets/levels", "assets/levels/one/map.png"));
    EXPECT_TRUE(buildglob::matches("assets/levels/", "assets/levels/map.png"));
    EXPECT_FALSE(buildglob::matches("assets/levels", "assets/levels2/map.png"));
    // * stays in one folder, ** crosses them, ? is one character
    EXPECT_TRUE(buildglob::matches("assets/*.png", "assets/a.png"));
    EXPECT_FALSE(buildglob::matches("assets/*.png", "assets/sub/a.png"));
    EXPECT_TRUE(buildglob::matches("assets/**/*.png", "assets/a.png"));
    EXPECT_TRUE(buildglob::matches("assets/**/*.png", "assets/x/y/a.png"));
    EXPECT_TRUE(buildglob::matches("assets/dev/**", "assets/dev/a/b.ogg"));
    EXPECT_TRUE(buildglob::matches("assets/level?.json", "assets/level7.json"));
    EXPECT_FALSE(buildglob::matches("assets/level?.json", "assets/level17.json"));
    EXPECT_EQ(buildglob::forSelection("assets/levels", true), "assets/levels/**");
    EXPECT_EQ(buildglob::forSelection("assets/a.png", false), "assets/a.png");

    std::string error;
    EXPECT_TRUE(buildglob::isValid("assets/**", error));
    EXPECT_FALSE(buildglob::isValid("", error));
    EXPECT_FALSE(buildglob::isValid("/abs/path", error));
    EXPECT_FALSE(buildglob::isValid("../outside/**", error));
    EXPECT_FALSE(buildglob::isValid("assets\\a.png", error));
    EXPECT_NE(error.find("'/'"), std::string::npos) << error;
}

TEST(AssetStripping, StringLiteralsOfLuaAndCppSkipComments) {
    const std::string lua = "local t = Texture(\"ui/logo.png\") -- \"ui/commented.png\"\n"
                            "local s = 'sounds/hit.ogg'\n"
                            "--[[ 'ui/block.png' ]]\n"
                            "local l = [[data/long.json]]\n"
                            "local e = \"a\\\"b.png\"\n";
    EXPECT_EQ(TextReferences::scanStringLiterals(lua, true),
              (std::vector<std::string>{"ui/logo.png", "sounds/hit.ogg", "data/long.json", "a\\\"b.png"}));
    const std::string cpp = "// \"ui/commented.png\"\nauto t = load(\"ui/logo.png\"); /* \"x.png\" */ char c = 'q';\n";
    EXPECT_EQ(TextReferences::scanStringLiterals(cpp, false), (std::vector<std::string>{"ui/logo.png", "q"}));
}

TEST(AssetStripping, BuildGlobToggles) {
    AssetStrippingSettings settings;
    settings = withBuildGlob(settings, true, "assets/dev/**", true);
    settings = withBuildGlob(settings, true, "assets/dev/**", true);
    EXPECT_EQ(settings.exclude, std::vector<std::string>{"assets/dev/**"});
    settings = withBuildGlob(settings, false, "assets/levels/**", true);
    EXPECT_EQ(settings.alwaysInclude, std::vector<std::string>{"assets/levels/**"});
    settings = withBuildGlob(settings, true, "assets/dev/**", false);
    EXPECT_TRUE(settings.exclude.empty());
}

namespace {

    // the prefab-runtime fixture (assets dir "assets", Lua dir "scripts") with textures a scene,
    // a Lua literal, an HTML document, project.yaml or nothing names
    class AssetStrippingProjectTest : public editor::test::FileOpsProjectTest {
    protected:
        void prepare() override {
            dir.write("assets/textures/used_by_lua.png", "png");
            dir.write("assets/textures/unused.png", "png-unused");
            dir.write("assets/textures/from_html.png", "png");
            dir.write("assets/textures/icon.png", "png");
            dir.write("assets/textures/computed_1.png", "png");
            dir.write("assets/dev/debug.png", "png");
            dir.write("assets/ui/menu.html", "<html><body><img src=\"../textures/from_html.png\"></body></html>\n");
            dir.write("assets/data/levels.json", "{\"next\": \"textures/icon.png\"}\n");
            dir.write("scripts/Loader.lua", "local t = Texture('textures/used_by_lua.png')\nlocal n = 'textures/computed_' .. 1\n");
            std::string yaml = dir.read("project.yaml");
            yaml += "windowIcon: textures/icon.png\n";
            dir.write("project.yaml", yaml);
        }
    };

}

namespace {

    // a default preset (a Preset Manager row in project.yaml) whose mesh names a texture no scene uses
    class AssetStrippingPresetTest : public AssetStrippingProjectTest {
    protected:
        void prepare() override {
            AssetStrippingProjectTest::prepare();
            dir.write("assets/Presets/Cookie.preset",
                      "preset:\n  component: mesh\n  values:\n    submeshes:\n      - material:\n          baseColorTexture:\n"
                      "            textureType: 2D\n            source: path\n            path: textures/unused.png\n");
            std::string yaml = dir.read("project.yaml");
            yaml += "presetManager:\n  - component: mesh\n    preset:\n      path: assets/Presets/Cookie.preset\n";
            dir.write("project.yaml", yaml);
        }
    };

}

namespace {

    // #1003: Enemy.prefab (in the build through the scene) holds a Particle System whose inline
    // effect names its texture as main's Unity importer wrote it in a project whose assets folder
    // is "assets": project-relative, which an assets-relative field reads as assets/assets/...
    class AssetStrippingDoubledEffectTest : public AssetStrippingProjectTest {
    protected:
        void prepare() override {
            AssetStrippingProjectTest::prepare();
            dir.write("assets/fx/textures/flame.png", "png");
            std::string prefab = dir.read("prefabs/Enemy.prefab");
            const size_t at = prefab.find("      script:\n");
            ASSERT_NE(at, std::string::npos);
            prefab.insert(at, "      particlesystem:\n        inlineEffect: \"{\\\"version\\\": 1, \\\"modules\\\": [{\\\"type\\\": "
                              "\\\"renderer\\\", \\\"texture\\\": \\\"assets/fx/textures/flame.png\\\"}]}\"\n");
            dir.write("prefabs/Enemy.prefab", prefab);
            // the game's asset folder, as the editor's Platform gives it, before the project indexes its files
            jasperengine::test::TestSystem::get().setAssetPath((dir.path() / "assets").string());
        }
        void TearDown() override {
            AssetStrippingProjectTest::TearDown();
            jasperengine::test::TestSystem::get().setAssetPath("");
        }
    };

}

// #1003: the build keeps that texture (Referenced Only ships it as assets/fx/textures/flame.png) and
// its Missing Assets check, which a failed export reports, lists nothing for it
TEST_F(AssetStrippingDoubledEffectTest, AnEffectWithTheAssetsFolderTwiceShipsItsTexture) {
    ASSERT_NE(text("prefabs/Enemy.prefab").find("assets/fx/textures/flame.png"), std::string::npos);
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(settings);
    const AssetStrippingPlan plan = AssetStrippingPlan::make(*project);
    ASSERT_TRUE(plan.referencedOnly());
    EXPECT_EQ(plan.leftOutReason("assets/fx/textures/flame.png"), "") << "the effect's texture ships";
    EXPECT_EQ(plan.leftOutReason("assets/textures/unused.png"), "unreferenced") << "the closure ran";
    MissingAssetTracker& tracker = project->getMissingAssets();
    tracker.update(project->getAssetDatabase(), project->getAssetIndex(), true);
    for (const MissingAssetTracker::Group& group : tracker.getGroups()) {
        EXPECT_EQ(group.lastPath.find("flame.png"), std::string::npos) << "missing: " << group.lastPath;
    }
}

// scene-check-presets-build-content R33: a preset is editor-only, so what it references is no root
// of Referenced Only, even when project.yaml names it as a default preset
TEST_F(AssetStrippingPresetTest, PresetReferencesAreNoRoots) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(settings);
    ASSERT_EQ(project->getPresetManager().size(), 1u) << "the row reads";
    const AssetStrippingPlan plan = AssetStrippingPlan::make(*project);
    EXPECT_EQ(plan.leftOutReason("assets/textures/unused.png"), "unreferenced");
}

TEST_F(AssetStrippingProjectTest, ShipAllLeavesOutOnlyExclusions) {
    AssetStrippingSettings settings;
    settings.exclude = {"assets/dev/**"};
    project->setAssetStripping(settings);
    const AssetStrippingPlan plan = AssetStrippingPlan::make(*project);
    EXPECT_FALSE(plan.referencedOnly());
    EXPECT_TRUE(plan.referenced().empty()) << "Ship All Assets runs no closure (REQ-43)";
    EXPECT_EQ(plan.leftOutReason("assets/textures/unused.png"), "");
    EXPECT_EQ(plan.leftOutReason("assets/dev/debug.png"), "excluded: assets/dev/**");
}

TEST_F(AssetStrippingProjectTest, ReferencedOnlyKeepsWhatTheBuildNames) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    settings.alwaysInclude = {"assets/ui/**", "assets/dev/**"};
    settings.exclude = {"assets/dev/**"};
    project->setAssetStripping(settings);
    const AssetStrippingPlan plan = AssetStrippingPlan::make(*project);
    ASSERT_TRUE(plan.referencedOnly());
    // a Lua literal, an Always Include document's image, project.yaml's icon, a data file's literal
    EXPECT_EQ(plan.leftOutReason("assets/textures/used_by_lua.png"), "");
    EXPECT_EQ(plan.leftOutReason("assets/ui/menu.html"), "");
    EXPECT_EQ(plan.leftOutReason("assets/textures/from_html.png"), "");
    EXPECT_EQ(plan.leftOutReason("assets/textures/icon.png"), "");
    // the scene's prefabs
    EXPECT_EQ(plan.leftOutReason("prefabs/Enemy.prefab"), "");
    EXPECT_EQ(plan.leftOutReason("prefabs/Bullet.prefab"), "");
    // nothing names these: a computed path needs Always Include
    EXPECT_EQ(plan.leftOutReason("assets/textures/unused.png"), "unreferenced");
    EXPECT_EQ(plan.leftOutReason("assets/textures/computed_1.png"), "unreferenced");
    // Exclude wins over Always Include
    EXPECT_EQ(plan.leftOutReason("assets/dev/debug.png"), "excluded: assets/dev/**");
    // Lua sources and data files always ship
    EXPECT_EQ(plan.leftOutReason("scripts/Loader.lua"), "");
    EXPECT_EQ(plan.leftOutReason("assets/data/levels.json"), "");
}

TEST_F(AssetStrippingProjectTest, ReadsLoadedDocumentsOncePerPlan) {
    AssetIndex& index = project->getAssetIndex();
    index.waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    settings.alwaysInclude = {"assets/ui/**"};
    project->setAssetStripping(settings);

    const Guid menu = project->getAssetDatabase().getAssetGuid("assets/ui/menu.html");
    ASSERT_FALSE(menu.isNull());
    int reads = 0;
    bool removed = true;
    index.setOverlayProvider([&](auto& memory) {
        reads++;
        if (removed) memory[menu] = {};  // the last image was removed without saving
    });
    AssetStrippingPlan::Builder builder(*project);
    removed = false;  // the next plan will see the file again
    while (!builder.step(0.0)) {}
    const AssetStrippingPlan edited = builder.take();
    EXPECT_EQ(reads, 1);
    EXPECT_EQ(edited.leftOutReason("assets/textures/from_html.png"), "unreferenced");

    const AssetStrippingPlan reverted = AssetStrippingPlan::make(*project);
    index.setOverlayProvider({});
    EXPECT_EQ(reads, 2);
    EXPECT_EQ(reverted.leftOutReason("assets/textures/from_html.png"), "");
}

// A scene never saved ships as the editor holds it (S98 REQ-4) and has no file the index read:
// what it names ships
TEST_F(AssetStrippingProjectTest, ReferencedOnlyKeepsWhatANeverSavedSceneNames) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(settings);
    if (SceneProject* current = project->getSelectedScene()) current->isModified = false;
    project->createNewScene("Unsaved", SceneType::SCENE_3D);
    SceneProject* unsaved = project->getScene(project->getSelectedSceneId());
    ASSERT_NE(unsaved, nullptr);
    ASSERT_TRUE(unsaved->filepath.empty());
    Scene* scene = unsaved->scene;
    const Entity entity = scene->createUserEntity();
    scene->addComponent<Transform>(entity, {});
    MeshComponent mesh;
    mesh.numSubmeshes = 1;
    mesh.submeshes[0].material.baseColorTexture.setPath("textures/unused.png");
    scene->addComponent<MeshComponent>(entity, mesh);
    unsaved->entities.push_back(entity);
    EXPECT_EQ(AssetStrippingPlan::make(*project).leftOutReason("assets/textures/unused.png"), "");
    EXPECT_EQ(AssetStrippingPlan::make(*project).leftOutReason("assets/textures/computed_1.png"), "unreferenced");
}

namespace {

    // scripts that build asset paths at runtime: from the assets root, assets-relative into a
    // loader or with an asset's extension, a broad one, and strings that are no paths
    class AssetStrippingRuntimePathTest : public AssetStrippingProjectTest {
    protected:
        void prepare() override {
            AssetStrippingProjectTest::prepare();
            dir.write("assets/ui/icons/coin.png", "png-coin");
            dir.write("assets/ui/icons/heart.png", "png-heart");
            dir.write("assets/ui/icons/notes.txt", "not an icon");
            dir.write("assets/sfx/hits/hit_1.ogg", "ogg");
            dir.write("assets/levels/level_1.png", "png");
            dir.write("assets/bg/sky.png", "png-sky");
            dir.write("assets/bg/sea.png", "png-sea");
            dir.write("assets/textures/score_1.png", "png");
            dir.write("scripts/Hud.lua",
                      "local Hud = {}\n"
                      "function Hud.icon(name) return Texture(\"/ui/icons/\" .. name .. \".png\") end\n"   // 2: from the root
                      "function Hud.hit(n) audio:loadSound(\"sfx/hits/hit_\" .. n) end\n"                   // 3: into a loader
                      "function Hud.level(n) local file = \"levels/level_\" .. n .. \".png\" return file end\n"  // 4: an asset's extension
                      "function Hud.bg(name) return Texture(\"/bg/\" .. name) end\n"                        // 5: broad
                      "function Hud.score(n) label.text = \"textures/score_\" .. n end\n"                    // 6: no path
                      "function Hud.say(n) print(\"score: \" .. n) end\n"                                    // 7: no path
                      "return Hud\n");
        }

        AssetStrippingPlan plan() {
            project->getAssetIndex().waitUntilReady();
            AssetStrippingSettings settings;
            settings.mode = AssetStrippingMode::ReferencedOnly;
            project->setAssetStripping(settings);
            return AssetStrippingPlan::make(*project);
        }
    };

}

// follow-up of #261: what a path a shipped script builds at runtime may name ships under Referenced
// Only (it was left out as unreferenced), and the plan says which pattern kept what
TEST_F(AssetStrippingRuntimePathTest, ReferencedOnlyKeepsWhatARuntimeBuiltPathMayName) {
    const AssetStrippingPlan built = plan();
    EXPECT_EQ(built.leftOutReason("assets/ui/icons/coin.png"), "");
    EXPECT_EQ(built.leftOutReason("assets/ui/icons/heart.png"), "");
    EXPECT_EQ(built.leftOutReason("assets/sfx/hits/hit_1.ogg"), "");
    EXPECT_EQ(built.leftOutReason("assets/levels/level_1.png"), "");
    // a string that reaches no loader and ends in no asset's extension is no path
    EXPECT_EQ(built.leftOutReason("assets/textures/score_1.png"), "unreferenced");
    EXPECT_EQ(built.leftOutReason("assets/textures/computed_1.png"), "unreferenced");
    EXPECT_EQ(built.leftOutReason("assets/textures/unused.png"), "unreferenced");
}

// the plan says which pattern kept what, and its cost
TEST_F(AssetStrippingRuntimePathTest, ThePlanListsEachRuntimePathWithWhatItKept) {
    const AssetStrippingPlan built = plan();
    std::vector<std::string> kept;
    for (const RuntimePathKept& entry : built.runtimePathsKept())
        kept.push_back(entry.script + ":" + std::to_string(entry.line) + " " + entry.pattern + (entry.broad ? " broad " : " ") +
                       std::to_string(entry.count) + " " + std::to_string(entry.bytes));
    EXPECT_EQ(kept, (std::vector<std::string>{
        "scripts/Hud.lua:2 assets/ui/icons/*.png 2 17",
        "scripts/Hud.lua:3 assets/sfx/hits/hit_* 1 3",
        "scripts/Hud.lua:4 assets/levels/level_*.png 1 3",
        "scripts/Hud.lua:5 assets/bg/* broad 2 14"}));
}

// a broad pattern keeps everything it may name (the build warns with its cost); Exclude From
// Build still wins
TEST_F(AssetStrippingRuntimePathTest, ABroadRuntimePathKeepsAllUnderItAndExcludeWins) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    settings.exclude = {"assets/bg/sea.png"};
    project->setAssetStripping(settings);
    const AssetStrippingPlan built = AssetStrippingPlan::make(*project);
    EXPECT_EQ(built.leftOutReason("assets/bg/sky.png"), "");
    EXPECT_EQ(built.leftOutReason("assets/bg/sea.png"), "excluded: assets/bg/sea.png");
}

// the build's W-RUNTIME-PATH-BROAD: the one broad pattern, what ships through it (not what Exclude
// From Build leaves out), and what the user can do
TEST_F(AssetStrippingRuntimePathTest, ABroadRuntimePathWarnsWithWhatItKeeps) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    settings.exclude = {"assets/bg/sea.png"};
    project->setAssetStripping(settings);
    const std::vector<std::string> warnings = AssetStrippingPlan::make(*project).broadRuntimePathWarnings();
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].rfind("scripts/Hud.lua:5 builds a path at runtime (assets/bg/*) too broad to tell what it loads: Referenced Only keeps the 1 asset(s) it may name, " +
                                    BuildReport::formatBytes(7) + ".", 0), 0u) << warnings[0];
    EXPECT_NE(warnings[0].find("Name the folder in the script"), std::string::npos) << warnings[0];
    EXPECT_NE(warnings[0].find("Exclude From Build"), std::string::npos) << warnings[0];
}

// "score: " .. n, a label's text, never becomes a pattern; a local assigned once carries its
// literal into the path, and the call it is handed to
TEST(AssetStripping, RuntimePathsAreOnlyPaths) {
    const std::vector<LuaConcatenation> chains = TextReferences::scanLuaConcatenations(
        "print(\"score: \" .. n)\n"
        "local file = \"sfx/\" .. id\n"
        "audio:loadSound(file)\n"
        "img:setTexture(\"ui/\" .. a, 1)\n");
    ASSERT_EQ(chains.size(), 3u);
    EXPECT_EQ(chains[0].callees, std::vector<std::string>{"print"});
    EXPECT_EQ(chains[1].callees, std::vector<std::string>{"loadSound"});
    EXPECT_EQ(chains[2].callees, std::vector<std::string>{"setTexture"});
}

namespace {

    // a project of a few thousand strippable assets and a script of 20 runtime-built paths: what
    // the patterns cost a Referenced Only plan (one pass over the assets, each against every pattern)
    class AssetStrippingRuntimePathCost : public AssetStrippingProjectTest {
    protected:
        void prepare() override {
            AssetStrippingProjectTest::prepare();
            std::string lua = "local M = {}\n";
            for (int folder = 0; folder < 20; folder++) {
                for (int file = 0; file < 150; file++)
                    dir.write("assets/gen/f" + std::to_string(folder) + "/item_" + std::to_string(file) + ".png", "png");
                lua += "function M.f" + std::to_string(folder) + "(n) return Texture(\"/gen/f" + std::to_string(folder) + "/item_\" .. n .. \".png\") end\n";
            }
            dir.write("scripts/Gen.lua", lua + "return M\n");
        }
    };

}

// Opt-in measurement (--gtest_also_run_disabled_tests): prints the plan's time with the 20 patterns
// and with the script's paths written out as literals
TEST_F(AssetStrippingRuntimePathCost, DISABLED_PlanTimeWithRuntimePaths) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(settings);
    auto timed = [&](const char* what) {
        const auto start = std::chrono::steady_clock::now();
        const AssetStrippingPlan built = AssetStrippingPlan::make(*project);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("[bench] AssetStrippingPlan::make %s: %.1f ms, %zu kept, %zu runtime pattern(s)\n", what, ms, built.referenced().size(),
                    built.runtimePathsKept().size());
        return built;
    };
    const AssetStrippingPlan withPatterns = timed("3000 assets, 20 runtime patterns");
    EXPECT_EQ(withPatterns.leftOutReason("assets/gen/f7/item_99.png"), "");
    dir.write("scripts/Gen.lua", "return {}\n");
    project->getAssetIndex().updateReferrer("scripts/Gen.lua");
    const AssetStrippingPlan without = timed("3000 assets, no runtime pattern");
    EXPECT_EQ(without.leftOutReason("assets/gen/f7/item_99.png"), "unreferenced");
}

TEST_F(AssetStrippingProjectTest, SettingsAreOneUndoStep) {
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    settings.alwaysInclude = {"assets/levels/**"};
    ASSERT_TRUE(history().addCommand(new AssetStrippingSettingsCmd(project.get(), settings)));
    EXPECT_EQ(project->getAssetStripping(), settings);
    EXPECT_NE(text("project.yaml").find("assetStripping: referencedOnly"), std::string::npos) << text("project.yaml");
    ASSERT_TRUE(history().undo());
    EXPECT_EQ(project->getAssetStripping(), AssetStrippingSettings());
    EXPECT_EQ(text("project.yaml").find("assetStripping"), std::string::npos) << text("project.yaml");
}

namespace {

    class StreamProjectSettingsTest : public editor::test::FileOpsProjectTest {
    protected:
        bool withKeys = false;
        void prepare() override {
            if (!withKeys) return;
            std::string yaml = dir.read("project.yaml");
            yaml += "export:\n  assetStripping: referencedOnly\n  alwaysInclude:\n    - assets/levels/**\n  exclude:\n    - assets/dev/**\n";
            dir.write("project.yaml", yaml);
        }
    };

    class StreamProjectSettingsWithKeysTest : public StreamProjectSettingsTest {
    protected:
        void SetUp() override {
            withKeys = true;
            StreamProjectSettingsTest::SetUp();
        }
    };

}

// REQ-50, AC35: an old project.yaml means Ship All Assets with empty lists, and saving it writes none of the keys
TEST_F(StreamProjectSettingsTest, NewBuildKeysDefault) {
    EXPECT_EQ(project->getAssetStripping(), AssetStrippingSettings());
    EXPECT_EQ(project->getAssetStripping().mode, AssetStrippingMode::ShipAll);
    ASSERT_TRUE(project->saveProjectFile());
    const std::string yaml = text("project.yaml");
    EXPECT_EQ(yaml.find("assetStripping"), std::string::npos) << yaml;
    EXPECT_EQ(yaml.find("alwaysInclude"), std::string::npos) << yaml;
    EXPECT_EQ(yaml.find("exclude:"), std::string::npos) << yaml;
}

TEST_F(StreamProjectSettingsWithKeysTest, BuildKeysRoundTrip) {
    const AssetStrippingSettings& settings = project->getAssetStripping();
    EXPECT_EQ(settings.mode, AssetStrippingMode::ReferencedOnly);
    EXPECT_EQ(settings.alwaysInclude, std::vector<std::string>{"assets/levels/**"});
    EXPECT_EQ(settings.exclude, std::vector<std::string>{"assets/dev/**"});
    ASSERT_TRUE(project->saveProjectFile());
    const std::string yaml = text("project.yaml");
    EXPECT_NE(yaml.find("assetStripping: referencedOnly"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("assets/levels/**"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("assets/dev/**"), std::string::npos) << yaml;
}

}  // namespace AssetStrippingTest_cpp
