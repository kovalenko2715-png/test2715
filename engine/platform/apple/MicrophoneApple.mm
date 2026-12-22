// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The microphone of macOS and iOS (docs/specs/microphone-capture.md R11-R12; exports, the Xcode
// workspace's engine targets and the macOS editor). The device is miniaudio's Core Audio capture.
// macOS asks with AVCaptureDevice: the prompt names the app (the editor itself in its Play) and
// needs NSMicrophoneUsageDescription in its Info.plist. iOS calls no microphone API of its own: the
// export adds the session bridge (platform/apple/ios/MicrophoneSessionIOS.m) to a game that declares
// microphone use, and the bridge registers here; a game without it has no microphone.

#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>
#include <TargetConditionals.h>

#include "Log.h"
#include "audio/MicrophoneBackend.h"

using namespace jasperengine;

#if TARGET_OS_IOS
extern "C" {
    // what the bridge gives: 0 undetermined, 1 granted, 2 denied; begin switches the audio session
    // to record (1 done), end puts back what the game had
    typedef struct JasperMicrophoneSession {
        int (*permission)(void);
        void (*request)(void);
        int (*begin)(void);
        void (*end)(void);
    } JasperMicrophoneSession;

    void jasperengine_microphone_register_session(const JasperMicrophoneSession* session);
}

namespace {
    const JasperMicrophoneSession* registeredSession = nullptr;
}

void jasperengine_microphone_register_session(const JasperMicrophoneSession* session){
    registeredSession = session;
}
#endif

namespace {

    class AppleMicrophone : public MicrophoneBackend {
    public:
        MicrophonePermission getPermission() override {
#if TARGET_OS_IOS
            if (!registeredSession) {
                static bool warned = false;
                if (!warned) {
                    warned = true;
                    Log::warn("Microphone: this iOS build has no microphone session; export it with a Microphone Usage Description");
                }
                return MicrophonePermission::Unavailable;
            }
            const int state = registeredSession->permission();
            return state == 1 ? MicrophonePermission::Granted : state == 2 ? MicrophonePermission::Denied : MicrophonePermission::Undetermined;
#else
            switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
                case AVAuthorizationStatusAuthorized: return MicrophonePermission::Granted;
                case AVAuthorizationStatusNotDetermined: return MicrophonePermission::Undetermined;
                default: return MicrophonePermission::Denied;
            }
#endif
        }

        void requestPermission() override {
#if TARGET_OS_IOS
            if (registeredSession) registeredSession->request();
#else
            // the answer is read back through authorizationStatusForMediaType
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) { (void)granted; }];
#endif
        }

        std::vector<std::string> getDevices() override {
#if TARGET_OS_IOS
            return {"Default"};
#else
            return microphonedevice::list();
#endif
        }

        MicrophoneOpenResult open(const std::string& device, uint32_t sampleRate, MicrophoneBuffer& buffer, uint32_t& openedRate,
                                  std::string& error) override {
#if TARGET_OS_IOS
            (void)device;
            if (!registeredSession || !registeredSession->begin()) {
                error = "the audio session did not switch to record";
                return MicrophoneOpenResult::Failed;
            }
            const MicrophoneOpenResult result = microphonedevice::open("", sampleRate, buffer, openedRate, error);
            if (result != MicrophoneOpenResult::Opened) registeredSession->end();
            else sessionBegun = true;
            return result;
#else
            return microphonedevice::open(device, sampleRate, buffer, openedRate, error);
#endif
        }

        bool isLost() override { return microphonedevice::isLost(); }

        void close() override {
            microphonedevice::close();
#if TARGET_OS_IOS
            if (sessionBegun && registeredSession) registeredSession->end();
            sessionBegun = false;
#endif
        }

    private:
#if TARGET_OS_IOS
        bool sessionBegun = false;
#endif
    };

}

std::unique_ptr<MicrophoneBackend> jasperengine::createPlatformMicrophoneBackend(){
    return std::make_unique<AppleMicrophone>();
}

#endif
