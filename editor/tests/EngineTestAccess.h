// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "Engine.h"

namespace jasperengine {
    // TEST-ONLY seam (Engine.h befriends it): a view loaded without a GPU, the per-frame gamepad
    // step. One definition for the whole test binary (unity builds and the ODR)
    struct EngineTestAccess {
        static bool setViewLoaded(bool loaded) {
            const bool previous = Engine::viewLoaded;
            Engine::viewLoaded = loaded;
            return previous;
        }
        static double setUnscaledDeltatime(double seconds) {
            const double previous = Engine::unscaledDeltatime;
            Engine::unscaledDeltatime = seconds;
            return previous;
        }
        struct FrameTiming {
            double step, maximum, remainder, scale;
        };
        static FrameTiming setFrameTiming(FrameTiming next) {
            FrameTiming saved{Engine::updateTime, Engine::maxDeltatime, Engine::updateTimeCount, Engine::timeScale};
            Engine::updateTime = next.step;
            Engine::maxDeltatime = next.maximum;
            Engine::updateTimeCount = next.remainder;
            Engine::timeScale = next.scale;
            return saved;
        }
        static void updateGamepadNavigation() { Engine::updateGamepadNavigation(); }
        static bool cursorMove(float x, float y) { return Engine::dispatchCursorPointer(Engine::CURSOR_MOVE, x, y); }
        // the gamepad cursor's press and release (its A button)
        static bool cursorDown(float x, float y) { return Engine::dispatchCursorPointer(Engine::CURSOR_DOWN, x, y); }
        static bool cursorUp(float x, float y) { return Engine::dispatchCursorPointer(Engine::CURSOR_UP, x, y); }
        static void refreshOrientation(double (*clockNow)()) { Engine::refreshOrientation(clockNow); }
    };
}
