// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "LoadTiming.h"
#ifdef JASPERENGINE_TEST_RECEIPTS
    #include "../../tests/core/support/ManualClock.h"
#endif

#include "FrameTimes.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace jasperengine::loadtiming {

std::atomic<bool> recordingFlag{false};

namespace {

#if JASPERENGINE_PROFILER
    constexpr size_t LOAD_TIMING_READ_RING = 2048;
    // the distinct paths whose repeats are counted before the count starts again from the ring
    constexpr size_t LOAD_TIMING_KEPT_PATHS = 8192;
    constexpr size_t LOAD_TIMING_KEPT_LOADS = 8;
    constexpr size_t LOAD_TIMING_KEPT_ASSETS = 64;
#else
    // a release build keeps the last load's first frame alone (R15)
    constexpr size_t LOAD_TIMING_KEPT_LOADS = 1;
#endif
    // a load whose uploads have not settled this long after its first frame ends unsettled, and one
    // whose game presents no frame this long after it loaded ends not presented
    constexpr double LOAD_TIMING_SETTLE_LIMIT_MS = 10000.0;

#ifdef JASPERENGINE_TEST_RECEIPTS
    std::function<uint64_t()>& loadTimingTestClock(){
        // A test advances its own clock while asset readers on other threads use real time.
        static thread_local std::function<uint64_t()> clock;
        return clock;
    }
#endif

    thread_local int loadContextDepth = 0;
    thread_local int loadSuppressDepth = 0;
    // the contexts decodes inherited (pushInheritedContext), innermost last
    thread_local std::vector<ReadContext> loadInherited;

    // a player is gameplay from its start; the editor says when Play runs
#if defined(JASPERENGINE_EDITOR)
    std::atomic<bool> loadGameplayFlag{false};
#else
    std::atomic<bool> loadGameplayFlag{true};
#endif
    std::atomic<bool> loadSceneActive{false};
    // the editor draws several views a loop: only the Game view's frame is the game's (GameFrameScope)
#if defined(JASPERENGINE_EDITOR)
    bool loadGameFrame = false;
#else
    bool loadGameFrame = true;
#endif
    // the open load's id while its reads are part of it (to its end), and whether it has not
    // reached its first frame yet (a read then is the load's, never late)
    std::atomic<uint32_t> loadOpenId{0};
    std::atomic<bool> loadBeforeFirstFrame{false};

    struct LoadTimingOpenLoad {
        LoadRecord record;
        uint64_t startNs = 0;
        std::string phaseName;
        uint64_t phaseStartNs = 0;
        bool phaseMain = true;
        bool phaseOpen = false;
        bool loaded = false;
        uint64_t loadedNs = 0;
        bool simulated = false;     // a frame ran after Loaded
        bool submitted = false;     // a game frame was drawn after Loaded: its present is the first frame
        bool scenesLoadedAtSubmit = false;
        bool firstFrame = false;    // presented
    };

    struct LoadTimingState {
        std::mutex mutex;                   // reads and repeats: any thread
        std::deque<AssetRead> reads;
        std::unordered_map<std::string, uint32_t> repeats;
        // the rest is the main thread's
        std::chrono::steady_clock::time_point leaseUntil{};
        std::deque<LoadRecord> loads;
        LoadTimingOpenLoad open;
        bool isOpen = false;
        uint32_t nextId = 1;
    };

    LoadTimingState& loadTimingState(){
        static LoadTimingState* s = new LoadTimingState();
        return *s;
    }

    double loadMsBetween(uint64_t from, uint64_t to){
        return to > from ? (double)(to - from) / 1.0e6 : 0.0;
    }

    void updateLoadRecordingFlag(LoadTimingState& s){
        const bool leased = std::chrono::steady_clock::now() < s.leaseUntil;
        recordingFlag.store(leased || s.isOpen, std::memory_order_relaxed);
    }

    void closeLoadPhase(LoadTimingOpenLoad& open, uint64_t now){
        if (!open.phaseOpen)
            return;
        Phase done;
        done.name = open.phaseName;
        done.startMs = loadMsBetween(open.startNs, open.phaseStartNs);
        done.ms = loadMsBetween(open.phaseStartNs, now);
        done.mainThread = open.phaseMain;
        open.record.phases.push_back(done);
        open.phaseOpen = false;
    }

#if JASPERENGINE_PROFILER
    void openLoadPhase(LoadTimingOpenLoad& open, const std::string& name, bool mainThread, uint64_t now){
        open.phaseName = name;
        open.phaseStartNs = now;
        open.phaseMain = mainThread;
        open.phaseOpen = true;
    }
#endif

    // the load's assets and main-thread stall, from the reads it made
    void summarizeLoad(LoadTimingState& s, LoadTimingOpenLoad& open){
#if JASPERENGINE_PROFILER
        LoadRecord& record = open.record;
        double stall = 0.0;
        for (const Phase& phase : record.phases){
            if (phase.mainThread)
                stall += phase.ms;
        }
        std::unordered_map<std::string, size_t> assetOf;
        std::lock_guard<std::mutex> lock(s.mutex);
        for (const AssetRead& read : s.reads){
            // a gameplay read while the load settles is not the load's (it is late)
            if (read.loadId != record.id || read.late)
                continue;
            // blocked reads during the phases the main thread went on with frames
            const double at = loadMsBetween(open.startNs, read.startNs);
            for (const Phase& phase : record.phases){
                if (!phase.mainThread && at >= phase.startMs && at < phase.startMs + phase.ms)
                    stall += read.blockedMainMs;
            }
            auto found = assetOf.find(read.path);
            if (found == assetOf.end()){
                found = assetOf.emplace(read.path, record.assets.size()).first;
                AssetCost cost;
                cost.path = read.path;
                record.assets.push_back(cost);
            }
            AssetCost& cost = record.assets[found->second];
            cost.mainMs += read.blockedMainMs;
            cost.backgroundMs += std::max(0.0, read.ms - read.blockedMainMs);
            cost.bytes += read.bytes;
            cost.reads++;
        }
        record.mainStallMs = stall;
        std::stable_sort(record.assets.begin(), record.assets.end(), [](const AssetCost& a, const AssetCost& b){
            return a.mainMs + a.backgroundMs > b.mainMs + b.backgroundMs;
        });
        if (record.assets.size() > LOAD_TIMING_KEPT_ASSETS)
            record.assets.resize(LOAD_TIMING_KEPT_ASSETS);
#else
        (void)s;
        (void)open;
#endif
    }

    void finishLoad(LoadTimingState& s){
        if (!s.isOpen)
            return;
        LoadTimingOpenLoad& open = s.open;
        closeLoadPhase(open, nowNs());
        summarizeLoad(s, open);
        open.record.finished = true;
        s.loads.push_back(std::move(open.record));
        while (s.loads.size() > LOAD_TIMING_KEPT_LOADS)
            s.loads.pop_front();
        s.open = LoadTimingOpenLoad();
        s.isOpen = false;
        loadOpenId.store(0, std::memory_order_relaxed);
        loadBeforeFirstFrame.store(false, std::memory_order_relaxed);
        updateLoadRecordingFlag(s);
    }

}

const char* kindName(Kind kind){
    return kind == Kind::Startup ? "startup" : "scene";
}

uint64_t nowNs(){
#ifdef JASPERENGINE_TEST_RECEIPTS
    if (loadTimingTestClock())
        return loadTimingTestClock()();
#endif
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void leaseRecording(double seconds){
    LoadTimingState& s = loadTimingState();
    const auto until = std::chrono::steady_clock::now() +
                       std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    s.leaseUntil = std::max(s.leaseUntil, until);
    updateLoadRecordingFlag(s);
}

ReadContext currentContext(){
    if (!loadInherited.empty()){
        ReadContext inherited = loadInherited.back();
        if (loadContextDepth > 0)
            inherited.late = false;
        return inherited;
    }
    ReadContext context;
    context.loadId = loadOpenId.load(std::memory_order_relaxed);
    context.late = loadGameplayFlag.load(std::memory_order_relaxed) && !loadSceneActive.load(std::memory_order_relaxed) &&
                   loadContextDepth == 0 && !loadBeforeFirstFrame.load(std::memory_order_relaxed);
    return context;
}

void pushInheritedContext(const ReadContext& context){
    loadInherited.push_back(context);
}

void popInheritedContext(){
    if (!loadInherited.empty())
        loadInherited.pop_back();
}

ContextScope::ContextScope(){
    loadContextDepth++;
}

ContextScope::~ContextScope(){
    loadContextDepth--;
}

SuppressScope::SuppressScope(){
    loadSuppressDepth++;
}

SuppressScope::~SuppressScope(){
    loadSuppressDepth--;
}

bool isSuppressed(){
    return loadSuppressDepth > 0;
}

void noteRead(const char* path, uint64_t bytes, uint64_t startNs, double ms, double blockedMainMs, bool async, const ReadContext& context){
#if JASPERENGINE_PROFILER
    AssetRead read;
    read.path = path ? path : "";
    read.frame = FrameTimes::currentFrame();
    read.startNs = startNs;
    read.ms = ms;
    read.blockedMainMs = blockedMainMs;
    read.bytes = bytes;
    read.thread = profiler::currentThreadName();
    read.async = async;
    read.late = context.late;
    read.loadId = context.loadId;
    LoadTimingState& s = loadTimingState();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.repeats.size() >= LOAD_TIMING_KEPT_PATHS && !s.repeats.count(read.path)){
        // the counts start again from what the ring still holds
        s.repeats.clear();
        for (const AssetRead& kept : s.reads)
            s.repeats[kept.path]++;
    }
    read.repeat = ++s.repeats[read.path];
    s.reads.push_back(std::move(read));
    while (s.reads.size() > LOAD_TIMING_READ_RING)
        s.reads.pop_front();
#else
    (void)path; (void)bytes; (void)startNs; (void)ms; (void)blockedMainMs; (void)async; (void)context;
#endif
}

void setGameplay(bool gameplay){
    loadGameplayFlag.store(gameplay, std::memory_order_relaxed);
}

bool isGameplay(){
    return loadGameplayFlag.load(std::memory_order_relaxed);
}

void setSceneLoadActive(bool active){
    loadSceneActive.store(active, std::memory_order_relaxed);
}

uint32_t beginLoad(Kind kind, const std::string& scene){
    LoadTimingState& s = loadTimingState();
    const uint64_t now = nowNs();
    if (s.isOpen){
        LoadTimingOpenLoad& open = s.open;
        // the startup takes in its first scene's load
        if (open.record.kind == Kind::Startup && !open.loaded){
            if (!scene.empty())
                open.record.scene = scene;
            return open.record.id;
        }
        // a load asked for again before it was drawn: the newest request is the one timed, from now
        if (!open.loaded && kind == Kind::Scene && open.record.kind == Kind::Scene){
            open.record.scene = scene;
            open.record.phases.clear();
            open.phaseOpen = false;
            open.startNs = now;
            return open.record.id;
        }
        finishLoad(s);
    }
    s.open = LoadTimingOpenLoad();
    s.open.record.id = s.nextId++;
    s.open.record.kind = kind;
    s.open.record.scene = scene;
    s.open.startNs = now;
    s.isOpen = true;
    loadOpenId.store(s.open.record.id, std::memory_order_relaxed);
    loadBeforeFirstFrame.store(true, std::memory_order_relaxed);
    updateLoadRecordingFlag(s);
    return s.open.record.id;
}

std::string phase(const char* name, bool mainThread){
#if JASPERENGINE_PROFILER
    LoadTimingState& s = loadTimingState();
    if (!s.isOpen || s.open.loaded || !name)
        return std::string();
    const uint64_t now = nowNs();
    std::string previous = s.open.phaseOpen ? s.open.phaseName : std::string();
    closeLoadPhase(s.open, now);
    openLoadPhase(s.open, name, mainThread, now);
    return previous;
#else
    (void)name;
    (void)mainThread;
    return std::string();
#endif
}

PhaseScope::PhaseScope(const char* name){
    previous = phase(name, true);
}

PhaseScope::~PhaseScope(){
    if (!previous.empty()){
        // the phase it interrupted goes on (main thread or not, as it was)
        LoadTimingState& s = loadTimingState();
        bool mainThread = true;
        for (auto it = s.open.record.phases.rbegin(); it != s.open.record.phases.rend(); ++it){
            if (it->name == previous){
                mainThread = it->mainThread;
                break;
            }
        }
        phase(previous.c_str(), mainThread);
    }
}

void markLoaded(){
    LoadTimingState& s = loadTimingState();
    if (!s.isOpen || s.open.loaded)
        return;
    const uint64_t now = nowNs();
    closeLoadPhase(s.open, now);
    s.open.record.totalMs = loadMsBetween(s.open.startNs, now);
    s.open.loaded = true;
    s.open.loadedNs = now;
#if JASPERENGINE_PROFILER
    openLoadPhase(s.open, "First Frame", false, now);
#endif
}

void onFrameCommitted(bool drawn, bool scenesLoaded, const PendingWork& pending){
    LoadTimingState& s = loadTimingState();
    if (s.isOpen && s.open.loaded){
        LoadTimingOpenLoad& open = s.open;
        const uint64_t now = nowNs();
        const double sinceStart = loadMsBetween(open.startNs, now);
        if (!open.simulated){
            // the game ran a frame after its load, drawn or not: gameplay has begun, and its reads
            // can be late from here even while nothing presents it
            open.simulated = true;
            open.record.firstSimulatedMs = sinceStart;
            loadBeforeFirstFrame.store(false, std::memory_order_relaxed);
        }
        const bool gameFrame = drawn && loadGameFrame;
        if (gameFrame && !open.submitted){
            // its present (onFramePresented) is the load's first frame
            open.submitted = true;
            open.scenesLoadedAtSubmit = scenesLoaded;
            open.record.pendingAtFirstFrame = pending;
        }else if (open.firstFrame && gameFrame && scenesLoaded){
            open.record.settledMs = sinceStart;
            finishLoad(s);
        }else if (open.firstFrame && sinceStart - open.record.firstFrameMs > LOAD_TIMING_SETTLE_LIMIT_MS){
            finishLoad(s);
        }else if (!open.firstFrame && loadMsBetween(open.loadedNs, now) > LOAD_TIMING_SETTLE_LIMIT_MS){
            // nothing presented the game since it loaded (a hidden window or Game view, Play without
            // rendering): no first frame, the first simulated one is what there is
            open.record.notPresented = true;
            loadBeforeFirstFrame.store(false, std::memory_order_relaxed);
            finishLoad(s);
        }
    }
    updateLoadRecordingFlag(s);
}

void onFramePresented(){
    LoadTimingState& s = loadTimingState();
    if (!s.isOpen || !s.open.submitted || s.open.firstFrame)
        return;
    LoadTimingOpenLoad& open = s.open;
    const uint64_t now = nowNs();
    const double sinceStart = loadMsBetween(open.startNs, now);
    open.firstFrame = true;
    closeLoadPhase(open, now);
    open.record.firstFrameMs = sinceStart;
    loadBeforeFirstFrame.store(false, std::memory_order_relaxed);
#if JASPERENGINE_PROFILER
    if (open.scenesLoadedAtSubmit && !open.record.pendingAtFirstFrame.any()){
        open.record.settledMs = sinceStart;
        finishLoad(s);
    }
#else
    finishLoad(s);
#endif
    updateLoadRecordingFlag(s);
}

void abandonLoad(){
    LoadTimingState& s = loadTimingState();
    if (s.isOpen){
        // what it got to is kept, marked: a Stop, a failed start or a quit cut it short
        s.open.record.abandoned = true;
        finishLoad(s);
    }
    loadSceneActive.store(false, std::memory_order_relaxed);
    updateLoadRecordingFlag(s);
}

GameFrameScope::GameFrameScope(){
    previous = loadGameFrame;
    loadGameFrame = true;
}

GameFrameScope::~GameFrameScope(){
    loadGameFrame = previous;
}

bool isLoadOpen(){
    return loadTimingState().isOpen;
}

std::vector<AssetRead> reads(){
    LoadTimingState& s = loadTimingState();
    std::lock_guard<std::mutex> lock(s.mutex);
    return std::vector<AssetRead>(s.reads.begin(), s.reads.end());
}

std::vector<AssetRead> readsOfFrame(uint64_t frame){
    LoadTimingState& s = loadTimingState();
    std::lock_guard<std::mutex> lock(s.mutex);
    std::vector<AssetRead> out;
    for (const AssetRead& read : s.reads){
        if (read.frame == frame)
            out.push_back(read);
    }
    return out;
}

std::vector<LoadRecord> loads(){
    LoadTimingState& s = loadTimingState();
    std::vector<LoadRecord> out(s.loads.begin(), s.loads.end());
    if (s.isOpen){
        LoadRecord current = s.open.record;
        if (s.open.phaseOpen){
            // the phase under way, as far as it went
            Phase running;
            running.name = s.open.phaseName;
            running.startMs = loadMsBetween(s.open.startNs, s.open.phaseStartNs);
            running.ms = loadMsBetween(s.open.phaseStartNs, nowNs());
            running.mainThread = s.open.phaseMain;
            current.phases.push_back(running);
        }
        out.push_back(std::move(current));
    }
    return out;
}

bool findLoad(uint32_t id, LoadRecord& out){
    for (const LoadRecord& record : loads()){
        if (record.id == id){
            out = record;
            return true;
        }
    }
    return false;
}

bool lastLoad(LoadRecord& out){
    LoadTimingState& s = loadTimingState();
    if (s.isOpen && s.open.firstFrame){
        out = s.open.record;
        return true;
    }
    // a load cut short is not one that ended
    for (auto it = s.loads.rbegin(); it != s.loads.rend(); ++it){
        if (!it->abandoned){
            out = *it;
            return true;
        }
    }
    return false;
}

void clearReads(){
    LoadTimingState& s = loadTimingState();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.reads.clear();
    s.repeats.clear();
}

#ifdef JASPERENGINE_TEST_RECEIPTS
void setClockForTest(std::function<uint64_t()> clock){
    loadTimingTestClock() = std::move(clock);
}

void resetForTest(){
    LoadTimingState& s = loadTimingState();
#if defined(JASPERENGINE_EDITOR)
    loadGameFrame = false;
#else
    loadGameFrame = true;
#endif
    clearReads();
    s.loads.clear();
    s.open = LoadTimingOpenLoad();
    s.isOpen = false;
    s.leaseUntil = {};
    loadOpenId.store(0, std::memory_order_relaxed);
    loadBeforeFirstFrame.store(false, std::memory_order_relaxed);
    loadSceneActive.store(false, std::memory_order_relaxed);
    updateLoadRecordingFlag(s);
}

void setGameFrameScopedForTest(bool scoped){
    loadGameFrame = !scoped;
}
#endif

}
