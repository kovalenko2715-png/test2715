// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The capture device of the desktop, Android and Apple microphones: miniaudio's, through the SoLoud
// backend that already plays the game's audio (engine/libs/soloud, its patch ledger).

#include "MicrophoneBackend.h"
#include "MicrophoneBuffer.h"

#include "soloud.h"

using namespace jasperengine;

namespace {

    void microphoneDeviceWrite(void* user, const float* frames, unsigned int count) {
        static_cast<MicrophoneBuffer*>(user)->write(frames, count);
    }

    void microphoneDeviceName(void* user, const char* name, int) {
        if (name) static_cast<std::vector<std::string>*>(user)->push_back(name);
    }

}

std::vector<std::string> microphonedevice::list(){
    std::vector<std::string> names;
    SoLoud::miniaudio_capture_devices(&microphoneDeviceName, &names);
    return names;
}

MicrophoneOpenResult microphonedevice::open(const std::string& device, uint32_t sampleRate, MicrophoneBuffer& buffer, uint32_t& openedRate,
                                            std::string& error){
    unsigned int rate = 0;
    const int result = SoLoud::miniaudio_capture_open(device.empty() ? nullptr : device.c_str(), sampleRate, &microphoneDeviceWrite, &buffer, &rate);
    switch (result) {
        case SoLoud::CAPTURE_OK:
            openedRate = rate > 0 ? rate : sampleRate;
            return MicrophoneOpenResult::Opened;
        case SoLoud::CAPTURE_DENIED:
            error = "the system denied the microphone (its privacy settings)";
            return MicrophoneOpenResult::Denied;
        case SoLoud::CAPTURE_NO_DEVICE:
            error = device.empty() ? "no microphone is connected" : "no microphone named \"" + device + "\"";
            return MicrophoneOpenResult::NoDevice;
        case SoLoud::CAPTURE_NOT_IMPLEMENTED:
            error = "this build has no capture device";
            return MicrophoneOpenResult::Failed;
        default:
            error = "the microphone did not open";
            return MicrophoneOpenResult::Failed;
    }
}

bool microphonedevice::isLost(){
    return SoLoud::miniaudio_capture_lost() != 0;
}

void microphonedevice::close(){
    SoLoud::miniaudio_capture_close();
}
