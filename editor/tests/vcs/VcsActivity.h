// SPDX-License-Identifier: MIT

#pragma once

#include "jobs/Primitives.h"

#include <functional>

namespace jasperengine::editor::test {

    // The test main thread pumps one service at a time. Another service can wake it too.
    inline jobs::Event vcsPosted;

    // Installed by a poll callback on its own thread. False means wait for stop().
    inline thread_local std::function<bool()> vcsTick;

}
