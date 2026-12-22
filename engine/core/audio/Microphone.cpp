// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Microphone.h"

#include "MicrophoneBuffer.h"
#include "audio/AudioCapture.h"
#include "pool/SoundPool.h"
#include "subsystem/AudioSystem.h"
#if JASPERENGINE_AUDIO_CAPTURE
#include "audio/AudioClock.h"
#endif

#include "soloud.h"
#include "soloud_wav.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace jasperengine;

namespace {

    struct MicrophoneClip {
        double seconds = 0.0;
        bool fromDevice = false;
    };

    struct MicrophoneState {
        bool declared = false;
        // the platform's, or the test's (setBackendForTesting, feedTestSource) until shutdown
        std::unique_ptr<MicrophoneBackend> backend;
        MicrophoneBuffer buffer;
        bool recording = false;
        // what the buffer holds came from a real device
        bool bufferFromDevice = false;
        int sampleRate = 0;
        double bufferSeconds = 0.0;
        Microphone::StopReason stopReason = Microphone::StopReason::None;
        bool stopPending = false;
        // the OS prompt is up: another request waits for its answer instead of asking again
        bool asking = false;
        std::vector<Microphone::PermissionCallback> permissionCallbacks;
        Microphone::StopCallback onStopped;
        std::map<std::string, MicrophoneClip> clips;
    };

    MicrophoneState& microphoneState() {
        static MicrophoneState* microphone = new MicrophoneState();
        return *microphone;
    }

    // made on first use by a game that declares microphone use, never before
    MicrophoneBackend* microphoneBackend() {
        MicrophoneState& mic = microphoneState();
        if (!mic.backend) mic.backend = createPlatformMicrophoneBackend();
        return mic.backend.get();
    }

    const char* const MICROPHONE_NOT_DECLARED =
        "microphone use is not declared: set Project Settings > Player > Microphone Usage Description (player.microphone_usage_description)";

    bool validMicrophoneClipName(const std::string& name) {
        if (name.empty() || name.size() > 64) return false;
        return std::all_of(name.begin(), name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        });
    }

    // the device closes; what it recorded stays for createClip
    void closeMicrophoneRecording(Microphone::StopReason reason, bool notify) {
        MicrophoneState& mic = microphoneState();
        if (!mic.recording) return;
        if (mic.backend) mic.backend->close();
        mic.recording = false;
        mic.stopReason = reason;
        if (notify) mic.stopPending = true;
    }

#if JASPERENGINE_AUDIO_CAPTURE
    constexpr double MICROPHONE_TWO_PI = 6.283185307179586;

    // A generated microphone: a sine or given samples, in step with the game's frames (the frames of
    // a frame's unscaled time, AudioClock), then silence. Nothing it records comes from a person.
    class TestMicrophone : public MicrophoneBackend {
    public:
        explicit TestMicrophone(const Microphone::TestFeed& feed): feed(feed) {}

        void setFeed(const Microphone::TestFeed& newFeed) {
            feed = newFeed;
            fed = 0;
        }
        void setPermission(MicrophonePermission newPermission) { permission = newPermission; }

        MicrophonePermission getPermission() override { return permission; }
        void requestPermission() override {
            if (permission == MicrophonePermission::Undetermined) permission = MicrophonePermission::Granted;
        }
        std::vector<std::string> getDevices() override { return {"Test Source"}; }

        MicrophoneOpenResult open(const std::string&, uint32_t sampleRate, MicrophoneBuffer& target, uint32_t& openedRate, std::string&) override {
            buffer = &target;
            rate = sampleRate;
            clock.reset(sampleRate);
            phase = 0.0;
            fed = 0;
            openedRate = sampleRate;
            return MicrophoneOpenResult::Opened;
        }
        bool isLost() override { return false; }
        void close() override { buffer = nullptr; }
        bool isRealDevice() const override { return false; }

        void update(double unscaledSeconds) override {
            if (!buffer) return;
            uint32_t frames = clock.advance(unscaledSeconds);
            float block[1024];
            while (frames > 0) {
                const uint32_t count = std::min<uint32_t>(frames, 1024);
                for (uint32_t i = 0; i < count; i++) block[i] = next();
                buffer->write(block, count);
                frames -= count;
            }
        }

    private:
        float next() {
            const uint64_t index = fed++;
            if (!feed.samples.empty()) {
                const double from = feed.samplesRate > 0 ? (double)index * feed.samplesRate / rate : (double)index;
                const size_t at = (size_t)from;
                if (at + 1 >= feed.samples.size()) return at < feed.samples.size() ? feed.samples[at] : 0.0f;
                const double t = from - (double)at;
                return (float)(feed.samples[at] * (1.0 - t) + feed.samples[at + 1] * t);
            }
            if (feed.seconds > 0.0 && (double)index >= feed.seconds * rate) return 0.0f;
            const float value = feed.level * (float)std::sin(phase);
            phase += MICROPHONE_TWO_PI * feed.frequency / rate;
            if (phase > MICROPHONE_TWO_PI) phase -= MICROPHONE_TWO_PI;
            return value;
        }

        Microphone::TestFeed feed;
        MicrophonePermission permission = MicrophonePermission::Granted;
        MicrophoneBuffer* buffer = nullptr;
        uint32_t rate = 48000;
        AudioClock clock;
        double phase = 0.0;
        uint64_t fed = 0;
    };
#endif

}

const char* Microphone::permissionName(MicrophonePermission permission){
    switch (permission) {
        case MicrophonePermission::Undetermined: return "undetermined";
        case MicrophonePermission::Granted: return "granted";
        case MicrophonePermission::Denied: return "denied";
        case MicrophonePermission::NotDeclared: return "not_declared";
        case MicrophonePermission::Unavailable: return "unavailable";
    }
    return "unavailable";
}

const char* Microphone::stopReasonName(StopReason reason){
    switch (reason) {
        case StopReason::None: return "none";
        case StopReason::Stopped: return "stopped";
        case StopReason::Paused: return "paused";
        case StopReason::DeviceLost: return "device_lost";
        case StopReason::Full: return "full";
        case StopReason::PlayStopped: return "play_stopped";
    }
    return "none";
}

void Microphone::setDeclared(bool declared){
    MicrophoneState& mic = microphoneState();
    if (mic.declared == declared) return;
    if (!declared) shutdown(StopReason::Stopped);
    mic.declared = declared;
}

bool Microphone::isDeclared(){
    return microphoneState().declared;
}

MicrophonePermission Microphone::getPermission(){
    if (!microphoneState().declared) return MicrophonePermission::NotDeclared;
    return microphoneBackend()->getPermission();
}

void Microphone::requestPermission(PermissionCallback callback){
    MicrophoneState& mic = microphoneState();
    if (callback) mic.permissionCallbacks.push_back(std::move(callback));
    if (!mic.declared) return;
    MicrophoneBackend* platform = microphoneBackend();
    if (!mic.asking && platform->getPermission() == MicrophonePermission::Undetermined) {
        mic.asking = true;
        platform->requestPermission();
    }
}

std::vector<std::string> Microphone::getDevices(){
    if (getPermission() != MicrophonePermission::Granted) return {};
    return microphoneBackend()->getDevices();
}

bool Microphone::start(const StartOptions& options, std::string& error){
    MicrophoneState& mic = microphoneState();
    if (!mic.declared) {
        error = MICROPHONE_NOT_DECLARED;
        return false;
    }
    if (!(options.seconds > 0.0) || options.seconds > MAX_SECONDS) {
        error = "seconds is more than 0 and at most " + std::to_string(MAX_SECONDS) + " (Microphone.maxSeconds)";
        return false;
    }
    int rate = options.sampleRate;
    if (rate == 0) {
        rate = AudioSystem::isInited() ? (int)AudioSystem::getSoloud().getBackendSamplerate() : 48000;
        rate = std::clamp(rate, MIN_SAMPLE_RATE, MAX_SAMPLE_RATE);
    } else if (rate < MIN_SAMPLE_RATE || rate > MAX_SAMPLE_RATE) {
        error = "sampleRate is 0 (the output's) or from " + std::to_string(MIN_SAMPLE_RATE) + " to " + std::to_string(MAX_SAMPLE_RATE);
        return false;
    }
    MicrophoneBackend* platform = microphoneBackend();
    const MicrophonePermission permission = platform->getPermission();
    if (permission != MicrophonePermission::Granted) {
        error = std::string("the microphone permission is ") + permissionName(permission) +
                (permission == MicrophonePermission::Undetermined ? ": call Microphone.requestPermission first" : "");
        return false;
    }
    // what an audio capture writes may hold the test source, never a person (S35 captures)
    if (platform->isRealDevice() && (AudioSystem::getOutputMode() == AudioOutputMode::Deterministic || AudioCapture::isActive())) {
        error = "no real microphone opens on the deterministic audio driver or while the audio is captured; "
                "feed the test source (audio_session action microphone)";
        return false;
    }

    closeMicrophoneRecording(StopReason::Stopped, false);
    const uint32_t frames = (uint32_t)std::ceil(options.seconds * rate);
    mic.buffer.allocate(frames + (options.loop ? MicrophoneBuffer::LOOP_MARGIN : 0), options.loop);
    uint32_t opened = (uint32_t)rate;
    std::string reason;
    const MicrophoneOpenResult result = platform->open(options.device, (uint32_t)rate, mic.buffer, opened, reason);
    if (result != MicrophoneOpenResult::Opened) {
        mic.buffer.release();
        mic.bufferFromDevice = false;
        error = reason.empty() ? "the microphone did not open" : reason;
        return false;
    }
    mic.recording = true;
    mic.bufferFromDevice = platform->isRealDevice();
    mic.sampleRate = (int)opened;
    mic.bufferSeconds = options.seconds;
    mic.stopReason = StopReason::None;
    mic.stopPending = false;
    return true;
}

void Microphone::stop(){
    closeMicrophoneRecording(StopReason::Stopped, false);
}

bool Microphone::isRecording(){
    return microphoneState().recording;
}

uint64_t Microphone::getPosition(){
    return microphoneState().buffer.getWritten();
}

double Microphone::getSeconds(){
    const MicrophoneState& mic = microphoneState();
    return mic.sampleRate > 0 ? (double)mic.buffer.getWritten() / mic.sampleRate : 0.0;
}

int Microphone::getSampleRate(){
    return microphoneState().sampleRate;
}

float Microphone::getLevel(){
    return microphoneState().recording ? microphoneState().buffer.getLevel() : 0.0f;
}

float Microphone::getPeak(){
    return microphoneState().recording ? microphoneState().buffer.getPeak() : 0.0f;
}

Microphone::StopReason Microphone::getStopReason(){
    return microphoneState().stopReason;
}

void Microphone::setOnStopped(StopCallback callback){
    microphoneState().onStopped = std::move(callback);
}

bool Microphone::hasOnStopped(){
    return (bool)microphoneState().onStopped;
}

std::string Microphone::createClip(const std::string& name, double fromSeconds, double lengthSeconds, std::string& error){
    MicrophoneState& mic = microphoneState();
    if (!mic.declared) {
        error = MICROPHONE_NOT_DECLARED;
        return "";
    }
    if (!validMicrophoneClipName(name)) {
        error = "a clip name is 1 to 64 letters, digits, '_', '-' or '.'";
        return "";
    }
    if (mic.sampleRate <= 0 || mic.buffer.getWritten() == 0) {
        error = "nothing is recorded: Microphone.start first";
        return "";
    }
    if (mic.bufferFromDevice && AudioCapture::isActive()) {
        error = "what a microphone recorded is not played while the audio is captured";
        return "";
    }
    if (!mic.clips.count(name) && (int)mic.clips.size() >= MAX_CLIPS) {
        error = "at most " + std::to_string(MAX_CLIPS) + " microphone clips: Microphone.releaseClip one";
        return "";
    }
    uint64_t first = 0, end = 0;
    mic.buffer.getReadable(first, end);
    uint64_t from = first;
    if (fromSeconds >= 0.0) {
        from = (uint64_t)std::llround(fromSeconds * mic.sampleRate);
        if (from < first) {
            error = "the recording before " + std::to_string((double)first / mic.sampleRate) + " s was recorded over";
            return "";
        }
    }
    if (from >= end) {
        error = "the recording is " + std::to_string((double)end / mic.sampleRate) + " s long";
        return "";
    }
    uint64_t count = end - from;
    if (lengthSeconds >= 0.0) count = std::min<uint64_t>(count, (uint64_t)std::llround(lengthSeconds * mic.sampleRate));
    if (count == 0) {
        error = "the clip would be empty";
        return "";
    }
    std::unique_ptr<float[]> samples(new float[count]);
    if (!mic.buffer.copy(from, (uint32_t)count, samples.get())) {
        error = "the recording went on over those frames: copy from later";
        return "";
    }
    auto wav = std::make_shared<SoLoud::Wav>();
    // the Wav takes the samples
    if (wav->loadRawWave(samples.release(), (unsigned int)count, (float)mic.sampleRate, 1, false, true) != SoLoud::SO_NO_ERROR) {
        error = "the clip was not made";
        return "";
    }
    const std::string filename = std::string(CLIP_PREFIX) + name;
    SoundPool::addMemoryClip(filename, std::move(wav));
    mic.clips[name] = {(double)count / mic.sampleRate, mic.bufferFromDevice};
    return filename;
}

bool Microphone::releaseClip(const std::string& name){
    MicrophoneState& mic = microphoneState();
    const std::string bare = name.compare(0, 11, CLIP_PREFIX) == 0 ? name.substr(11) : name;
    if (!mic.clips.erase(bare)) return false;
    SoundPool::removeMemoryClip(std::string(CLIP_PREFIX) + bare);
    return true;
}

std::vector<Microphone::ClipInfo> Microphone::getClips(){
    std::vector<ClipInfo> clips;
    for (const auto& [name, clip] : microphoneState().clips) clips.push_back({name, clip.seconds, clip.fromDevice});
    return clips;
}

Microphone::Status Microphone::getStatus(){
    const MicrophoneState& mic = microphoneState();
    Status status;
    status.declared = mic.declared;
    // read without making a platform layer: asking it is the game's call to make
    status.permission = !mic.declared ? MicrophonePermission::NotDeclared
                      : mic.backend ? mic.backend->getPermission() : MicrophonePermission::Undetermined;
    status.source = !mic.backend || mic.sampleRate == 0 ? "none" : mic.backend->isRealDevice() ? "device" : "test";
    status.recording = mic.recording;
    status.seconds = getSeconds();
    status.bufferSeconds = mic.bufferSeconds;
    status.loop = mic.buffer.isLooping();
    status.position = mic.buffer.getWritten();
    status.sampleRate = mic.sampleRate;
    status.level = getLevel();
    status.peak = getPeak();
    status.stopReason = mic.stopReason;
    status.clips = getClips();
    return status;
}

void Microphone::update(double unscaledSeconds){
    MicrophoneState& mic = microphoneState();
    if (!mic.recording && !mic.stopPending && mic.permissionCallbacks.empty()) return;

    if (mic.recording && mic.backend) {
        mic.backend->update(unscaledSeconds);
        if (mic.backend->isLost()) closeMicrophoneRecording(StopReason::DeviceLost, true);
        else if (mic.buffer.isFull()) closeMicrophoneRecording(StopReason::Full, true);
    }

    if (!mic.permissionCallbacks.empty()) {
        const MicrophonePermission permission = getPermission();
        if (permission != MicrophonePermission::Undetermined) {
            mic.asking = false;
            // a callback may ask again: it waits for the next answer
            std::vector<PermissionCallback> callbacks;
            callbacks.swap(mic.permissionCallbacks);
            for (PermissionCallback& callback : callbacks) callback(permission == MicrophonePermission::Granted, permission);
        }
    }

    if (mic.stopPending) {
        mic.stopPending = false;
        if (mic.onStopped) {
            StopCallback callback = mic.onStopped;
            callback(mic.stopReason);
        }
    }
}

void Microphone::onPause(){
    closeMicrophoneRecording(StopReason::Paused, true);
}

void Microphone::shutdown(StopReason reason){
    MicrophoneState& mic = microphoneState();
    closeMicrophoneRecording(reason, false);
    forgetCallbacks();
    for (const auto& [name, clip] : mic.clips) SoundPool::removeMemoryClip(std::string(CLIP_PREFIX) + name);
    mic.clips.clear();
    mic.buffer.release();
    mic.bufferFromDevice = false;
    mic.sampleRate = 0;
    mic.bufferSeconds = 0.0;
    mic.stopPending = false;
    mic.stopReason = StopReason::None;
    mic.asking = false;
    mic.backend.reset();
}

void Microphone::forgetCallbacks(){
    MicrophoneState& mic = microphoneState();
    mic.permissionCallbacks.clear();
    mic.onStopped = nullptr;
}

#if JASPERENGINE_AUDIO_CAPTURE
void Microphone::setBackendForTesting(std::unique_ptr<MicrophoneBackend> newBackend){
    MicrophoneState& mic = microphoneState();
    closeMicrophoneRecording(StopReason::Stopped, false);
    mic.backend = std::move(newBackend);
}

void Microphone::feedTestSource(const TestFeed& feed){
    MicrophoneState& mic = microphoneState();
    if (auto* test = dynamic_cast<TestMicrophone*>(mic.backend.get())) {
        test->setFeed(feed);
        return;
    }
    // a real device stops: the rest of the Play hears only the test source
    closeMicrophoneRecording(StopReason::Stopped, false);
    mic.buffer.release();
    mic.bufferFromDevice = false;
    mic.sampleRate = 0;
    mic.backend = std::make_unique<TestMicrophone>(feed);
}

void Microphone::setTestPermission(MicrophonePermission permission){
    MicrophoneState& mic = microphoneState();
    if (!dynamic_cast<TestMicrophone*>(mic.backend.get())) feedTestSource(TestFeed());
    static_cast<TestMicrophone*>(mic.backend.get())->setPermission(permission);
}

bool Microphone::isTestSource(){
    return dynamic_cast<TestMicrophone*>(microphoneState().backend.get()) != nullptr;
}
#endif
