// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPER_TEST_PHYSICS_JOBS_WAIT_H
#define JASPER_TEST_PHYSICS_JOBS_WAIT_H

#include <gtest/gtest.h>

namespace jasperengine::test {

    // Each test ends with the Jolt job envelopes its worlds' steps left queued on the shared job
    // system (PhysicsSystem::waitForPhysicsJobs: nothing to wait for before a world made it), so
    // the next test does not start behind them; one still queued after kTimeoutSeconds fails the
    // test that left it. TestMain installs it in every test binary.
    class PhysicsJobsWait : public ::testing::EmptyTestEventListener {
    public:
        static constexpr double kTimeoutSeconds = 10.0;
        void OnTestEnd(const ::testing::TestInfo&) override;
    };

}

#endif
