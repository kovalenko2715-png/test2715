// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PhysicsJobsWait.h"

#include "subsystem/PhysicsSystem.h"

void jasperengine::test::PhysicsJobsWait::OnTestEnd(const ::testing::TestInfo&){
    // (OnTestEnd runs before googletest stops counting results as this test's)
    if (!PhysicsSystem::waitForPhysicsJobs(kTimeoutSeconds))
        ADD_FAILURE() << "the physics jobs this test's worlds queued did not end within " << kTimeoutSeconds
                      << " s: a world still steps, or the job system's workers are held";
}
