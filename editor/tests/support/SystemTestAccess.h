// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor tests' one definition of System's test seam: a unity build merges the sources that
// would each define it

#include "System.h"
#include "TestSystem.h"

#include <mutex>

namespace jasperengine {
    // TEST-ONLY seam (System.h befriends it): detach / restore the instance, under the lock the
    // log thread reads it with (TestSystem::platformLog)
    struct SystemTestAccess {
        static System* swap(System* system) {
            std::lock_guard<std::mutex> lock(test::TestSystem::instanceMutex());
            System* previous = System::systemInstance;
            System::systemInstance = system;
            return previous;
        }
    };
}
