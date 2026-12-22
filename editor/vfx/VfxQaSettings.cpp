// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxQaSettings.h"

using namespace jasperengine::editor;

const std::vector<vfxedit::VfxQaField>& jasperengine::editor::vfxedit::vfxQaFields() {
    using S = vfxedit::VfxQaSettings;
    static const std::vector<vfxedit::VfxQaField> fields = {
        {"vfx.qa.overdraw_mobile", "overdrawMobile", "Overdraw Layers Mobile", "Peak layers of a Visual Effect over a pixel that warn on mobile; twice as many fail.", &S::overdrawMobile, nullptr, 1, 256},
        {"vfx.qa.overdraw_web", "overdrawWeb", "Overdraw Layers Web", "Peak layers of a Visual Effect over a pixel that warn on the web; twice as many fail.", &S::overdrawWeb, nullptr, 1, 256},
        {"vfx.qa.overdraw_desktop", "overdrawDesktop", "Overdraw Layers Desktop", "Peak layers of a Visual Effect over a pixel that warn on desktop; twice as many fail.", &S::overdrawDesktop, nullptr, 1, 256},
        {"vfx.qa.draw_calls_mobile", "drawCallsMobile", "Draw Calls Mobile", "Draws one Visual Effect may add to a frame on mobile; twice as many fail.", nullptr, &S::drawCallsMobile, 1, 1000},
        {"vfx.qa.draw_calls_web", "drawCallsWeb", "Draw Calls Web", "Draws one Visual Effect may add to a frame on the web; twice as many fail.", nullptr, &S::drawCallsWeb, 1, 1000},
        {"vfx.qa.draw_calls_desktop", "drawCallsDesktop", "Draw Calls Desktop", "Draws one Visual Effect may add to a frame on desktop; twice as many fail.", nullptr, &S::drawCallsDesktop, 1, 1000},
        {"vfx.qa.cpu_ms_mobile", "cpuMsMobile", "CPU Budget Mobile (ms)", "Estimated evaluation and draw preparation one Visual Effect may take a frame on mobile.", &S::cpuMsMobile, nullptr, 0.01, 16},
        {"vfx.qa.cpu_ms_web", "cpuMsWeb", "CPU Budget Web (ms)", "Estimated evaluation and draw preparation one Visual Effect may take a frame on the web.", &S::cpuMsWeb, nullptr, 0.01, 16},
        {"vfx.qa.cpu_ms_desktop", "cpuMsDesktop", "CPU Budget Desktop (ms)", "Estimated evaluation and draw preparation one Visual Effect may take a frame on desktop.", &S::cpuMsDesktop, nullptr, 0.01, 16},
        {"vfx.qa.blown_out_percent", "blownOutPercent", "Blown Out (%)", "Share of the covered pixels at display white that warns.", &S::blownOutPercent, nullptr, 1, 100},
        {"vfx.qa.invisible_percent", "invisiblePercent", "Invisible Below (%)", "A frame whose effect covers less of the view than this counts as blank.", &S::invisiblePercent, nullptr, 0, 10},
        {"vfx.qa.loop_seam_percent", "loopSeamPercent", "Loop Seam (%)", "Change of the covered share of the view across a loop's wrap that warns.", &S::loopSeamPercent, nullptr, 0.1, 100},
        {"vfx.qa.flash_rate", "flashRate", "Flash Rate (per s)", "Flashes and Impact Frames in any one second above which the check warns.", &S::flashRate, nullptr, 0.5, 30},
        {"vfx.qa.shake_amplitude", "shakeAmplitude", "Shake Amplitude", "A Screen layer's shake amplitude (world units) above which the check warns.", &S::shakeAmplitude, nullptr, 0.01, 5},
        {"vfx.qa.bake_mib_mobile", "bakeMibMobile", "Bake Size Mobile (MiB)", "A Baked sheet's cook size that warns on mobile; twice as much fails.", &S::bakeMibMobile, nullptr, 0.5, 1024},
        {"vfx.qa.bake_mib_web", "bakeMibWeb", "Bake Size Web (MiB)", "A Baked sheet's cook size that warns on the web; twice as much fails.", &S::bakeMibWeb, nullptr, 0.5, 1024},
        {"vfx.qa.bake_mib_desktop", "bakeMibDesktop", "Bake Size Desktop (MiB)", "A Baked sheet's cook size that warns on desktop; twice as much fails.", &S::bakeMibDesktop, nullptr, 0.5, 1024},
        {"vfx.qa.fix_rounds", "fixRounds", "Fix Rounds", "Consecutive failures of a check after which an agent stops and reports.", nullptr, &S::fixRounds, 1, 10},
    };
    return fields;
}

bool jasperengine::editor::vfxedit::VfxQaSettings::operator==(const VfxQaSettings& other) const {
    for (const vfxedit::VfxQaField& field : vfxedit::vfxQaFields()) {
        if (field.real && this->*field.real != other.*field.real) return false;
        if (field.whole && this->*field.whole != other.*field.whole) return false;
    }
    return true;
}
