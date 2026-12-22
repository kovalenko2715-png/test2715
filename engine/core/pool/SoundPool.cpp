// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SoundPool.h"
#ifdef JASPERENGINE_TEST_RECEIPTS
    #include "../../tests/core/support/SoundPoolTestAccess.h"
#endif
#include "io/StrippedAssets.h"

#include "Engine.h"
#include "Log.h"
#include "io/Data.h"
#include "io/AssetIOService.h"
#include "thread/ResourceProgress.h"

#include "io/ContentFiles.h"
#include "io/ResourcePack.h"
#include "audio/AudioFileCheck.h"
#include "component/AudioSourceComponent.h"
#if JASPERENGINE_SOUND_LAYER
#include "audio/AudioImport.h"
#include "audio/ClipSource.h"
#endif
#include "audio/SoloudEngineFile.h"
#include "subsystem/AudioSystem.h"

#include "soloud.h"
#include "soloud_wav.h"
#include "soloud_wavstream.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <vector>

using namespace jasperengine;

SoundPool::PendingBuilds SoundPool::pendingBuilds;
std::unordered_set<std::string> SoundPool::failedBuilds;
std::mutex SoundPool::cacheMutex;
std::atomic<bool> SoundPool::shutdownRequested{false};
std::atomic<size_t> SoundPool::pendingCount{0};

namespace {

#ifdef JASPERENGINE_TEST_RECEIPTS
    std::atomic<uint64_t> decodeCounter{0};
    std::atomic<bool> loadsHeld{false};
    std::atomic<uint64_t> collectPasses{0};
    bool soundLoadsHeld() { return loadsHeld.load(); }
#else
    constexpr bool soundLoadsHeld() { return false; }
#endif

    // main thread, as the rest of the bookkeeping
    uint64_t unusedBudgetBytes = SoundPool::defaultUnusedBudget;
    uint64_t stampCounter = 0;

}

sounds_t& SoundPool::getMap(){
    //To prevent similar problem of static init fiasco but on deinitialization
    //https://isocpp.org/wiki/faq/ctors#static-init-order-on-first-use
    static sounds_t* map = new sounds_t();
    return *map;
};

std::unordered_map<std::string, uint32_t>& SoundPool::getGenerations(){
    static auto* generations = new std::unordered_map<std::string, uint32_t>();
    return *generations;
}

std::unordered_map<std::string, SoundPool::EntryInfo>& SoundPool::getInfo(){
    static auto* info = new std::unordered_map<std::string, EntryInfo>();
    return *info;
}

std::unordered_set<std::string>& SoundPool::getPendingPins(){
    static auto* pins = new std::unordered_set<std::string>();
    return *pins;
}

std::unordered_set<std::string>& SoundPool::getFresh(){
    static auto* ids = new std::unordered_set<std::string>();
    return *ids;
}

std::unordered_set<std::string>& SoundPool::getPinsBeforePlay(){
    static auto* ids = new std::unordered_set<std::string>();
    return *ids;
}

std::unordered_set<std::string>& SoundPool::getDropOnRelease(){
    static auto* ids = new std::unordered_set<std::string>();
    return *ids;
}

size_t SoundPool::sampleBytes(SoLoud::AudioSource* sample){
    // what the clip holds is its sample's: the wrapper adds a voice's state, no bytes
    SoLoud::AudioSource* held = sample;
#if JASPERENGINE_SOUND_LAYER
    if (auto* clip = dynamic_cast<AudioClipSource*>(held)) held = clip->getSample().get();
#endif
    if (auto* wav = dynamic_cast<SoLoud::Wav*>(held)) {
        return (size_t)wav->mSampleCount * wav->mChannels * sizeof(float);
    }
    if (auto* stream = dynamic_cast<SoLoud::WavStream*>(held)) {
        return stream->mMemFile ? stream->mMemFile->length() : 0;
    }
    return 0;
}

void SoundPool::touch(const std::string& id){
    getInfo()[id].stamp = ++stampCounter;
}

void SoundPool::cached(const std::string& id, bool trim){
    auto it = getMap().find(id);
    if (it == getMap().end() || !it->second) return;
    EntryInfo& info = getInfo()[id];
    info.bytes = sampleBytes(it->second.get());
    info.stamp = ++stampCounter;
    if (getPendingPins().erase(id)) getPinned()[id] = it->second;
    if (trim) trimUnused();
}

void SoundPool::trimUnused(){
    struct Candidate {
        const std::string* id;
        uint64_t stamp;
        size_t bytes;
    };
    std::vector<Candidate> unused;
    std::vector<std::string> unloaded;
    size_t total = 0;
    for (const auto& [id, sample] : getMap()) {
        // (a null entry is a load on its way or one that failed)
        if (!sample || sample.use_count() > 1 || getFresh().count(id)) continue;
        if (getDropOnRelease().count(id)) {
            unloaded.push_back(id);
            continue;
        }
        const EntryInfo& info = getInfo()[id];
        unused.push_back({&id, info.stamp, info.bytes});
        total += info.bytes;
    }
    for (const std::string& id : unloaded) {
        getMap().erase(id);
        getInfo().erase(id);
        getDropOnRelease().erase(id);
    }
    const uint64_t budget = unusedBudgetBytes;
    auto fits = [&]() { return budget > 0 && total <= budget && unused.size() <= maxUnusedEntries; };
    if (fits()) return;
    std::sort(unused.begin(), unused.end(), [](const Candidate& a, const Candidate& b) { return a.stamp < b.stamp; });
    std::vector<std::string> dropped;
    size_t count = unused.size();
    for (const Candidate& candidate : unused) {
        if (budget > 0 && total <= budget && count <= maxUnusedEntries) break;
        dropped.push_back(*candidate.id);
        total -= candidate.bytes;
        count--;
    }
    for (const std::string& id : dropped) {
        getMap().erase(id);
        getInfo().erase(id);
    }
}

void SoundPool::setUnusedBudget(uint64_t bytes){
    unusedBudgetBytes = bytes;
    trimUnused();
}

uint64_t SoundPool::getUnusedBudget(){
    return unusedBudgetBytes;
}

void SoundPool::release(const std::string& id){
    auto it = getMap().find(id);
    if (it == getMap().end() || !it->second || it->second.use_count() > 1) return;
    touch(id);
    trimUnused();
}

size_t SoundPool::getUnusedBytes(){
    size_t total = 0;
    for (const auto& [id, sample] : getMap()) {
        if (!sample || sample.use_count() > 1) continue;
        auto info = getInfo().find(id);
        total += info != getInfo().end() ? info->second.bytes : sampleBytes(sample.get());
    }
    return total;
}

size_t SoundPool::getLoadingCount(){
    std::lock_guard<std::mutex> lock(cacheMutex);
    return pendingBuilds.size();
}

#ifdef JASPERENGINE_TEST_RECEIPTS
uint64_t SoundPoolTestAccess::getDecodeCount(){
    return decodeCounter.load();
}

uint64_t SoundPoolTestAccess::getCollectPasses(){
    return collectPasses.load();
}

void SoundPoolTestAccess::holdLoads(bool hold){
    loadsHeld = hold;
}

jobs::TaskRef SoundPoolTestAccess::pendingLoadHandle(const std::string& filename, AudioLoadType requested){
    const std::string id = SoundPool::key(filename, SoundPool::resolveLoadType(filename, requested));
    std::lock_guard<std::mutex> lock(SoundPool::cacheMutex);
    auto it = SoundPool::pendingBuilds.find(id);
    return it == SoundPool::pendingBuilds.end() ? jobs::TaskRef() : jobs::TaskRef(it->second);
}
#endif

AudioLoadState SoundPool::getLoadState(const std::string& filename, AudioLoadType requested){
    const std::string id = key(filename, resolveLoadType(filename, requested));
    if (get(id)) return AudioLoadState::Loaded;
    std::lock_guard<std::mutex> lock(cacheMutex);
    if (pendingBuilds.count(id)) return AudioLoadState::Loading;
    if (failedBuilds.count(id)) return AudioLoadState::Failed;
    return AudioLoadState::Unloaded;
}

int SoundPool::unload(const std::string& filename, const AudioLoadType* requested){
    std::vector<std::string> ids;
    if (requested) {
        ids.push_back(key(filename, resolveLoadType(filename, *requested)));
    } else {
        auto ofFile = [&filename](const std::string& id) {
            std::string file;
            AudioLoadType type;
            parseClipRef(id, file, type);
            return file == filename;
        };
        for (const auto& [id, sample] : getMap()) if (ofFile(id)) ids.push_back(id);
        for (const auto& [id, sample] : getPinned()) if (ofFile(id)) ids.push_back(id);
        for (const std::string& id : getPendingPins()) if (ofFile(id)) ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    }
    int dropped = 0;
    for (const std::string& id : ids) {
        getPinned().erase(id);
        getPendingPins().erase(id);
        auto it = getMap().find(id);
        if (it == getMap().end() || !it->second) continue;
        if (it->second.use_count() <= 1) {
            getMap().erase(it);
            getInfo().erase(id);
            dropped++;
        } else {
            getDropOnRelease().insert(id);
        }
    }
    return dropped;
}

void SoundPool::beginPlayPins(){
    getPinsBeforePlay().clear();
    for (const auto& [id, sample] : getPinned()) getPinsBeforePlay().insert(id);
    for (const std::string& id : getPendingPins()) getPinsBeforePlay().insert(id);
}

void SoundPool::endPlayPins(){
    for (auto it = getPinned().begin(); it != getPinned().end();) {
        if (getPinsBeforePlay().count(it->first)) ++it;
        else it = getPinned().erase(it);
    }
    for (auto it = getPendingPins().begin(); it != getPendingPins().end();) {
        if (getPinsBeforePlay().count(*it)) ++it;
        else it = getPendingPins().erase(it);
    }
    getPinsBeforePlay().clear();
    trimUnused();
}

std::shared_ptr<SoLoud::AudioSource> SoundPool::get(const std::string& id){
    auto it = getMap().find(id);
    return it == getMap().end() ? nullptr : it->second;
}

std::vector<std::string> SoundPool::idsOfFile(const std::string& filename){
    std::vector<std::string> ids;
    for (const auto& [id, sample] : getMap()) {
        std::string file;
        AudioLoadType type;
        parseClipRef(id, file, type);
        if (file == filename && sample) ids.push_back(id);
    }
    return ids;
}

void SoundPool::replace(const std::string& id, std::shared_ptr<SoLoud::AudioSource> sound){
    if (!sound){
        return;
    }
    std::string file;
    AudioLoadType type;
    parseClipRef(id, file, type);
    getMap()[id] = std::move(sound);
    getGenerations()[file]++;
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        failedBuilds.erase(id);
    }
    cached(id);
}

uint32_t SoundPool::generation(const std::string& filename){
    auto it = getGenerations().find(filename);
    return it == getGenerations().end() ? 0 : it->second;
}

void SoundPool::invalidate(const std::string& filename){
    getGenerations()[filename]++;
}

namespace {

#if JASPERENGINE_SOUND_LAYER
    // the head of an Ogg file, enough to reach its first audio page (AudioClipSource's look at whether
    // its seeks can trust the stream's sample positions)
    constexpr size_t OGG_HEAD_BYTES = 256 * 1024;
#endif

    // the sample with the clip's import settings, when they change its samples
    std::shared_ptr<SoLoud::AudioSource> withImportSettings(std::shared_ptr<SoLoud::AudioSource> sample, const std::string& filename,
                                                            const unsigned char* bytes, size_t size){
#if !JASPERENGINE_SOUND_LAYER
        (void)filename;
        (void)bytes;
        (void)size;
        return sample;
#else
        const std::optional<ClipImportSettings> settings = AudioImportTable::find(filename);
        if (!settings || settings->playsAsFile() || !sample){
            return sample;
        }
        const auto* stream = dynamic_cast<SoLoud::WavStream*>(sample.get());
        std::vector<unsigned char> head;
        if (stream && stream->mFiletype == SoLoud::WAVSTREAM_OGG && !bytes){
            SoloudEngineFile file(filename);
            if (file.isOpen()){
                head.resize(OGG_HEAD_BYTES);
                head.resize(file.read(head.data(), (unsigned int)head.size()));
                bytes = head.data();
                size = head.size();
            }
        }
        auto clip = std::make_shared<AudioClipSource>(std::move(sample), *settings, bytes, size);
        clip->setSingleInstance(false);
        return clip;
#endif
    }

}

std::shared_ptr<SoLoud::AudioSource> SoundPool::decode(const std::string& id, const std::string& filename){
    std::string file;
    AudioLoadType type;
    parseClipRef(id, file, type);
    if (type == AudioLoadType::Auto) type = AudioLoadType::DecompressOnLoad;
    return loadSoundInternal(id, filename, type, false);
}

SoundLoadResult SoundPool::loadClip(const std::string& filename, AudioLoadType requested){
    // a game's import settings, before its first clip and again after a mount (the editor
    // registers a project's itself)
#if JASPERENGINE_SOUND_LAYER
    static std::mutex importsMutex;
    static std::atomic<uint64_t> importsLoadedAt{0};   // the content generation + 1, 0: never
    const uint64_t wanted = ContentFiles::generation() + 1;
    if (importsLoadedAt.load(std::memory_order_acquire) != wanted) {
        std::lock_guard<std::mutex> lock(importsMutex);
        if (importsLoadedAt.load(std::memory_order_acquire) != wanted) {
            AudioImportTable::load(AudioImportTable::FILE_NAME);
            importsLoadedAt.store(wanted, std::memory_order_release);
        }
    }
#endif
    const AudioLoadType loadType = resolveLoadType(filename, requested);
    const std::string id = key(filename, loadType);

    SoundLoadResult result;
    result.id = id;
    result.loadType = loadType;

    // a clip a game made: there or not, no file to read
    if (isMemoryClip(filename)) {
        auto it = getMap().find(id);
        if (it == getMap().end() || !it->second) {
            result.state = ResourceLoadState::Failed;
            result.errorMessage = "no clip named " + filename + " (Microphone.createClip makes one)";
            return result;
        }
        result.state = ResourceLoadState::Finished;
        result.data = it->second;
        touch(id);
        return result;
    }

    auto& shared = getMap()[id];
    // a cached clip is a load a build must serve too (editor Play's build content check)
    StrippedAssets::noteLoad(filename);

    if (shared){
        result.state = ResourceLoadState::Finished;
        result.data = shared;
        touch(id);
        // wanted again after an unload: cached as usual
        getDropOnRelease().erase(id);
        return result;
    }

    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (failedBuilds.count(id)) {
            result.state = ResourceLoadState::Failed;
            return result;
        }
    }

    // on the deterministic driver a start never waits a number of frames that varies
    if (Engine::isAsyncLoading() && AudioSystem::getOutputMode() != AudioOutputMode::Deterministic) {
        std::lock_guard<std::mutex> lock(cacheMutex);

        if (shutdownRequested.load()) {
            throw std::runtime_error("Shutdown requested");
        }

        auto it = pendingBuilds.find(id);
        if (it != pendingBuilds.end()) {
            if (!it->second.isReady() || soundLoadsHeld()) {
                result.state = ResourceLoadState::Loading;
                return result;
            }
            std::string error;
            if (!collect(it, error)) {
                result.state = ResourceLoadState::Failed;
                result.errorMessage = error;
                return result;
            }
            result.state = ResourceLoadState::Finished;
            result.data = getMap()[id];
            touch(id);
            return result;
        }

        std::string soundName = std::filesystem::path(filename).filename().string();
        uint64_t buildId = std::hash<std::string>{}(id);

        ResourceProgress::startBuild(buildId, ResourceType::Sound, soundName);

        if (loadType == AudioLoadType::Streaming) {
            // a stream opens the file (each voice reads it): a Background job, no bytes read here
            jobs::SubmitOptions options;
            options.lane = jobs::Lane::Background;
            options.name = "sound-stream";
            options.tags = jobs::Tag::Asset;
            pendingBuilds[id] = jobs::submit([id, filename, loadType]() {
                return loadSoundInternal(id, filename, loadType, true);
            }, options);
            pendingCount = pendingBuilds.size();
        } else {
            // read on an asset reader thread, decoded on a Background job
            AssetIOService::ReadRequest request;
            request.path = filename;
            request.priority = IOPriority::Normal;
            request.name = "sound-decode";
            request.onFailure = [buildId, filename](const std::string& error) {
                ResourceProgress::failBuild(buildId);
                if (!AssetIOService::isCancellation(error))
                    Log::error("Sound file not loaded: %s (%s)", filename.c_str(), error.c_str());
            };
            pendingBuilds[id] = AssetIOService::instance().submitRead(request,
                [id, filename, loadType](std::vector<uint8_t>&& bytes) {
                    return decodeSound(id, filename, loadType, bytes.data(), (unsigned int)bytes.size(), true);
                }
            );
            pendingCount = pendingBuilds.size();
        }
    } else {
        try {
            shared = loadSoundInternal(id, filename, loadType, false);

            result.state = ResourceLoadState::Finished;
            result.data = shared;
            cached(id);
            return result;
        } catch (const std::exception& e) {
            {
                std::lock_guard<std::mutex> lock(cacheMutex);
                failedBuilds.insert(id);
            }

            result.state = ResourceLoadState::Failed;
            result.errorMessage = e.what();
            return result;
        }
    }

    result.state = ResourceLoadState::Loading;
    return result;
}

bool SoundPool::collect(PendingBuilds::iterator it, std::string& error){
    const std::string id = it->first;
    std::shared_ptr<SoLoud::AudioSource> sample;
    try {
        // taken out of the task, not copied: the worker that ran it lets go of the task a moment
        // after it reads finished, and a copy left in it would be a second holder of a Loaded clip
        // (unload() would keep it, the budget would pass it over)
        sample = std::move(it->second.get());
    } catch (const std::exception& e) {
        error = e.what();
    }
    pendingBuilds.erase(it);
    pendingCount = pendingBuilds.size();
    // made meanwhile on this thread (loadClipNow, a synchronous load): voices may play it already
    auto cachedIt = getMap().find(id);
    if (cachedIt != getMap().end() && cachedIt->second) return true;
    if (!sample) {
        if (error.empty()) error = "Sound file not loaded: " + id;
        failedBuilds.insert(id);
        return false;
    }
    // (cached takes no lock of the pool's); the requester's next loadClip takes it, or the budget does
    getMap()[id] = sample;
    getFresh().insert(id);
    cached(id, false);
    return true;
}

void SoundPool::collectFinished(){
    // last frame's samples had their frame to be taken: from now on the budget applies to them
    if (!getFresh().empty()) {
        getFresh().clear();
        trimUnused();
    }
    // an idle frame reads this counter and nothing else
    if (pendingCount.load(std::memory_order_relaxed) == 0 || soundLoadsHeld()) return;
    std::lock_guard<std::mutex> lock(cacheMutex);
#ifdef JASPERENGINE_TEST_RECEIPTS
    collectPasses++;
#endif
    for (auto it = pendingBuilds.begin(); it != pendingBuilds.end();) {
        if (!it->second.isReady()) {
            ++it;
            continue;
        }
        auto next = std::next(it);
        std::string error;
        collect(it, error);
        it = next;
    }
}

SoundLoadResult SoundPool::loadClipNow(const std::string& filename, AudioLoadType requested){
    SoundLoadResult result = loadClip(filename, requested);
    if (result.state != ResourceLoadState::Loading) return result;
    try {
        std::shared_ptr<SoLoud::AudioSource> sample = loadSoundInternal(result.id, filename, result.loadType, false);
        getMap()[result.id] = sample;
        result.state = ResourceLoadState::Finished;
        result.data = sample;
        cached(result.id);
    } catch (const std::exception& e) {
        result.state = ResourceLoadState::Failed;
        result.errorMessage = e.what();
    }
    return result;
}

void SoundPool::retry(const std::string& idOrFile){
    std::lock_guard<std::mutex> lock(cacheMutex);
    failedBuilds.erase(idOrFile);
    // a file name: each of its load types
    const std::string prefix = idOrFile + "#";
    for (auto it = failedBuilds.begin(); it != failedBuilds.end();) {
        if (it->compare(0, prefix.size(), prefix) == 0) it = failedBuilds.erase(it);
        else ++it;
    }
    std::lock_guard<std::mutex> sizeLock(sizeMutex());
    fileSizes().erase(idOrFile);
}

std::shared_ptr<SoLoud::AudioSource> SoundPool::loadSoundInternal(const std::string& id, const std::string& filename, AudioLoadType loadType, bool trackProgress){
    uint64_t buildId = std::hash<std::string>{}(id);

    auto failBuild = [&](const std::string& message) {
        if (trackProgress) {
            ResourceProgress::failBuild(buildId);
        }
        Log::error("%s", message.c_str());
        throw std::runtime_error(message);
    };
    auto checkShutdown = [&]() {
        if (trackProgress && shutdownRequested.load()) {
            ResourceProgress::failBuild(buildId);
            throw std::runtime_error("Shutdown requested");
        }
    };

    if (trackProgress) {
        checkShutdown();
        ResourceProgress::updateProgress(buildId, 0.35f);
    }

    std::shared_ptr<SoLoud::AudioSource> sound;
    SoLoud::result res = SoLoud::SO_NO_ERROR;

    if (loadType == AudioLoadType::Streaming) {
        // each voice reads the file through the engine File (APK assets on Android)
        auto stream = std::make_shared<EngineWavStream>();
        std::string problem;
        if (!stream->open(filename, &res, &problem)) {
            if (res == SoLoud::FILE_NOT_FOUND) {
                failBuild("Sound file not found: " + filename);
            }
            if (!problem.empty()) {
                failBuild("Sound file '" + filename + "' cannot be played: " + problem);
            }
        }
        sound = stream;
    } else {
        Data filedata;

        if (filedata.open(filename.c_str()) != FileErrors::FILEDATA_OK){
            failBuild("Sound file not found: " + filename);
        }
        return decodeSound(id, filename, loadType, filedata.getMemPtr(), filedata.length(), trackProgress);
    }

    if (res == SoLoud::SOLOUD_ERRORS::FILE_LOAD_FAILED){
        failBuild("Sound file type of '" + filename + "' could not be loaded");
    }else if (res == SoLoud::SOLOUD_ERRORS::OUT_OF_MEMORY){
        failBuild("Out of memory when loading '" + filename + "'");
    }else if (res != SoLoud::SOLOUD_ERRORS::SO_NO_ERROR){
        failBuild("Unknown error when loading '" + filename + "'");
    }

    // shared by every source playing the file: voices of one sample overlap (spec A9)
    sound->setSingleInstance(false);
    sound->setVolume(1.0);
#ifdef JASPERENGINE_TEST_RECEIPTS
    decodeCounter++;
#endif

    if (trackProgress) {
        checkShutdown();
        ResourceProgress::updateProgress(buildId, 1.0f);
        ResourceProgress::completeBuild(buildId);
    }

    return withImportSettings(std::move(sound), filename, nullptr, 0);
}

std::shared_ptr<SoLoud::AudioSource> SoundPool::decodeSound(const std::string& id, const std::string& filename,
                                                             AudioLoadType loadType, unsigned char* data,
                                                             unsigned int size, bool trackProgress){
    uint64_t buildId = std::hash<std::string>{}(id);

    auto failBuild = [&](const std::string& message) {
        if (trackProgress) {
            ResourceProgress::failBuild(buildId);
        }
        Log::error("%s", message.c_str());
        throw std::runtime_error(message);
    };
    auto checkShutdown = [&]() {
        if (trackProgress && shutdownRequested.load()) {
            ResourceProgress::failBuild(buildId);
            throw std::runtime_error("Shutdown requested");
        }
    };

    if (trackProgress) {
        checkShutdown();
        ResourceProgress::updateProgress(buildId, 0.7f);
    }

    // what SoLoud's decoders would trust and must not (AudioFileCheck): refused with the reason;
    // a WAV's sizes become the bytes it holds (written to a pipe they say 0xFFFFFFFF)
    AudioFileFormat format;
    std::string problem;
    const AudioDecode decode = loadType == AudioLoadType::CompressedInMemory ? AudioDecode::Stream : AudioDecode::Whole;
    if (!AudioFileCheck::prepare(data, size, decode, format, problem)) {
        failBuild("Sound file '" + filename + "' cannot be played: " + problem);
    }

    std::shared_ptr<SoLoud::AudioSource> sound;
    SoLoud::result res = SoLoud::SO_NO_ERROR;
    if (loadType == AudioLoadType::CompressedInMemory) {
        // the file's bytes (copied), decoded while it plays
        auto stream = std::make_shared<SoLoud::WavStream>();
        res = stream->loadMem(data, size, true, true);
        sound = stream;
    } else {
        auto wav = std::make_shared<SoLoud::Wav>();
        res = wav->loadMem(data, size, false, false);
        sound = wav;
    }

    if (res == SoLoud::SOLOUD_ERRORS::FILE_LOAD_FAILED){
        failBuild("Sound file type of '" + filename + "' could not be loaded");
    }else if (res == SoLoud::SOLOUD_ERRORS::OUT_OF_MEMORY){
        failBuild("Out of memory when loading '" + filename + "'");
    }else if (res != SoLoud::SOLOUD_ERRORS::SO_NO_ERROR){
        failBuild("Unknown error when loading '" + filename + "'");
    }

    // shared by every source playing the file: voices of one sample overlap (spec A9)
    sound->setSingleInstance(false);
    sound->setVolume(1.0);
#ifdef JASPERENGINE_TEST_RECEIPTS
    decodeCounter++;
#endif

    if (trackProgress) {
        checkShutdown();
        ResourceProgress::updateProgress(buildId, 1.0f);
        ResourceProgress::completeBuild(buildId);
    }

    return withImportSettings(std::move(sound), filename, data, size);
}

void SoundPool::quiescePending(bool cancel){
    for (auto& [id, task] : pendingBuilds) {
        if (cancel && task.cancel()) {
            ResourceProgress::failBuild(std::hash<std::string>{}(id));
        }
        task.wait();
    }
    pendingBuilds.clear();
    pendingCount = 0;
}

std::mutex& SoundPool::sizeMutex(){
    static std::mutex* mutex = new std::mutex();
    return *mutex;
}

std::unordered_map<std::string, uint64_t>& SoundPool::fileSizes(){
    static auto* sizes = new std::unordered_map<std::string, uint64_t>();
    return *sizes;
}

uint64_t SoundPool::fileSize(const std::string& filename){
    {
        std::lock_guard<std::mutex> lock(sizeMutex());
        // the sizes of what was mounted before (a pack mounted since may hold another file)
        static uint64_t sizesGeneration = 0;
        if (sizesGeneration != ContentFiles::generation()) {
            sizesGeneration = ContentFiles::generation();
            fileSizes().clear();
        }
        auto it = fileSizes().find(filename);
        if (it != fileSizes().end()) return it->second;
    }
    // the packed entry's or the file's (0: neither is there)
    uint64_t size = 0;
    if (!ContentFiles::size(filename, size)) size = 0;
    std::lock_guard<std::mutex> lock(sizeMutex());
    fileSizes()[filename] = size;
    return size;
}

AudioLoadType SoundPool::resolveLoadType(const std::string& filename, AudioLoadType requested){
    if (isMemoryClip(filename)) return AudioLoadType::DecompressOnLoad;
    AudioLoadType type = requested;
#if JASPERENGINE_SOUND_LAYER
    // the source's own choice first, then the clip's import settings, then Auto (S97 D9)
    if (type == AudioLoadType::Auto) {
        if (const std::optional<ClipImportSettings> settings = AudioImportTable::find(filename)) type = settings->loadType;
    }
#endif
    if (type == AudioLoadType::Auto) {
        type = fileSize(filename) >= streamingThreshold ? AudioLoadType::Streaming : AudioLoadType::DecompressOnLoad;
    }
    // a packed file has no random access: its bytes stay in memory instead (spec A8)
    if (type == AudioLoadType::Streaming && ResourcePack::contains(filename)) {
        type = AudioLoadType::CompressedInMemory;
    }
    return type;
}

const char* SoundPool::loadTypeName(AudioLoadType type){
    switch (type) {
        case AudioLoadType::Auto: return "auto";
        case AudioLoadType::DecompressOnLoad: return "decompress_on_load";
        case AudioLoadType::CompressedInMemory: return "compressed_in_memory";
        case AudioLoadType::Streaming: return "streaming";
    }
    return "auto";
}

bool SoundPool::loadTypeFromName(const std::string& name, AudioLoadType& type){
    std::string key;
    for (char c : name) {
        if (c == ' ' || c == '_' || c == '-') continue;
        key += (char)std::tolower((unsigned char)c);
    }
    if (key == "auto") type = AudioLoadType::Auto;
    else if (key == "decompressonload" || key == "decompress") type = AudioLoadType::DecompressOnLoad;
    else if (key == "compressedinmemory" || key == "compressed") type = AudioLoadType::CompressedInMemory;
    else if (key == "streaming" || key == "stream") type = AudioLoadType::Streaming;
    else return false;
    return true;
}

std::string SoundPool::key(const std::string& filename, AudioLoadType resolved){
    const std::string base = filename + "#" + loadTypeName(resolved);
    if (isMemoryClip(filename)) return base;
#if JASPERENGINE_SOUND_LAYER
    const std::optional<ClipImportSettings> settings = AudioImportTable::find(filename);
    if (!settings || settings->playsAsFile()) return base;
    char hash[24];
    std::snprintf(hash, sizeof(hash), "#i%016llx", (unsigned long long)settings->hash());
    return base + hash;
#else
    return base;
#endif
}

void SoundPool::parseClipRef(const std::string& ref, std::string& filename, AudioLoadType& type){
    filename = ref;
    type = AudioLoadType::Auto;
    size_t hash = ref.rfind('#');
    if (hash == std::string::npos) return;
    // the import settings' suffix names a sample of the same file and type
    if (ref.compare(hash, 2, "#i") == 0) {
        const size_t before = ref.rfind('#', hash - 1);
        if (before != std::string::npos) {
            AudioLoadType parsed;
            if (hash > 0 && loadTypeFromName(ref.substr(before + 1, hash - before - 1), parsed)) {
                filename = ref.substr(0, before);
                type = parsed;
                return;
            }
        }
    }
    AudioLoadType parsed;
    if (loadTypeFromName(ref.substr(hash + 1), parsed)) {
        filename = ref.substr(0, hash);
        type = parsed;
    }
}

double SoundPool::getLength(SoLoud::AudioSource* sample){
    if (auto* wav = dynamic_cast<SoLoud::Wav*>(sample)) return wav->getLength();
    if (auto* stream = dynamic_cast<SoLoud::WavStream*>(sample)) return stream->getLength();
#if JASPERENGINE_SOUND_LAYER
    if (auto* clip = dynamic_cast<AudioClipSource*>(sample)) return clip->getLength();
#endif
    return 0.0;
}

double SoundPool::getLoopPoint(SoLoud::AudioSource* sample, double requested){
    if (requested != 0.0) return requested;
#if JASPERENGINE_SOUND_LAYER
    auto* clip = dynamic_cast<AudioClipSource*>(sample);
    return clip ? clip->getDefaultLoopPoint() : 0.0;
#else
    (void)sample;
    return 0.0;
#endif
}

std::vector<SoundPoolEntry> SoundPool::getEntries(){
    std::vector<SoundPoolEntry> entries;
    for (const auto& [id, sample] : getMap()) {
        if (!sample) continue;
        SoundPoolEntry entry;
        entry.id = id;
        parseClipRef(id, entry.file, entry.loadType);
        entry.length = getLength(sample.get());
        entry.memoryBytes = sampleBytes(sample.get());
        // (the pool's own reference is no holder; a pin is one)
        entry.holders = (int)sample.use_count() - 1;
        entry.unused = entry.holders == 0;
        entries.push_back(entry);
    }
    return entries;
}

size_t SoundPool::getMemoryBytes(){
    size_t total = 0;
    for (const SoundPoolEntry& entry : getEntries()) total += entry.memoryBytes;
    return total;
}

void SoundPool::requestShutdown(){
    std::lock_guard<std::mutex> lock(cacheMutex);
    shutdownRequested = true;
    quiescePending(true);
}

void SoundPool::cancelShutdown(){
    std::lock_guard<std::mutex> lock(cacheMutex);
    shutdownRequested = false;
}

void SoundPool::remove(const std::string& id){
    bool removedPending = false;
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        auto pendingIt = pendingBuilds.find(id);
        if (pendingIt != pendingBuilds.end()) {
            // a load not started never runs; a running one is waited for, so it cannot
            // outlive removal or update a later build that reuses the same resource id
            if (pendingIt->second.cancel()) {
                ResourceProgress::failBuild(std::hash<std::string>{}(id));
            }
            pendingIt->second.wait();
            pendingBuilds.erase(pendingIt);
            pendingCount = pendingBuilds.size();
            removedPending = true;
        }
        failedBuilds.erase(id);
    }

    auto it = getMap().find(id);
    if (it != getMap().end()){
        if (!it->second || it->second.use_count() <= 1){
            getMap().erase(it);
            getInfo().erase(id);
            getDropOnRelease().erase(id);
            getFresh().erase(id);
        }
    }else if (!removedPending){
        if (Engine::isViewLoaded()){
            Log::debug("Trying to destroy a non existent sound: %s", id.c_str());
        }
    }
}

bool SoundPool::isMemoryClip(const std::string& filename){
    return filename.compare(0, 11, "microphone:") == 0;
}

void SoundPool::addMemoryClip(const std::string& filename, std::shared_ptr<SoLoud::AudioSource> sample){
    const std::string id = key(filename, AudioLoadType::DecompressOnLoad);
    getDropOnRelease().erase(id);
    // a source playing the clip it replaces takes the new one at its next play, as a hot reload
    if (getMap().count(id)) getGenerations()[filename]++;
    getMap()[id] = sample;
    getPinned()[id] = std::move(sample);
    cached(id);
}

void SoundPool::removeMemoryClip(const std::string& filename){
    const std::string id = key(filename, AudioLoadType::DecompressOnLoad);
    getPinned().erase(id);
    auto it = getMap().find(id);
    if (it == getMap().end()) return;
    if (it->second && it->second.use_count() > 1) {
        // a source or a voice still holds it: it goes with its last holder
        getDropOnRelease().insert(id);
        return;
    }
    getMap().erase(it);
    getInfo().erase(id);
}

sounds_t& SoundPool::getPinned(){
    static sounds_t* map = new sounds_t();
    return *map;
}

void SoundPool::pin(const std::string& id){
    auto it = getMap().find(id);
    if (it != getMap().end() && it->second) getPinned()[id] = it->second;
    else getPendingPins().insert(id);
}

void SoundPool::clear(){
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        quiescePending(false);
        failedBuilds.clear();
    }
    getPinned().clear();
    getPendingPins().clear();
    getPinsBeforePlay().clear();
    getDropOnRelease().clear();
    getFresh().clear();
    getMap().clear();
    getInfo().clear();
    std::lock_guard<std::mutex> lock(sizeMutex());
    fileSizes().clear();
}

void SoundPool::clearUnused(){
    // Quiesce in-flight loads before sweeping the cache. The worker functions do
    // not acquire cacheMutex, while holding it prevents a replacement load from
    // being registered under the same id during the wait.
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        quiescePending(false);
        failedBuilds.clear();
    }

    std::vector<std::string> ids;
    ids.reserve(getMap().size());
    for (const auto& [id, _] : getMap()) {
        ids.push_back(id);
    }
    for (const auto& id : ids) {
        remove(id);
    }
}
