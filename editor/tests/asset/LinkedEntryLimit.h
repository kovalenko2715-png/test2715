// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <utility>

namespace jasperengine::editor::test {

    // open() walks the linked folders on the caller before parallel indexing begins.
    struct LinkedEntryLimit {
        static inline thread_local std::size_t active = 0;
        explicit LinkedEntryLimit(std::size_t limit) : previous(std::exchange(active, limit)) {}
        ~LinkedEntryLimit() { active = previous; }

    private:
        std::size_t previous;
    };

}
