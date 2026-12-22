// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AnimTestEnvironment.h"

#include <gtest/gtest.h>

#include "Engine.h"
#include "System.h"
#include "TempDir.h"
#include "TestSystem.h"
#include "pool/AnimationClipPool.h"
#include "pool/AnimationClipPoolTesting.h"
#include "subsystem/MeshSystem.h"

#include <filesystem>
#include <mutex>

using namespace jasperengine;

namespace {

    const test::TempDir& animationFiles(){
        static const test::TempDir files;
        return files;
    }

    // where takeWarnings reads from in the test System's log
    size_t warningsFrom = 0;

    bool isAnimationTest(const ::testing::TestInfo& info){
        const std::string file = std::filesystem::path(info.file()).generic_string();
        return file.find("/tests/core/animation/") != std::string::npos;
    }

    // the tests of this folder run on their own asset root; the rest of the binary keeps the
    // test System's (TestPaths::assetDir)
    class AnimationAssetRoot : public ::testing::EmptyTestEventListener {
    public:
        void OnTestStart(const ::testing::TestInfo& info) override {
            if (!isAnimationTest(info)) return;
            test::TestSystem::get().setAssetPath(animtest::assetDir());
            warningsFrom = test::TestSystem::get().getLogSequence();
        }
        void OnTestEnd(const ::testing::TestInfo& info) override {
            if (isAnimationTest(info)) test::TestSystem::get().setAssetPath("");
        }
    };

    // gtest owns the listener; appended when this file is loaded
    const bool listenerInstalled = [](){
        ::testing::UnitTest::GetInstance()->listeners().Append(new AnimationAssetRoot());
        return true;
    }();

}

const std::string& animtest::assetDir(){
    static const std::string dir = animationFiles().str();
    return dir;
}

std::string animtest::writeAsset(const std::string& relativePath, const std::string& text){
    return animationFiles().write(relativePath, text).lexically_normal().generic_string();
}

std::vector<std::string> animtest::takeWarnings(){
    std::vector<std::string> out;
    for (const test::TestSystem::LogEntry& entry : test::TestSystem::get().getLogsSince(warningsFrom)){
        if (entry.type == D_LOG_WARN) out.push_back(entry.message);
    }
    warningsFrom = test::TestSystem::get().getLogSequence();
    return out;
}

animtest::AsyncClipLoads::AsyncClipLoads(): wasAsync(Engine::isAsyncLoading()){
    Engine::setAsyncLoading(true);
}

animtest::AsyncClipLoads::~AsyncClipLoads(){
    Engine::setAsyncLoading(wasAsync);
    setAnimationClipPoolTestHooks(AnimationClipPoolTestHooks());
}

std::shared_ptr<const AnimationClip> animtest::AsyncClipLoads::load(const std::string& path, std::string* error){
    bool loading = false;
    auto clip = AnimationClipPool::pollOrLoad(path, loading, error);
    background.drain();
    if (loading) clip = AnimationClipPool::pollOrLoad(path, loading, error);
    EXPECT_FALSE(loading) << path << " still building";
    return clip;
}

animtest::PooledLockHolder::PooledLockHolder(): loader([this](){
    std::lock_guard<std::recursive_mutex> lock(MeshSystem::getPooledGLTFMutex());
    locked.set();
    EXPECT_TRUE(release.waitFor(10000.0)) << "the lookup waited on another load's glTF lock";
}){
    locked.wait();
}

animtest::PooledLockHolder::~PooledLockHolder(){
    release.set();
    loader.join();
}
