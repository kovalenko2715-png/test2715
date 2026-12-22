// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The bundle state a device keeps between runs (docs/specs/content-bundles.md R30, R31, R54):
// probation, failed starts seen at the next start, disabling, old files and remembered keys.
// Every "process" is a BundleState loaded again from the same file.

#include "bundle/BundleState.h"
#include "io/AtomicFile.h"
#include "util/Base64.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <string>
#include <system_error>
#include <vector>

namespace BundleStateTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;
namespace fs = std::filesystem;

namespace {

    BundleStateFile bundleFile(const std::string& name, int64_t stamp, uint64_t size = 1000) {
        return {{name, stamp, size}, name + "-" + std::to_string(stamp) + ".jbundle"};
    }

    // a stand-in for the content-key cipher: reversible and never the plain bytes
    bool sealXor(std::string_view plain, std::string& sealed) {
        sealed = "S1";
        for (char c : plain) sealed.push_back(static_cast<char>(c ^ 0x5A));
        return true;
    }
    bool unsealXor(std::string_view sealed, std::string& plain) {
        if (sealed.substr(0, 2) != "S1") return false;
        plain.clear();
        for (char c : sealed.substr(2)) plain.push_back(static_cast<char>(c ^ 0x5A));
        return true;
    }

    class BundleStateTest: public ::testing::Test {
    protected:
        void TearDown() override { io::setAtomicFileFaultInjector(nullptr); }

        fs::path statePath() const { return dir.path() / kStateFileName; }
        // a new run of the game: the state as the previous one left it on the disk
        BundleState run() {
            BundleState state;
            state.load(statePath());
            return state;
        }
        std::string stateText() const { return dir.read(kStateFileName); }

        test::TempDir dir;
    };

    // A start whose bundles were all on probation and became healthy through markHealthy
    void startHealthy(BundleState& state, const std::vector<BundleStateFile>& present, const std::vector<BundleStateFile>& active) {
        state.checkStart(present);
        state.beginStart(active);
        state.markHealthy();
    }

}

TEST_F(BundleStateTest, FirstStartPutsANewFileOnProbationAndWritesItDownBeforeMounting) {
    BundleState state;
    EXPECT_EQ(state.load(statePath()).kind, StateLoad::Kind::Missing);
    const BundleStateFile a = bundleFile("base", 100);
    const StartCheck check = state.checkStart({a});
    ASSERT_EQ(check.usable.size(), 1u);
    EXPECT_TRUE(check.disabled.empty());
    EXPECT_TRUE(check.failedInPreviousStart.empty());

    const StartBegin begin = state.beginStart({a});
    EXPECT_TRUE(begin.write.written()) << begin.write.message;
    ASSERT_EQ(begin.onProbation.size(), 1u);
    EXPECT_EQ(begin.onProbation[0], a.id);
    EXPECT_TRUE(state.inWindow());
    EXPECT_EQ(state.status(a.id), Probation::OnProbation);

    // on the disk before anything mounts: a crash from here on is seen by the next start
    const nlohmann::json saved = nlohmann::json::parse(stateText());
    ASSERT_TRUE(saved.contains("start"));
    EXPECT_EQ(saved["start"][0]["name"], "base");
    EXPECT_EQ(saved["start"][0]["stamp"], 100);
    EXPECT_EQ(saved["bundles"][0]["status"], "probation");
    EXPECT_EQ(saved["bundles"][0]["file"], "base-100.jbundle");
}

TEST_F(BundleStateTest, TenSecondsAfterTheStartSceneWithoutAnErrorMakeItHealthy) {
    BundleState state = run();
    const BundleStateFile a = bundleFile("base", 100);
    state.checkStart({a});
    state.beginStart({a});

    // the window runs from the start scene's load, not from the start
    EXPECT_TRUE(state.tick(50.0).healthy.empty());
    state.onStartSceneLoaded(51.0);
    EXPECT_TRUE(state.tick(51.0 + kHealthyWindowSeconds - 0.01).healthy.empty());
    EXPECT_TRUE(state.inWindow());
    const HealthReport report = state.tick(51.0 + kHealthyWindowSeconds);
    ASSERT_EQ(report.healthy.size(), 1u);
    EXPECT_TRUE(report.write.written()) << report.write.message;
    EXPECT_FALSE(state.inWindow());
    EXPECT_TRUE(state.tick(100.0).healthy.empty());

    BundleState next = run();
    EXPECT_EQ(next.status(a.id), Probation::Healthy);
    EXPECT_FALSE(nlohmann::json::parse(stateText()).contains("start"));
    next.checkStart({a});
    EXPECT_TRUE(next.beginStart({a}).onProbation.empty());
    EXPECT_FALSE(next.inWindow());
}

TEST_F(BundleStateTest, MarkHealthyEndsProbationAtOnce) {
    BundleState state = run();
    const BundleStateFile a = bundleFile("base", 100);
    state.checkStart({a});
    state.beginStart({a});
    EXPECT_EQ(state.markHealthy().healthy.size(), 1u);
    EXPECT_EQ(state.status(a.id), Probation::Healthy);
    // the start is decided: a later error does not count
    EXPECT_TRUE(state.onScriptError(1.0).counted.empty());
    EXPECT_TRUE(state.markHealthy().healthy.empty());
    EXPECT_EQ(run().status(a.id), Probation::Healthy);
}

TEST_F(BundleStateTest, AScriptErrorInTheWindowFailsTheStartOnce) {
    const BundleStateFile a = bundleFile("base", 100);
    {
        BundleState state = run();
        state.checkStart({a});
        state.beginStart({a});
        state.onStartSceneLoaded(1.0);
        const FailureReport failure = state.onScriptError(4.0);
        ASSERT_EQ(failure.counted.size(), 1u);
        EXPECT_TRUE(failure.disabled.empty());
        EXPECT_TRUE(failure.write.written()) << failure.write.message;
        EXPECT_EQ(state.find(a.id)->failedStarts, 1);
        // the window is closed: neither the clock nor a later call makes this start healthy
        EXPECT_TRUE(state.tick(30.0).healthy.empty());
        EXPECT_TRUE(state.markHealthy().healthy.empty());
        EXPECT_TRUE(state.onScriptError(5.0).counted.empty());
        // the game then crashes without a clean exit
    }
    BundleState next = run();
    const StartCheck check = next.checkStart({a});
    EXPECT_TRUE(check.failedInPreviousStart.empty());
    EXPECT_EQ(next.find(a.id)->failedStarts, 1);
    EXPECT_EQ(next.status(a.id), Probation::OnProbation);
}

TEST_F(BundleStateTest, AScriptErrorBeforeTheStartSceneLoadsCounts) {
    BundleState state = run();
    const BundleStateFile a = bundleFile("base", 100);
    state.checkStart({a});
    state.beginStart({a});
    EXPECT_EQ(state.onScriptError(0.5).counted.size(), 1u);
}

TEST_F(BundleStateTest, AScriptErrorAfterTheWindowElapsedDoesNotCount) {
    BundleState state = run();
    const BundleStateFile a = bundleFile("base", 100);
    state.checkStart({a});
    state.beginStart({a});
    state.onStartSceneLoaded(0.0);
    // no tick ran since the window elapsed
    EXPECT_TRUE(state.onScriptError(kHealthyWindowSeconds + 0.5).counted.empty());
    EXPECT_EQ(state.tick(kHealthyWindowSeconds + 0.5).healthy.size(), 1u);
    EXPECT_EQ(state.find(a.id)->failedStarts, 0);
}

TEST_F(BundleStateTest, ACrashBeforeHealthyCountsAtTheNextStart) {
    const BundleStateFile a = bundleFile("base", 100);
    {
        BundleState state = run();
        state.checkStart({a});
        state.beginStart({a});
        state.onStartSceneLoaded(1.0);
        state.tick(3.0);
        // killed here: no code runs
    }
    BundleState next = run();
    const StartCheck check = next.checkStart({a});
    ASSERT_EQ(check.failedInPreviousStart.size(), 1u);
    EXPECT_EQ(check.failedInPreviousStart[0], a.id);
    EXPECT_TRUE(check.disabledNow.empty());
    ASSERT_EQ(check.usable.size(), 1u);
    EXPECT_EQ(next.find(a.id)->failedStarts, 1);
    // the record of that start is gone with its verdict, also from the disk at the next write
    next.beginStart({a});
    EXPECT_EQ(nlohmann::json::parse(stateText())["bundles"][0]["failedStarts"], 1);
}

TEST_F(BundleStateTest, ACleanExitIsNotAFailure) {
    const BundleStateFile a = bundleFile("base", 100);
    {
        BundleState state = run();
        state.checkStart({a});
        state.beginStart({a});
        const StateChange exit = state.onCleanExit();
        EXPECT_TRUE(exit.changed);
        EXPECT_TRUE(exit.write.written()) << exit.write.message;
        EXPECT_FALSE(nlohmann::json::parse(stateText()).contains("start"));
    }
    BundleState next = run();
    EXPECT_TRUE(next.checkStart({a}).failedInPreviousStart.empty());
    EXPECT_EQ(next.find(a.id)->failedStarts, 0);
    // still on probation: the next start tries again
    EXPECT_EQ(next.beginStart({a}).onProbation.size(), 1u);
}

TEST_F(BundleStateTest, ASuspendIsNotAFailureAndAResumeWritesTheStartDownAgain) {
    const BundleStateFile a = bundleFile("base", 100);
    {
        BundleState state = run();
        state.checkStart({a});
        state.beginStart({a});
        EXPECT_TRUE(state.onSuspend().changed);
        // the platform kills the suspended game
    }
    {
        BundleState next = run();
        EXPECT_TRUE(next.checkStart({a}).failedInPreviousStart.empty());
        next.beginStart({a});
        next.onSuspend();
        EXPECT_TRUE(next.onResume().changed);
        EXPECT_TRUE(next.inWindow());
        // a crash after the resume
    }
    BundleState last = run();
    EXPECT_EQ(last.checkStart({a}).failedInPreviousStart.size(), 1u);
}

TEST_F(BundleStateTest, TwoFailedStartsDisableAFileAndThePreviousOneStaysUsable) {
    const BundleStateFile old = bundleFile("base", 100);
    const BundleStateFile fresh = bundleFile("base", 200);
    {
        BundleState state = run();
        startHealthy(state, {old}, {old});
    }
    for (int crash = 0; crash < kFailedStartsToDisable; crash++) {
        BundleState state = run();
        const StartCheck check = state.checkStart({old, fresh});
        ASSERT_EQ(check.usable.size(), 2u);
        const StartBegin begin = state.beginStart({fresh});
        ASSERT_EQ(begin.onProbation.size(), 1u);
        EXPECT_EQ(begin.onProbation[0], fresh.id);
    }
    BundleState state = run();
    const StartCheck check = state.checkStart({old, fresh});
    ASSERT_EQ(check.disabledNow.size(), 1u);
    EXPECT_EQ(check.disabledNow[0], fresh.id);
    ASSERT_EQ(check.disabled.size(), 1u);
    EXPECT_EQ(check.disabled[0].file, fresh.file);
    ASSERT_EQ(check.usable.size(), 1u);
    EXPECT_EQ(check.usable[0].file, old.file);
    EXPECT_EQ(state.status(fresh.id), Probation::Disabled);
    // the start with the previous file has nothing on probation
    EXPECT_TRUE(state.beginStart({old}).onProbation.empty());

    // it stays disabled at every later start
    BundleState later = run();
    EXPECT_EQ(later.checkStart({old, fresh}).disabled.size(), 1u);
    EXPECT_EQ(nlohmann::json::parse(stateText())["bundles"][1]["status"], "disabled");
}

TEST_F(BundleStateTest, ASecondScriptErrorDisablesInThatSession) {
    const BundleStateFile a = bundleFile("menu", 100);
    {
        BundleState state = run();
        state.checkStart({a});
        state.beginStart({a});
        state.onScriptError(1.0);
    }
    BundleState state = run();
    state.checkStart({a});
    state.beginStart({a});
    const FailureReport failure = state.onScriptError(1.0);
    ASSERT_EQ(failure.disabled.size(), 1u);
    EXPECT_EQ(failure.disabled[0], a.id);
    EXPECT_EQ(run().checkStart({a}).disabled.size(), 1u);
}

TEST_F(BundleStateTest, EnablePutsADisabledFileBackOnProbationWithNoFailedStart) {
    const BundleStateFile a = bundleFile("menu", 100);
    // the last of these starts finds it disabled and mounts nothing
    for (int start = 0; start <= kFailedStartsToDisable; start++) {
        BundleState state = run();
        state.beginStart(state.checkStart({a}).usable);
    }
    BundleState state = run();
    ASSERT_EQ(state.status(a.id), Probation::Disabled);
    EXPECT_FALSE(state.enable("other").changed);
    const StateChange enabled = state.enable("menu");
    EXPECT_TRUE(enabled.changed);
    EXPECT_TRUE(enabled.write.written()) << enabled.write.message;
    EXPECT_FALSE(state.enable("menu").changed);

    BundleState next = run();
    EXPECT_EQ(next.status(a.id), Probation::OnProbation);
    EXPECT_EQ(next.find(a.id)->failedStarts, 0);
    EXPECT_EQ(next.checkStart({a}).usable.size(), 1u);
    EXPECT_EQ(next.beginStart({a}).onProbation.size(), 1u);
}

TEST_F(BundleStateTest, AFailedStartCountsAgainstEveryBundleOnProbation) {
    const BundleStateFile healthy = bundleFile("base", 100);
    const BundleStateFile a = bundleFile("minigame-a", 300);
    const BundleStateFile b = bundleFile("minigame-b", 400);
    {
        BundleState state = run();
        startHealthy(state, {healthy}, {healthy});
    }
    {
        BundleState state = run();
        state.checkStart({healthy, a, b});
        EXPECT_EQ(state.beginStart({healthy, a, b}).onProbation.size(), 2u);
    }
    BundleState state = run();
    const StartCheck check = state.checkStart({healthy, a, b});
    ASSERT_EQ(check.failedInPreviousStart.size(), 2u);
    EXPECT_EQ(state.find(a.id)->failedStarts, 1);
    EXPECT_EQ(state.find(b.id)->failedStarts, 1);
    EXPECT_EQ(state.status(healthy.id), Probation::Healthy);
    EXPECT_EQ(state.find(healthy.id)->failedStarts, 0);

    // a script error in the window counts against both as well
    state.beginStart({healthy, a, b});
    const FailureReport failure = state.onScriptError(0.0);
    EXPECT_EQ(failure.counted.size(), 2u);
    EXPECT_EQ(failure.disabled.size(), 2u);
}

TEST_F(BundleStateTest, AFileMountedWhileTheGameRunsIsNotOnProbationInThatSession) {
    const BundleStateFile base = bundleFile("base", 100);
    const BundleStateFile mounted = bundleFile("minigame-n", 500);
    {
        BundleState state = run();
        startHealthy(state, {base}, {base});
    }
    {
        BundleState state = run();
        state.checkStart({base});
        EXPECT_TRUE(state.beginStart({base}).onProbation.empty());
        // Bundles.mount(minigame-n) runs here: nothing is recorded, then its scene crashes
    }
    BundleState state = run();
    const StartCheck check = state.checkStart({base, mounted});
    EXPECT_TRUE(check.failedInPreviousStart.empty());
    EXPECT_EQ(state.status(mounted.id), Probation::Unseen);
    // its probation is this start
    const StartBegin begin = state.beginStart({base, mounted});
    ASSERT_EQ(begin.onProbation.size(), 1u);
    EXPECT_EQ(begin.onProbation[0], mounted.id);
}

TEST_F(BundleStateTest, AHealthyFileReportsTheOlderFilesOfItsNameForDeletion) {
    const BundleStateFile v1 = bundleFile("base", 100);
    const BundleStateFile v2 = bundleFile("base", 200);
    const BundleStateFile v3 = bundleFile("base", 300);
    const BundleStateFile other = bundleFile("minigame-n", 50);
    {
        BundleState state = run();
        startHealthy(state, {v1, other}, {v1, other});
    }
    // v3 disabled, so v2 is the one this start uses
    for (int crash = 0; crash < kFailedStartsToDisable; crash++) {
        BundleState state = run();
        state.checkStart({v1, v3, other});
        state.beginStart({v3, other});
    }
    BundleState state = run();
    const StartCheck check = state.checkStart({v1, v2, v3, other});
    ASSERT_EQ(check.disabled.size(), 1u);
    state.beginStart({v2, other});
    // until v2 is healthy v1 stays, so the game can fall back to it
    state.onStartSceneLoaded(0.0);
    const HealthReport early = state.tick(1.0);
    EXPECT_TRUE(early.deletableFiles.empty());
    const HealthReport report = state.tick(kHealthyWindowSeconds);
    ASSERT_EQ(report.healthy.size(), 1u);
    EXPECT_EQ(report.healthy[0], v2.id);
    ASSERT_EQ(report.deletableFiles.size(), 1u);
    EXPECT_EQ(report.deletableFiles.front().file, v1.file);
    EXPECT_EQ(report.deletableFiles.front().id, v1.id);
}

TEST_F(BundleStateTest, ACorruptStateIsAnEmptyStateAndIsReported) {
    const BundleStateFile a = bundleFile("base", 100);
    const std::vector<std::string> damaged = {
        "{not json",
        "[1, 2]",
        "{\"schemaVersion\": 99, \"bundles\": []}",
        "{\"schemaVersion\": 1, \"bundles\": [{\"name\": 3, \"stamp\": 1, \"size\": 1}]}",
        "{\"schemaVersion\": 1, \"bundles\": [{\"name\": \"base\", \"stamp\": 100, \"size\": 1000, \"status\": \"weird\"}]}",
        "{\"schemaVersion\": 1, \"keys\": {\"base\": {\"stamp\": \"x\"}}}",
        std::string("\0\xff\xfe garbage", 11),
    };
    for (const std::string& bytes : damaged) {
        SCOPED_TRACE(bytes);
        dir.write(kStateFileName, bytes);
        BundleState state;
        const StateLoad load = state.load(statePath());
        EXPECT_EQ(load.kind, StateLoad::Kind::Corrupt);
        EXPECT_NE(load.message.find("starts afresh"), std::string::npos) << load.message;
        EXPECT_TRUE(state.records().empty());
        const StartCheck check = state.checkStart({a});
        EXPECT_EQ(check.usable.size(), 1u);
        EXPECT_TRUE(state.beginStart({a}).write.written());
        // replaced by a state the next run reads
        BundleState next;
        EXPECT_EQ(next.load(statePath()).kind, StateLoad::Kind::Loaded);
        EXPECT_EQ(next.status(a.id), Probation::OnProbation);
    }
}

TEST_F(BundleStateTest, TheFileRoundTripsAndKeepsKeysOfANewerPlayer) {
    dir.write(kStateFileName, R"({
        "schemaVersion": 1,
        "futureTopLevel": {"x": 1},
        "bundles": [
            {"name": "base", "stamp": 100, "size": 1000, "file": "base-100.jbundle", "status": "healthy",
             "failedStarts": 0, "futureRecordKey": "kept"},
            {"name": "minigame-n", "stamp": 7, "size": 9, "file": "n.jbundle", "status": "probation", "failedStarts": 1}
        ]
    })");
    BundleState state;
    ASSERT_EQ(state.load(statePath()).kind, StateLoad::Kind::Loaded);
    ASSERT_EQ(state.records().size(), 2u);
    EXPECT_EQ(state.status({"base", 100, 1000}), Probation::Healthy);
    EXPECT_EQ(state.find({"minigame-n", 7, 9})->failedStarts, 1);
    // another size is another file
    EXPECT_EQ(state.status({"base", 100, 999}), Probation::Unseen);

    const BundleStateFile base = {{"base", 100, 1000}, "base-100.jbundle"};
    const BundleStateFile n = {{"minigame-n", 7, 9}, "n.jbundle"};
    state.checkStart({base, n});
    state.beginStart({base, n});
    const nlohmann::json saved = nlohmann::json::parse(stateText());
    EXPECT_EQ(saved["futureTopLevel"]["x"], 1);
    EXPECT_EQ(saved["bundles"][0]["futureRecordKey"], "kept");
    EXPECT_EQ(saved["schemaVersion"], BundleState::SCHEMA_VERSION);

    BundleState next;
    ASSERT_EQ(next.load(statePath()).kind, StateLoad::Kind::Loaded);
    EXPECT_EQ(next.toJson(), state.toJson());
}

TEST_F(BundleStateTest, AFileThatIsGoneLosesItsRecord) {
    const BundleStateFile a = bundleFile("base", 100);
    const BundleStateFile b = bundleFile("minigame-n", 100);
    {
        BundleState state = run();
        startHealthy(state, {a, b}, {a, b});
    }
    BundleState state = run();
    state.checkStart({a});
    state.beginStart({a});
    EXPECT_EQ(run().records().size(), 1u);
    EXPECT_EQ(run().status(b.id), Probation::Unseen);
}

TEST_F(BundleStateTest, NothingIsWrittenWithoutAChange) {
    {
        BundleState state = run();
        state.checkStart({});
        EXPECT_TRUE(state.beginStart({}).onProbation.empty());
        EXPECT_FALSE(state.onCleanExit().changed);
        EXPECT_FALSE(state.forgetKey("base").changed);
        EXPECT_TRUE(state.markHealthy().healthy.empty());
        EXPECT_TRUE(state.onScriptError(0.0).counted.empty());
    }
    EXPECT_FALSE(dir.exists(kStateFileName));

    const BundleStateFile a = bundleFile("base", 100);
    {
        BundleState state = run();
        startHealthy(state, {a}, {a});
    }
    const std::string before = stateText();
    // a start with only healthy files: nothing to write down
    io::setAtomicFileFaultInjector([](std::string_view, const fs::path&) {
        return std::make_error_code(std::errc::io_error);
    });
    BundleState state = run();
    state.checkStart({a});
    const StartBegin begin = state.beginStart({a});
    EXPECT_EQ(begin.write.error, io::WriteError::None);
    EXPECT_EQ(begin.write.attempts, 0);
    EXPECT_FALSE(state.onCleanExit().changed);
    io::setAtomicFileFaultInjector(nullptr);
    EXPECT_EQ(stateText(), before);
}

TEST_F(BundleStateTest, AFailedWriteIsReportedAndTriedAgainAtTheNextChange) {
    const BundleStateFile a = bundleFile("base", 100);
    BundleState state = run();
    state.checkStart({a});
    io::setAtomicFileFaultInjector([](std::string_view step, const fs::path&) {
        return step == "open" ? std::make_error_code(std::errc::no_space_on_device) : std::error_code();
    });
    const StartBegin begin = state.beginStart({a});
    EXPECT_FALSE(begin.write.ok());
    EXPECT_FALSE(dir.exists(kStateFileName));
    io::setAtomicFileFaultInjector(nullptr);
    EXPECT_TRUE(state.onSuspend().write.written());
    EXPECT_EQ(run().status(a.id), Probation::OnProbation);
}

TEST_F(BundleStateTest, ARememberedKeyIsKeptSealedAndNeverAsPlainBytes) {
    const std::string key = "K3y-0f-minigame-n:0123456789abcdef0123456789abcdef";
    {
        BundleState state = run();
        const StateChange remembered = state.rememberKey("minigame-n", 500, key, sealXor);
        EXPECT_TRUE(remembered.changed);
        EXPECT_TRUE(remembered.write.written()) << remembered.write.message;
    }
    const std::string bytes = stateText();
    EXPECT_EQ(bytes.find(key), std::string::npos);
    EXPECT_EQ(bytes.find("0123456789abcdef"), std::string::npos);
    EXPECT_EQ(bytes.find(Base64::encode(reinterpret_cast<const unsigned char*>(key.data()), key.size())), std::string::npos);

    BundleState next = run();
    EXPECT_EQ(next.rememberedKeyStamp("minigame-n"), 500);
    const std::optional<RememberedKey> back = next.rememberedKey("minigame-n", unsealXor);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->key, key);
    EXPECT_EQ(back->stamp, 500);
    EXPECT_FALSE(next.rememberedKey("other", unsealXor).has_value());
    // a content key that does not open it
    EXPECT_FALSE(next.rememberedKey("minigame-n", [](std::string_view, std::string&) { return false; }).has_value());
    // a key survives the starts that forget the records of files
    next.checkStart({});
    next.beginStart({});
    EXPECT_EQ(run().rememberedKeyStamp("minigame-n"), 500);

    // a newer build with another key: the caller drops the stale one
    EXPECT_TRUE(next.forgetKey("minigame-n").changed);
    EXPECT_FALSE(run().rememberedKeyStamp("minigame-n").has_value());
    EXPECT_FALSE(nlohmann::json::parse(stateText()).contains("keys"));
}

TEST_F(BundleStateTest, AKeyThatCannotBeSealedIsNotKept) {
    BundleState state = run();
    EXPECT_FALSE(state.rememberKey("minigame-n", 1, "secret-bytes", [](std::string_view, std::string&) { return false; }).changed);
    EXPECT_FALSE(state.rememberKey("minigame-n", 1, "secret-bytes", SealBytes()).changed);
    EXPECT_FALSE(state.rememberedKeyStamp("minigame-n").has_value());
    EXPECT_FALSE(dir.exists(kStateFileName));
}

}
