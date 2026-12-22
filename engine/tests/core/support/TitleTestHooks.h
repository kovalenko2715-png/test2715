// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "Export.h"

#include <string>

namespace jasperengine::titleanim {
    // AC6's red control uses wrapped local time. Set the flag before other threads sample.
    JASPERENGINE_API void setMarkerPassSplitDisabledForTesting(bool disabled);
}

namespace jasperengine::titleart::tfx {
    // D14 forces the headroom on every render. Zero restores the device default.
    JASPERENGINE_API void setLightHeadroomForTesting(float headroom);
}

namespace jasperengine::titleart {
    // Reload the index under root/je-titleart. An empty root restores the assets directory.
    JASPERENGINE_API void resetTitleCookedIndexForTesting(const std::string& root = std::string());
}
