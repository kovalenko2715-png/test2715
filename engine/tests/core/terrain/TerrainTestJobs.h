// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef TERRAIN_TEST_JOBS_H
#define TERRAIN_TEST_JOBS_H

#include "TempDir.h"
#include "io/AssetIOService.h"
#include "support/JobsTestUtil.h"

#include <string>
#include <vector>

namespace terrainworldtest {

    // Drain between frames so scatter and collision work can use all of the configured workers.
    inline void drainTerrainJobs() {
        using namespace jasperengine;
        testsupport::SingleBackgroundSlot background;
        auto& reads = AssetIOService::instance();
        if (reads.queuedCount()) {
            // Readers claim the highest priority first, FIFO within it. A Low read with one
            // slot waits behind queued terrain reads. Already claimed ones hold that slot
            // through decode. With zero readers all reads are ordinary Background work.
            static const jasperengine::test::TempDir files;
            static const std::string path = files.write("receipt", "r").generic_string();
            AssetIOService::ReadRequest request;
            request.path = path;
            request.priority = IOPriority::Low;
            jobs::Event read;
            request.onFailure = [&](const std::string&) { read.set(); };
            auto marker = reads.submitRead(request, [&](std::vector<uint8_t>&&) { read.set(); });
            read.wait(); // Task::wait alone could run a queued read ahead of the others
            marker.wait();
            EXPECT_EQ(marker.status(), jobs::TaskStatus::Completed);
        }
        background.drain();
    }

}

#endif // TERRAIN_TEST_JOBS_H
