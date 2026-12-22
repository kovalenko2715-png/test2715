// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPER_TEST_HEAP_TRIM_WAIT_H
#define JASPER_TEST_HEAP_TRIM_WAIT_H

#include <gtest/gtest.h>

namespace jasperengine::test {

    // Whether no heap trim is queued or running once `timeoutSeconds` have passed at most (a finished
    // scene load asks for one: memory::requestHeapTrim). Test builds' engine only (its
    // JASPERENGINE_TEST_RECEIPTS seam); true where there is none.
    bool waitForHeapTrim(double timeoutSeconds);

    // Each test ends with the heap trim its scene loads asked for, so the next one does not run beside
    // it; one still pending after kTimeoutSeconds fails the test that left it. TestMain installs it
    // in every test binary.
    class HeapTrimWait : public ::testing::EmptyTestEventListener {
    public:
        static constexpr double kTimeoutSeconds = 10.0;
        void OnTestEnd(const ::testing::TestInfo&) override;
    };

}

#endif
