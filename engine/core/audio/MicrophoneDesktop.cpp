// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Windows, Linux and the other desktops: no permission API. The permission is Granted until the
// system refuses the device (Windows' microphone privacy switch), then Denied for the run.

#include "MicrophoneBackend.h"

using namespace jasperengine;

namespace {

    class DesktopMicrophone : public MicrophoneBackend {
    public:
        MicrophonePermission getPermission() override {
            return denied ? MicrophonePermission::Denied : MicrophonePermission::Granted;
        }

        void requestPermission() override {}

        std::vector<std::string> getDevices() override {
            return microphonedevice::list();
        }

        MicrophoneOpenResult open(const std::string& device, uint32_t sampleRate, MicrophoneBuffer& buffer, uint32_t& openedRate,
                                  std::string& error) override {
            const MicrophoneOpenResult result = microphonedevice::open(device, sampleRate, buffer, openedRate, error);
            if (result == MicrophoneOpenResult::Denied) denied = true;
            return result;
        }

        bool isLost() override { return microphonedevice::isLost(); }
        void close() override { microphonedevice::close(); }

    private:
        bool denied = false;
    };

}

std::unique_ptr<MicrophoneBackend> jasperengine::createPlatformMicrophoneBackend(){
    return std::make_unique<DesktopMicrophone>();
}
