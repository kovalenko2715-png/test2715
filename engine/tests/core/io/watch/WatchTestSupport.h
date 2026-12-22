// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// Shared helpers of the file watch tests: a temp folder per test, file writes, backend budgets.

#pragma once

#include "JobsTestUtil.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

namespace jasperengine::test {

    // std::filesystem::temp_directory_path()/je-watch-<random>, removed in teardown (S05 §7)
    class WatchTempDir {
    public:
        WatchTempDir() {
            std::random_device device;
            std::mt19937_64 random(device() ^ static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
            path = (std::filesystem::temp_directory_path() / ("je-watch-" + std::to_string(random()))).lexically_normal();
            std::filesystem::create_directories(path);
            // the folder as the OS names it (macOS: /private/var/...)
            std::error_code ec;
            const std::filesystem::path canonical = std::filesystem::canonical(path, ec);
            if (!ec) path = canonical;
        }
        ~WatchTempDir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
        WatchTempDir(const WatchTempDir&) = delete;
        WatchTempDir& operator=(const WatchTempDir&) = delete;

        std::filesystem::path path;
    };

    inline void writeText(const std::filesystem::path& path, const std::string& text) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    // A time limit under a sanitizer, which slows the watcher and the test 5-50x (S06's
    // testsupport::timeScale)
    inline std::chrono::milliseconds timeLimit(std::chrono::milliseconds limit) {
        return std::chrono::milliseconds(static_cast<int64_t>(static_cast<double>(limit.count()) * testsupport::timeScale()));
    }
    inline double timeLimit(double milliseconds) {
        return milliseconds * testsupport::timeScale();
    }

}
