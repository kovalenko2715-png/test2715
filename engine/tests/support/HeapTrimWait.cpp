// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "HeapTrimWait.h"

#if defined(JASPER_TEST_ENGINE_RECEIPTS)
#include "../core/support/AsyncReceipts.h"
#endif

#include <chrono>
#include <thread>

bool jasperengine::test::waitForHeapTrim(double timeoutSeconds){
#if defined(JASPER_TEST_ENGINE_RECEIPTS)
    // the trim runs on a Background worker: it is not helped, only waited for
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (memory::heapTrimPending()){
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
#else
    (void)timeoutSeconds;
#endif
    return true;
}

void jasperengine::test::HeapTrimWait::OnTestEnd(const ::testing::TestInfo&){
    // (OnTestEnd runs before googletest stops counting results as this test's)
    if (!waitForHeapTrim(kTimeoutSeconds))
        ADD_FAILURE() << "the heap trim this test's scene loads asked for did not end within " << kTimeoutSeconds
                      << " s: memory::setHeapTrimHeldForTesting still holds it, or the Background workers are held";
}
