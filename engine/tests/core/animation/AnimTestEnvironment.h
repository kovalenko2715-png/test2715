// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The asset root of the animation clip tests (jasperengine-core-tests, engine/tests/core/animation):
// while one of them runs, the test System's asset-relative paths resolve under a fresh temporary
// asset directory (AnimTestEnvironment.cpp sets it around each test of this folder), so tests can
// write .anim files and load them through both the asset-relative and the absolute form.

#ifndef ANIM_TEST_ENVIRONMENT_H
#define ANIM_TEST_ENVIRONMENT_H

#include "support/JobsTestUtil.h"

#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace jasperengine { class AnimationClip; }

namespace animtest {

    // the asset root (absolute, generic separators, no trailing '/')
    const std::string& assetDir();
    // writes `text` to assetDir()/relativePath (directories created); returns the absolute path
    std::string writeAsset(const std::string& relativePath, const std::string& text);
    // the warnings logged (Log::warn) since the test began or the last call, oldest first
    std::vector<std::string> takeWarnings();

    // A clip load and the marker behind it share the one Background slot.
    class AsyncClipLoads {
    public:
        AsyncClipLoads();
        ~AsyncClipLoads();
        testsupport::SingleBackgroundSlot background;
        std::shared_ptr<const jasperengine::AnimationClip> load(const std::string& path, std::string* error = nullptr);
    private:
        bool wasAsync;
    };

    // Another model loading from a pooled glTF holds this lock throughout its build.
    class PooledLockHolder {
    public:
        PooledLockHolder();
        ~PooledLockHolder();
    private:
        jasperengine::jobs::Event locked, release;
        std::thread loader;
    };

}

#endif
