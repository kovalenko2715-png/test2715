// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SOUNDPOOL_H
#define SOUNDPOOL_H

#include "Engine.h"
#include "component/AudioSourceComponent.h"
#include "jobs/JobSystem.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SoLoud{
    class AudioSource;
}

namespace jasperengine{

    typedef std::map<std::string, std::shared_ptr<SoLoud::AudioSource>> sounds_t;

    struct SoundLoadResult {
        std::string id;
        ResourceLoadState state = ResourceLoadState::NotStarted;
        std::string errorMessage;
        std::shared_ptr<SoLoud::AudioSource> data = nullptr;
        // what the sample is: Auto resolved by the file size
        AudioLoadType loadType = AudioLoadType::DecompressOnLoad;
    };

    // A cached sample, for the memory checks: get_play_state's audio.clips (PlayTools.cpp) and tests
    struct SoundPoolEntry {
        std::string id;
        std::string file;
        AudioLoadType loadType = AudioLoadType::DecompressOnLoad;
        // decoded PCM (Decompress On Load), the file's bytes (Compressed In Memory), 0 (Streaming:
        // each voice reads the file)
        size_t memoryBytes = 0;
        double length = 0;
        // what holds it besides the pool: sources, voices, a preload pin
        int holders = 0;
        // no holder: cached within the unused-clip budget
        bool unused = false;
    };

    // The shared samples, one per file and load type ("<file>#<type>": a decoded and a streamed
    // copy of one file can coexist). Samples are multi-instance: any number of voices play one.
    //
    // Lifetime (docs/specs/S97-audio-gaps.md REQ-8): an entry is held while a source, a voice or a
    // preload pin holds its sample. When the last one lets go it is unused and stays cached, the
    // least recently used dropped first past the budget (setUnusedBudget; streamed entries count 0
    // bytes) or past maxUnusedEntries. remove() / unload() drop an unused entry at once, as do
    // clearUnused() (low memory) and clear(). A scene load drops nothing. Main thread only: load
    // jobs only make the samples.
    class JASPERENGINE_API SoundPool{
    private:
        static sounds_t& getMap();

        friend struct SoundPoolTestAccess;
        using PendingBuilds = std::unordered_map<std::string, jobs::Task<std::shared_ptr<SoLoud::AudioSource>>>;
        static PendingBuilds pendingBuilds;
        static std::unordered_set<std::string> failedBuilds;
        static std::mutex cacheMutex;
        static std::atomic<bool> shutdownRequested;
        // pendingBuilds' size, read without the lock: an idle frame's collectFinished reads only this
        static std::atomic<size_t> pendingCount;

        static std::mutex& sizeMutex();
        static sounds_t& getPinned();
        static std::unordered_map<std::string, uint64_t>& fileSizes();

        static std::unordered_map<std::string, uint32_t>& getGenerations();

        // an entry's bytes (taken once, when it is cached) and when it was last handed out or
        // released: the unused ones go oldest first
        struct EntryInfo {
            size_t bytes = 0;
            uint64_t stamp = 0;
        };
        static std::unordered_map<std::string, EntryInfo>& getInfo();
        // ids preloaded while their load was on its way: pinned when it arrives
        static std::unordered_set<std::string>& getPendingPins();
        // ids unloaded while held: dropped, not cached, when their last holder lets go
        static std::unordered_set<std::string>& getDropOnRelease();
        // ids collectFinished cached for a requester that asks again later this frame (a source, a
        // one-shot): no trim drops them before the next collectFinished
        static std::unordered_set<std::string>& getFresh();
        // the pins (and pending pins) there were when Play started: edit mode's (eval_lua)
        static std::unordered_set<std::string>& getPinsBeforePlay();
        // a sample was cached under `id`: its bytes, a pending pin, then the budget (unless `trim` is false)
        static void cached(const std::string& id, bool trim = true);
        static void touch(const std::string& id);
        static size_t sampleBytes(SoLoud::AudioSource* sample);

        static std::shared_ptr<SoLoud::AudioSource> loadSoundInternal(const std::string& id, const std::string& filename, AudioLoadType loadType, bool trackProgress);
        // makes the sample of a load type held in memory from the file's bytes (on a Background
        // job for async loads: the bytes are read on an asset reader thread)
        static std::shared_ptr<SoLoud::AudioSource> decodeSound(const std::string& id, const std::string& filename,
                                                                AudioLoadType loadType, unsigned char* data,
                                                                unsigned int size, bool trackProgress);
        // waits for every pending load (cancelling those not started first when `cancel`)
        // and drops them; cacheMutex held
        static void quiescePending(bool cancel);
        // a ready load of `it` into the cache (its pin) or the failed set, then out of pendingBuilds;
        // an id cached meanwhile (loadClipNow) keeps its sample. Failed: false with the reason. cacheMutex held.
        static bool collect(PendingBuilds::iterator it, std::string& error);

    public:
        // Auto streams a file from this size on (spec A8: on disk, compressed)
        static constexpr uint64_t streamingThreshold = 1024 * 1024;

        // Auto -> the clip's import settings' load type when not Auto, else Streaming from
        // streamingThreshold on, else Decompress On Load; Streaming of a file the platform cannot
        // open for random access (a resource pack) -> Compressed In Memory
        static AudioLoadType resolveLoadType(const std::string& filename, AudioLoadType requested);
        // the size of a file on disk or in the pack (cached), 0 when it does not exist
        static uint64_t fileSize(const std::string& filename);
        // "<file>#<type>" of a resolved type, and "<file>#<type>#i<hash>" while the clip's import
        // settings change its samples (AudioImportTable): those samples are a AudioClipSource
        static std::string key(const std::string& filename, AudioLoadType resolved);
        static const char* loadTypeName(AudioLoadType type);
        // "auto", "decompress_on_load", "compressed_in_memory", "streaming" (also the Unity names); false when unknown
        static bool loadTypeFromName(const std::string& name, AudioLoadType& type);
        // a scene resource entry or a pool id: "<file>" (Auto), "<file>#<type>" or "<file>#<type>#i<hash>"
        static void parseClipRef(const std::string& ref, std::string& filename, AudioLoadType& type);

        // the sample of a file with a load type: Finished (data), Loading (async loading on),
        // Failed (not found, not audio). Synchronous unless Engine::isAsyncLoading.
        static SoundLoadResult loadClip(const std::string& filename, AudioLoadType requested = AudioLoadType::Auto);
        // The clip now, on this thread, also while its asynchronous load is on its way (a Sound
        // Event's pick has to start this frame): Finished or Failed, never Loading
        static SoundLoadResult loadClipNow(const std::string& filename, AudioLoadType requested = AudioLoadType::Auto);
        // The asynchronous loads that ended since the last call: cached (and pinned, for a preload)
        // or failed, so a preload with no source behind it reaches Loaded or Failed by itself. Once a
        // frame (AudioMixer::update); with no load on its way it reads one counter. Main thread.
        static void collectFinished();
        // A failed file is not tried again until this or remove(); a file name retries every load type
        static void retry(const std::string& idOrFile);

        static void requestShutdown();
        // re-allows async loads after a recreated view
        static void cancelShutdown();

        // Project Settings > Audio > Unused Clip Cache: the bytes unused entries may keep
        static constexpr uint64_t defaultUnusedBudget = 16ull * 1024 * 1024;
        static constexpr size_t maxUnusedEntries = 256;
        static void setUnusedBudget(uint64_t bytes);
        static uint64_t getUnusedBudget();

        // A holder let `id` go (a source switched clip, a voice ended): unused, it stays cached
        // within the budget (at budget 0 it goes at once)
        static void release(const std::string& id);
        // holders let samples go without naming them (voices that ended): the unused entries
        // drop, oldest first, until they fit the budget (all of them at budget 0)
        static void trimUnused();
        // drops the cached sample now when no one else holds it (AudioSource.destroySound)
        static void remove(const std::string& id);
        // keeps a sample until unload() or clear() (AudioSystem.preload): clearUnused leaves it.
        // An id still loading is pinned when it arrives.
        static void pin(const std::string& id);
        // AudioSystem.unload: removes the pin of the file's entries (all its load types, or the one
        // `requested` resolves to) and drops those now unused; the count dropped. A held entry
        // stays until its last holder lets go.
        static int unload(const std::string& filename, const AudioLoadType* requested = nullptr);
        // Editor Play start: the pins there are now stay at its stop
        static void beginPlayPins();
        // Editor Play stop (the game exits): the pins its scripts took go; their samples stay cached
        // as unused, within the budget
        static void endPlayPins();
        // Unity's AudioDataLoadState of a clip in the pool: Loaded when cached, Loading while its
        // load is on its way, Failed after a failed load, else Unloaded
        static AudioLoadState getLoadState(const std::string& filename, AudioLoadType requested = AudioLoadType::Auto);
        // the bytes of the unused entries
        static size_t getUnusedBytes();
        // loads on their way (asynchronous loading)
        static size_t getLoadingCount();

        // The cached sample of `id` ("<file>#<type>"; nullptr when none)
        static std::shared_ptr<SoLoud::AudioSource> get(const std::string& id);
        // The ids cached for a file (each load type it was loaded with)
        static std::vector<std::string> idsOfFile(const std::string& filename);
        // Hot reload (S05 R13): the entry `id` becomes `sound` and its file's generation goes up.
        // Voices playing the old sample finish on it (their sources hold it); new plays take this
        // one (AudioSystem compares the generation). Main thread.
        static void replace(const std::string& id, std::shared_ptr<SoLoud::AudioSource> sound);
        // a file's generation (every hot reload of it adds one, and every change of its import settings)
        static uint32_t generation(const std::string& filename);
        // the clip's next voice takes a new sample (its import settings changed); voices playing keep theirs
        static void invalidate(const std::string& filename);
        // Makes the sample of `id` ("<file>#<type>", a bare file: Decompress On Load) from
        // `filename` as loadClip would; any thread. Throws with the reason.
        static std::shared_ptr<SoLoud::AudioSource> decode(const std::string& id, const std::string& filename);

        // Clips with no file behind them ("microphone:<name>", Microphone.createClip): loadClip finds
        // them under that name whatever the load type, never reads a file for one and fails for one
        // not added. Pinned until removeMemoryClip or clear(). Main thread.
        static bool isMemoryClip(const std::string& filename);
        static void addMemoryClip(const std::string& filename, std::shared_ptr<SoLoud::AudioSource> sample);
        static void removeMemoryClip(const std::string& filename);

        // the clip's length in seconds (a Wav, a WavStream or a AudioClipSource's region)
        static double getLength(SoLoud::AudioSource* sample);
        // a voice's loop point in seconds: the component's, else a AudioClipSource's loop start
        static double getLoopPoint(SoLoud::AudioSource* sample, double requested);

        static std::vector<SoundPoolEntry> getEntries();
        static size_t getMemoryBytes();

        // necessary for engine shutdown
        static void clear();
        // removes only entries no one else references (safe while other scenes are alive)
        static void clearUnused();
    };
}

#endif /* SOUNDPOOL_H */
