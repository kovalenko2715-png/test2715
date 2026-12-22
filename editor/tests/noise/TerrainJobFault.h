// SPDX-License-Identifier: MIT

#pragma once

namespace jasperengine::editor::test {

    // Each run captures the submitting thread's fault before dispatch to a worker.
    using TerrainJobFault = void (*)();
    inline thread_local TerrainJobFault terrainJobFault = nullptr;

}
