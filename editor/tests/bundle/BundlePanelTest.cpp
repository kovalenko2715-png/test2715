// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Build Settings > Bundles (docs/specs/content-bundles.md R13, R38, R58, R64): the pane's logic
// without ImGui (row summaries, the Show Files filter, Duplicate's name), what the panel and
// get_build_info describe of each bundle (sizes, reasons, the findings that name their fix), and the
// protection level a build gets with its text.

#include <gtest/gtest.h>

#include "Project.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleEdits.h"
#include "bundle/BundlePanelData.h"
#include "bundle/ContentProtection.h"
#include "cook/BuildReport.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "util/AssetDatabase.h"
#include "window/dialog/BundlesPane.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace BundlePanelTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    BundlePanelInfo infoWith(std::vector<BundlePanelFile> files) {
        BundlePanelInfo info;
        info.name = "racing";
        info.files = std::move(files);
        for (const BundlePanelFile& file : info.files) {
            info.bytes += file.bytes;
            if (!file.alsoIn.empty()) info.alsoInBytes += file.bytes;
        }
        return info;
    }

    const BundlePanelInfo* infoNamed(const std::vector<BundlePanelInfo>& infos, const std::string& name) {
        for (const BundlePanelInfo& info : infos)
            if (info.name == name) return &info;
        return nullptr;
    }

    // Menu (the start scene), Arcade and Racing in Scenes In Build
    struct PanelProject {
        jasperengine::test::TestTempDir dir{"bundle-panel"};
        Project project;
        uint32_t menu = 0, arcade = 0, racing = 0;

        void open() {
            editor::test::ensureEngine();
            std::ofstream(dir.path() / "project.yaml") << "name: Box\n";
            project.setSkipProjectLock(true);
            ASSERT_TRUE(project.loadProject(dir.path(), false));
            auto scene = [&](const char* name) {
                std::string error;
                const uint32_t id = project.createSceneNow(name, SceneType::SCENE_2D, fs::path("scenes") / (std::string(name) + ".scene"), false,
                                                           UnsavedChoice::Discard, &error, true);
                EXPECT_NE(id, NULL_PROJECT_SCENE) << error;
                return id;
            };
            menu = scene("Menu");
            arcade = scene("Arcade");
            racing = scene("Racing");
            project.setStartSceneId(menu);
            project.getAssetIndex().waitUntilReady();
        }

        std::string guid(uint32_t sceneId) const {
            const SceneProject* scene = project.getScene(sceneId);
            if (!scene || scene->filepath.empty()) return std::string();
            const Guid found = project.getAssetDatabase().getAssetGuid(scene->filepath);
            return found.isNull() ? std::string() : found.str();
        }

        void create(const std::string& name, const std::vector<uint32_t>& scenes) {
            BundleDefinition bundle;
            bundle.name = name;
            for (uint32_t id : scenes) bundle.scenes.push_back({guid(id), ""});
            std::string error, why;
            std::unique_ptr<EditBundleCmd> step = bundleedits::create(project, bundle, error);
            ASSERT_TRUE(step) << error;
            ASSERT_TRUE(bundleedits::commit(project, std::move(step), why)) << why;
        }

        ~PanelProject() { editor::test::closeProject(project); }
    };

}

TEST(BundlePanel, RowSummaryCountsScenesAndExtraPaths) {
    EXPECT_EQ(bundlespane::sceneSummary(3, 0), "3 scenes");
    EXPECT_EQ(bundlespane::sceneSummary(1, 1), "1 scene, 1 extra path");
    EXPECT_EQ(bundlespane::sceneSummary(0, 2), "0 scenes, 2 extra paths");
}

TEST(BundlePanel, ContentsSummaryNamesTheBundleThatAlsoHoldsFiles) {
    const BundlePanelInfo alone = infoWith({{"scenes/Racing.scene", 2048, "a scene of the bundle", {}}});
    EXPECT_EQ(bundlespane::contentsSummary(alone), "1 file, ~" + BuildReport::formatBytes(2048));

    const BundlePanelInfo shared = infoWith({{"scenes/Racing.scene", 2048, "a scene of the bundle", {}},
                                             {"scripts/shared/util.lua", 1024, "require in scenes/Racing.scene", {"base"}}});
    EXPECT_EQ(bundlespane::contentsSummary(shared),
              "2 files, ~" + BuildReport::formatBytes(3072) + " (" + BuildReport::formatBytes(1024) + " also in base)");

    const BundlePanelInfo twoOthers = infoWith({{"a.png", 10, "x", {"base"}}, {"b.png", 20, "y", {"arcade"}}});
    EXPECT_NE(bundlespane::contentsSummary(twoOthers).find("also in other bundles"), std::string::npos);
}

TEST(BundlePanel, ShowFilesFilterMatchesPathReasonAndBundleIgnoringCase) {
    const BundlePanelInfo info = infoWith({{"assets/Models/Car.glb", 1, "model in scenes/Racing.scene", {}},
                                           {"scripts/Hats.lua", 1, "pattern Models/Hats/*.glb in scripts/Shop.lua:12", {"base"}},
                                           {"assets/ui/hud.html", 1, "Extra Paths assets/ui/**", {"arcade"}}});
    EXPECT_EQ(bundlespane::filterFiles(info, ""), (std::vector<size_t>{0, 1, 2}));
    EXPECT_EQ(bundlespane::filterFiles(info, "car"), (std::vector<size_t>{0}));
    EXPECT_EQ(bundlespane::filterFiles(info, "PATTERN"), (std::vector<size_t>{1}));
    EXPECT_EQ(bundlespane::filterFiles(info, "Arcade"), (std::vector<size_t>{2}));
    EXPECT_TRUE(bundlespane::filterFiles(info, "nothing like it").empty());
}

TEST(BundlePanel, DuplicateNameIsFreeAndValid) {
    EXPECT_EQ(bundlespane::duplicateName("racing", {"base", "racing"}), "racing-copy");
    EXPECT_EQ(bundlespane::duplicateName("racing", {"base", "racing", "racing-copy", "Racing-Copy2"}), "racing-copy3");
    std::string why;
    EXPECT_TRUE(BundleFile::isValidName(bundlespane::duplicateName("racing", {"racing"}), &why)) << why;
}

TEST(BundlePanel, BundleExportsGoBesideThePlayersFolder) {
    EXPECT_EQ(bundlepanel::outputDirFor(fs::path("/builds/Box-desktop")), fs::path("/builds/Box-desktop-bundles"));
    EXPECT_EQ(bundlepanel::outputDirFor(fs::path("/builds/Box-desktop/")), fs::path("/builds/Box-desktop-bundles"));
}

TEST(BundlePanel, ReasonsReadAsWords) {
    EXPECT_EQ(bundlepanel::reasonText({"", "scene", BundleReasonKind::Root, "", 0}), "a scene of the bundle");
    EXPECT_EQ(bundlepanel::reasonText({"", "assets/extra/**", BundleReasonKind::ExtraPath, "", 0}), "Extra Paths assets/extra/**");
    EXPECT_EQ(bundlepanel::reasonText({"scripts/Shop.lua", "Models/Hats/*.glb", BundleReasonKind::Pattern, "", 12}),
              "pattern Models/Hats/*.glb in scripts/Shop.lua:12");
    EXPECT_EQ(bundlepanel::reasonText({"scripts/Menu.lua", "textures/bg.png", BundleReasonKind::Literal, "", 3}),
              "path \"textures/bg.png\" in scripts/Menu.lua:3");
    EXPECT_EQ(bundlepanel::reasonText({"scenes/Racing.scene", "MeshComponent.material", "material", "Root/Car", 0}),
              "material MeshComponent.material in scenes/Racing.scene (Root/Car)");
}

// R13, R38: base first, each file with its size and its reason, the sizes summed; the findings of a
// definition say what stops the export and are not repeated by the closure's own scene checks
TEST(BundlePanel, DescribesEachBundleWithSizesReasonsAndFindings) {
    PanelProject p;
    ASSERT_NO_FATAL_FAILURE(p.open());
    ASSERT_NO_FATAL_FAILURE(p.create("racing", {p.racing}));
    ASSERT_NO_FATAL_FAILURE(p.create("empty", {}));

    const std::vector<BundlePanelInfo> infos = bundlepanel::describe(p.project, BuildPlatform::Linux);
    ASSERT_EQ(infos.size(), 3u);
    EXPECT_EQ(infos[0].name, "base");
    EXPECT_TRUE(infos[0].includeInBuild);
    EXPECT_EQ(infos[0].scenes, (std::vector<std::string>{"scenes/Menu.scene", "scenes/Arcade.scene"}));

    const BundlePanelInfo* racing = infoNamed(infos, "racing");
    ASSERT_NE(racing, nullptr);
    EXPECT_EQ(racing->scenes, std::vector<std::string>{"scenes/Racing.scene"});
    EXPECT_FALSE(racing->includeInBuild);
    EXPECT_TRUE(racing->errors.empty()) << racing->errors.front().message;
    ASSERT_FALSE(racing->files.empty());
    uint64_t sum = 0;
    bool sceneListed = false;
    for (const BundlePanelFile& file : racing->files) {
        sum += file.bytes;
        if (file.path != "scenes/Racing.scene") continue;
        sceneListed = true;
        EXPECT_EQ(file.bytes, fs::file_size(p.dir.path() / "scenes" / "Racing.scene"));
        EXPECT_EQ(file.reason, "a scene of the bundle");
    }
    EXPECT_TRUE(sceneListed);
    EXPECT_EQ(racing->bytes, sum);
    for (const BundlePanelFile& file : infos[0].files) EXPECT_NE(file.path, "scenes/Racing.scene") << "base no longer holds it";

    const BundlePanelInfo* empty = infoNamed(infos, "empty");
    ASSERT_NE(empty, nullptr);
    ASSERT_EQ(empty->errors.size(), 1u);
    EXPECT_EQ(empty->errors[0].code, "E-BUNDLE-DEFINITION");
    EXPECT_NE(empty->errors[0].message.find("it has no scenes: add one from Scenes In Build"), std::string::npos) << empty->errors[0].message;
}

// R58, R64: None without Protect Content or in a Development Build, Basic prebuilt, Stronger compiled;
// the text never says the content cannot be taken
TEST(BundlePanel, ProtectionLevelOfABuild) {
    EXPECT_EQ(protectionLevel(false, false, BuildMethod::Compile), ProtectionLevel::None);
    EXPECT_EQ(protectionLevel(true, true, BuildMethod::Compile), ProtectionLevel::None);
    EXPECT_EQ(protectionLevel(true, false, BuildMethod::Prebuilt), ProtectionLevel::Basic);
    EXPECT_EQ(protectionLevel(true, false, BuildMethod::Auto), ProtectionLevel::Basic);
    EXPECT_EQ(protectionLevel(true, false, BuildMethod::Compile), ProtectionLevel::Stronger);
    EXPECT_STREQ(protectionLevelName(ProtectionLevel::Stronger), "stronger");
    EXPECT_STREQ(protectionLevelLabel(ProtectionLevel::Basic), "Basic");

    const std::string text = PROTECT_CONTENT_TEXT;
    for (const char* says : {"reverse engineering instead of an unzip", "the key ships inside the game", "can still take it",
                             "A Compile build hides the key better than a prebuilt one", "own key from your server better than both"})
        EXPECT_NE(text.find(says), std::string::npos) << says;
    EXPECT_NE(protectionLevelText(ProtectionLevel::None, true, true).find("Development Build is never protected"), std::string::npos);
    EXPECT_NE(protectionLevelText(ProtectionLevel::None, false, false).find("Protect Content"), std::string::npos);
    EXPECT_NE(protectionLevelText(ProtectionLevel::Basic, true, false).find("Compile"), std::string::npos);
}

}  // namespace BundlePanelTest_cpp
