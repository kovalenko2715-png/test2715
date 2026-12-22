// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>

namespace jasperengine::editor::test {

    inline std::atomic<int> cachedLuaRuns{0};

}
