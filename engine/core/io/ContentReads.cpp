// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ContentReads.h"

#include <atomic>

using namespace jasperengine;

namespace {

    std::atomic<ContentReads::Observer> contentReadsObserver{nullptr};

}

void ContentReads::setObserver(Observer observer) {
    contentReadsObserver.store(observer, std::memory_order_release);
}

void ContentReads::opened(const char* path) {
    if (const Observer observer = contentReadsObserver.load(std::memory_order_acquire)) observer(path);
}
