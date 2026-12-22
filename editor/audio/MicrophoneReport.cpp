// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "MicrophoneReport.h"

#include <cmath>

using namespace jasperengine;

namespace {

    // levels rounded: what an agent compares against a threshold, not a signal to rebuild
    double microphoneRounded(double value) {
        return std::round(value * 10000.0) / 10000.0;
    }

}

nlohmann::json editor::microphoneReport(const Microphone::Status& status){
    nlohmann::json clips = nlohmann::json::array();
    for (const Microphone::ClipInfo& clip : status.clips) {
        clips.push_back({{"name", std::string(Microphone::CLIP_PREFIX) + clip.name}, {"seconds", microphoneRounded(clip.seconds)},
                         {"source", clip.fromDevice ? "device" : "test"}});
    }
    return {{"declared", status.declared},
            {"permission", Microphone::permissionName(status.permission)},
            {"source", status.source},
            {"recording", status.recording},
            {"seconds", microphoneRounded(status.seconds)},
            {"buffer_seconds", microphoneRounded(status.bufferSeconds)},
            {"loop", status.loop},
            {"position", status.position},
            {"sample_rate", status.sampleRate},
            {"level", microphoneRounded(status.level)},
            {"peak", microphoneRounded(status.peak)},
            {"stop_reason", Microphone::stopReasonName(status.stopReason)},
            {"clips", clips}};
}
