// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
// Android: an app sandbox cannot read other windows' pixels and there is no system
// colour sampler to borrow, so the screen eyedropper reports itself unsupported
// everywhere (begin's `why` is what the colour picker shows), as the macOS live
// session does. Reading the editor's own surface back is a later, separate feature.

#include "platform/ScreenColor.h"

#include <cstring>

using namespace jasperengine::editor;

bool screencolor::liveSupported() {
    return false;
}

bool screencolor::waylandSession() {
    return false;
}

bool screencolor::begin(std::string& why) {
    why = "the screen eyedropper is not available on Android";
    return false;
}

void screencolor::end() {
}

bool screencolor::active() {
    return false;
}

bool screencolor::cursor(int& x, int& y) {
    x = 0;
    y = 0;
    return false;
}

bool screencolor::read9x9(int, int, uint8_t rgb[kLoupePixels * 3]) {
    std::memset(rgb, 0, kLoupePixels * 3);
    return false;
}

screencolor::Button screencolor::pollButton() {
    return Button::Idle;
}

bool screencolor::toWindow(void*, int, int, float&, float&) {
    return false;
}

bool screencolor::pickOnceSupported() {
    return false;
}

void screencolor::pickOnce(std::function<void(bool, float, float, float)> done) {
    if (done) done(false, 0.0f, 0.0f, 0.0f);
}
