// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/S80-title-art-core.md R13, R19, R44, R49, §6.3 "Targets")
// - Purpose: the program's one pool of render targets (S81's Realtime intermediates and S86's 3D
//   passes take theirs from it too): keyed by (width, height, format, filter, depth format,
//   sample count), handed out as move-only RAII TargetRefs that return their target on
//   destruction (no manual release).
// - Rules: contents are undefined on acquire (a pass that needs a clear clears). A target unused
//   for TITLE_TARGET_IDLE_RENDERS complete renders is freed (endRender() counts them). The pool
//   never exceeds its byte limit: an acquire beyond it frees idle targets first (least recently
//   used), then has the reclaim hook give back lent targets their holder can do without (the node
//   cache's results kept across renders, least recently used first), then fails (problem
//   `out_of_target_memory`), never exhausting the engine's GPU pools.
//   clear() drops every target (device loss: SystemRender::getContextId() changed); a TargetRef
//   held across it reads null and returns nothing. The 2D passes request neither depth nor
//   MSAA; S86's 3D passes request them under their own keys and hand plain colour targets back
//   to the compositor.
// - Budget: a pool that joined a TitleGpuBudget (joinBudget) counts its targets against it and,
//   before it makes a target, asks the budget to make room (other holders' least recently used
//   items go first, by the budget's one use clock); its own limit stays the hard one.
// - The GPU objects come from a TitleTargetAllocator (the sokol one in render/, a fake in tests).
// - Thread-safety: main thread (the render thread of the jobs' GPU steps).

#pragma once

#include "Export.h"
#include "render/Render.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine {
    class TextureRender;
}

namespace jasperengine::titleart {

    constexpr int TITLE_TARGET_IDLE_RENDERS = 3;

    enum class TitleDepthFormat : uint8_t { None, Depth, DepthStencil };

    struct TargetKey {
        int width = 0;
        int height = 0;
        ColorFormat format = ColorFormat::RGBA;
        TextureFilter filter = TextureFilter::LINEAR;
        TitleDepthFormat depth = TitleDepthFormat::None;
        int samples = 1;

        friend bool operator==(const TargetKey& a, const TargetKey& b) {
            return a.width == b.width && a.height == b.height && a.format == b.format && a.filter == b.filter &&
                   a.depth == b.depth && a.samples == b.samples;
        }
        friend bool operator!=(const TargetKey& a, const TargetKey& b) { return !(a == b); }
    };

    // bytes per texel of a colour format
    JASPERENGINE_API size_t colorFormatBytes(ColorFormat format);
    // whether a colour format is a float one (RGBA16F, RGBA32F, R32F, RG16F, R16F)
    JASPERENGINE_API bool isFloatColorFormat(ColorFormat format);
    // the GPU memory of a target: colour x samples, plus a single-sample resolve when
    // multisampled, plus depth (4 bytes per sample)
    JASPERENGINE_API size_t targetBytes(const TargetKey& key);

    // One GPU render target (the allocator's own subclass holds the framebuffer and its textures)
    class JASPERENGINE_API TitleTarget {
    public:
        virtual ~TitleTarget() = default;
        // the colour texture passes render into: what the editor reads back (bakes, checks,
        // previews, FrameReadback::readTexture) and draws; null when the allocator has none
        virtual TextureRender* colorTexture() const { return nullptr; }
    };

    class JASPERENGINE_API TitleTargetAllocator {
    public:
        virtual ~TitleTargetAllocator() = default;
        // null with `error` when the GPU cannot make it
        virtual std::unique_ptr<TitleTarget> create(const TargetKey& key, std::string* error) = 0;
        virtual size_t bytes(const TargetKey& key) const { return targetBytes(key); }
    };

    class TitleTargetPool;

    // A target lent by the pool; returns it on destruction or reset()
    class JASPERENGINE_API TargetRef {
    public:
        TargetRef() = default;
        TargetRef(TargetRef&& other) noexcept;
        TargetRef& operator=(TargetRef&& other) noexcept;
        TargetRef(const TargetRef&) = delete;
        TargetRef& operator=(const TargetRef&) = delete;
        ~TargetRef();

        // null when empty, failed, or the pool was cleared since
        TitleTarget* get() const;
        template<class T> T* as() const { return static_cast<T*>(get()); }
        explicit operator bool() const { return get() != nullptr; }
        const TargetKey& key() const { return targetKey; }
        void reset();
        // gives the target back as if last used at `useOrder` (a holder's eviction keeps its age)
        void resetAt(uint64_t useOrder);

    private:
        friend class TitleTargetPool;
        TitleTargetPool* pool = nullptr;
        size_t slot = 0;
        uint64_t generation = 0;
        TargetKey targetKey;
    };

    struct TitleTargetPoolStats {
        size_t bytesLive = 0;       // lent out now
        size_t bytesIdle = 0;       // held for reuse
        size_t peakBytes = 0;       // the most lent out at once since resetPeak()
        size_t targets = 0;         // allocated (live + idle)
        uint64_t acquires = 0;
        uint64_t reuses = 0;        // acquires served by an idle target
        uint64_t allocations = 0;
        uint64_t failures = 0;
        uint64_t depthOrMsaaAcquires = 0;   // acquires with a depth format or samples > 1
        uint64_t floatAcquires = 0;         // acquires of a float colour format (the RGBA8 path makes none)
    };

    // The one GPU budget of a title renderer (R44, R49; RendererLimits::poolBytes): every title GPU
    // object a renderer keeps between renders counts against it: its pool's targets, the node
    // cache's uploads, the 3D renderer's cubes, meshes, pictures and copies, its live titles' glyph
    // atlases. A holder says what it keeps and frees its least recently used item on request;
    // makeRoom frees across holders, oldest first by the one use clock, never an item a holder
    // reports in use. The one exception: an environment build's transient source and reduce cubes
    // pass the budget for the render that builds them and go at the build's end (a 2048 bake
    // peaks near the limit + 270 MB). Main thread.
    class JASPERENGINE_API TitleGpuBudget {
    public:
        struct Holder {
            std::function<size_t()> bytes;          // what it keeps now
            std::function<uint64_t()> oldest;       // the use tick of its oldest item it may free now; UINT64_MAX: none
            std::function<bool()> freeOldest;       // frees that item; false when it freed nothing
        };

        explicit TitleGpuBudget(size_t limitBytes) : maxBytes(limitBytes) {}
        TitleGpuBudget(const TitleGpuBudget&) = delete;
        TitleGpuBudget& operator=(const TitleGpuBudget&) = delete;

        int add(Holder holder);
        void remove(int id);
        // the shared use clock: a holder stamps every item it uses with it
        uint64_t tick() { return ++clock; }
        size_t used() const;
        // frees the oldest items across holders until `bytes` more fit; false when what is left is in use
        bool makeRoom(size_t bytes);
        // items freed to make room since construction
        uint64_t evictions() const { return evicted; }

    private:
        size_t maxBytes = 0;
        uint64_t clock = 0;
        uint64_t evicted = 0;
        int nextId = 1;
        std::map<int, Holder> holders;
    };

    class JASPERENGINE_API TitleTargetPool {
    public:
        TitleTargetPool(TitleTargetAllocator& allocator, size_t maxBytes);
        ~TitleTargetPool();
        TitleTargetPool(const TitleTargetPool&) = delete;
        TitleTargetPool& operator=(const TitleTargetPool&) = delete;

        // an idle target of this key or a new one; an empty ref with `error`
        // ("out_of_target_memory: ..." or the allocator's message) when it cannot
        TargetRef acquire(const TargetKey& key, std::string* error = nullptr);
        // one complete render ended: targets idle for TITLE_TARGET_IDLE_RENDERS renders are freed
        void endRender();
        // frees every idle target (TitleArtRenderer::trim)
        void trim();
        // drops every target, lent or idle (device loss); lent refs read null from now on
        void clear();

        void setMaxBytes(size_t bytes) { limit = bytes; }
        // what an acquire the limit refuses asks to give back a lent target (TitleRenderServices:
        // the node cache's least recently used entry); it returns false once it has nothing to give
        void setReclaim(std::function<bool()> giveBack) { reclaim = std::move(giveBack); }
        // counts this pool's targets against `budget` (null: leaves it); the budget must outlive
        // the pool or be left first
        void joinBudget(TitleGpuBudget* budget);
        size_t maxBytes() const { return limit; }
        const TitleTargetPoolStats& stats() const { return counters; }
        void resetPeak() { counters.peakBytes = counters.bytesLive; }

    private:
        friend class TargetRef;
        struct Slot {
            std::unique_ptr<TitleTarget> target;
            TargetKey key;
            size_t bytes = 0;
            bool lent = false;
            uint64_t lastUse = 0;       // the render count when it was last returned
            uint64_t useOrder = 0;      // LRU among idle targets
        };
        TitleTargetAllocator& allocator;
        size_t limit = 0;
        TitleGpuBudget* budget = nullptr;
        int budgetId = 0;
        std::function<bool()> reclaim;
        std::vector<Slot> slots;
        std::vector<size_t> freeSlots;
        uint64_t generation = 1;
        uint64_t renders = 0;
        uint64_t useClock = 0;
        TitleTargetPoolStats counters;

        void giveBack(size_t slot, uint64_t refGeneration, uint64_t useOrder = 0);
        uint64_t nextUse();
        size_t oldestIdle() const;
        TitleTarget* targetOf(size_t slot, uint64_t refGeneration) const;
        void freeSlot(size_t slot);
        bool evictIdleFor(size_t bytes);
    };

}
