// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Load timing (docs/specs/profiler-attribution.md AC11, AC12): the asset reads of Data::open, late
// only in gameplay outside a load the game asked for, repeats counted, nothing while off; and the
// timing of a scene load and of the startup, phase by phase, to its first frame and until it
// settled, the last eight kept. The loads run on a fake clock.

#include "io/Data.h"
#include "jobs/JobSystem.h"
#include "profiler/LoadTiming.h"
#include "profiler/Profile.h"
#include "support/ManualClock.h"

#include "TempDir.h"

#include <gtest/gtest.h>

#include <fstream>
#include <string>

namespace LoadTimingTest_cpp {

using namespace jasperengine;

namespace {

    class LoadTiming : public ::testing::Test {
    protected:
        uint64_t clockNs = 1000000000ull;

        void SetUp() override{
            profiler::setEnabled(false);
            loadtiming::resetForTest();
            loadtiming::setGameplay(false);
        }
        void TearDown() override{
            loadtiming::setClockForTest(nullptr);
            loadtiming::resetForTest();
#if defined(JASPERENGINE_EDITOR)
            loadtiming::setGameplay(false);
#else
            loadtiming::setGameplay(true);
#endif
        }
        void useFakeClock(){
            loadtiming::setClockForTest([this](){ return clockNs; });
        }
        void advanceMs(double ms){
            clockNs += (uint64_t)(ms * 1.0e6);
        }
        static std::string writeFile(const jasperengine::test::TempDir& dir, const std::string& name, const std::string& content){
            const std::string path = (dir.path() / name).string();
            std::ofstream(path, std::ios::binary) << content;
            return path;
        }
        static std::vector<loadtiming::AssetRead> readsOf(const std::string& path){
            std::vector<loadtiming::AssetRead> out;
            for (const loadtiming::AssetRead& read : loadtiming::reads()){
                if (read.path == path)
                    out.push_back(read);
            }
            return out;
        }
    };

}

TEST_F(LoadTiming, DataOpenIsRecordedOnce){
    jasperengine::test::TempDir dir;
    const std::string path = writeFile(dir, "texture.bin", "0123456789");
    // off: nothing
    {
        Data data;
        ASSERT_EQ(data.open(path.c_str()), 0u);
    }
    EXPECT_TRUE(readsOf(path).empty());

    loadtiming::leaseRecording(30.0);
    {
        Data data;
        ASSERT_EQ(data.open(path.c_str()), 0u);
    }
    std::vector<loadtiming::AssetRead> reads = readsOf(path);
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_FALSE(reads[0].async);
    EXPECT_EQ(reads[0].bytes, 10u);
    // on the main thread the whole read blocks it
    EXPECT_EQ(reads[0].blockedMainMs, jobs::isMainThread() ? reads[0].ms : 0.0);
    EXPECT_FALSE(reads[0].thread.empty());

    // inside the asset I/O service's read: not again
    {
        const loadtiming::SuppressScope inService;
        Data data;
        ASSERT_EQ(data.open(path.c_str()), 0u);
    }
    EXPECT_EQ(readsOf(path).size(), 1u);
    // again: its repeat counts
    {
        Data data;
        ASSERT_EQ(data.open(path.c_str()), 0u);
    }
    reads = readsOf(path);
    ASSERT_EQ(reads.size(), 2u);
    EXPECT_EQ(reads[1].repeat, 2u);
}

TEST_F(LoadTiming, LateOnlyInGameplayOutsideRequestedLoads){
    // the editor outside Play: never late
    EXPECT_FALSE(loadtiming::currentContext().late);
    loadtiming::setGameplay(true);
    EXPECT_TRUE(loadtiming::currentContext().late);
    // a scene load the game asked for
    loadtiming::setSceneLoadActive(true);
    EXPECT_FALSE(loadtiming::currentContext().late);
    loadtiming::setSceneLoadActive(false);
    // addChildScene, a preload, a hot reload
    {
        const loadtiming::ContextScope requested;
        EXPECT_FALSE(loadtiming::currentContext().late);
    }
    EXPECT_TRUE(loadtiming::currentContext().late);
    // a timed load before its first frame: its reads are its own
    const uint32_t id = loadtiming::beginLoad(loadtiming::Kind::Scene, "Level");
    EXPECT_FALSE(loadtiming::currentContext().late);
    EXPECT_EQ(loadtiming::currentContext().loadId, id);
    loadtiming::markLoaded();
    loadtiming::onFrameCommitted(true, false, loadtiming::PendingWork{1, 0, 0, 0});
    loadtiming::onFramePresented();
    // after it, while its uploads settle, gameplay reads are late again
    EXPECT_TRUE(loadtiming::currentContext().late);
    EXPECT_EQ(loadtiming::currentContext().loadId, id);

    // the context goes with the read
    loadtiming::noteRead("late.png", 64, loadtiming::nowNs(), 3.0, 3.0, false, loadtiming::currentContext());
    const std::vector<loadtiming::AssetRead> reads = readsOf("late.png");
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_TRUE(reads[0].late);
    EXPECT_EQ(reads[0].loadId, id);
}

TEST_F(LoadTiming, SceneLoadPhasesAndFirstFrame){
    useFakeClock();
    const uint32_t id = loadtiming::beginLoad(loadtiming::Kind::Scene, "Level");
    advanceMs(1); loadtiming::phase("Unload");
    advanceMs(2); loadtiming::phase("Build Scenes");
    advanceMs(3); loadtiming::phase("Load Assets", false);
    advanceMs(1);
    loadtiming::noteRead("level.glb", 4096, loadtiming::nowNs(), 2.0, 0.5, true, loadtiming::currentContext());
    advanceMs(3); loadtiming::markLoaded();
    EXPECT_TRUE(loadtiming::isLoadOpen());
    advanceMs(5); loadtiming::onFrameCommitted(true, false, loadtiming::PendingWork{2, 1, 0, 0});
    loadtiming::onFramePresented();
    loadtiming::LoadRecord record;
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_FALSE(record.finished);
    EXPECT_DOUBLE_EQ(record.totalMs, 10.0);
    EXPECT_DOUBLE_EQ(record.firstFrameMs, 15.0);
    EXPECT_EQ(record.pendingAtFirstFrame.uploads, 2u);
    EXPECT_EQ(record.pendingAtFirstFrame.shaders, 1u);
    // the last finished load is this one from its first frame on (Profiler.lastLoadTiming)
    ASSERT_TRUE(loadtiming::lastLoad(record));
    EXPECT_EQ(record.id, id);

    advanceMs(6); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_TRUE(record.finished);
    EXPECT_DOUBLE_EQ(record.settledMs, 21.0);
    EXPECT_FALSE(loadtiming::isLoadOpen());
    ASSERT_EQ(record.phases.size(), 4u);
    const char* const names[] = {"Unload", "Build Scenes", "Load Assets", "First Frame"};
    const double starts[] = {1.0, 3.0, 6.0, 10.0};
    const double lengths[] = {2.0, 3.0, 4.0, 5.0};
    for (size_t i = 0; i < 4; i++){
        EXPECT_EQ(record.phases[i].name, names[i]);
        EXPECT_DOUBLE_EQ(record.phases[i].startMs, starts[i]);
        EXPECT_DOUBLE_EQ(record.phases[i].ms, lengths[i]);
    }
    EXPECT_FALSE(record.phases[2].mainThread);
    // the main thread: Unload and Build Scenes, and its blocked read during Load Assets
    EXPECT_DOUBLE_EQ(record.mainStallMs, 5.5);
    ASSERT_EQ(record.assets.size(), 1u);
    EXPECT_EQ(record.assets[0].path, "level.glb");
    EXPECT_DOUBLE_EQ(record.assets[0].mainMs, 0.5);
    EXPECT_DOUBLE_EQ(record.assets[0].backgroundMs, 1.5);
    EXPECT_EQ(record.assets[0].bytes, 4096u);
}

TEST_F(LoadTiming, StartupNestsTheFirstScene){
    useFakeClock();
    const uint32_t startup = loadtiming::beginLoad(loadtiming::Kind::Startup, std::string());
    loadtiming::phase("Engine Init");
    advanceMs(4); loadtiming::phase("Project Init");
    advanceMs(1);
    EXPECT_EQ(loadtiming::beginLoad(loadtiming::Kind::Scene, "Title"), startup);
    loadtiming::phase("Unload");
    advanceMs(1); loadtiming::phase("Build Scenes");
    {
        advanceMs(1);
        const loadtiming::PhaseScope setup("Renderer Setup");
        advanceMs(2);
    }
    advanceMs(1); loadtiming::markLoaded();
    advanceMs(1); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());
    loadtiming::onFramePresented();
    loadtiming::LoadRecord record;
    ASSERT_TRUE(loadtiming::lastLoad(record));
    EXPECT_EQ(record.id, startup);
    EXPECT_EQ(record.kind, loadtiming::Kind::Startup);
    EXPECT_EQ(record.scene, "Title");
    EXPECT_TRUE(record.finished);
    EXPECT_DOUBLE_EQ(record.firstFrameMs, 11.0);
    EXPECT_DOUBLE_EQ(record.settledMs, 11.0);
    std::vector<std::string> names;
    for (const loadtiming::Phase& phase : record.phases)
        names.push_back(phase.name);
    const std::vector<std::string> expected = {"Engine Init", "Project Init", "Unload", "Build Scenes", "Renderer Setup", "Build Scenes", "First Frame"};
    EXPECT_EQ(names, expected);
}

TEST_F(LoadTiming, KeepsTheLastEight){
    useFakeClock();
    uint32_t last = 0;
    for (int i = 0; i < 10; i++){
        last = loadtiming::beginLoad(loadtiming::Kind::Scene, "Level " + std::to_string(i));
        advanceMs(1); loadtiming::markLoaded();
        advanceMs(1); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());
        loadtiming::onFramePresented();
    }
    const std::vector<loadtiming::LoadRecord> loads = loadtiming::loads();
    ASSERT_EQ(loads.size(), 8u);
    EXPECT_EQ(loads.back().id, last);
    EXPECT_EQ(loads.front().scene, "Level 2");
}

TEST_F(LoadTiming, SettledAfterUploads){
    useFakeClock();
    const uint32_t id = loadtiming::beginLoad(loadtiming::Kind::Scene, "Heavy");
    advanceMs(5); loadtiming::markLoaded();
    advanceMs(5); loadtiming::onFrameCommitted(true, false, loadtiming::PendingWork{0, 0, 3, 7});
    loadtiming::onFramePresented();
    loadtiming::LoadRecord record;
    advanceMs(20); loadtiming::onFrameCommitted(true, false, loadtiming::PendingWork());
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_FALSE(record.finished);
    // uploads that never settle: the load ends unsettled after 10 s
    advanceMs(10001); loadtiming::onFrameCommitted(true, false, loadtiming::PendingWork());
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_TRUE(record.finished);
    EXPECT_LT(record.settledMs, 0.0);
    EXPECT_EQ(record.pendingAtFirstFrame.textures, 7u);
}


// review blocker 1: a load Stop cut short ends there, recording goes off, and the next start is timed
// from its own request
TEST_F(LoadTiming, StopDuringLoadEndsItAndTheNextStartIsFresh){
    useFakeClock();
    const uint32_t first = loadtiming::beginLoad(loadtiming::Kind::Startup, "Level");
    loadtiming::phase("Play Start");
    advanceMs(5); loadtiming::phase("Load Assets", false);
    EXPECT_TRUE(loadtiming::isRecording());
    advanceMs(5);
    loadtiming::abandonLoad();
    EXPECT_FALSE(loadtiming::isLoadOpen());
    EXPECT_FALSE(loadtiming::isRecording()) << "the Edit mode records nothing";
    loadtiming::LoadRecord record;
    ASSERT_TRUE(loadtiming::findLoad(first, record));
    EXPECT_TRUE(record.abandoned);
    EXPECT_FALSE(loadtiming::lastLoad(record)) << "a cut-short load is not the last load";

    advanceMs(60000);   // a minute in Edit mode
    const uint32_t second = loadtiming::beginLoad(loadtiming::Kind::Startup, "Level");
    EXPECT_NE(second, first);
    loadtiming::phase("Play Start");
    advanceMs(2); loadtiming::markLoaded();
    advanceMs(1); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());
    advanceMs(1); loadtiming::onFramePresented();
    ASSERT_TRUE(loadtiming::lastLoad(record));
    EXPECT_EQ(record.id, second);
    EXPECT_DOUBLE_EQ(record.firstFrameMs, 4.0);
    EXPECT_DOUBLE_EQ(record.phases.front().startMs, 0.0);
}

// review blocker 2: a frame that drew nothing is never the first frame; the first frame is the present
// of a drawn one, and a load whose game is never presented ends not presented with its first simulated
// frame
TEST_F(LoadTiming, FirstFrameIsThePresentOfADrawnFrame){
    useFakeClock();
    const uint32_t id = loadtiming::beginLoad(loadtiming::Kind::Scene, "Level");
    advanceMs(10); loadtiming::markLoaded();
    advanceMs(2); loadtiming::onFrameCommitted(false, false, loadtiming::PendingWork());   // hidden
    advanceMs(3); loadtiming::onFramePresented();      // nothing drawn: no first frame
    loadtiming::LoadRecord record;
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_LT(record.firstFrameMs, 0.0);
    EXPECT_DOUBLE_EQ(record.firstSimulatedMs, 12.0);
    advanceMs(5); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());     // shown again
    EXPECT_FALSE(loadtiming::findLoad(id, record) && record.firstFrameMs >= 0.0) << "submitted, not yet presented";
    advanceMs(4); loadtiming::onFramePresented();
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_DOUBLE_EQ(record.firstFrameMs, 24.0);
    EXPECT_FALSE(record.notPresented);
    EXPECT_TRUE(record.finished);
}

TEST_F(LoadTiming, NeverPresentedEndsNotPresented){
    useFakeClock();
    const uint32_t id = loadtiming::beginLoad(loadtiming::Kind::Scene, "Hidden");
    advanceMs(10); loadtiming::markLoaded();
    for (int i = 0; i < 3; i++){
        advanceMs(16); loadtiming::onFrameCommitted(false, false, loadtiming::PendingWork());
        loadtiming::onFramePresented();
    }
    advanceMs(10001); loadtiming::onFrameCommitted(false, false, loadtiming::PendingWork());
    loadtiming::LoadRecord record;
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_TRUE(record.finished);
    EXPECT_TRUE(record.notPresented);
    EXPECT_LT(record.firstFrameMs, 0.0);
    EXPECT_DOUBLE_EQ(record.firstSimulatedMs, 26.0);
    EXPECT_FALSE(loadtiming::isRecording());
}

// review finding 10: in the editor only the Game view's frame is the game's
TEST_F(LoadTiming, EditorCountsOnlyTheGameViewFrame){
    useFakeClock();
    loadtiming::setGameFrameScopedForTest(true);
    const uint32_t id = loadtiming::beginLoad(loadtiming::Kind::Scene, "Level");
    advanceMs(10); loadtiming::markLoaded();
    advanceMs(1); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());     // a Scene view's draw
    loadtiming::onFramePresented();
    loadtiming::LoadRecord record;
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_LT(record.firstFrameMs, 0.0);
    {
        const loadtiming::GameFrameScope gameFrame;
        advanceMs(2); loadtiming::onFrameCommitted(true, true, loadtiming::PendingWork());
    }
    advanceMs(1); loadtiming::onFramePresented();
    ASSERT_TRUE(loadtiming::findLoad(id, record));
    EXPECT_DOUBLE_EQ(record.firstFrameMs, 14.0);
}

}
