// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MICROPHONEREPORT_H
#define MICROPHONEREPORT_H

#include "audio/Microphone.h"

#include "json.hpp"

namespace jasperengine::editor {

    // What audio_session's microphone action returns (docs/specs/microphone-capture.md R21): the
    // permission, the source, levels and lengths. Built from Microphone::Status alone, which holds
    // no sample, so no result carries what a microphone heard.
    nlohmann::json microphoneReport(const Microphone::Status& status);

}

#endif //MICROPHONEREPORT_H
