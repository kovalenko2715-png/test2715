// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MICROPHONE_H
#define MICROPHONE_H

#include "Export.h"
#include "MicrophoneBackend.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine {

    // Microphone capture (docs/specs/microphone-capture.md): Unity's Microphone with a permission of
    // its own. Off unless the project declares microphone use (Project Settings > Player >
    // Microphone Usage Description): then every call answers not_declared and no platform API is
    // touched. One recording at a time, mono, into a buffer of at most MAX_SECONDS; createClip copies
    // what it holds into a clip an AudioSource plays ("microphone:<name>"). Nothing recorded is
    // written to disk or logged, and no call hands its samples back. Main thread.
    class JASPERENGINE_API Microphone {
    public:
        static constexpr int MAX_SECONDS = 60;
        static constexpr int MAX_CLIPS = 8;
        static constexpr int MIN_SAMPLE_RATE = 8000;
        static constexpr int MAX_SAMPLE_RATE = 48000;
        static constexpr const char* CLIP_PREFIX = "microphone:";

        enum class StopReason { None, Stopped, Paused, DeviceLost, Full, PlayStopped };

        static const char* permissionName(MicrophonePermission permission);
        static const char* stopReasonName(StopReason reason);

        // Project Settings > Player > Microphone Usage Description is not empty (the player's
        // game.json, the editor's Play)
        static void setDeclared(bool declared);
        static bool isDeclared();

        static MicrophonePermission getPermission();
        // the OS prompt when the permission is undetermined; callback(granted, permission) on a
        // later frame, also when the answer was known already
        using PermissionCallback = std::function<void(bool granted, MicrophonePermission permission)>;
        static void requestPermission(PermissionCallback callback);
        // the microphones' names, the default first (empty when undeclared or not granted)
        static std::vector<std::string> getDevices();

        struct StartOptions {
            std::string device;          // "" the default
            double seconds = 10.0;       // the buffer, up to MAX_SECONDS
            bool loop = false;           // keep the last `seconds` (else stop when full)
            int sampleRate = 0;          // 0: the audio output's rate
        };
        // a recording in progress is replaced; false and the reason when nothing records
        static bool start(const StartOptions& options, std::string& error);
        static void stop();
        static bool isRecording();
        // frames recorded since start (in a loop, those recorded over too)
        static uint64_t getPosition();
        static double getSeconds();
        static int getSampleRate();
        // the last block's RMS and largest magnitude, 0..1 (0 while not recording)
        static float getLevel();
        static float getPeak();
        // why the last recording ended (None while one records or before any)
        static StopReason getStopReason();
        // on the frame after a recording ended by itself or by a pause (not after stop())
        using StopCallback = std::function<void(StopReason reason)>;
        static void setOnStopped(StopCallback callback);
        static bool hasOnStopped();

        // Copies `lengthSeconds` (< 0: to the end) of the last recording from `fromSeconds` (< 0:
        // its first frame still held) into clip "microphone:<name>", replacing one of that name;
        // its name for AudioSource.loadSound, or "" and the reason
        static std::string createClip(const std::string& name, double fromSeconds, double lengthSeconds, std::string& error);
        static bool releaseClip(const std::string& name);

        struct ClipInfo {
            std::string name;
            double seconds = 0.0;
            bool fromDevice = false;
        };
        static std::vector<ClipInfo> getClips();

        // what an agent may read (levels and lengths, never samples)
        struct Status {
            bool declared = false;
            MicrophonePermission permission = MicrophonePermission::NotDeclared;
            const char* source = "none";   // none, device, test
            bool recording = false;
            double seconds = 0.0;
            double bufferSeconds = 0.0;
            bool loop = false;
            uint64_t position = 0;
            int sampleRate = 0;
            float level = 0.0f;
            float peak = 0.0f;
            StopReason stopReason = StopReason::None;
            std::vector<ClipInfo> clips;
        };
        static Status getStatus();

        // each frame (Engine): permission answers, a device that stopped, a full buffer, the test source
        static void update(double unscaledSeconds);
        // the app went to the background (mobile OSes stop capture there)
        static void onPause();
        // the end of a Play or of the game: the recording stops, its clips and callbacks go
        static void shutdown(StopReason reason);
        // before the Lua state closes: no callback may outlive it
        static void forgetCallbacks();

#if JASPERENGINE_AUDIO_CAPTURE
        // TEST-ONLY seams (the unit tests, audio_session's microphone action): a platform layer of
        // the test's, and a generated source in place of the device for the rest of the Play
        static void setBackendForTesting(std::unique_ptr<MicrophoneBackend> backend);
        struct TestFeed {
            double frequency = 440.0;
            float level = 0.5f;          // a sine's amplitude
            double seconds = 0.0;        // then silence (0: no end)
            std::vector<float> samples;  // instead of the sine, at samplesRate, then silence
            uint32_t samplesRate = 0;
        };
        static void feedTestSource(const TestFeed& feed);
        static void setTestPermission(MicrophonePermission permission);
        static bool isTestSource();
#endif
    };

}

#endif //MICROPHONE_H
