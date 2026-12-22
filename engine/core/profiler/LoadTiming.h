// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LoadTiming_h
#define LoadTiming_h

// Load timing (docs/specs/profiler-attribution.md R8-R15): one recording for the Profiler's Asset
// Loading module, Late Loads and the Load Profiler.
//
// Asset reads: every whole-file read at the two choke points, the asset I/O service's completion
// (io/AssetIOService.cpp, on a reader thread or a waiter's) and a synchronous Data::open, goes in
// a ring of the last 2,048 while recording is on (the profiler records, an MCP lease runs, or a
// load is timed): its path, frame, time, the main thread's blocked time, bytes, thread, whether it
// was late (gameplay, outside a load the game asked for) and how many times the path was read.
//
// Loads: each scene load from its request, and the startup (a player's launch; the editor's Play
// start), as phases, the time to Loaded, to the end of the first frame committed after it, to the
// frame where everything settled, the main thread's stall and the assets read for it; the last
// eight are kept. A release build (no JASPERENGINE_PROFILER) keeps the last load's kind, scene and
// first-frame time only, and records no reads.
//
// Main thread: loads and phases (SceneManager, GameRunner, Engine, the editor's Play). Reads: any
// thread.

#include "Export.h"
#include "profiler/Profile.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::loadtiming {

    enum class Kind : uint8_t { Scene, Startup };
    JASPERENGINE_API const char* kindName(Kind kind);   // "scene", "startup"

    struct AssetRead {
        std::string path;
        uint64_t frame = 0;         // FrameTimes serial when it ended
        uint64_t startNs = 0;       // nowNs()
        double ms = 0.0;
        double blockedMainMs = 0.0; // the main thread waited this long for it
        uint64_t bytes = 0;
        std::string thread;
        bool async = false;         // through the asset I/O service
        bool late = false;
        uint32_t repeat = 1;        // the path's reads since recording began (1: the first)
        uint32_t loadId = 0;        // the timed load it was part of (0: none)
    };

    struct Phase {
        std::string name;
        double startMs = 0.0;       // from the load's request
        double ms = 0.0;
        bool mainThread = true;     // the main thread did nothing else meanwhile
    };

    struct AssetCost {
        std::string path;
        double mainMs = 0.0;        // read on (or waited for by) the main thread
        double backgroundMs = 0.0;
        uint64_t bytes = 0;
        uint32_t reads = 0;
    };

    // what was still pending when the first frame after the load was committed
    struct PendingWork {
        uint32_t uploads = 0;       // deferred GPU uploads
        uint32_t shaders = 0;
        uint32_t pipelines = 0;
        uint32_t textures = 0;      // textures still loading
        bool any() const { return uploads || shaders || pipelines || textures; }
    };

    struct LoadRecord {
        uint32_t id = 0;
        Kind kind = Kind::Scene;
        std::string scene;
        double totalMs = -1.0;      // request to Loaded (-1: not yet)
        double firstFrameMs = -1.0; // request to the end of the first frame committed after Loaded
        double settledMs = -1.0;    // request to the first frame with nothing left loading (-1: not within 10 s)
        double firstSimulatedMs = -1.0; // request to the first frame that ran after Loaded, drawn or not
        bool notPresented = false;  // no game frame was presented within 10 s of Loaded (firstFrameMs -1)
        bool abandoned = false;     // cut short (Play stopped, a failed start, a quit) before it ended
        double mainStallMs = 0.0;   // the main-thread phases and the main thread's blocked reads
        bool finished = false;      // settled, or gave up waiting for it
        PendingWork pendingAtFirstFrame;
        std::vector<Phase> phases;
        std::vector<AssetCost> assets;  // by main + background ms, most first (top 64)
    };

    // ---- recording

    JASPERENGINE_API extern std::atomic<bool> recordingFlag;
    // reads are recorded now
    inline bool isRecording(){
#if JASPERENGINE_PROFILER
        return profiler::isEnabled() || recordingFlag.load(std::memory_order_relaxed);
#else
        return false;
#endif
    }
    // MCP: record for `seconds` from now (get_frame_times asset_loads)
    JASPERENGINE_API void leaseRecording(double seconds);
    JASPERENGINE_API uint64_t nowNs();

    // the calling thread's context of a read: late?, the load it is part of
    struct ReadContext {
        bool late = false;
        uint32_t loadId = 0;
    };
    JASPERENGINE_API ReadContext currentContext();
    // a read's decode (AssetIOService's continuation) gives the reads it makes the context of the
    // read it decodes: a model a scene load asked for loads its textures as part of that load
    JASPERENGINE_API void pushInheritedContext(const ReadContext& context);
    JASPERENGINE_API void popInheritedContext();

    // reads made inside are a load the game asked for (addChildScene, a preloadScene update) or a
    // hot reload: never late. On the thread that makes (or submits) the reads.
    class JASPERENGINE_API ContextScope {
    public:
        ContextScope();
        ~ContextScope();
        ContextScope(const ContextScope&) = delete;
        ContextScope& operator=(const ContextScope&) = delete;
    };

    // a Data::open inside the asset I/O service's own read is not counted again
    class JASPERENGINE_API SuppressScope {
    public:
        SuppressScope();
        ~SuppressScope();
        SuppressScope(const SuppressScope&) = delete;
        SuppressScope& operator=(const SuppressScope&) = delete;
    };
    JASPERENGINE_API bool isSuppressed();

    JASPERENGINE_API void noteRead(const char* path, uint64_t bytes, uint64_t startNs, double ms, double blockedMainMs, bool async,
                                   const ReadContext& context);

    // gameplay: a player, or the editor while Play runs (outside it nothing is late)
    JASPERENGINE_API void setGameplay(bool gameplay);
    JASPERENGINE_API bool isGameplay();
    // SceneManager: a load the game asked for is under way (covering, loading, loaded, a factory)
    JASPERENGINE_API void setSceneLoadActive(bool active);

    // ---- loads (main thread)

    // a scene load from its request (a startup still open takes it in: its scene, its phases)
    JASPERENGINE_API uint32_t beginLoad(Kind kind, const std::string& scene);
    // closes the open load's phase and opens `name`; the previous phase's name ("" none)
    JASPERENGINE_API std::string phase(const char* name, bool mainThread = true);
    // a phase inside another (the renderer's setup during the startup): the other resumes after
    class JASPERENGINE_API PhaseScope {
    public:
        explicit PhaseScope(const char* name);
        ~PhaseScope();
        PhaseScope(const PhaseScope&) = delete;
        PhaseScope& operator=(const PhaseScope&) = delete;
    private:
        std::string previous;
    };
    // the scenes are loaded (SceneManager's Loaded): the first frame comes next
    JASPERENGINE_API void markLoaded();
    // after each frame (drawn or not), before SceneManager::updateLoading: `drawn` the frame was drawn
    // and committed, `scenesLoaded` Engine::areScenesLoaded(false), `pending` what is still in flight
    JASPERENGINE_API void onFrameCommitted(bool drawn, bool scenesLoaded, const PendingWork& pending);
    // after the platform presented a frame (Engine::systemFramePresented; the editor's window): the
    // first present after a drawn game frame is the load's first frame
    JASPERENGINE_API void onFramePresented();
    // Play stopped, a start failed or the game quits: the open load ends where it got to, and
    // recording goes off unless something else asks for it
    JASPERENGINE_API void abandonLoad();
    // the editor's Game view frame: in the editor only frames drawn inside it count for a load
    // (a Scene view's draw is not the game's); a player counts every frame
    class JASPERENGINE_API GameFrameScope {
    public:
        GameFrameScope();
        ~GameFrameScope();
        GameFrameScope(const GameFrameScope&) = delete;
        GameFrameScope& operator=(const GameFrameScope&) = delete;
    private:
        bool previous = false;
    };
    JASPERENGINE_API bool isLoadOpen();

    // ---- reading

    JASPERENGINE_API std::vector<AssetRead> reads();
    JASPERENGINE_API std::vector<AssetRead> readsOfFrame(uint64_t frame);
    // the kept loads, oldest first (the open one last)
    JASPERENGINE_API std::vector<LoadRecord> loads();
    JASPERENGINE_API bool findLoad(uint32_t id, LoadRecord& out);
    // the last load that reached its first frame
    JASPERENGINE_API bool lastLoad(LoadRecord& out);
    // the Profiler's Clear: the reads and the repeat counts
    JASPERENGINE_API void clearReads();

}

#endif /* LoadTiming_h */
