// SPDX-License-Identifier: MIT

#pragma once

#include "pool/SoundPool.h"

namespace jasperengine {

    struct SoundPoolTestAccess {
        // Decodes and stream opens, including those by asynchronous jobs.
        JASPERENGINE_API static uint64_t getDecodeCount();
        JASPERENGINE_API static uint64_t getCollectPasses();
        // Keep completed loads in Loading until the next unheld frame.
        JASPERENGINE_API static void holdLoads(bool hold);
        // Keep the worker's reference to a completed task alive across collection.
        JASPERENGINE_API static jobs::TaskRef pendingLoadHandle(const std::string& filename,
                                                                AudioLoadType requested = AudioLoadType::Auto);
    };

}
