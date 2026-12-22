// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Safe area (docs/superpowers/specs/2026-10-31-safe-area-design.md §9): Screen's mapping of the
// platform's pixel insets to the canvas for every scaling mode, the app's extra insets, the
// change event and its order, cutouts, the Safe Area component's anchors, its serialization and
// exported code, the editor's device profiles and their overlay, and the desktop simulation
// variable. The platforms' own code runs on devices (Android/Web compile checks).

#include <gtest/gtest.h>

#include "Engine.h"
#include "EngineTestAccess.h"
#include "Screen.h"
#include "System.h"
#include "Scene.h"
#include "subsystem/UISystem.h"
#include "util/CanvasScaler.h"
#include "component/SafeAreaComponent.h"
#include "component/RectTransformComponent.h"
#include "component/Transform.h"
#include "component/CameraComponent.h"
#include "object/Camera.h"

#include "Catalog.h"
#include "Stream.h"
#include "project/ProjectPrefabInternal.h"
#include "util/ProjectUtils.h"
#include "window/DeviceProfiles.h"

#include "TestSystem.h"
#include "log/Logger.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cmath>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace jasperengine {
    // TEST-ONLY seam (System.h befriends it): detach / restore the instance
    struct SafeAreaTestAccess {
        static System* swap(System* system) {
            std::lock_guard<std::mutex> lock(test::TestSystem::instanceMutex());
            System* previous = System::systemInstance;
            System::systemInstance = system;
            return previous;
        }
    };
}

namespace SafeAreaTest_cpp {

using namespace jasperengine;

namespace {

    class SafeAreaScreenSystem : public System {
    public:
        int width = 1000;
        int height = 2000;
        // the display rotation as a platform reports it (Android's DisplayListener), apart from
        // the surface size
        ScreenOrientation orientation = ScreenOrientation::Portrait;
        int getScreenWidth() override { return width; }
        int getScreenHeight() override { return height; }
        ScreenOrientation getScreenOrientation() override { return orientation; }
        std::vector<std::string> warnings;
        void platformLog(const int type, const char* fmt, va_list args) override {
            if (type != D_LOG_WARN) return;
            char text[1024];
            std::vsnprintf(text, sizeof(text), fmt, args);
            warnings.push_back(text);
        }
        // the warnings containing `needle` (the engine's logger delivers on its own thread)
        std::vector<std::string> warningsWith(const std::string& needle) {
            ::jasperengine::Logger::flush();
            // The sink can still forward a new line after the flush.
            std::lock_guard<std::mutex> lock(test::TestSystem::instanceMutex());
            std::vector<std::string> found;
            for (const std::string& w : warnings) if (w.find(needle) != std::string::npos) found.push_back(w);
            return found;
        }
    };

    // a System of a given screen, the Engine's canvas and Screen's safe area reset around each test
    class SafeAreaTest : public ::testing::Test {
    protected:
        SafeAreaScreenSystem system;
        System* previous = nullptr;
        int previousCanvasWidth = 0;
        int previousCanvasHeight = 0;
        Scaling previousScaling = Scaling::FITWIDTH;

        void SetUp() override {
            previous = SafeAreaTestAccess::swap(&system);
            previousCanvasWidth = Engine::getPreferredCanvasWidth();
            previousCanvasHeight = Engine::getPreferredCanvasHeight();
            previousScaling = Engine::getScalingMode();
            Engine::clearAllSubscriptions(true);
            Screen::resetSafeAreaState();
            Screen::setPlatformSafeArea(EdgeInsets());
        }

        void TearDown() override {
            Engine::clearAllSubscriptions(true);
            Screen::setPlatformSafeArea(EdgeInsets());
            Screen::resetSafeAreaState();
            Engine::setCanvasSize(previousCanvasWidth, previousCanvasHeight);
            Engine::setScalingMode(previousScaling);
            Engine::systemViewChanged();
            SafeAreaTestAccess::swap(previous);
        }

        // the screen, the project canvas and its scaling, as an exported game starts with them
        void view(int width, int height, int canvasWidth, int canvasHeight, Scaling scaling) {
            system.width = width;
            system.height = height;
            Engine::setCanvasSize(canvasWidth, canvasHeight);
            Engine::setScalingMode(scaling);
            Engine::systemViewChanged();
        }
    };

    SafeAreaInput inputFor(int width, int height, int canvasWidth, int canvasHeight, Scaling scaling, EdgeInsets insets) {
        SafeAreaInput input;
        input.screenWidth = width;
        input.screenHeight = height;
        int cw = 0, ch = 0;
        Engine::computeViewLayout(width, height, canvasWidth, canvasHeight, scaling, cw, ch, input.viewRect);
        input.canvasWidth = (float)cw;
        input.canvasHeight = (float)ch;
        input.insetsPixels = insets;
        return input;
    }

    void safeAreaExpectRect(const Rect& rect, float x, float y, float w, float h) {
        EXPECT_NEAR(rect.getX(), x, 1e-3f);
        EXPECT_NEAR(rect.getY(), y, 1e-3f);
        EXPECT_NEAR(rect.getWidth(), w, 1e-3f);
        EXPECT_NEAR(rect.getHeight(), h, 1e-3f);
    }

    void expectInsets(const EdgeInsets& insets, float left, float top, float right, float bottom) {
        EXPECT_NEAR(insets.left, left, 1e-3f);
        EXPECT_NEAR(insets.top, top, 1e-3f);
        EXPECT_NEAR(insets.right, right, 1e-3f);
        EXPECT_NEAR(insets.bottom, bottom, 1e-3f);
    }

}

// ---- 1. mapping for each scaling mode ---------------------------------------------------------

TEST(SafeAreaMapping, FitWidthAndFitHeightScaleTheInsets) {
    // 1000x2000 pixels, a 500-wide canvas: half a canvas unit per pixel
    const EdgeInsets notch(0, 100, 0, 50);
    SafeAreaResult r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 1000, Scaling::FITWIDTH, notch));
    safeAreaExpectRect(r.safeArea, 0, 50, 500, 925);
    expectInsets(r.safeAreaInsets, 0, 50, 0, 25);
    safeAreaExpectRect(r.safeAreaPixels, 0, 100, 1000, 1850);

    r = Screen::computeSafeArea(inputFor(1000, 2000, 400, 1000, Scaling::FITHEIGHT, notch));
    safeAreaExpectRect(r.safeArea, 0, 50, 500, 925);
}

TEST(SafeAreaMapping, NativeIsPixelsAndStretchScalesEachAxis) {
    const EdgeInsets insets(20, 100, 40, 50);
    SafeAreaResult r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 1000, Scaling::NATIVE, insets));
    safeAreaExpectRect(r.safeArea, 20, 100, 940, 1850);

    // 500x800 stretched over 1000x2000: 0.5 across, 0.4 down
    r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 800, Scaling::STRETCH, insets));
    safeAreaExpectRect(r.safeArea, 10, 40, 470, 740);
    expectInsets(r.safeAreaInsets, 10, 40, 20, 20);
}

TEST(SafeAreaMapping, LetterboxBarsAbsorbTheInsets) {
    // a square canvas on a tall screen: 500-pixel bars above and below the 1000x1000 view
    SafeAreaResult r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 500, Scaling::LETTERBOX, EdgeInsets(0, 100, 0, 50)));
    safeAreaExpectRect(r.safeArea, 0, 0, 500, 500);
    EXPECT_TRUE(r.safeAreaInsets.isZero());
    // partly inside the view: only that part counts
    r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 500, Scaling::LETTERBOX, EdgeInsets(0, 600, 0, 0)));
    safeAreaExpectRect(r.safeArea, 0, 50, 500, 450);
}

TEST(SafeAreaMapping, CropAddsTheCroppedPart) {
    // a square canvas cropped on a tall screen: only its middle quarter-width columns... the
    // view is 2000 wide, 500 pixels of it off each side
    SafeAreaResult r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 500, Scaling::CROP, EdgeInsets()));
    safeAreaExpectRect(r.safeArea, 125, 0, 250, 500);
    expectInsets(r.safeAreaInsets, 125, 0, 125, 0);
    safeAreaExpectRect(r.safeAreaPixels, 0, 0, 1000, 2000);
}

TEST(SafeAreaMapping, InsetsCoveringTheScreenUseTheWholeScreen) {
    SafeAreaResult r = Screen::computeSafeArea(inputFor(1000, 2000, 500, 1000, Scaling::FITWIDTH, EdgeInsets(0, 1500, 0, 600)));
    EXPECT_TRUE(r.deviceRectEmpty);
    safeAreaExpectRect(r.safeArea, 0, 0, 500, 1000);
}

TEST(SafeAreaMapping, NoViewYetIsTheWholeCanvas) {
    SafeAreaInput input;
    input.canvasWidth = 800;
    input.canvasHeight = 600;
    input.insetsPixels = EdgeInsets(10, 10, 10, 10);
    SafeAreaResult r = Screen::computeSafeArea(input);
    safeAreaExpectRect(r.safeArea, 0, 0, 800, 600);
}

// ---- 2. extra insets --------------------------------------------------------------------------

TEST(SafeAreaMapping, ExtrasAddToTheDeviceInsets) {
    SafeAreaInput input = inputFor(1000, 2000, 500, 1000, Scaling::FITWIDTH, EdgeInsets(0, 100, 0, 50));
    input.extraInsets = EdgeInsets(0, 0, 0, 30);
    SafeAreaResult r = Screen::computeSafeArea(input);
    safeAreaExpectRect(r.deviceSafeArea, 0, 50, 500, 925);
    safeAreaExpectRect(r.safeArea, 0, 50, 500, 895);
    expectInsets(r.safeAreaInsets, 0, 50, 0, 55);
    expectInsets(r.deviceSafeAreaInsets, 0, 50, 0, 25);
    expectInsets(r.extraInsets, 0, 0, 0, 30);

    // pixels at the current scale; negatives are 0
    input.extraInsets = EdgeInsets(-5, 0, 0, 100);
    input.extraInPixels = true;
    r = Screen::computeSafeArea(input);
    expectInsets(r.extraInsets, 0, 0, 0, 50);
}

TEST(SafeAreaMapping, OversizeExtrasKeepOneByOne) {
    SafeAreaInput input = inputFor(1000, 2000, 500, 1000, Scaling::FITWIDTH, EdgeInsets());
    input.extraInsets = EdgeInsets(400, 0, 400, 0);
    SafeAreaResult r = Screen::computeSafeArea(input);
    EXPECT_TRUE(r.extrasTooLarge);
    safeAreaExpectRect(r.safeArea, 249.5f, 0, 1, 1000);
}

// #1113: the issue's four inputs. Only an extra that takes a device safe area of 1 or more below 1
// is the extras' doing; no view yet and a view off the canvas keep the 1 fallback without blaming them
TEST(SafeAreaMapping, OnlyRealOversizeExtrasAreTooLarge) {
    SafeAreaInput landscape;
    landscape.canvasWidth = 1560;
    landscape.canvasHeight = 720;
    landscape.screenWidth = 2340;
    landscape.screenHeight = 1080;
    landscape.viewRect = Rect(0, 0, 2340, 1080);
    landscape.insetsPixels = EdgeInsets(131, 0, 0, 0);
    SafeAreaInput offCanvas = landscape;
    offCanvas.viewRect = Rect(0, 1080, 2340, 1080);
    SafeAreaInput oversize = landscape;
    oversize.extraInsets = EdgeInsets(1550, 0, 20, 0);
    struct Row { const char* name; SafeAreaInput input; float deviceW, deviceH, safeW, safeH; bool tooLarge; };
    const Row rows[] = {
        {"no view yet", SafeAreaInput{}, 0, 0, 1, 1, false},
        {"landscape with a cutout", landscape, 1472.667f, 720, 1472.667f, 720, false},
        {"view off the canvas", offCanvas, 1472.667f, 0, 1472.667f, 1, false},
        {"extras wider than the safe area", oversize, 1472.667f, 720, 1, 720, true},
    };
    for (const Row& row : rows) {
        SCOPED_TRACE(row.name);
        const SafeAreaResult r = Screen::computeSafeArea(row.input);
        EXPECT_NEAR(r.deviceSafeArea.getWidth(), row.deviceW, 1e-2f);
        EXPECT_NEAR(r.deviceSafeArea.getHeight(), row.deviceH, 1e-2f);
        // the minimum-size fallback stays: 1 on a clamped axis
        EXPECT_NEAR(r.safeArea.getWidth(), row.safeW, 1e-2f);
        EXPECT_NEAR(r.safeArea.getHeight(), row.safeH, 1e-2f);
        EXPECT_EQ(r.extrasTooLarge, row.tooLarge);
    }
}

// #1113: the warning names the clamped axis and the size Screen.safeArea really has; a state
// without a real oversize does not use up the once-per-setExtraInsets warning
TEST_F(SafeAreaTest, OversizeWarningNamesTheAxisAndTheSize) {
    view(2340, 1080, 1560, 720, Scaling::FITHEIGHT);
    Screen::setPlatformSafeArea(EdgeInsets(131, 0, 0, 0));
    Screen::setExtraInsets(EdgeInsets(0, 0, 0, 0));
    EXPECT_TRUE(system.warningsWith("Screen.setExtraInsets").empty());

    Screen::setExtraInsets(EdgeInsets(1550, 0, 20, 0));
    // The cutout takes 87 1/3 canvas units. The one-unit fallback is centred between 1637 1/3 and 1540.
    safeAreaExpectRect(Screen::getSafeArea(), 1588.167f, 0, 1, 720);
    const std::vector<std::string> warned = system.warningsWith("Screen.setExtraInsets");
    ASSERT_EQ(warned.size(), 1u);
    EXPECT_EQ(warned[0], "Screen.setExtraInsets: the extra insets are larger than the safe area's width; Screen.safeArea is 1x720");
    // once: the next computation of the same extras says nothing again
    Screen::updateSafeArea();
    EXPECT_EQ(system.warningsWith("Screen.setExtraInsets").size(), 1u);

    // both axes
    Screen::setExtraInsets(EdgeInsets(1550, 400, 20, 400));
    const std::vector<std::string> both = system.warningsWith("Screen.setExtraInsets");
    ASSERT_EQ(both.size(), 2u);
    EXPECT_EQ(both[1], "Screen.setExtraInsets: the extra insets are larger than the safe area's width and height; Screen.safeArea is 1x1");
    Screen::clearExtraInsets();
}

// #1150: Android (and iOS) push the insets of a new surface size before Engine::systemViewChanged,
// so Screen computes once against the old canvas, then against the new one. A width-only shrink at
// FITHEIGHT keeps the safe rectangle and changes the insets: the second result must be kept, the
// event must come once and read it, through shrink and expand cycles; a left cutout stays put; a
// height-only shrink at FITWIDTH is the same on the other axis
TEST_F(SafeAreaTest, ResizeThatKeepsTheRectangleTakesTheNewInsets) {
    struct Case {
        const char* name;
        Scaling scaling;
        int canvasWidth, canvasHeight;   // the project's
        int bigWidth, bigHeight, smallWidth, smallHeight;
        EdgeInsets insets;               // the platform's, view pixels (left, top, right, bottom)
        EdgeInsets expected;             // Screen.safeAreaInsets at the small size
        float rectX, rectY, rectW, rectH;
    };
    const Case cases[] = {
        {"FITHEIGHT width-only shrink (the issue's table)", Scaling::FITHEIGHT, 1280, 720, 1920, 1200, 1600, 1200,
         EdgeInsets(), EdgeInsets(0, 0, 0, 0), 0, 0, 960, 720},
        {"FITHEIGHT with a left cutout", Scaling::FITHEIGHT, 1280, 720, 1920, 1200, 1600, 1200,
         EdgeInsets(113, 0, 0, 0), EdgeInsets(67.8f, 0, 0, 0), 67.8f, 0, 892.2f, 720},
        {"FITWIDTH height-only shrink", Scaling::FITWIDTH, 720, 1280, 1200, 1920, 1200, 1600,
         EdgeInsets(), EdgeInsets(0, 0, 0, 0), 0, 0, 720, 960},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        system.orientation = c.bigWidth > c.bigHeight ? ScreenOrientation::LandscapeLeft : ScreenOrientation::Portrait;
        view(c.bigWidth, c.bigHeight, c.canvasWidth, c.canvasHeight, c.scaling);
        Screen::setPlatformSafeArea(c.insets);
        Screen::dispatchSafeAreaEvent();
        std::vector<EdgeInsets> seen;
        Engine::onSafeAreaChanged.add("test_resize", [&seen]() { seen.push_back(Screen::getSafeAreaInsets()); });
        for (int cycle = 0; cycle < 3; cycle++) {
            SCOPED_TRACE("cycle " + std::to_string(cycle));
            // shrink, in the platforms' order: the insets with the new surface size, then the view
            seen.clear();
            system.width = c.smallWidth;
            system.height = c.smallHeight;
            Screen::setPlatformSafeArea(c.insets);
            Engine::systemViewChanged();
            Screen::dispatchSafeAreaEvent();
            safeAreaExpectRect(Screen::getSafeArea(), c.rectX, c.rectY, c.rectW, c.rectH);
            expectInsets(Screen::getSafeAreaInsets(), c.expected.left, c.expected.top, c.expected.right, c.expected.bottom);
            expectInsets(Screen::getDeviceSafeAreaInsets(), c.expected.left, c.expected.top, c.expected.right, c.expected.bottom);
            EXPECT_EQ(seen.size(), 1u) << "one event";
            if (!seen.empty()) {
                expectInsets(seen.back(), c.expected.left, c.expected.top, c.expected.right, c.expected.bottom);
            }
            // and back: the big size's whole canvas
            system.width = c.bigWidth;
            system.height = c.bigHeight;
            Screen::setPlatformSafeArea(c.insets);
            Engine::systemViewChanged();
            Screen::dispatchSafeAreaEvent();
            const EdgeInsets big = Screen::getSafeAreaInsets();
            EXPECT_NEAR(big.right, 0.0f, 1e-3f);
            EXPECT_NEAR(big.bottom, 0.0f, 1e-3f);
        }
        Engine::onSafeAreaChanged.remove("test_resize");
    }
}

TEST_F(SafeAreaTest, PixelExtrasFollowTheCanvasScale) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setExtraInsets(EdgeInsets(0, 0, 0, 100), true);
    expectInsets(Screen::getExtraInsets(), 0, 0, 0, 50);
    // twice the pixels: half the canvas units
    view(2000, 4000, 500, 1000, Scaling::FITWIDTH);
    expectInsets(Screen::getExtraInsets(), 0, 0, 0, 25);
    safeAreaExpectRect(Screen::getSafeArea(), 0, 0, 500, 975);
    // canvas units do not
    Screen::setExtraInsets(EdgeInsets(0, 0, 0, 100));
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    expectInsets(Screen::getExtraInsets(), 0, 0, 0, 100);
    Screen::clearExtraInsets();
    EXPECT_TRUE(Screen::getExtraInsets().isZero());
}

// ---- 3. the event -----------------------------------------------------------------------------

TEST_F(SafeAreaTest, EventOncePerChangeAfterCanvasAndOrientation) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    std::vector<std::string> events;
    Engine::onViewChanged.add("test_canvas", [&events]() { events.push_back("canvas"); });
    Engine::onOrientationChanged.add("test_orientation", [&events](int) { events.push_back("orientation"); });
    Engine::onSafeAreaChanged.add("test_safe", [&events]() { events.push_back("safe"); });

    const uint64_t revision = Screen::getSafeAreaRevision();
    // a push between frames: the event at the start of the next frame's update
    Screen::setPlatformSafeArea(EdgeInsets(0, 100, 0, 50));
    EXPECT_TRUE(events.empty());
    EXPECT_GT(Screen::getSafeAreaRevision(), revision);
    Screen::dispatchSafeAreaEvent();
    EXPECT_EQ(events, (std::vector<std::string>{"safe"}));

    // the same values again: nothing
    events.clear();
    const uint64_t same = Screen::getSafeAreaRevision();
    Screen::setPlatformSafeArea(EdgeInsets(0, 100, 0, 50));
    Screen::dispatchSafeAreaEvent();
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(Screen::getSafeAreaRevision(), same);

    // a rotation: the new insets and size, one event after the canvas and orientation ones
    events.clear();
    Screen::setPlatformSafeArea(EdgeInsets(100, 0, 100, 30));
    system.width = 2000;
    system.height = 1000;
    Engine::systemViewChanged();
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.front(), "canvas");
    EXPECT_EQ(events.back(), "safe");
    EXPECT_EQ(std::count(events.begin(), events.end(), std::string("safe")), 1);
    Screen::dispatchSafeAreaEvent();
    EXPECT_EQ(std::count(events.begin(), events.end(), std::string("safe")), 1);
}

TEST_F(SafeAreaTest, RotationArrivalOrdersGiveOneEventWithTheFinalValue) {
    // Android learns a quarter turn, its insets and its new surface size on separate schedules:
    // whatever the order, the game sees one change, with the landscape insets on the landscape size
    const EdgeInsets portrait(0, 100, 0, 50);
    const EdgeInsets landscape(100, 0, 0, 30);
    auto start = [&]() {
        Engine::resetApplicationState();
        system.orientation = ScreenOrientation::Portrait;
        view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
        Screen::setPlatformSafeArea(portrait);
        Engine::systemOrientationChanged();   // the baseline orientation
        Screen::dispatchSafeAreaEvent();
    };
    std::vector<Rect> seen;
    Engine::onSafeAreaChanged.add("test_safe", [&seen]() { seen.push_back(Screen::getSafeArea()); });
    auto expectLandscape = [&](const char* order) {
        ASSERT_EQ(seen.size(), 1u) << order;
        // 2000x1000 pixels on a 500-wide canvas: a quarter canvas unit per pixel
        safeAreaExpectRect(seen[0], 25, 0, 475, 242.5f);
    };

    // 1. the rotation, then the insets (held: they are the landscape's), then the new size
    start();
    seen.clear();
    system.orientation = ScreenOrientation::LandscapeLeft;
    Engine::systemOrientationChanged();
    EXPECT_TRUE(Engine::isOrientationPending());
    Screen::setPlatformSafeArea(landscape);
    Screen::dispatchSafeAreaEvent();
    EXPECT_TRUE(seen.empty()) << "nothing against the old size";
    system.width = 2000;
    system.height = 1000;
    Engine::systemViewChanged();
    Screen::dispatchSafeAreaEvent();
    expectLandscape("rotation, insets, size");

    // 2. the insets and the rotation in one frame (no dispatch between them), then the size
    start();
    seen.clear();
    Screen::setPlatformSafeArea(landscape);
    system.orientation = ScreenOrientation::LandscapeLeft;
    Engine::systemOrientationChanged();
    system.width = 2000;
    system.height = 1000;
    Engine::systemViewChanged();
    Screen::dispatchSafeAreaEvent();
    expectLandscape("insets, rotation, size in one frame");

    // 3. the rotation, the size, then the insets the frame after: the size first (a real change),
    // then the insets
    start();
    seen.clear();
    system.orientation = ScreenOrientation::LandscapeLeft;
    Engine::systemOrientationChanged();
    system.width = 2000;
    system.height = 1000;
    Engine::systemViewChanged();
    Screen::setPlatformSafeArea(landscape);
    Screen::dispatchSafeAreaEvent();
    ASSERT_FALSE(seen.empty());
    safeAreaExpectRect(seen.back(), 25, 0, 475, 242.5f);

    // 4. a view that keeps its shape: the held insets apply when the turn times out
    start();
    seen.clear();
    system.orientation = ScreenOrientation::LandscapeLeft;
    EngineTestAccess::refreshOrientation([] { return 1.0; });
    Screen::setPlatformSafeArea(landscape);
    EXPECT_TRUE(seen.empty());
    EngineTestAccess::refreshOrientation([] { return 1.5; });
    EXPECT_FALSE(Engine::isOrientationPending());
    Screen::dispatchSafeAreaEvent();
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_NEAR(Screen::getSafeAreaInsets().left, 50.0f, 1e-3f) << "the landscape insets on the old size";
}

TEST_F(SafeAreaTest, ResetMakesTheNextValueABaseline) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    int events = 0;
    Engine::onSafeAreaChanged.add("test_safe", [&events]() { events++; });
    Screen::setExtraInsets(EdgeInsets(0, 10, 0, 0));
    Screen::resetSafeAreaState();
    EXPECT_TRUE(Screen::getExtraInsets().isZero());
    Screen::dispatchSafeAreaEvent();
    EXPECT_EQ(events, 0);
}

// ---- 4. cutouts -------------------------------------------------------------------------------

TEST(SafeAreaMapping, CutoutsMappedAndClipped) {
    SafeAreaInput input = inputFor(1000, 2000, 500, 1000, Scaling::FITWIDTH, EdgeInsets(0, 100, 0, 0));
    input.cutoutsPixels = {Rect(400, 0, 200, 100), Rect(900, -50, 200, 100), Rect(0, 2100, 10, 10)};
    SafeAreaResult r = Screen::computeSafeArea(input);
    ASSERT_EQ(r.cutouts.size(), 2u);
    safeAreaExpectRect(r.cutouts[0], 200, 0, 100, 50);
    safeAreaExpectRect(r.cutouts[1], 450, 0, 50, 25);
}

// ---- 8. the desktop simulation variable -------------------------------------------------------

TEST(SafeAreaSimulation, ParsesTopRightBottomLeft) {
    EdgeInsets insets;
    ASSERT_TRUE(Screen::parseSimulatedSafeArea("47,0,34,0", insets));
    expectInsets(insets, 0, 47, 0, 34);
    ASSERT_TRUE(Screen::parseSimulatedSafeArea(" 10 , 20,30, 40 ", insets));
    expectInsets(insets, 40, 10, 20, 30);
    EXPECT_FALSE(Screen::parseSimulatedSafeArea("10,20,30", insets));
    EXPECT_FALSE(Screen::parseSimulatedSafeArea("10,20,30,40,50", insets));
    EXPECT_FALSE(Screen::parseSimulatedSafeArea("10,-2,30,40", insets));
    EXPECT_FALSE(Screen::parseSimulatedSafeArea("1.5,2,3,4", insets));
    EXPECT_FALSE(Screen::parseSimulatedSafeArea("", insets));
    EXPECT_FALSE(Screen::parseSimulatedSafeArea(nullptr, insets));
}

// ---- 5. the Safe Area component ---------------------------------------------------------------

namespace {

    Entity uiElement(Scene& scene, Entity parent, unsigned int width, unsigned int height) {
        Entity entity = scene.createEntity();
        scene.addComponent<Transform>(entity, Transform());
        RectTransformComponent layout;
        layout.width = width;
        layout.height = height;
        scene.addComponent<RectTransformComponent>(entity, layout);
        if (parent != NULL_ENTITY) scene.addEntityChild(parent, entity, false);
        return entity;
    }

}

TEST_F(SafeAreaTest, ComponentAnchorsTheRootToTheSafeArea) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(20, 100, 40, 50));
    Scene scene;
    Entity panel = uiElement(scene, NULL_ENTITY, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    scene.getSystem<UISystem>()->update(0);

    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_TRUE(layout.usingAnchors);
    EXPECT_EQ(layout.anchorPreset, AnchorPreset::NONE);
    EXPECT_NEAR(layout.anchorPointLeft, 10.0f / 500.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointTop, 50.0f / 1000.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointRight, 480.0f / 500.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointBottom, 975.0f / 1000.0f, 1e-5f);
    EXPECT_EQ(layout.width, 470u);
    EXPECT_EQ(layout.height, 925u);
    const Transform& transform = scene.getComponent<Transform>(panel);
    EXPECT_NEAR(transform.position.x, 10.0f, 1e-4f);
    EXPECT_NEAR(transform.position.y, 50.0f, 1e-4f);

    // edges turned off stay at the reference's edges; extras ignored on request
    SafeAreaComponent& safe = scene.getComponent<SafeAreaComponent>(panel);
    safe.left = false;
    safe.bottom = false;
    safe.includeExtraInsets = false;
    Screen::setExtraInsets(EdgeInsets(0, 30, 0, 0));
    scene.getSystem<UISystem>()->update(0);
    EXPECT_EQ(layout.anchorPointLeft, 0.0f);
    EXPECT_EQ(layout.anchorPointBottom, 1.0f);
    EXPECT_NEAR(layout.anchorPointTop, 50.0f / 1000.0f, 1e-5f);
    safe.includeExtraInsets = true;
    scene.getSystem<UISystem>()->update(0);
    EXPECT_NEAR(layout.anchorPointTop, 80.0f / 1000.0f, 1e-5f);

    // a Screen change shows in the next update
    Screen::clearExtraInsets();
    Screen::setPlatformSafeArea(EdgeInsets());
    scene.getSystem<UISystem>()->update(0);
    EXPECT_EQ(layout.anchorPointTop, 0.0f);
    EXPECT_EQ(layout.anchorPointRight, 1.0f);
    EXPECT_EQ(safe.appliedRevision, Screen::getSafeAreaRevision());
}

// what the editor writes, copies or reads as the scene's values (a pushed stored layout) holds the
// panel without the device's insets: the component drives those fields, they are not data; the
// view gets the device's layout back at the pop
TEST_F(SafeAreaTest, StoredLayoutHoldsThePanelWithoutTheInsets) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(20, 100, 40, 50));
    Scene scene;
    Entity panel = uiElement(scene, NULL_ENTITY, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    UISystem* ui = scene.getSystem<UISystem>().get();
    ui->update(0);
    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_NEAR(layout.anchorPointTop, 50.0f / 1000.0f, 1e-5f);

    ui->pushStoredLayout();
    EXPECT_EQ(layout.anchorPointLeft, 0.0f);
    EXPECT_EQ(layout.anchorPointTop, 0.0f);
    EXPECT_EQ(layout.anchorPointRight, 1.0f);
    EXPECT_EQ(layout.anchorPointBottom, 1.0f);
    EXPECT_EQ(layout.width, 500u);
    EXPECT_EQ(layout.height, 1000u);
    ui->popStoredLayout();
    EXPECT_NEAR(layout.anchorPointLeft, 10.0f / 500.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointTop, 50.0f / 1000.0f, 1e-5f);
    EXPECT_EQ(layout.height, 925u);
}

// a Canvas Scaler scales the UI, not the safe area: the same fractions of the screen in UI units
TEST_F(SafeAreaTest, ComponentInAScaledUIKeepsTheScreenFractions) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(20, 100, 40, 50));
    Scene scene;
    // a UI camera: the Canvas Scaler scales the UI it shows
    const Entity camera = scene.createEntity();
    scene.addComponent<Transform>(camera, Transform());
    CameraComponent cameraComponent;
    cameraComponent.type = CameraType::CAMERA_UI;
    scene.addComponent<CameraComponent>(camera, cameraComponent);
    scene.setCamera(camera);
    CanvasScalerSettings scaler;
    scaler.mode = UIScaleMode::ScaleWithScreenSize;
    scaler.referenceResolution = Vector2(1080, 1920);
    scaler.screenMatchMode = ScreenMatchMode::Expand;
    scene.setCanvasScaler(scaler);
    scene.setCanvasScalerUseProjectDefault(false);
    scene.updateCameraSize();
    ASSERT_TRUE(scene.isUIScaled());
    const Vector2 ui = scene.getSystem<UISystem>()->getCanvasSize();
    ASSERT_GT(std::fabs(ui.x - 500.0f), 1.0f) << "the UI size differs from the game canvas";

    Entity panel = uiElement(scene, NULL_ENTITY, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    scene.getSystem<UISystem>()->update(0);

    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_NEAR(layout.anchorPointLeft, 10.0f / 500.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointTop, 50.0f / 1000.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointRight, 480.0f / 500.0f, 1e-5f);
    EXPECT_NEAR(layout.anchorPointBottom, 975.0f / 1000.0f, 1e-5f);
    EXPECT_NEAR((float)layout.width, ui.x * 470.0f / 500.0f, 1.0f);
    EXPECT_NEAR((float)layout.height, ui.y * 925.0f / 1000.0f, 1.0f);
}

// #1139: a scaled UI whose height has a fraction (2161.08) lays a stretched root out a whole unit
// taller (2162); a Safe Area panel in it, without insets, ends at the root's edge: anchor 1, not
// 2161.08 / 2162 (a portrait Game view saved 0.9999461 for 1)
TEST_F(SafeAreaTest, ComponentInAFractionalUIEndsAtItsParentsEdge) {
    view(1000, 2001, 500, 1000, Scaling::FITWIDTH);
    Scene scene;
    const Entity camera = scene.createEntity();
    scene.addComponent<Transform>(camera, Transform());
    CameraComponent cameraComponent;
    cameraComponent.type = CameraType::CAMERA_UI;
    scene.addComponent<CameraComponent>(camera, cameraComponent);
    scene.setCamera(camera);
    CanvasScalerSettings scaler;
    scaler.mode = UIScaleMode::ScaleWithScreenSize;
    scaler.referenceResolution = Vector2(1080, 1920);
    scaler.screenMatchMode = ScreenMatchMode::Expand;
    scene.setCanvasScaler(scaler);
    scene.setCanvasScalerUseProjectDefault(false);
    scene.updateCameraSize();
    ASSERT_TRUE(scene.isUIScaled());
    UISystem* ui = scene.getSystem<UISystem>().get();
    const float uiHeight = ui->getCanvasSize().y;
    ASSERT_GT(std::ceil(uiHeight) - uiHeight, 0.01f) << "a UI height with a fraction: " << uiHeight;

    Entity root = uiElement(scene, NULL_ENTITY, 10, 10);
    RectTransformComponent& rootLayout = scene.getComponent<RectTransformComponent>(root);
    rootLayout.usingAnchors = true;
    rootLayout.anchorPointRight = 1.0f;
    rootLayout.anchorPointBottom = 1.0f;
    Entity panel = uiElement(scene, root, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    ui->update(0);
    // the panel reads its parent's world rect: placed by this update, its matrix by the next
    Transform& rootTransform = scene.getComponent<Transform>(root);
    rootTransform.modelMatrix = Matrix4::translateMatrix(rootTransform.position);
    ui->update(0);

    ASSERT_EQ(rootLayout.height, (unsigned int)std::ceil(uiHeight));
    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_EQ(layout.anchorPointLeft, 0.0f);
    EXPECT_EQ(layout.anchorPointTop, 0.0f);
    EXPECT_EQ(layout.anchorPointRight, 1.0f);
    EXPECT_EQ(layout.anchorPointBottom, 1.0f);
    EXPECT_EQ(layout.height, rootLayout.height);
}

TEST_F(SafeAreaTest, ComponentUnderASmallerParentClamps) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(20, 100, 40, 50));
    Scene scene;
    // the left half of the canvas
    Entity half = uiElement(scene, NULL_ENTITY, 250, 1000);
    Entity panel = uiElement(scene, half, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    scene.getSystem<UISystem>()->update(0);

    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_NEAR(layout.anchorPointLeft, 10.0f / 250.0f, 1e-5f);
    // the safe area's right edge is outside the parent: its edge
    EXPECT_EQ(layout.anchorPointRight, 1.0f);
    EXPECT_NEAR(layout.anchorPointTop, 0.05f, 1e-5f);

    // a nested Safe Area inside the safe panel is already safe: 0..1 (rule 7.7)
    Screen::setPlatformSafeArea(EdgeInsets(0, 100, 0, 0));
    Scene nested;
    Entity outer = uiElement(nested, NULL_ENTITY, 10, 10);
    nested.addComponent<SafeAreaComponent>(outer, SafeAreaComponent());
    Entity inner = uiElement(nested, outer, 10, 10);
    nested.addComponent<SafeAreaComponent>(inner, SafeAreaComponent());
    nested.getSystem<UISystem>()->update(0);
    // the inner one reads the outer's world rect: placed by this update, its matrix by the next
    Transform& outerTransform = nested.getComponent<Transform>(outer);
    outerTransform.modelMatrix = Matrix4::translateMatrix(outerTransform.position);
    nested.getSystem<UISystem>()->update(0);
    const RectTransformComponent& innerLayout = nested.getComponent<RectTransformComponent>(inner);
    EXPECT_NEAR(innerLayout.anchorPointTop, 0.0f, 1e-5f);
    EXPECT_NEAR(innerLayout.anchorPointBottom, 1.0f, 1e-5f);
}

TEST_F(SafeAreaTest, ComponentInAYUpSceneMirrors) {
    // a 2D camera: layout's "top" (smaller y) is the screen's bottom, so the notch at the
    // screen's top is at the layout's bottom
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(0, 100, 0, 50));
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_ORTHO);
    scene.setCamera(&camera);
    Entity panel = uiElement(scene, NULL_ENTITY, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    scene.getSystem<UISystem>()->update(0);
    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_NEAR(layout.anchorPointTop, 25.0f / 1000.0f, 1e-5f) << "the home indicator (screen bottom)";
    EXPECT_NEAR(layout.anchorPointBottom, 950.0f / 1000.0f, 1e-5f) << "the notch (screen top)";
    // the Top edge off: the screen's top (layout bottom) stays at the edge
    scene.getComponent<SafeAreaComponent>(panel).top = false;
    scene.getSystem<UISystem>()->update(0);
    EXPECT_EQ(layout.anchorPointBottom, 1.0f);
    EXPECT_NEAR(layout.anchorPointTop, 0.025f, 1e-5f);
}

TEST_F(SafeAreaTest, InactiveComponentKeepsItsLastAnchors) {
    view(1000, 2000, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(0, 100, 0, 0));
    Scene scene;
    Entity panel = uiElement(scene, NULL_ENTITY, 10, 10);
    scene.addComponent<SafeAreaComponent>(panel, SafeAreaComponent());
    scene.getSystem<UISystem>()->update(0);
    const RectTransformComponent& layout = scene.getComponent<RectTransformComponent>(panel);
    EXPECT_NEAR(layout.anchorPointTop, 0.05f, 1e-5f);
    // a disabled component
    scene.getComponent<SafeAreaComponent>(panel).enabled = false;
    Screen::setPlatformSafeArea(EdgeInsets(0, 200, 0, 0));
    scene.getSystem<UISystem>()->update(0);
    EXPECT_NEAR(layout.anchorPointTop, 0.05f, 1e-5f);
    // an inactive GameObject
    scene.getComponent<SafeAreaComponent>(panel).enabled = true;
    scene.setEntityActive(panel, false);
    scene.getSystem<UISystem>()->update(0);
    EXPECT_NEAR(layout.anchorPointTop, 0.05f, 1e-5f);
    scene.setEntityActive(panel, true);
    scene.getSystem<UISystem>()->update(0);
    EXPECT_NEAR(layout.anchorPointTop, 0.1f, 1e-5f);
}

TEST_F(SafeAreaTest, EditorReferenceScalesToTheProjectCanvas) {
    // edit mode: the Engine's view is the Scene view; UI is laid out for the 500x1000 canvas as a
    // Play in a 1000x2000 Game view would
    view(300, 300, 500, 1000, Scaling::FITWIDTH);
    Screen::setPlatformSafeArea(EdgeInsets(0, 100, 0, 50));
    Screen::setEditorReference(500, 1000, 1000, 2000, Scaling::FITWIDTH);
    EXPECT_TRUE(Screen::hasEditorReference());
    safeAreaExpectRect(Screen::getSafeArea(), 0, 50, 500, 925);
    EXPECT_EQ(Screen::getSafeAreaCanvasWidth(), 500.0f);
    // a Game view of another aspect: the same fractions of the canvas
    Screen::setEditorReference(500, 1000, 500, 1000, Scaling::STRETCH);
    safeAreaExpectRect(Screen::getSafeArea(), 0, 100, 500, 850);
    // #610: a Game view of another aspect under Fit Width: the canvas a Play there has (500 x 900),
    // which edit mode lays UI out in, the insets at that Play's scale
    Screen::setEditorReference(500, 1000, 1000, 1800, Scaling::FITWIDTH);
    EXPECT_EQ(Screen::getSafeAreaCanvasWidth(), 500.0f);
    EXPECT_EQ(Screen::getSafeAreaCanvasHeight(), 900.0f);
    safeAreaExpectRect(Screen::getSafeArea(), 0, 50, 500, 825);
    Screen::clearEditorReference();
    EXPECT_FALSE(Screen::hasEditorReference());
}

// ---- 6. serialization, prefabs and the exported code -------------------------------------------

using namespace jasperengine::editor;

TEST(SafeAreaComponent, CatalogNamesAndProperties) {
    const ComponentType type = ComponentType::SafeAreaComponent;
    // appended after the Video Player (prefab override masks use the ordinal); later features append after it
    EXPECT_EQ(static_cast<int>(type), static_cast<int>(ComponentType::VideoPlayerComponent) + 1);
    EXPECT_GE(static_cast<int>(LastComponentType), static_cast<int>(type));
    EXPECT_EQ(Catalog::getComponentName(type, true), "safearea");
    EXPECT_EQ(Catalog::getComponentDisplayName(type), "Safe Area");
    EXPECT_EQ(Catalog::getComponentType("safearea"), type);
    EXPECT_EQ(Catalog::getComponentType("SafeAreaComponent"), type);
    EXPECT_TRUE(Catalog::hasEnabledProperty(type));

    Scene scene;
    const Entity entity = scene.createUserEntity();
    scene.addComponent<Transform>(entity, {});
    scene.addComponent<SafeAreaComponent>(entity, {});
    SafeAreaComponent& safe = scene.getComponent<SafeAreaComponent>(entity);
    EXPECT_EQ(Catalog::findProperty(&scene, entity, type, "left").ref, &safe.left);
    EXPECT_EQ(Catalog::findProperty(&scene, entity, type, "includeExtraInsets").ref, &safe.includeExtraInsets);
    EXPECT_EQ(Catalog::findProperty(&scene, entity, type, "enabled").ref, &safe.enabled);
    EXPECT_FALSE(Catalog::findProperty(&scene, entity, type, "appliedRevision").ref) << "runtime, not a property";
    const std::vector<ComponentType> found = Catalog::findComponents(&scene, entity);
    EXPECT_NE(std::find(found.begin(), found.end(), type), found.end());
}

TEST(SafeAreaComponent, StreamWritesOnlyNonDefaults) {
    EXPECT_EQ(Stream::encodeSafeAreaComponent(SafeAreaComponent()).size(), 0u);
    SafeAreaComponent authored;
    authored.left = false;
    authored.includeExtraInsets = false;
    YAML::Node node = Stream::encodeSafeAreaComponent(authored);
    EXPECT_EQ(node.size(), 2u);
    EXPECT_FALSE(node["top"].IsDefined());
    const SafeAreaComponent decoded = Stream::decodeSafeAreaComponent(node);
    EXPECT_FALSE(decoded.left);
    EXPECT_TRUE(decoded.top && decoded.right && decoded.bottom && decoded.enabled);
    EXPECT_FALSE(decoded.includeExtraInsets);

    // decoded over an existing one: what the YAML leaves out is the default again
    SafeAreaComponent existing;
    existing.top = false;
    existing.appliedRevision = 42;
    const SafeAreaComponent over = Stream::decodeSafeAreaComponent(node, &existing);
    EXPECT_TRUE(over.top);
    EXPECT_EQ(over.appliedRevision, 42u);

    // a whole entity: the component and its key round trip
    Scene scene;
    const Entity entity = scene.createUserEntity();
    scene.addComponent<Transform>(entity, {});
    scene.addComponent<RectTransformComponent>(entity, {});
    scene.addComponent<SafeAreaComponent>(entity, authored);
    YAML::Node components = Stream::encodeComponents(entity, &scene, scene.getSignature(entity));
    ASSERT_TRUE(components["safearea"].IsDefined());
    Scene other;
    const Entity copy = other.createUserEntity();
    Stream::decodeComponents(copy, NULL_ENTITY, &other, components);
    ASSERT_TRUE(other.findComponent<SafeAreaComponent>(copy));
    EXPECT_FALSE(other.getComponent<SafeAreaComponent>(copy).left);
    EXPECT_FALSE(other.getComponent<SafeAreaComponent>(copy).includeExtraInsets);

    // a default one is `safearea: {}` and comes back
    Scene plain;
    const Entity plainEntity = plain.createUserEntity();
    plain.addComponent<Transform>(plainEntity, {});
    plain.addComponent<SafeAreaComponent>(plainEntity, {});
    YAML::Node plainComponents = Stream::encodeComponents(plainEntity, &plain, plain.getSignature(plainEntity));
    Scene plainCopy;
    const Entity plainCopyEntity = plainCopy.createUserEntity();
    Stream::decodeComponents(plainCopyEntity, NULL_ENTITY, &plainCopy, YAML::Load(YAML::Dump(plainComponents)));
    EXPECT_TRUE(plainCopy.findComponent<SafeAreaComponent>(plainCopyEntity));

    // removed and added back (undo of Remove Component)
    std::vector<Entity> entities{entity};
    const YAML::Node removed = ProjectUtils::removeEntityComponent(&scene, entity, ComponentType::SafeAreaComponent, entities, true);
    EXPECT_FALSE(scene.findComponent<SafeAreaComponent>(entity));
    ProjectUtils::addEntityComponent(&scene, entity, ComponentType::SafeAreaComponent, entities, removed);
    ASSERT_TRUE(scene.findComponent<SafeAreaComponent>(entity));
    EXPECT_FALSE(scene.getComponent<SafeAreaComponent>(entity).left);
}

TEST(SafeAreaComponent, PrefabInstanceOverride) {
    const ComponentType type = ComponentType::SafeAreaComponent;
    auto make = [](Scene& scene, const SafeAreaComponent& safe) {
        const Entity entity = scene.createUserEntity();
        scene.addComponent<Transform>(entity, {});
        scene.addComponent<SafeAreaComponent>(entity, safe);
        return entity;
    };
    Scene asset;
    const Entity assetRoot = make(asset, SafeAreaComponent());
    Scene instance;
    SafeAreaComponent noBottom;
    noBottom.bottom = false;
    const Entity instanceRoot = make(instance, noBottom);
    EXPECT_EQ(prefabinternal::diffComponentProperties(&asset, assetRoot, &instance, instanceRoot, type),
              std::vector<std::string>{"bottom"});

    prefabinternal::ScratchEntity values;
    values.takeComponents(&instance, instanceRoot, Catalog::componentTypeToSignature(&instance, type));
    Scene loaded;
    const Entity loadedRoot = make(loaded, SafeAreaComponent());
    std::set<std::string> names{"bottom"};
    prefabinternal::copyProperties(values, &loaded, loadedRoot, type, names, "test");
    EXPECT_FALSE(loaded.getComponent<SafeAreaComponent>(loadedRoot).bottom);
    EXPECT_TRUE(loaded.getComponent<SafeAreaComponent>(loadedRoot).top);
}

// ---- 7. device profiles and the overlay --------------------------------------------------------

TEST(SafeAreaDevices, ProfileInsetsForEveryOrientation) {
    constexpr ScreenOrientation P = ScreenOrientation::Portrait;
    constexpr ScreenOrientation LL = ScreenOrientation::LandscapeLeft;
    constexpr ScreenOrientation LR = ScreenOrientation::LandscapeRight;
    constexpr ScreenOrientation PU = ScreenOrientation::PortraitUpsideDown;
    struct Expected { const char* id; EdgeInsets portrait, landscapeLeft, landscapeRight; };
    const Expected table[] = {
        {"iphone_15_pro", EdgeInsets(0, 177, 0, 102), EdgeInsets(177, 0, 177, 63), EdgeInsets(177, 0, 177, 63)},
        {"iphone_15_pro_max", EdgeInsets(0, 177, 0, 102), EdgeInsets(177, 0, 177, 63), EdgeInsets(177, 0, 177, 63)},
        {"iphone_13", EdgeInsets(0, 141, 0, 102), EdgeInsets(141, 0, 141, 63), EdgeInsets(141, 0, 141, 63)},
        {"iphone_x", EdgeInsets(0, 132, 0, 102), EdgeInsets(132, 0, 132, 63), EdgeInsets(132, 0, 132, 63)},
        {"iphone_se", EdgeInsets(), EdgeInsets(), EdgeInsets()},
        {"ipad_pro_11", EdgeInsets(0, 0, 0, 40), EdgeInsets(0, 0, 0, 40), EdgeInsets(0, 0, 0, 40)},
        {"pixel_8", EdgeInsets(0, 128, 0, 0), EdgeInsets(128, 0, 0, 0), EdgeInsets(0, 0, 128, 0)},
        {"pixel_3_xl", EdgeInsets(0, 171, 0, 0), EdgeInsets(171, 0, 0, 0), EdgeInsets(0, 0, 171, 0)},
        {"galaxy_s23", EdgeInsets(0, 110, 0, 0), EdgeInsets(110, 0, 0, 0), EdgeInsets(0, 0, 110, 0)},
    };
    for (const Expected& expected : table) {
        const DeviceProfile* profile = findDeviceProfile(expected.id);
        ASSERT_TRUE(profile) << expected.id;
        EXPECT_EQ(profileInsets(*profile, P), expected.portrait) << expected.id;
        EXPECT_EQ(profileInsets(*profile, LL), expected.landscapeLeft) << expected.id;
        EXPECT_EQ(profileInsets(*profile, LR), expected.landscapeRight) << expected.id;
        int w = 0, h = 0;
        profileSize(*profile, LL, w, h);
        EXPECT_EQ(w, profile->height);
        EXPECT_EQ(h, profile->width);
    }
    // Android upside down: the cutout at the bottom
    EXPECT_EQ(profileInsets(*findDeviceProfile("pixel_8"), PU), EdgeInsets(0, 0, 0, 128));
    // the cutout turns with the screen: the Pixel 8's punch hole (portrait top) on the left in LandscapeLeft
    const Rect hole = profileCutout(*findDeviceProfile("pixel_8"), LL);
    EXPECT_EQ(hole.getX(), 44.0f);
    EXPECT_EQ(hole.getY(), 1080.0f - 498.0f - 84.0f);
    EXPECT_EQ(profileCutout(*findDeviceProfile("pixel_8"), LR).getX(), 2400.0f - 44.0f - 84.0f);

    // the Custom device turns its portrait insets
    CustomDeviceSettings custom;
    custom.width = 1000;
    custom.height = 2000;
    custom.top = 80;
    custom.bottom = 30;
    setCustomDevice(custom);
    const DeviceProfile* profile = findDeviceProfile("custom");
    ASSERT_TRUE(profile);
    EXPECT_EQ(profileInsets(*profile, P), EdgeInsets(0, 80, 0, 30));
    EXPECT_EQ(profileInsets(*profile, LL), EdgeInsets(80, 0, 30, 0));
    EXPECT_EQ(profileInsets(*profile, LR), EdgeInsets(30, 0, 80, 0));
    EXPECT_EQ(profileInsets(*profile, PU), EdgeInsets(0, 30, 0, 80));
    setCustomDevice(CustomDeviceSettings());
}

TEST(SafeAreaDevices, RasterizedOverlay) {
    // an iPhone 13 shrunk to 200 pixels across: corners, notch and home indicator over white
    const DeviceProfile* profile = findDeviceProfile("iphone_13");
    ASSERT_TRUE(profile);
    const int w = 200, h = 433;
    std::vector<uint8_t> image((size_t)w * h * 4, 255);
    rasterizeDeviceOverlay(image.data(), w, h, *profile, ScreenOrientation::Portrait, false);
    auto pixel = [&](int x, int y) { return &image[((size_t)y * w + x) * 4]; };
    EXPECT_EQ(pixel(0, 0)[0], 0) << "outside the rounded corner";
    EXPECT_EQ(pixel(w - 1, h - 1)[0], 0);
    EXPECT_EQ(pixel(w / 2, h / 2)[0], 255) << "the middle of the screen";
    EXPECT_EQ(pixel(w / 2, 4)[0], 0) << "the notch";
    EXPECT_EQ(pixel(4, h / 2)[0], 255) << "the left edge between the corners";
    // the home indicator: light gray at 60% over white, 8 points above the bottom
    const float s = (float)w / (float)profile->width;
    const int barY = (int)std::round(h - (8.0f + 2.5f) * 3.0f * s);
    const uint8_t* bar = pixel(w / 2, barY);
    EXPECT_LT(bar[0], 255);
    EXPECT_GT(bar[0], 200);
    EXPECT_EQ(bar[0], bar[1]);
    EXPECT_EQ(bar[1], bar[2]);

    // the outline: green on the safe rectangle's edge
    std::vector<uint8_t> outlined((size_t)w * h * 4, 255);
    const Rect safe(10, 20, 100, 200);
    rasterizeDeviceOverlay(outlined.data(), w, h, *profile, ScreenOrientation::Portrait, true, &safe, false);
    const uint8_t* edge = &outlined[((size_t)20 * w + 10) * 4];
    EXPECT_EQ(edge[0], 0);
    EXPECT_EQ(edge[1], 255);
    EXPECT_EQ(outlined[((size_t)0 * w + 0) * 4], 255) << "no corner drawn with screen = false";
    EXPECT_EQ(outlined[((size_t)4 * w + w / 2) * 4], 255) << "no cutout drawn with screen = false";
    const uint8_t* noBar = &outlined[((size_t)barY * w + w / 2) * 4];
    EXPECT_EQ(noBar[0], 255) << "no home indicator drawn with screen = false";

    // a punch hole turned with the device: on the left in LandscapeLeft
    const DeviceProfile* pixel8 = findDeviceProfile("pixel_8");
    const int lw = 400, lh = 180;
    std::vector<uint8_t> landscape((size_t)lw * lh * 4, 255);
    rasterizeDeviceOverlay(landscape.data(), lw, lh, *pixel8, ScreenOrientation::LandscapeLeft, false);
    const float ls = (float)lw / 2400.0f;
    const int holeX = (int)((44.0f + 42.0f) * ls);
    const int holeY = (int)((1080.0f - 498.0f - 42.0f) * ls);
    EXPECT_EQ(landscape[((size_t)holeY * lw + holeX) * 4], 0);
    EXPECT_EQ(landscape[((size_t)holeY * lw + (lw - holeX)) * 4], 255);
}

}  // namespace SafeAreaTest_cpp
