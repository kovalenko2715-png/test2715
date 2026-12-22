// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Web's microphone (docs/specs/microphone-capture.md R13): getUserMedia. The browser shows its own
// prompt and indicator; a page that is not a secure context (https or localhost) has no microphone. The
// permission request opens a stream and stops its tracks at once, so the indicator shows only while a
// recording runs. A recording is its own AudioContext at the asked rate: the stream through a
// ScriptProcessorNode (the main thread, as miniaudio's Web playback) into the buffer, its output
// silenced. Stopping stops the tracks and closes the context. The JavaScript is inline (EM_JS), as
// the engine's other Web code. (miniaudio's own Web capture leaves the stream's tracks running.)

#include "audio/MicrophoneBackend.h"
#include "audio/MicrophoneBuffer.h"

#include <emscripten.h>

using namespace jasperengine;

namespace {
    MicrophoneBuffer* microphoneWebBuffer = nullptr;
    float microphoneWebStaging[4096];
}

extern "C" {
    // the staging block JavaScript copies a callback's frames to
    EMSCRIPTEN_KEEPALIVE float* jasperengine_microphone_web_staging() {
        return microphoneWebStaging;
    }

    EMSCRIPTEN_KEEPALIVE void jasperengine_microphone_web_frames(int count) {
        if (microphoneWebBuffer && count > 0) microphoneWebBuffer->write(microphoneWebStaging, (uint32_t)(count > 4096 ? 4096 : count));
    }
}

// 0 undetermined, 1 granted, 2 denied, 3 unavailable
EM_JS(int, jasper_microphone_permission, (), {
    if (!window.isSecureContext || !navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) return 3;
    if (!Module.jasperMicrophone) {
        var mic = { state: 0, asking: false, recording: null };
        Module.jasperMicrophone = mic;
        // a permission the page has from an earlier visit: no prompt needed
        if (navigator.permissions && navigator.permissions.query) {
            navigator.permissions.query({ name: 'microphone' }).then(function(status) {
                var read = function() {
                    if (status.state === 'granted') mic.state = 1;
                    else if (status.state === 'denied') mic.state = 2;
                };
                read();
                status.onchange = read;
            }, function() {});
        }
    }
    return Module.jasperMicrophone.state;
});

EM_JS(void, jasper_microphone_request, (), {
    var mic = Module.jasperMicrophone;
    if (!mic || mic.asking || mic.state !== 0) return;
    mic.asking = true;
    navigator.mediaDevices.getUserMedia({ audio: true, video: false }).then(function(stream) {
        stream.getTracks().forEach(function(track) { track.stop(); });
        mic.state = 1;
        mic.asking = false;
    }, function(error) {
        // NotAllowedError (the user or the page's policy refused), NotFoundError (no microphone)
        mic.state = (error && error.name === 'NotFoundError') ? 3 : 2;
        mic.asking = false;
    });
});

// starts a recording at `rate`; 0 when no AudioContext opens at that rate
EM_JS(int, jasper_microphone_open, (int rate), {
    var mic = Module.jasperMicrophone;
    if (!mic) return 0;
    var context;
    try {
        context = new (window.AudioContext || window.webkitAudioContext)({ sampleRate: rate });
    } catch (e) {
        return 0;
    }
    var recording = { context: context, stream: null, source: null, node: null, mute: null, lost: false, closed: false };
    mic.recording = recording;
    var staging = _jasperengine_microphone_web_staging();
    navigator.mediaDevices.getUserMedia({ audio: true, video: false }).then(function(stream) {
        if (recording.closed) {
            stream.getTracks().forEach(function(track) { track.stop(); });
            return;
        }
        recording.stream = stream;
        stream.getTracks().forEach(function(track) { track.onended = function() { recording.lost = true; }; });
        recording.source = context.createMediaStreamSource(stream);
        recording.node = context.createScriptProcessor(2048, 1, 1);
        recording.node.onaudioprocess = function(event) {
            if (recording.closed) return;
            var input = event.inputBuffer.getChannelData(0);
            var count = Math.min(input.length, 4096);
            HEAPF32.set(input.subarray(0, count), staging >> 2);
            _jasperengine_microphone_web_frames(count);
        };
        recording.mute = context.createGain();
        recording.mute.gain.value = 0;
        recording.source.connect(recording.node);
        recording.node.connect(recording.mute);
        recording.mute.connect(context.destination);
        if (context.state === 'suspended') context.resume().catch(function() {});
    }, function() {
        recording.lost = true;
    });
    return 1;
});

EM_JS(int, jasper_microphone_lost, (), {
    var mic = Module.jasperMicrophone;
    return mic && mic.recording && mic.recording.lost ? 1 : 0;
});

EM_JS(void, jasper_microphone_close, (), {
    var mic = Module.jasperMicrophone;
    if (!mic || !mic.recording) return;
    var recording = mic.recording;
    mic.recording = null;
    recording.closed = true;
    if (recording.node) recording.node.onaudioprocess = null;
    if (recording.source) recording.source.disconnect();
    if (recording.node) recording.node.disconnect();
    if (recording.mute) recording.mute.disconnect();
    if (recording.stream) recording.stream.getTracks().forEach(function(track) { track.stop(); });
    recording.context.close().catch(function() {});
});

namespace {

    class WebMicrophone : public MicrophoneBackend {
    public:
        MicrophonePermission getPermission() override {
            switch (jasper_microphone_permission()) {
                case 1: return MicrophonePermission::Granted;
                case 2: return MicrophonePermission::Denied;
                case 3: return MicrophonePermission::Unavailable;
                default: return MicrophonePermission::Undetermined;
            }
        }

        void requestPermission() override { jasper_microphone_request(); }

        std::vector<std::string> getDevices() override {
            // the browser picks the device (its own settings)
            return {"Default"};
        }

        MicrophoneOpenResult open(const std::string&, uint32_t sampleRate, MicrophoneBuffer& buffer, uint32_t& openedRate,
                                  std::string& error) override {
            microphoneWebBuffer = &buffer;
            if (!jasper_microphone_open((int)sampleRate)) {
                microphoneWebBuffer = nullptr;
                error = "the browser opened no audio context at " + std::to_string(sampleRate) + " Hz";
                return MicrophoneOpenResult::Failed;
            }
            openedRate = sampleRate;
            return MicrophoneOpenResult::Opened;
        }

        bool isLost() override { return jasper_microphone_lost() != 0; }

        void close() override {
            jasper_microphone_close();
            microphoneWebBuffer = nullptr;
        }
    };

}

std::unique_ptr<MicrophoneBackend> jasperengine::createPlatformMicrophoneBackend(){
    return std::make_unique<WebMicrophone>();
}
