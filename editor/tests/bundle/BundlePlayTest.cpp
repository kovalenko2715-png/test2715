// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Content bundles in the editor's Play (docs/specs/content-bundles.md R40, R41, AC13): the per-user
// Simulate Not Installed toggles, the files a not installed bundle alone holds, the simulated mount
// state the Bundles API answers from, the Play trace's store (merge, staleness, bound, persistence),
// and the engine seams the trace stands on (a job runs with its submitter's mark; Data::open tells
// the observer).

#include <gtest/gtest.h>

#include "bundle/BundleCatalog.h"
#include "bundle/BundlePlay.h"
#include "io/ContentReads.h"
#include "io/Data.h"
#include "jobs/JobSystem.h"
#include "support/TestTempDir.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace BundlePlayTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    std::vector<PlayBundle> arcadeBundles() {
        PlayBundle base;
        base.name = "base";
        base.scenes = {"Menu"};
        base.sceneIds = {1};
        PlayBundle racing;
        racing.name = "racing";
        racing.scenes = {"Racing", "RacingHud"};
        racing.sceneIds = {2, 3};
        racing.data = {{"title", "Turbo Racing"}};
        PlayBundle golf;
        golf.name = "golf";
        golf.scenes = {"Golf"};
        golf.sceneIds = {4};
        return {base, racing, golf};
    }

    std::vector<std::string> namesOf(const std::vector<BundleInfo>& infos) {
        std::vector<std::string> names;
        for (const BundleInfo& info : infos) names.push_back(info.name);
        return names;
    }

    bundle::BundleCatalog catalogOf(int64_t racingStamp) {
        bundle::BundleCatalog catalog;
        catalog.platform = "linux";
        catalog.backend = "glcore";
        bundle::CatalogEntry racing;
        racing.name = "racing";
        racing.stamp = racingStamp;
        racing.file = "racing-linux-glcore.jbundle";
        bundle::CatalogEntry golf;
        golf.name = "golf";
        golf.stamp = 900;
        golf.file = "golf-linux-glcore.jbundle";
        catalog.entries = {golf, racing};
        return catalog;
    }

    std::map<std::string, std::string> compareStatuses(const PlayBundleState& state, const bundle::BundleCatalog& catalog) {
        std::vector<bundle::CompareRow> rows;
        std::string error;
        EXPECT_TRUE(bundle::compare(catalog, {"linux", "glcore"}, state.device(), nullptr, rows, error)) << error;
        std::map<std::string, std::string> out;
        for (const bundle::CompareRow& row : rows) out[row.name] = bundle::compareStatusName(row.status);
        return out;
    }

    // what the observer saw, from any thread
    std::mutex observedMutex;
    std::vector<std::string> observed;

    void observeOpen(const char* path) {
        std::lock_guard<std::mutex> lock(observedMutex);
        observed.push_back(path);
    }

}

// ---------------------------------------------------------------- the toggles

TEST(BundlePlay, TogglesAreKeptPerUserOutsideTheProjectFiles) {
    jasperengine::test::TestTempDir dir("bundle-play-toggles");
    EXPECT_TRUE(bundleplay::simulatedNotInstalled(dir.path()).empty()) << "no file: nothing marked";

    const uint64_t before = bundleplay::revision();
    ASSERT_TRUE(bundleplay::setSimulatedNotInstalled(dir.path(), "racing", true).ok());
    ASSERT_TRUE(bundleplay::setSimulatedNotInstalled(dir.path(), "golf", true).ok());
    EXPECT_GT(bundleplay::revision(), before) << "the Bundles pane computes again";
    EXPECT_EQ(bundleplay::simulatedNotInstalled(dir.path()), (std::set<std::string>{"golf", "racing"}));
    EXPECT_EQ(bundleplay::togglesFile(dir.path()), dir.path() / ".jasperengine" / "user" / "bundles.yaml");
    EXPECT_TRUE(fs::is_regular_file(bundleplay::togglesFile(dir.path())));

    ASSERT_TRUE(bundleplay::setSimulatedNotInstalled(dir.path(), "golf", false).ok());
    EXPECT_EQ(bundleplay::simulatedNotInstalled(dir.path()), (std::set<std::string>{"racing"}));

    EXPECT_EQ(bundleplay::parseToggles(bundleplay::encodeToggles({"a", "b-2"})), (std::set<std::string>{"a", "b-2"}));
    EXPECT_TRUE(bundleplay::parseToggles("simulateNotInstalled: [unclosed").empty()) << "an unreadable file marks nothing";
    EXPECT_TRUE(bundleplay::parseToggles("other: 1\n").empty());
}

// ---------------------------------------------------------------- what a not installed bundle alone holds

TEST(BundlePlay, OnlyFilesNoInstalledBundleHoldsAreRefused) {
    const std::map<std::string, std::vector<std::string>> holdings = {
        {"base", {"scenes/Menu.scene", "shared/ui.png", "main.lua"}},
        {"golf", {"scenes/Golf.scene", "shared/ui.png", "golf/ball.png", "minigames/common.lua"}},
        {"racing", {"scenes/Racing.scene", "shared/ui.png", "racing/car.png", "minigames/common.lua"}},
    };
    EXPECT_TRUE(bundleplay::notInstalledFiles(holdings, {}).empty()) << "nothing marked: nothing refused";

    const std::map<std::string, std::string> racingOnly = bundleplay::notInstalledFiles(holdings, {"racing"});
    EXPECT_EQ(racingOnly, (std::map<std::string, std::string>{{"racing/car.png", "racing"}, {"scenes/Racing.scene", "racing"}}))
        << "a file base or an installed bundle also holds stays readable";

    const std::map<std::string, std::string> both = bundleplay::notInstalledFiles(holdings, {"golf", "racing"});
    ASSERT_EQ(both.count("minigames/common.lua"), 1u) << "held by two bundles, neither installed";
    EXPECT_EQ(both.at("minigames/common.lua"), "golf") << "the message names the first by name";
    EXPECT_EQ(both.count("shared/ui.png"), 0u);

    EXPECT_EQ(bundleplay::notInstalledMessage("racing/car.png", "racing").rfind("racing/car.png is in bundle 'racing', which is not installed", 0), 0u);
}

TEST(BundlePlay, AddToExtraPathsTakesTheFolderWhenSeveralOfItAreMissing) {
    const std::vector<std::string> missing = {"levels/a.json", "levels/b.json", "sfx/hit.ogg", "readme.txt"};
    EXPECT_EQ(bundleplay::extraPathFor("levels/a.json", missing), "levels/*");
    EXPECT_EQ(bundleplay::extraPathFor("sfx/hit.ogg", missing), "sfx/hit.ogg");
    EXPECT_EQ(bundleplay::extraPathFor("readme.txt", missing), "readme.txt") << "a file at the root is named itself";
}

// ---------------------------------------------------------------- the simulated mounts

TEST(BundlePlay, NotInstalledBundlesAreNotListedUntilAFileOfThemMounts) {
    PlayBundleState state(arcadeBundles(), {"racing"}, 5000, "1.4");
    EXPECT_EQ(namesOf(state.list()), (std::vector<std::string>{"base", "golf"}));
    EXPECT_FALSE(state.installed("racing"));
    EXPECT_EQ(state.notInstalled(), (std::set<std::string>{"racing"}));
    for (const BundleInfo& info : state.list()) {
        EXPECT_EQ(info.status, "active");
        EXPECT_EQ(info.source, "embedded") << "the project's content";
        EXPECT_EQ(info.stamp, 5000) << "the Play's start";
        EXPECT_EQ(info.version, "1.4");
        EXPECT_TRUE(info.path.empty());
    }

    const BundleMountResult mounted = state.mount("racing", 4200, "data://bundles/racing-linux-glcore.jbundle");
    ASSERT_FALSE(mounted.error) << mounted.error.message;
    EXPECT_EQ(mounted.activated, (std::vector<std::string>{"racing"}));
    EXPECT_EQ(mounted.scenes, (std::vector<std::string>{"Racing", "RacingHud"}));
    EXPECT_EQ(mounted.status, "active");
    EXPECT_TRUE(state.installed("racing"));
    EXPECT_TRUE(state.notInstalled().empty());
    const std::vector<BundleInfo> listed = state.list();
    ASSERT_EQ(namesOf(listed), (std::vector<std::string>{"base", "golf", "racing"}));
    EXPECT_EQ(listed[2].source, "file");
    EXPECT_EQ(listed[2].path, "data://bundles/racing-linux-glcore.jbundle");
    EXPECT_EQ(listed[2].stamp, 4200) << "the file's stamp";
    EXPECT_EQ(listed[2].data.at("title"), "Turbo Racing");

    // a file of an installed bundle changes nothing: its content is the project's
    const BundleMountResult again = state.mount("golf", 9000, "data://bundles/golf-linux-glcore.jbundle");
    ASSERT_FALSE(again.error);
    EXPECT_TRUE(again.activated.empty());
    EXPECT_EQ(again.stamp, 5000);
    // and one of a bundle the project does not define is refused, naming why
    const BundleMountResult unknown = state.mount("bowling", 9000, "data://bundles/bowling-linux.jbundle");
    EXPECT_EQ(unknown.error.code, "not_available");
    EXPECT_NE(unknown.error.message.find("no bundle 'bowling'"), std::string::npos) << unknown.error.message;
}

TEST(BundlePlay, ACatalogComparesWithWhatThePlayHasInstalled) {
    PlayBundleState state(arcadeBundles(), {"racing"}, 5000, "1.4");
    const bundle::BundleCatalog catalog = catalogOf(4200);
    std::map<std::string, std::string> statuses = compareStatuses(state, catalog);
    EXPECT_EQ(statuses["racing"], "not_installed") << "the download flow starts here";
    EXPECT_EQ(statuses["golf"], "installed_newer") << "the project is newer than the export";

    ASSERT_FALSE(state.mount("racing", 4200, "data://bundles/racing-linux-glcore.jbundle").error);
    statuses = compareStatuses(state, catalog);
    EXPECT_EQ(statuses["racing"], "up_to_date") << "mounted at the catalog's stamp";
    EXPECT_EQ(compareStatuses(state, catalogOf(4300))["racing"], "update_available");
}

// ---------------------------------------------------------------- the Play trace's store

TEST(BundlePlay, TraceMergesSessionsOncePerPathAndBounded) {
    PlayTrace trace;
    EXPECT_FALSE(trace.merge("racing", {}));
    EXPECT_TRUE(trace.merge("racing", {{"racing/ghost.json", "Racing"}, {"racing/skins/red.png", "Racing"}}));
    EXPECT_TRUE(trace.merge("racing", {{"racing/ghost.json", "RacingHud"}, {"racing/skins/blue.png", "RacingHud"}}));
    EXPECT_FALSE(trace.merge("racing", {{"racing/skins/blue.png", "Racing"}})) << "nothing new";
    const std::vector<PlayTraceEntry>* racing = trace.find("racing");
    ASSERT_NE(racing, nullptr);
    ASSERT_EQ(racing->size(), 3u);
    EXPECT_EQ((*racing)[0], (PlayTraceEntry{"racing/ghost.json", "Racing"})) << "the first scene that opened it is kept";
    EXPECT_EQ((*racing)[2].path, "racing/skins/blue.png");

    std::vector<PlayTraceEntry> many;
    for (size_t i = 0; i < PlayTrace::MAX_PER_BUNDLE + 20; i++) many.push_back({"gen/f" + std::to_string(i) + ".bin", "Golf"});
    EXPECT_TRUE(trace.merge("golf", many));
    EXPECT_EQ(trace.find("golf")->size(), PlayTrace::MAX_PER_BUNDLE);
    EXPECT_EQ(trace.find("golf")->front().path, "gen/f0.bin") << "the first kept";
}

TEST(BundlePlay, TraceEntriesGoOnceTheBundleHoldsTheFile) {
    PlayTrace trace;
    trace.merge("racing", {{"racing/ghost.json", "Racing"}, {"racing/skins/red.png", "Racing"}});
    trace.merge("golf", {{"golf/hole1.json", "Golf"}});
    // an Extra Paths glob now holds the skins; golf was deleted
    const std::set<std::string> holdsNow = {"racing/skins/red.png"};
    const bool changed = trace.prune([&](const std::string& bundle, const std::string& path) {
        return bundle == "racing" && !holdsNow.count(path);
    });
    EXPECT_TRUE(changed);
    ASSERT_NE(trace.find("racing"), nullptr);
    EXPECT_EQ(*trace.find("racing"), (std::vector<PlayTraceEntry>{{"racing/ghost.json", "Racing"}}));
    EXPECT_EQ(trace.find("golf"), nullptr) << "a bundle with nothing left goes";
    EXPECT_FALSE(trace.prune([](const std::string&, const std::string&) { return true; }));
}

TEST(BundlePlay, TraceSurvivesARestartAndIgnoresWhatItCannotRead) {
    jasperengine::test::TestTempDir dir("bundle-play-trace");
    EXPECT_TRUE(PlayTrace::load(dir.path()).bundles.empty()) << "no file: an empty trace";

    PlayTrace trace;
    trace.merge("racing", {{"racing/ghost.json", "Racing"}});
    const uint64_t before = bundleplay::revision();
    ASSERT_TRUE(trace.save(dir.path()).ok());
    EXPECT_GT(bundleplay::revision(), before);
    EXPECT_EQ(PlayTrace::fileOf(dir.path()), dir.path() / ".jasperengine" / "bundle-play-trace.json");
    EXPECT_EQ(PlayTrace::load(dir.path()).bundles, trace.bundles);

    // a newer editor's trace, or a broken file, reads as none
    PlayTrace newer;
    EXPECT_FALSE(PlayTrace::parse("{\"version\": 2, \"bundles\": {\"racing\": [{\"path\": \"a\"}]}}", newer));
    EXPECT_TRUE(newer.bundles.empty());
    EXPECT_FALSE(PlayTrace::parse("not json", newer));
    // a parsed trace keeps the bound
    std::string text = "{\"version\": 1, \"bundles\": {\"golf\": [";
    for (size_t i = 0; i < PlayTrace::MAX_PER_BUNDLE + 5; i++) text += std::string(i ? "," : "") + "{\"path\": \"f" + std::to_string(i) + "\"}";
    text += "]}}";
    PlayTrace bounded;
    ASSERT_TRUE(PlayTrace::parse(text, bounded));
    EXPECT_EQ(bounded.find("golf")->size(), PlayTrace::MAX_PER_BUNDLE);
}

// ---------------------------------------------------------------- the engine seams of the trace

TEST(BundlePlay, AJobRunsWithItsSubmittersMark) {
    // the game's work (a marked thread) and what it hands to workers is the game's; the editor's is not
    const bool previous = jobs::setThreadMark(true);
    bool inner = false;
    const bool marked = jobs::submit([&inner]() {
        inner = jobs::submit([]() { return jobs::threadMark(); }).get();
        return jobs::threadMark();
    }).get();
    jobs::setThreadMark(false);
    const bool unmarked = jobs::submit([]() { return jobs::threadMark(); }).get();
    jobs::setThreadMark(previous);
    EXPECT_TRUE(marked);
    EXPECT_TRUE(inner) << "a job a marked job submits is marked too";
    EXPECT_FALSE(unmarked);
}

TEST(BundlePlay, ContentOpensReachTheObserverOnlyWhileOneIsSet) {
    {
        std::lock_guard<std::mutex> lock(observedMutex);
        observed.clear();
    }
    ContentReads::setObserver(&observeOpen);
    Data opened;
    opened.open("asset://bundle-play-test/absent.txt");
    ContentReads::setObserver(nullptr);
    Data after;
    after.open("asset://bundle-play-test/after.txt");
    std::lock_guard<std::mutex> lock(observedMutex);
    EXPECT_EQ(observed, (std::vector<std::string>{"asset://bundle-play-test/absent.txt"}));
}

}  // namespace BundlePlayTest_cpp
