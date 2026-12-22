// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace jasperengine::editor {

    // With JASPER_TEST_JOB_HOLD set, a test can hold a running job at a known step until
    // it removes the project-relative file. Unset, no filesystem access is needed.
    inline bool testJobHeld(const std::filesystem::path& projectRoot) {
        static const char* const file = std::getenv("JASPER_TEST_JOB_HOLD");
        if (!file || !*file || projectRoot.empty()) return false;
        std::error_code ec;
        return std::filesystem::exists(projectRoot / file, ec);
    }

}
