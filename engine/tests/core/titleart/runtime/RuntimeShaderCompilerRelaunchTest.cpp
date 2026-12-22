// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A new engine run in one process (a recreated Android activity: the job system shuts down and a
// new one starts) still compiles shader variants. The compile queue was bound to the job system
// of the first run: a push to it after the relaunch was cancelled, so a variant first asked for
// then stayed Loading for ever. Title Art's programs are asked for frame after frame, so a title
// waited for its shaders on Android for good (S81's render gate, Deviation 37).

#include "GpuEnvironment.h"
#include "JobsTestUtil.h"

#include "io/AssetIOService.h"
#include "jobs/JobSystem.h"
#include "pool/ShaderPool.h"
#include "shader/RuntimeShaderCompiler.h"

#include <filesystem>

namespace RuntimeShaderCompilerRelaunchTest_cpp {

using namespace jasperengine;

namespace {

    // Stop the asset readers with the pool and start them on its replacement. They keep the
    // system passed at start(), so leaving them on a retired pool cancels every later read.
    void restartCompilerJobs(const jobs::Config& config){
        RuntimeShaderCompiler::shutdown();
        AssetIOService::instance().stop();
        jobs::shutdown();
        jobs::initialize(config);
        AssetIOService::instance().start();
    }

    ResourceLoadState runtimeShaderCompilerRelaunchSettle(ShaderKey key){
        jobs::Config config;
        config.workers = 1;
        restartCompilerJobs(config);
        std::error_code ec;
        std::filesystem::remove_all(RuntimeShaderCompiler::getCacheDirectory(), ec);
        EXPECT_FALSE(ec) << ec.message();
        RuntimeShaderCompiler::beginFrame();
        const auto first = RuntimeShaderCompiler::request(key).state;
        if (jobs::system().isSingleThreaded()) return first;
        EXPECT_EQ(first, ResourceLoadState::Loading);
        // The only worker takes the compiler's Heavy job before this marker. An incorrectly
        // retired compiler queue leaves the variant Loading even after the marker runs.
        testsupport::SingleBackgroundSlot{}.drain(jobs::GateClass::Heavy);
        RuntimeShaderCompiler::beginFrame();
        return RuntimeShaderCompiler::request(key).state;
    }

}

TEST(RuntimeShaderCompilerRelaunchGpu, AVariantFirstAskedAfterAnEngineRelaunchCompiles) {
    JASPER_REQUIRE_GPU();
    if (!RuntimeShaderCompiler::isSupported()) GTEST_SKIP() << "this build has no runtime compiler";
    const bool enabled = RuntimeShaderCompiler::isEnabled(), async = RuntimeShaderCompiler::isAsync();
    RuntimeShaderCompiler::setEnabled(true);
    RuntimeShaderCompiler::setAsync(true);
    const ShaderKey key = ShaderPool::getShaderKey(ShaderType::TITLE_ART, 36);
    EXPECT_EQ(runtimeShaderCompilerRelaunchSettle(key), ResourceLoadState::Finished) << "the first engine run compiles it";
    EXPECT_EQ(runtimeShaderCompilerRelaunchSettle(key), ResourceLoadState::Finished) << "the relaunched engine compiles it too";
    restartCompilerJobs(jobs::Config{});
    RuntimeShaderCompiler::setEnabled(enabled);
    RuntimeShaderCompiler::setAsync(async);
}

}  // namespace RuntimeShaderCompilerRelaunchTest_cpp
