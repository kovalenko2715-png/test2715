// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S41 AC1 (R2): the project scaling modes Integer and Integer (Expand) are the Pixel Perfect
// Camera's layout at PPU 1, with the preferred canvas as the reference; the Engine's view of a
// Pixel Perfect Camera goes with its main scene (R3).

#include "Engine.h"
#include "Input.h"
#include "Scene.h"
#include "TestSystem.h"
#include "pixelart/PixelPerfectLayout.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

namespace EngineViewLayoutTest_cpp {

using namespace jasperengine;

TEST(EngineViewLayoutTest, IntegerModes){
    const int screens[][2] = {{320, 180}, {1280, 720}, {1366, 768}, {1920, 1080}, {2400, 1080}, {1280, 800}, {800, 600}, {300, 100}};
    const int references[][2] = {{320, 180}, {384, 216}, {256, 224}};
    for (const auto& screen : screens){
        for (const auto& reference : references){
            for (Scaling scaling : {Scaling::INTEGER, Scaling::INTEGER_EXPAND}){
                SCOPED_TRACE(::testing::Message() << screen[0] << "x" << screen[1] << " ref " << reference[0] << "x" << reference[1]
                             << " expand " << (scaling == Scaling::INTEGER_EXPAND));
                int canvasWidth = 0, canvasHeight = 0;
                Rect viewRect;
                Engine::computeViewLayout(screen[0], screen[1], reference[0], reference[1], scaling, canvasWidth, canvasHeight, viewRect);
                const pixelart::PixelPerfectLayout layout = pixelart::computePixelPerfectLayout(screen[0], screen[1], reference[0],
                    reference[1], scaling == Scaling::INTEGER ? PixelUpscaleMode::INTEGER : PixelUpscaleMode::INTEGER_EXPAND, 0, false, 1);
                EXPECT_EQ(canvasWidth, layout.baseWidth);
                EXPECT_EQ(canvasHeight, layout.baseHeight);
                EXPECT_EQ((float)canvasWidth, layout.canvasWidth);
                EXPECT_EQ(viewRect.getX(), layout.viewport.getX());
                EXPECT_EQ(viewRect.getY(), layout.viewport.getY());
                EXPECT_EQ(viewRect.getWidth(), layout.viewport.getWidth());
                EXPECT_EQ(viewRect.getHeight(), layout.viewport.getHeight());
            }
        }
    }
}

// the other modes are untouched by the integer ones (FITWIDTH at 1366 x 768 keeps its fractional scale)
TEST(EngineViewLayoutTest, OtherModesKeepTheirLayout){
    int canvasWidth = 0, canvasHeight = 0;
    Rect viewRect;
    Engine::computeViewLayout(1366, 768, 640, 360, Scaling::LETTERBOX, canvasWidth, canvasHeight, viewRect);
    EXPECT_EQ(canvasWidth, 640);
    EXPECT_EQ(canvasHeight, 360);
    EXPECT_EQ(viewRect.getWidth(), 1366.0f);
}

// R3: a Pixel Perfect Camera's view is its main scene's: with the main scene removed, or replaced
// by none, the Engine lays out without it (a new main scene's own camera sets it on its update)
TEST(EngineViewLayoutTest, ThePixelPerfectViewGoesWithItsMainScene){
    PixelPerfectViewRequest request;
    request.active = true;
    request.referenceWidth = 320;
    request.referenceHeight = 180;
    Scene scene;
    Engine::setScene(&scene);
    Engine::setPixelPerfectView(request);
    ASSERT_TRUE(Engine::getPixelPerfectView().active);
    Engine::removeScene(&scene);
    EXPECT_FALSE(Engine::getPixelPerfectView().active) << "the main scene removed";
    Engine::setScene(&scene);
    Engine::setPixelPerfectView(request);
    Engine::setScene(nullptr);
    EXPECT_FALSE(Engine::getPixelPerfectView().active) << "no main scene";
}

// R6, R12: a pointer maps through the base image's exact canvas (B / PPU), not the Engine's integer
// canvas: Integer (Expand) at 1366 x 768 with PPU 16 is 341 x 192 base pixels, 21.3125 x 12 units
TEST(EngineViewLayoutTest, PointerMapsThroughTheExactCanvas){
    // the screen as the suites after this one expect it, given back however the test ends
    struct ScreenRestore {
        int width = test::TestSystem::get().getScreenWidth();
        int height = test::TestSystem::get().getScreenHeight();
        ~ScreenRestore(){
            test::TestSystem::get().setScreenSize(width, height);
            Engine::setPixelPerfectView(PixelPerfectViewRequest());
            Engine::systemViewChanged();
        }
    } restore;
    test::TestSystem::get().setScreenSize(1366, 768);
    PixelPerfectViewRequest request;
    request.active = true;
    request.referenceWidth = 320;
    request.referenceHeight = 180;
    request.mode = PixelUpscaleMode::INTEGER_EXPAND;
    request.pixelsPerUnit = 16;
    Engine::setPixelPerfectView(request);
    Engine::systemViewChanged();
    const jasperengine::Rect view = Engine::getViewRect();
    ASSERT_EQ(Engine::getPixelPerfectLayout().baseWidth, 341);
    EXPECT_EQ(Engine::getCanvasWidth(), 21) << "the integer canvas rounds";
    // the right and bottom edges of the viewport, then its middle
    Engine::systemMouseMove(view.getX() + view.getWidth(), view.getY() + view.getHeight(), 0);
    EXPECT_NEAR(Input::getMousePosition().x, 341.0f / 16.0f, 1e-4f);
    EXPECT_NEAR(Input::getMousePosition().y, 192.0f / 16.0f, 1e-4f);
    Engine::systemMouseMove(view.getX() + view.getWidth() * 0.5f, view.getY(), 0);
    EXPECT_NEAR(Input::getMousePosition().x, 341.0f / 32.0f, 1e-4f);
    Engine::setPixelPerfectView(PixelPerfectViewRequest());
    Engine::systemViewChanged();
}

// ---- #1198: a pointer at screen pixel N (its edge, an integer, as X11 and Win32 send it, or its
// centre N + 0.5) is in canvas pixel floor(exact (N - view origin) * canvas / view)

namespace {

    const char* pointerTag = "core-tests-pointer-rows";

    // a screen, a scaling and a preferred canvas, given back however the test ends
    struct PointerLayout {
        int width = test::TestSystem::get().getScreenWidth();
        int height = test::TestSystem::get().getScreenHeight();
        int canvasWidth = Engine::getPreferredCanvasWidth();
        int canvasHeight = Engine::getPreferredCanvasHeight();
        Scaling scaling = Engine::getScalingMode();

        void set(int screenWidth, int screenHeight, int preferredWidth, int preferredHeight, Scaling mode){
            test::TestSystem::get().setScreenSize(screenWidth, screenHeight);
            Engine::setScalingMode(mode);
            Engine::setCanvasSize(preferredWidth, preferredHeight);
            Engine::systemViewChanged();
        }

        ~PointerLayout(){
            Engine::systemTouchCancel();
            Engine::onMouseUp.remove(pointerTag);
            Engine::setPixelPerfectView(PixelPerfectViewRequest());
            set(width, height, canvasWidth, canvasHeight, scaling);
            Input::resetFrameState();
        }
    };

    // the canvas coordinate the game reads for a pointer at screen coordinate `at` on one axis,
    // the other at the view's middle; a finger (7) or the mouse
    float arriveAt(bool touch, bool vertical, float at){
        const jasperengine::Rect view = Engine::getViewRect();
        const float x = vertical ? view.getX() + view.getWidth() * 0.5f : at;
        const float y = vertical ? at : view.getY() + view.getHeight() * 0.5f;
        if (touch){
            Engine::systemTouchMove(7, x, y);
            const Vector2 position = Input::getTouchPosition(7);
            return vertical ? position.y : position.x;
        }
        Engine::systemMouseMove(x, y, 0);
        const Vector2 position = Input::getMousePosition();
        return vertical ? position.y : position.x;
    }

    // Every screen pixel of the view on one axis, at its edge and at its centre: how many arrive
    // outside the canvas pixel of the exact mapping (in double, where (N - origin) * canvas and
    // k * view are exact), and how many arrive before the previous sample (not monotonic)
    struct AxisSweep {
        int wrongEdges = 0;
        int wrongCentres = 0;
        int backwards = 0;
        std::string first;
    };

    AxisSweep sweepAxis(bool touch, bool vertical, float canvasSize){
        const jasperengine::Rect view = Engine::getViewRect();
        const double origin = (double)(vertical ? view.getY() : view.getX()) + (vertical ? Engine::getViewShift().y : Engine::getViewShift().x);
        const double viewSize = vertical ? view.getHeight() : view.getWidth();
        if (touch){
            Engine::systemTouchCancel();
            Engine::systemTouchStart(7, view.getX(), view.getY());
        }
        AxisSweep sweep;
        float previous = -1.0f;
        for (int step = 0; step < 2 * (int)viewSize; step++){
            const float at = (float)(origin + step * 0.5);
            const float got = arriveAt(touch, vertical, at);
            const double k = std::floor((double)got);
            const double scaled = ((double)at - origin) * canvasSize;
            if (!(k * viewSize <= scaled && scaled < (k + 1.0) * viewSize)){
                (step % 2 == 0 ? sweep.wrongEdges : sweep.wrongCentres)++;
                if (sweep.first.empty())
                    sweep.first = "screen " + std::to_string(at) + " arrived at " + std::to_string(got);
            }
            if (got < previous)
                sweep.backwards++;
            previous = got;
        }
        if (touch)
            Engine::systemTouchCancel();
        return sweep;
    }

}

// The issue's sizes and an odd one, view = canvas: every screen pixel's edge and centre arrive at
// that same coordinate, for the mouse and a finger (main: row 407 of 720 arrived as 406.99997)
TEST(EngineViewLayoutTest, IntegerPointerArrivesAtItsPixelWhenViewIsCanvas){
    PointerLayout restore;
    const int sizes[][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}, {1366, 768}};
    for (const auto& size : sizes){
        restore.set(size[0], size[1], size[0], size[1], Scaling::FITWIDTH);
        ASSERT_EQ(Engine::getViewRect().getWidth(), (float)size[0]);
        ASSERT_EQ(Engine::getCanvasWidth(), size[0]);
        ASSERT_EQ(Engine::getCanvasHeight(), size[1]);
        for (bool touch : {false, true}){
            for (bool vertical : {false, true}){
                SCOPED_TRACE(::testing::Message() << size[0] << "x" << size[1] << (touch ? " touch" : " mouse") << (vertical ? " rows" : " columns"));
                if (touch){
                    Engine::systemTouchCancel();
                    Engine::systemTouchStart(7, 0.0f, 0.0f);
                }
                const int count = vertical ? size[1] : size[0];
                // edges in another pixel (the issue's count), centres in another pixel, any value moved
                int wrongEdges = 0, wrongCentres = 0, moved = 0;
                std::string first;
                for (int step = 0; step < 2 * count; step++){
                    const float at = (float)step * 0.5f;
                    const float got = arriveAt(touch, vertical, at);
                    if (std::floor(got) != std::floor(at))
                        (step % 2 == 0 ? wrongEdges : wrongCentres)++;
                    if (got != at){
                        moved++;
                        if (first.empty())
                            first = std::to_string(at) + " arrived at " + std::to_string(got);
                    }
                }
                EXPECT_EQ(wrongEdges, 0) << "edges in another pixel";
                EXPECT_EQ(wrongCentres, 0) << "centres in another pixel";
                EXPECT_EQ(moved, 0) << "values moved, first: " << first;
                if (touch)
                    Engine::systemTouchCancel();
            }
        }
    }
}

// Scaled and letterboxed views, a canvas larger than the view and a Pixel Perfect Camera's exact
// canvas: each screen pixel's edge and centre land in the canvas pixel of the exact mapping, in
// order. Main's float divide-then-multiply put some of them one canvas pixel short
TEST(EngineViewLayoutTest, ScaledPointerArrivesAtTheExactCanvasPixel){
    PointerLayout restore;
    struct Case { const char* name; int screenWidth, screenHeight, canvasWidth, canvasHeight; Scaling scaling; };
    const Case cases[] = {
        {"stretch 1920x1080 on 1280x720", 1920, 1080, 1280, 720, Scaling::STRETCH},
        {"stretch 1280x720 on 1920x1080", 1280, 720, 1920, 1080, Scaling::STRETCH},
        {"letterbox 2400x1080 on 1280x720", 2400, 1080, 1280, 720, Scaling::LETTERBOX},
        {"fit width 1366x768 on 1280x720", 1366, 768, 1280, 720, Scaling::FITWIDTH},
    };
    for (const Case& c : cases){
        restore.set(c.screenWidth, c.screenHeight, c.canvasWidth, c.canvasHeight, c.scaling);
        for (bool touch : {false, true}){
            for (bool vertical : {false, true}){
                SCOPED_TRACE(::testing::Message() << c.name << (touch ? " touch" : " mouse") << (vertical ? " rows" : " columns"));
                const AxisSweep sweep = sweepAxis(touch, vertical, (float)(vertical ? Engine::getCanvasHeight() : Engine::getCanvasWidth()));
                EXPECT_EQ(sweep.wrongEdges, 0) << sweep.first;
                EXPECT_EQ(sweep.wrongCentres, 0) << sweep.first;
                EXPECT_EQ(sweep.backwards, 0);
            }
        }
    }

    // Integer (Expand) at 1366 x 768 with PPU 16: an offset view and a fractional canvas in units
    PixelPerfectViewRequest request;
    request.active = true;
    request.referenceWidth = 320;
    request.referenceHeight = 180;
    request.mode = PixelUpscaleMode::INTEGER_EXPAND;
    request.pixelsPerUnit = 16;
    restore.set(1366, 768, 1366, 768, Scaling::FITWIDTH);
    Engine::setPixelPerfectView(request);
    Engine::systemViewChanged();
    const pixelart::PixelPerfectLayout& layout = Engine::getPixelPerfectLayout();
    for (bool vertical : {false, true}){
        SCOPED_TRACE(vertical ? "pixel perfect rows" : "pixel perfect columns");
        const AxisSweep sweep = sweepAxis(false, vertical, vertical ? layout.canvasHeight : layout.canvasWidth);
        EXPECT_EQ(sweep.wrongEdges, 0) << sweep.first;
        EXPECT_EQ(sweep.wrongCentres, 0) << sweep.first;
        EXPECT_EQ(sweep.backwards, 0);
    }
}

// Canvas to screen and back (Engine's inverse, here the release a focus loss sends at the mouse's
// canvas position): the release arrives where the mouse was, to the bit
TEST(EngineViewLayoutTest, FocusLossReleaseArrivesWhereTheMouseWas){
    PointerLayout restore;
    float releasedX = -1.0f, releasedY = -1.0f;
    Engine::onMouseUp.add(pointerTag, std::function<void(int, float, float, int)>([&](int, float x, float y, int){
        releasedX = x;
        releasedY = y;
    }));
    struct Case { int screenWidth, screenHeight, canvasWidth, canvasHeight; Scaling scaling; };
    const Case cases[] = {
        {1280, 720, 1280, 720, Scaling::FITWIDTH},
        {1366, 768, 1366, 768, Scaling::FITWIDTH},
        {1920, 1080, 1280, 720, Scaling::STRETCH},
        {1366, 768, 1280, 720, Scaling::FITWIDTH},
        {2400, 1080, 1280, 720, Scaling::LETTERBOX},
    };
    for (const Case& c : cases){
        restore.set(c.screenWidth, c.screenHeight, c.canvasWidth, c.canvasHeight, c.scaling);
        const jasperengine::Rect view = Engine::getViewRect();
        SCOPED_TRACE(::testing::Message() << c.screenWidth << "x" << c.screenHeight << " on " << c.canvasWidth << "x" << c.canvasHeight);
        int moved = 0;
        std::string first;
        const int steps = 2 * (int)std::max(view.getWidth(), view.getHeight());
        for (int step = 0; step < steps; step++){
            const float x = view.getX() + std::min((float)step * 0.5f, view.getWidth() - 0.5f);
            const float y = view.getY() + std::min((float)step * 0.5f, view.getHeight() - 0.5f);
            Engine::systemMouseMove(x, y, 0);
            Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, x, y, 0);
            const Vector2 held = Input::getMousePosition();
            releasedX = releasedY = -1.0f;
            Engine::systemFocusChanged(false);
            Engine::systemFocusChanged(true);
            if (releasedX != held.x || releasedY != held.y){
                moved++;
                if (first.empty())
                    first = "(" + std::to_string(held.x) + ", " + std::to_string(held.y) + ") released at (" + std::to_string(releasedX) +
                            ", " + std::to_string(releasedY) + ")";
            }
        }
        EXPECT_EQ(moved, 0) << "first: " << first;
    }
}

}  // namespace EngineViewLayoutTest_cpp
