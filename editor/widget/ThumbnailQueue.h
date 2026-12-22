// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R79, D13)
// - Purpose: renders thumbnails for a grid on the main thread within a per-frame time budget,
//   generalised from Title Art's TitlePreviewQueue (which stays as it is): the queue knows keys,
//   versions, priorities and images, never what is rendered. The host supplies the render step,
//   and, for pixels, the texture upload and release (as NoiseGraphWindow::makeTexture makes and
//   retires its textures).
// - Requests: request(key, version, priority) every frame a tile wants its picture, with the key
//   naming the tile (and its size) and the version its content (a recipe hash). The answer is what
//   to draw now: the finished image of that version, or, while a new version renders, the old
//   image marked stale (never a blank tile once one was drawn). A request of the same key in one
//   frame keeps the highest priority.
// - Scheduling: runFrame(budgetMs) once per frame steps the waiting renders: Hovered first, then
//   Visible, then Prefetch, oldest request first within a priority. Each step is given what is left
//   of the budget; a render that is not done returns Pending and continues next frame. The first
//   step of a frame always runs; after it a step starts only when the mean step time measured so
//   far fits what is left.
// - Cancellation: a render whose key was not requested since the last runFrame is dropped (its
//   key left the view), and cancel(key) drops one now; the host's cancel callback hears of a render
//   it had started.
// - Memory: finished images are kept least-recently-requested first out while their bytes exceed
//   the cap; images requested this frame are never evicted. Released images (evicted, replaced by
//   a new version, cleared) go to the release callback at the start of the next runFrame, after
//   the frame that may still draw them.
// - Thread-safety: main thread.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor {

    struct ThumbnailImage {
        uint64_t texture = 0;               // the host's texture handle (an ImTextureID); 0: none yet
        int width = 0;
        int height = 0;
        size_t bytes = 0;                   // what it holds; 0: width * height * 4
        std::vector<uint8_t> rgba;          // pixels to upload when texture is 0 (dropped after upload)

        size_t cost() const { return bytes ? bytes : (size_t)width * (size_t)height * 4u; }
    };

    enum class ThumbnailPriority : uint8_t { Hovered, Visible, Prefetch };

    enum class ThumbnailStepState : uint8_t { Pending, Done, Failed };

    struct ThumbnailStep {
        ThumbnailStepState state = ThumbnailStepState::Done;
        ThumbnailImage image;               // Done
        std::string error;                  // Failed
    };

    struct ThumbnailRenderer {
        // one step of the render of `key` at `version` within about budgetMs; Pending: call again
        std::function<ThumbnailStep(const std::string& key, const std::string& version, double budgetMs)> render;
        // pixels to a texture handle (0: failed); unset: the pixels stay in the image
        std::function<uint64_t(const std::vector<uint8_t>& rgba, int width, int height)> upload;
        // a finished image the queue no longer holds
        std::function<void(const ThumbnailImage& image)> release;
        // a render that returned Pending and was dropped before it finished
        std::function<void(const std::string& key, const std::string& version)> cancel;
    };

    // what a tile draws this frame
    struct ThumbnailLookup {
        const ThumbnailImage* image = nullptr;  // null: nothing to draw yet
        bool stale = false;                 // the image is of an older version; the new one renders
        bool pending = false;               // a render is waiting or running
        bool failed = false;
        std::string error;
    };

    struct ThumbnailQueueStats {
        size_t waiting = 0;                 // renders not done
        size_t ready = 0;                   // finished images held
        size_t bytes = 0;                   // their memory
        uint64_t steps = 0;
        uint64_t evictions = 0;
        uint64_t cancellations = 0;
        double lastFrameMs = 0.0;
        double meanStepMs = 0.0;
    };

    class ThumbnailQueue {
    public:
        // `clockMs`: a monotonic clock in ms (tests pass a fake one)
        explicit ThumbnailQueue(ThumbnailRenderer renderer, std::function<double()> clockMs = {});
        ~ThumbnailQueue();
        ThumbnailQueue(const ThumbnailQueue&) = delete;
        ThumbnailQueue& operator=(const ThumbnailQueue&) = delete;

        ThumbnailLookup request(const std::string& key, const std::string& version, ThumbnailPriority priority);
        // drops the render of `key` (its finished image stays until evicted)
        void cancel(const std::string& key);
        // drops the key's image and render (its next request renders again)
        void invalidate(const std::string& key);
        // every image released and every render dropped
        void clear();

        void runFrame(double budgetMs = 4.0);

        void setMemoryCap(size_t bytes) { memoryCap = bytes; }
        size_t getMemoryCap() const { return memoryCap; }
        const ThumbnailQueueStats& stats() const { return counters; }

    private:
        struct Entry {
            std::string version;            // the version `image` is of
            ThumbnailImage image;
            bool hasImage = false;
            std::string wanted;             // the version last requested
            bool rendering = false;         // a render of `wanted` is waiting or has started
            bool started = false;           // its first step ran
            bool failed = false;            // the render of `wanted` failed
            std::string error;
            ThumbnailPriority priority = ThumbnailPriority::Prefetch;
            uint64_t order = 0;             // when the render was asked for
            uint64_t lastUsed = 0;          // the frame it was last requested in
        };

        ThumbnailRenderer renderer;
        std::function<double()> clock;
        std::map<std::string, Entry> entries;
        std::vector<ThumbnailImage> retired;
        size_t memoryCap = 64u * 1024u * 1024u;
        uint64_t frame = 1;
        uint64_t nextOrder = 1;
        double stepMsTotal = 0.0;
        ThumbnailQueueStats counters;

        void retire(ThumbnailImage& image);
        void dropRender(Entry& entry, const std::string& key);
        Entry* pick(const std::vector<std::string>& passed, std::string& key);
        void evict();
        void refreshCounts();
    };

}
