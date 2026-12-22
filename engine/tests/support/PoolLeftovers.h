// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPER_TEST_POOL_LEFTOVERS_H
#define JASPER_TEST_POOL_LEFTOVERS_H

#include <gtest/gtest.h>

namespace jasperengine::test {

    // Fails a test that ends with loads left in the engine's process-wide pools: TextureDataPool's
    // first loads (a finished one nobody claimed too), replacements, stopped loads and Basis
    // transcodes, and SoundPool's loads. A later test would take them as its own (#870: a preview's
    // unclaimed generated loads were counted as a SceneLoad test's stopped decodes), so the test that
    // left them fails, by name, with what it left. TestMain installs it in every test binary.
    class PoolLeftoversCheck : public ::testing::EmptyTestEventListener {
    public:
        void OnTestStart(const ::testing::TestInfo&) override;
        void OnTestEnd(const ::testing::TestInfo&) override;
    };

}

#endif
