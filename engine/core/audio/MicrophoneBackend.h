// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MICROPHONEBACKEND_H
#define MICROPHONEBACKEND_H

#include "Export.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine {

    class MicrophoneBuffer;

    // Unity's names where it has them (Application.HasUserAuthorization, Android's Permission)
    enum class MicrophonePermission {
        Undetermined,   // never asked: requestPermission shows the OS prompt
        Granted,
        Denied,
        NotDeclared,    // Project Settings > Player > Microphone Usage Description is empty
        Unavailable     // no microphone API here (an insecure web page, no device support)
    };

    enum class MicrophoneOpenResult { Opened, Denied, NoDevice, Failed };

    // A platform's microphone (docs/specs/microphone-capture.md R8-R14): its permission and its
    // device. Main thread; only the device's audio thread writes the buffer. Microphone makes one
    // only once a game that declares microphone use calls it.
    class JASPERENGINE_API MicrophoneBackend {
    public:
        virtual ~MicrophoneBackend() = default;

        virtual MicrophonePermission getPermission() = 0;
        // shows the OS prompt when the permission is Undetermined; the answer is getPermission's later
        virtual void requestPermission() = 0;
        // the devices' names, the default first
        virtual std::vector<std::string> getDevices() = 0;
        // opens a device ("" the default) and starts writing what it hears to buffer, at
        // sampleRate when it can (openedRate: the rate it writes)
        virtual MicrophoneOpenResult open(const std::string& device, uint32_t sampleRate, MicrophoneBuffer& buffer,
                                          uint32_t& openedRate, std::string& error) = 0;
        // the open device stopped by itself (unplugged, taken by the OS)
        virtual bool isLost() = 0;
        // no write reaches the buffer after this returns
        virtual void close() = 0;
        // false for the test source alone: nothing it records comes from a person
        virtual bool isRealDevice() const { return true; }
        // the frames of the main thread's frame (the test source writes its frames here)
        virtual void update(double /*unscaledSeconds*/) {}
    };

    // this platform's (engine/platform/*/Microphone*, core/audio/MicrophoneDesktop.cpp)
    std::unique_ptr<MicrophoneBackend> createPlatformMicrophoneBackend();

    // the miniaudio capture device the desktop, Android and Apple backends share (MicrophoneDevice.cpp)
    namespace microphonedevice {
        std::vector<std::string> list();
        MicrophoneOpenResult open(const std::string& device, uint32_t sampleRate, MicrophoneBuffer& buffer, uint32_t& openedRate,
                                  std::string& error);
        bool isLost();
        void close();
    }

}

#endif //MICROPHONEBACKEND_H
