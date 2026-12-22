// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "util/DoubleClicks.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <deque>

namespace jasperengine::editor {

namespace {

struct ClickPress {
    double seconds = 0.0;
    float x = 0.0f;
    float y = 0.0f;
    int clickCount = 0;
};

struct ClickButton {
    std::deque<ClickPress> pending;   // reported, not yet taken by ImGui (its queue's order)
    ClickPress last;
    int lastCount = 0;                // 0: no press counted yet
};

struct ClickFeed {
    ClickButton buttons[ImGuiMouseButton_COUNT];
    bool clockStarted = false;
    uint32_t lastMilliseconds = 0;
    double clockSeconds = 0.0;
};

ClickFeed& clickFeed() {
    static ClickFeed instance;
    return instance;
}

// the presses of `button` still in ImGui's event queue (not taken by a frame yet)
size_t queuedPresses(int button) {
    const ImGuiContext* context = ImGui::GetCurrentContext();
    if (!context) return 0;
    size_t count = 0;
    for (const ImGuiInputEvent& event : context->InputEventsQueue) {
        if (event.Type == ImGuiInputEventType_MouseButton && event.MouseButton.Button == button && event.MouseButton.Down) count++;
    }
    return count;
}

}

void DoubleClicks::press(int button, double seconds, float x, float y, int clickCount) {
    if (button < 0 || button >= ImGuiMouseButton_COUNT) return;
    std::deque<ClickPress>& pending = clickFeed().buttons[button].pending;
    pending.push_back({seconds, x, y, clickCount});
    // (a backend that reports presses ImGui never gets: the oldest go, the queue sync below keeps up)
    if (pending.size() > 64) pending.pop_front();
}

double DoubleClicks::fromMilliseconds(uint32_t milliseconds) {
    ClickFeed& f = clickFeed();
    if (f.clockStarted) f.clockSeconds += static_cast<uint32_t>(milliseconds - f.lastMilliseconds) / 1000.0;
    f.clockStarted = true;
    f.lastMilliseconds = milliseconds;
    return f.clockSeconds;
}

void DoubleClicks::apply(ImGuiIO& io) {
    for (int button = 0; button < ImGuiMouseButton_COUNT; button++) {
        ClickButton& b = clickFeed().buttons[button];
        if (io.MouseClicked[button] && !b.pending.empty()) {
            const ClickPress press = b.pending.front();
            b.pending.pop_front();
            int count = press.clickCount;
            if (count <= 0) {
                const float dx = press.x - b.last.x;
                const float dy = press.y - b.last.y;
                const double since = press.seconds - b.last.seconds;
                const bool repeated = b.lastCount > 0 && since >= 0.0 && since < io.MouseDoubleClickTime &&
                                      dx * dx + dy * dy < io.MouseDoubleClickMaxDist * io.MouseDoubleClickMaxDist;
                count = repeated ? b.lastCount + 1 : 1;
            }
            b.last = press;
            b.lastCount = count;
            io.MouseClickedCount[button] = static_cast<ImU16>(count);
            io.MouseClickedLastCount[button] = static_cast<ImU16>(count);
            io.MouseDoubleClicked[button] = count == 2;
        }
        // presses ImGui dropped (its queue cleared) or took without a click: only those still queued wait
        const size_t queued = queuedPresses(button);
        while (b.pending.size() > queued) b.pending.pop_front();
    }
}

void DoubleClicks::reset() {
    clickFeed() = ClickFeed();
}

}
