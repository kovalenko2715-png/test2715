// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "spritenormals/SpriteNormalsSession.h"

namespace jasperengine::editor::spritenormals {

    // The shutdown barrier, without cancelling work or suppressing its callbacks.
    struct SpriteNormalsRunTestAccess {
        static void drain() {
            const auto shared = SpriteNormalsRun::registry();
            std::unique_lock<std::mutex> lock(shared->mutex);
            shared->done.wait(lock, [&shared]() { return shared->active == 0; });
        }
    };
}
