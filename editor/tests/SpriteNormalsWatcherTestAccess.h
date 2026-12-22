// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "spritenormals/SpriteNormalsWatcher.h"

namespace jasperengine::editor {

    struct SpriteNormalsWatcherTestAccess {
        using W = SpriteNormalsWatcher;
        // a whole scan now: started, finished, collected
        static bool scan(W& w, double elapsed = 0.0) {
            // A wake advances the next scan. Keep its scheduling decision when advancing time.
            w.lastScan = elapsed > 0.0 ? w.lastScan - elapsed : -1.0;
            w.tick();
            const auto job = w.scan;
            if (!job) return false;
            {
                std::unique_lock<std::mutex> lock(job->mutex);
                job->finished.wait(lock, [&job]() { return job->done.load(); });
            }
            w.tick();
            return true;
        }
        static bool scanning(W& w) { return w.scan != nullptr; }
        static std::shared_ptr<W::ScanJob> job(W& w) { return w.scan; }
        static void startScan(W& w) {
            w.lastScan = -1.0;
            w.tick();
        }
        static int idleScans(W& w) { return w.idleScans; }
        static void failNextScan(W& w) { w.failNextScan = true; }
        static double interval(W& w) { return w.interval(); }
        static int hashes(W& w) { return w.hashCount->load(); }
        static void stretchSettleInterval(W& w, double scale) { w.settleSeconds *= scale; }
        static std::shared_ptr<spritenormals::SpriteNormalsRun> regeneration(W& w) { return w.regen; }
        static size_t queued(W& w) { return w.queue.size(); }
        static const std::string& lastLog(W& w) { return w.lastLog; }
    };

}
