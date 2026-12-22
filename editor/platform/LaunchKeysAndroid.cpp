// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
// Android has no launch-time modifier-key state to read (the process starts from
// the activity, not from a key press), so Shift-open-the-hub has no equivalent
// here and this honestly answers false.

#include "platform/LaunchKeys.h"

bool jasperengine::editor::platform::shiftHeld() {
    return false;
}
