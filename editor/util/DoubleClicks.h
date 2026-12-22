// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract
// - Purpose: a double click is counted by when the user pressed, not by when the editor's frames
//   got to the presses. ImGui counts repeated clicks from its frame clock (the sum of DeltaTime),
//   and its event queue gives each press and release a frame of its own: two frames over
//   io.MouseDoubleClickTime between the presses (a loaded editor) lose a quick double click, so a
//   Project window entry does not open, a drag field does not become a text field.
// - Fed by the platform backends with each button press as the OS stamped it: Linux the X server's
//   event time (BackendLinux.cpp), Windows the message time (BackendWin.cpp), macOS the event's
//   timestamp and its own clickCount (BackendMac.mm). apply() runs right after ImGui::NewFrame(): for
//   each press ImGui took this frame it sets io.MouseClickedCount (and MouseClickedLastCount,
//   MouseDoubleClicked) from the OS's times, the system's double-click time and ImGui's distance.
//   A press no backend reported (an injected one) keeps ImGui's own count.
// - The system's double-click time: Windows GetDoubleClickTime, macOS NSEvent.doubleClickInterval
//   (both also set io.MouseDoubleClickTime); Linux has no system-wide one, so ImGui's 0.3 s.
// - Thread-safety: main thread only (the backends' event handlers and the UI run there).

#pragma once

#include <cstdint>

struct ImGuiIO;

namespace jasperengine::editor {

    class DoubleClicks {
    public:
        // A press of ImGui's mouse button `button`, `seconds` on the OS's event clock; `clickCount`
        // is the OS's own count of it (NSEvent.clickCount), 0 when the OS has none; x, y in ImGui's
        // mouse coordinates
        static void press(int button, double seconds, float x, float y, int clickCount = 0);
        // A 32-bit millisecond event clock (X11 Time, Win32 message time) as seconds that keep
        // counting past its wrap
        static double fromMilliseconds(uint32_t milliseconds);
        // After ImGui::NewFrame(): the counts of the presses ImGui took this frame (see the contract)
        static void apply(ImGuiIO& io);
        // drops every pending and remembered press (tests, a backend shutting down)
        static void reset();
    };

}
