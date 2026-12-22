// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Platform services (docs/superpowers/specs/2026-10-31-platform-services-design.md §9): the
// pure rules every platform shares (locale, orientation, frame pacing, URLs, OS strings), the
// frame limiter, Engine's lifecycle events (idempotent pause, focus order), Screen's
// orientation and sleep rules, the editor's device simulation and the project.yaml migration of
// android.orientation. The platforms' own code runs on devices (Android/Web compile checks).

#include <gtest/gtest.h>

#include "Engine.h"
#include "EngineTestAccess.h"
#include "Input.h"
#include "input/InputScheme.h"
#include "subsystem/GamepadCursor.h"
#include "Screen.h"
#include "System.h"
#include "log/Logger.h"
#include "util/FrameLimiter.h"
#include "util/PlatformRules.h"

#include "Platform.h"
#include "Project.h"
#include "Stream.h"
#include "Generator.h"
#include "Workspace.h"
#include "window/DeviceProfiles.h"
#include "support/EditorTestSupport.h"
#include "support/SystemTestAccess.h"

#include <filesystem>
#include <functional>

#include <chrono>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <regex>
#include <string>
#include <vector>

namespace jasperengine::editor {
    // TEST-ONLY seam (Generator.h befriends it)
    struct GeneratorTestAccess {
        static std::string platformCMake(Generator& generator) {
            return generator.getPlatformCMakeConfig(true, WindowSettings(), "/project", "/project/assets", "/project/lua");
        }
    };
}

namespace PlatformServicesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // A System of a given screen that records what the engine asks of the platform
    class RecordingSystem : public System {
    public:
        int width = 1280;
        int height = 720;
        std::vector<std::string> locales = {"en-US"};
        std::string region;
        ScreenOrientation orientation = ScreenOrientation::Portrait;
        bool reportOrientation = false;
        std::vector<std::pair<ScreenOrientation, uint8_t>> policies;
        std::vector<bool> keepScreenOn;
        std::vector<FramePacing> pacings;
        std::vector<std::string> opened;
        // the accelerometer: whether there is one, what Input asked, the samples a poll delivers
        bool accelerometer = false;
        int displayRotation = 0;
        std::vector<bool> accelerometerActive;
        int accelerometerPolls = 0;
        std::vector<Vector3> accelerometerSamples;

        int getScreenWidth() override { return width; }
        bool hasAccelerometer() override { return accelerometer; }
        void setAccelerometerActive(bool active) override { accelerometerActive.push_back(active); }
        void pollAccelerometer() override {
            accelerometerPolls++;
            for (const Vector3& sample : accelerometerSamples) Engine::systemAcceleration(sample.x, sample.y, sample.z);
            accelerometerSamples.clear();
        }
        int getDisplayRotation() override { return displayRotation; }
        int getScreenHeight() override { return height; }
        std::vector<std::string> getPreferredLocales() override { return locales; }
        std::string getRegionOverride() override { return region; }
        void applyOrientationPolicy(ScreenOrientation requested, uint8_t mask) override { policies.push_back({requested, mask}); }
        ScreenOrientation getScreenOrientation() override {
            return reportOrientation ? orientation : System::getScreenOrientation();
        }
        void setKeepScreenOn(bool keepOn) override { keepScreenOn.push_back(keepOn); }
        void applyFramePacing(const FramePacing& pacing) override { pacings.push_back(pacing); }
        void platformLog(const int type, const char* fmt, va_list args) override {
            if (type != D_LOG_WARN) return;
            char text[1024];
            std::vsnprintf(text, sizeof(text), fmt, args);
            warnings.push_back(text);
        }
        std::vector<std::string> warnings;
        // the warnings containing `needle` (the engine's logger delivers on its own thread)
        size_t warningCount(const std::string& needle) {
            ::jasperengine::Logger::flush();
            size_t n = 0;
            for (const std::string& w : warnings) if (w.find(needle) != std::string::npos) n++;
            return n;
        }

    protected:
        bool platformOpenURL(const std::string& url) override {
            opened.push_back(url);
            return true;
        }
    };

    // Installs a RecordingSystem for one test and puts the previous System back
    class PlatformServicesTest : public ::testing::Test {
    protected:
        RecordingSystem system;
        System* previous = nullptr;

        void SetUp() override {
            previous = SystemTestAccess::swap(&system);
            Engine::resetApplicationState();
            Engine::clearAllSubscriptions(true);
        }

        void TearDown() override {
            Engine::clearAllSubscriptions(true);
            Engine::resetApplicationState();
            Engine::setVSyncCount(1);
            Screen::initialize(ScreenOrientation::AutoRotation, PlatformRules::DEFAULT_ALLOWED_ORIENTATIONS, true);
            ::jasperengine::Logger::flush();   // nothing is delivered to this System after it goes
            SystemTestAccess::swap(previous);
        }
    };

    uint8_t platformServicesBits(std::initializer_list<ScreenOrientation> orientations) {
        uint8_t mask = 0;
        for (ScreenOrientation o : orientations) mask |= PlatformRules::orientationBit(o);
        return mask;
    }

    constexpr ScreenOrientation P = ScreenOrientation::Portrait;
    constexpr ScreenOrientation PU = ScreenOrientation::PortraitUpsideDown;
    constexpr ScreenOrientation LL = ScreenOrientation::LandscapeLeft;
    constexpr ScreenOrientation LR = ScreenOrientation::LandscapeRight;
    constexpr ScreenOrientation AUTO = ScreenOrientation::AutoRotation;

}

// ---- 1. SystemLanguage ------------------------------------------------------------------------

TEST(LocaleRules, SystemLanguageOfTags) {
    EXPECT_EQ(LocaleRules::toSystemLanguage("es-MX"), SystemLanguage::Spanish);
    EXPECT_EQ(LocaleRules::toSystemLanguage("pt_BR.UTF-8"), SystemLanguage::Portuguese);
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh-Hant-TW"), SystemLanguage::ChineseTraditional);
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh-HK"), SystemLanguage::ChineseTraditional);
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh_MO"), SystemLanguage::ChineseTraditional);
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh-CN"), SystemLanguage::ChineseSimplified);
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh-Hans"), SystemLanguage::ChineseSimplified);
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh"), SystemLanguage::ChineseSimplified);
    // a script beats the region
    EXPECT_EQ(LocaleRules::toSystemLanguage("zh-Hans-HK"), SystemLanguage::ChineseSimplified);
    EXPECT_EQ(LocaleRules::toSystemLanguage("nb-NO"), SystemLanguage::Norwegian);
    EXPECT_EQ(LocaleRules::toSystemLanguage("nn"), SystemLanguage::Norwegian);
    EXPECT_EQ(LocaleRules::toSystemLanguage("sr-Latn"), SystemLanguage::SerboCroatian);
    EXPECT_EQ(LocaleRules::toSystemLanguage("hr"), SystemLanguage::SerboCroatian);
    EXPECT_EQ(LocaleRules::toSystemLanguage("bs-BA"), SystemLanguage::SerboCroatian);
    EXPECT_EQ(LocaleRules::toSystemLanguage("iw"), SystemLanguage::Hebrew);
    EXPECT_EQ(LocaleRules::toSystemLanguage("he-IL"), SystemLanguage::Hebrew);
    EXPECT_EQ(LocaleRules::toSystemLanguage("in"), SystemLanguage::Indonesian);
    EXPECT_EQ(LocaleRules::toSystemLanguage("hi-IN"), SystemLanguage::Hindi);
    EXPECT_EQ(LocaleRules::toSystemLanguage("C"), SystemLanguage::English);
    EXPECT_EQ(LocaleRules::toSystemLanguage("POSIX"), SystemLanguage::English);
    EXPECT_EQ(LocaleRules::toSystemLanguage("EN_us"), SystemLanguage::English);
    EXPECT_EQ(LocaleRules::toSystemLanguage(""), SystemLanguage::Unknown);
    EXPECT_EQ(LocaleRules::toSystemLanguage("xx"), SystemLanguage::Unknown);
    EXPECT_EQ(LocaleRules::toSystemLanguage("tlh"), SystemLanguage::Unknown);
}

TEST(LocaleRules, SystemLanguageValuesAreUnitys) {
    // UnityEngine.SystemLanguage
    const std::pair<SystemLanguage, int> unity[] = {
        {SystemLanguage::Afrikaans, 0}, {SystemLanguage::Arabic, 1}, {SystemLanguage::Basque, 2},
        {SystemLanguage::Belarusian, 3}, {SystemLanguage::Bulgarian, 4}, {SystemLanguage::Catalan, 5},
        {SystemLanguage::Chinese, 6}, {SystemLanguage::Czech, 7}, {SystemLanguage::Danish, 8}, {SystemLanguage::Dutch, 9},
        {SystemLanguage::English, 10}, {SystemLanguage::Estonian, 11}, {SystemLanguage::Faroese, 12},
        {SystemLanguage::Finnish, 13}, {SystemLanguage::French, 14}, {SystemLanguage::German, 15},
        {SystemLanguage::Greek, 16}, {SystemLanguage::Hebrew, 17}, {SystemLanguage::Hungarian, 18},
        {SystemLanguage::Icelandic, 19}, {SystemLanguage::Indonesian, 20}, {SystemLanguage::Italian, 21},
        {SystemLanguage::Japanese, 22}, {SystemLanguage::Korean, 23}, {SystemLanguage::Latvian, 24},
        {SystemLanguage::Lithuanian, 25}, {SystemLanguage::Norwegian, 26}, {SystemLanguage::Polish, 27},
        {SystemLanguage::Portuguese, 28}, {SystemLanguage::Romanian, 29}, {SystemLanguage::Russian, 30},
        {SystemLanguage::SerboCroatian, 31}, {SystemLanguage::Slovak, 32}, {SystemLanguage::Slovenian, 33},
        {SystemLanguage::Spanish, 34}, {SystemLanguage::Swedish, 35}, {SystemLanguage::Thai, 36},
        {SystemLanguage::Turkish, 37}, {SystemLanguage::Ukrainian, 38}, {SystemLanguage::Vietnamese, 39},
        {SystemLanguage::ChineseSimplified, 40}, {SystemLanguage::ChineseTraditional, 41},
        {SystemLanguage::Unknown, 42}, {SystemLanguage::Hindi, 43},
    };
    for (const auto& [language, value] : unity) {
        EXPECT_EQ((int)language, value) << LocaleRules::systemLanguageName(language);
    }
    EXPECT_STREQ(LocaleRules::systemLanguageName(SystemLanguage::Spanish), "Spanish");
    EXPECT_STREQ(LocaleRules::systemLanguageName((SystemLanguage)99), "Unknown");
    // the other enums keep Unity's values too
    EXPECT_EQ((int)ScreenOrientation::Portrait, 1);
    EXPECT_EQ((int)ScreenOrientation::AutoRotation, 5);
    EXPECT_EQ((int)DeviceOrientation::FaceDown, 6);
    EXPECT_EQ((int)DeviceType::Desktop, 3);
    EXPECT_EQ((int)NetworkReachability::ReachableViaLocalAreaNetwork, 2);
    EXPECT_EQ(SleepTimeout::NeverSleep, -1);
    EXPECT_EQ(SleepTimeout::SystemSetting, -2);
}

// ---- 2. normalize, codes, region ---------------------------------------------------------------

TEST(LocaleRules, NormalizeAndCodes) {
    EXPECT_EQ(LocaleRules::normalize("es_MX.UTF-8@euro"), "es-MX");
    EXPECT_EQ(LocaleRules::normalize("zh_hant_tw"), "zh-Hant-TW");
    EXPECT_EQ(LocaleRules::normalize("C"), "en-US");
    EXPECT_EQ(LocaleRules::normalize("C.UTF-8"), "en-US");
    EXPECT_EQ(LocaleRules::normalize(""), "");
    EXPECT_EQ(LocaleRules::normalize("es-419"), "es-419");
    EXPECT_EQ(LocaleRules::languageCode("PT-br"), "pt");
    EXPECT_EQ(LocaleRules::regionCode("pt-br"), "BR");
    EXPECT_EQ(LocaleRules::regionCode("zh-Hant-TW"), "TW");
    EXPECT_EQ(LocaleRules::regionCode("es-419"), "419");
    EXPECT_EQ(LocaleRules::regionCode("fr"), "");
    EXPECT_EQ(LocaleRules::scriptCode("sr-Latn-RS"), "Latn");
    EXPECT_EQ(LocaleRules::parseLanguageList("es_MX:es:en_US.UTF-8:es"), (std::vector<std::string>{"es-MX", "es", "en-US"}));
    EXPECT_EQ(LocaleRules::resolveRegion("us", "es-MX"), "US");
    EXPECT_EQ(LocaleRules::resolveRegion("", "es-MX"), "MX");
}

TEST_F(PlatformServicesTest, RegionOverrideWinsOverTheLocalesRegion) {
    system.locales = {"es_MX.UTF-8", "en-US"};
    EXPECT_EQ(system.getLocale(), "es-MX");
    EXPECT_EQ(system.getLanguageCode(), "es");
    EXPECT_EQ(system.getRegionCode(), "MX");
    EXPECT_EQ(system.getSystemLanguage(), SystemLanguage::Spanish);
    // a Spanish speaker set to the United States
    system.region = "US";
    EXPECT_EQ(system.getRegionCode(), "US");
    system.locales = {};
    system.region = "";
    EXPECT_EQ(system.getLocale(), "en-US");
}

// ---- 3. orientation mapping --------------------------------------------------------------------

TEST(PlatformRules, AndroidRequestedOrientationOfEveryMask) {
    // fixed requests ignore the mask
    EXPECT_EQ(PlatformRules::androidRequestedOrientation(P, 0), PlatformRules::ANDROID_PORTRAIT);
    EXPECT_EQ(PlatformRules::androidRequestedOrientation(PU, 0), PlatformRules::ANDROID_REVERSE_PORTRAIT);
    EXPECT_EQ(PlatformRules::androidRequestedOrientation(LL, 0), PlatformRules::ANDROID_LANDSCAPE);
    EXPECT_EQ(PlatformRules::androidRequestedOrientation(LR, 0), PlatformRules::ANDROID_REVERSE_LANDSCAPE);

    const ScreenOrientation order[] = {P, PU, LL, LR};
    for (int combination = 0; combination < 16; combination++) {
        uint8_t mask = 0;
        for (int i = 0; i < 4; i++) {
            if (combination & (1 << i)) mask |= PlatformRules::orientationBit(order[i]);
        }
        bool unsupported = false;
        const int value = PlatformRules::androidRequestedOrientation(AUTO, mask, &unsupported);
        int expected = PlatformRules::ANDROID_FULL_USER;
        bool expectedUnsupported = false;
        if (mask == 0) expected = PlatformRules::ANDROID_USER;  // empty: the default set P, LL, LR
        else if (mask == platformServicesBits({P})) expected = PlatformRules::ANDROID_PORTRAIT;
        else if (mask == platformServicesBits({PU})) expected = PlatformRules::ANDROID_REVERSE_PORTRAIT;
        else if (mask == platformServicesBits({LL})) expected = PlatformRules::ANDROID_LANDSCAPE;
        else if (mask == platformServicesBits({LR})) expected = PlatformRules::ANDROID_REVERSE_LANDSCAPE;
        else if (mask == platformServicesBits({P, PU})) expected = PlatformRules::ANDROID_USER_PORTRAIT;
        else if (mask == platformServicesBits({LL, LR})) expected = PlatformRules::ANDROID_USER_LANDSCAPE;
        else if (mask == platformServicesBits({P, LL, LR})) expected = PlatformRules::ANDROID_USER;
        else if (mask == platformServicesBits({P, PU, LL, LR})) expected = PlatformRules::ANDROID_FULL_USER;
        else expectedUnsupported = true;
        EXPECT_EQ(value, expected) << "mask " << (int)mask;
        EXPECT_EQ(unsupported, expectedUnsupported) << "mask " << (int)mask;
        EXPECT_EQ(!PlatformRules::androidOrientationWarning(AUTO, mask).empty(), expectedUnsupported) << "mask " << (int)mask;
    }
    // #1103: the warning names the set and what Android uses instead
    EXPECT_EQ(PlatformRules::androidOrientationWarning(AUTO, platformServicesBits({P, PU, LR})),
              "Android cannot auto-rotate within exactly Portrait, PortraitUpsideDown and LandscapeRight "
              "(Screen.autorotateTo*): it allows all four orientations (fullUser)");
    EXPECT_EQ(PlatformRules::androidOrientationWarning(LR, platformServicesBits({P, PU, LR})), "");
    EXPECT_EQ(PlatformRules::orientationSetText(platformServicesBits({LL})), "LandscapeLeft");
    EXPECT_EQ(PlatformRules::orientationSetText(platformServicesBits({P, LR})), "Portrait and LandscapeRight");
    EXPECT_STREQ(PlatformRules::androidManifestOrientation(PlatformRules::ANDROID_USER_LANDSCAPE), "userLandscape");
    EXPECT_STREQ(PlatformRules::androidManifestOrientation(PlatformRules::ANDROID_FULL_USER), "fullUser");
    EXPECT_STREQ(PlatformRules::androidManifestOrientation(PlatformRules::ANDROID_REVERSE_PORTRAIT), "reversePortrait");
}

TEST(PlatformRules, DeviceOrientationWithHysteresis) {
    using DO = DeviceOrientation;
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(-1, true, DO::Portrait), DO::Unknown);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(5, true, DO::Unknown), DO::Portrait);
    // OrientationEventListener: 270 is the right side up, Unity's LandscapeLeft
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(270, true, DO::Unknown), DO::LandscapeLeft);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(90, true, DO::Unknown), DO::LandscapeRight);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(180, true, DO::Unknown), DO::PortraitUpsideDown);
    // 50 degrees stays portrait (within 45 + 10), 60 turns
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(50, true, DO::Portrait), DO::Portrait);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(60, true, DO::Portrait), DO::LandscapeRight);
    // and back: 40 stays landscape right
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(40, true, DO::LandscapeRight), DO::LandscapeRight);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(30, true, DO::LandscapeRight), DO::Portrait);
    // a tablet whose rotation 0 is landscape: held at 0 degrees it is in LandscapeLeft, a quarter
    // turn clockwise from there is portrait
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(0, false, DO::Unknown), DO::LandscapeLeft);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(90, false, DO::Unknown), DO::Portrait);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(180, false, DO::Unknown), DO::LandscapeRight);
    EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(270, false, DO::Unknown), DO::PortraitUpsideDown);
}

TEST(PlatformRules, DeviceAndInterfaceOrientationAgree) {
    // the display turns the content back as far as the device turned: rotation r counter-clockwise
    // is the listener's (360 - r) clockwise, and both name the same orientation, on phones and tablets
    for (bool naturalPortrait : {true, false}) {
        for (int rotation : {0, 90, 180, 270}) {
            const int degrees = (360 - rotation) % 360;
            EXPECT_EQ(PlatformRules::deviceOrientationFromDegrees(degrees, naturalPortrait, DeviceOrientation::Unknown),
                      PlatformRules::deviceOrientationOf(PlatformRules::orientationFromRotation(rotation, naturalPortrait)))
                << "rotation " << rotation << (naturalPortrait ? " phone" : " tablet");
        }
    }
}

// ---- the accelerometer (#967, docs/specs/input-device-motion.md) -----------------------------

namespace {

    void expectNearVector(const Vector3& actual, const Vector3& expected, const std::string& what) {
        EXPECT_NEAR(actual.x, expected.x, 0.01f) << what;
        EXPECT_NEAR(actual.y, expected.y, 0.01f) << what;
        EXPECT_NEAR(actual.z, expected.z, 0.01f) << what;
    }

}

// The Android emulator's `adb emu sensor set acceleration x:y:z` (m/s^2, the natural frame of a
// natural-portrait phone, gravity included) and what Input.acceleration reads in each screen
// orientation: upright and turned 30 degrees right as the player sees it, with compensateSensors
// on (Unity's default: turned with the screen) and off (the device's frame)
TEST(PlatformRules, AccelerationOfTheEmulatorRows) {
    struct Row { ScreenOrientation orientation; Vector3 injected; Vector3 compensated; };
    const Row rows[] = {
        {P, Vector3(0.0f, 9.81f, 0.0f), Vector3(0.0f, -1.0f, 0.0f)},
        {P, Vector3(-4.905f, 8.496f, 0.0f), Vector3(0.5f, -0.866f, 0.0f)},
        {LL, Vector3(9.81f, 0.0f, 0.0f), Vector3(0.0f, -1.0f, 0.0f)},
        {LL, Vector3(8.496f, 4.905f, 0.0f), Vector3(0.5f, -0.866f, 0.0f)},
        {PU, Vector3(0.0f, -9.81f, 0.0f), Vector3(0.0f, -1.0f, 0.0f)},
        {PU, Vector3(4.905f, -8.496f, 0.0f), Vector3(0.5f, -0.866f, 0.0f)},
        {LR, Vector3(-9.81f, 0.0f, 0.0f), Vector3(0.0f, -1.0f, 0.0f)},
        {LR, Vector3(-8.496f, -4.905f, 0.0f), Vector3(0.5f, -0.866f, 0.0f)},
    };
    for (const Row& row : rows) {
        const Vector3 device = PlatformRules::accelerationFromReaction(row.injected);
        const int rotation = PlatformRules::rotationOf(row.orientation);
        const std::string what = std::string(PlatformRules::orientationName(row.orientation)) + " " + row.injected.toString();
        expectNearVector(PlatformRules::compensateAcceleration(device, rotation, true), row.compensated, what + " compensated");
        expectNearVector(PlatformRules::compensateAcceleration(device, rotation, false), row.injected * (-1.0f / 9.80665f), what + " device");
    }
    // face up reads the same in every orientation
    for (ScreenOrientation orientation : {P, LL, PU, LR}) {
        const Vector3 device = PlatformRules::accelerationFromReaction(Vector3(0.0f, 0.0f, 9.81f));
        expectNearVector(PlatformRules::compensateAcceleration(device, PlatformRules::rotationOf(orientation), true),
                         Vector3(0.0f, 0.0f, -1.0f), PlatformRules::orientationName(orientation));
    }
}

TEST(PlatformRules, AccelerationTurnsByTheDisplayRotation) {
    const Vector3 v(0.1f, 0.2f, 0.3f);
    // a quarter turn counterclockwise: the screen's right is the device's up (Unity: (-y, x, z))
    EXPECT_EQ(PlatformRules::compensateAcceleration(v, 90, true), Vector3(-0.2f, 0.1f, 0.3f));
    EXPECT_EQ(PlatformRules::compensateAcceleration(v, 180, true), Vector3(-0.1f, -0.2f, 0.3f));
    EXPECT_EQ(PlatformRules::compensateAcceleration(v, 270, true), Vector3(0.2f, -0.1f, 0.3f));
    // the nearest quarter, and window.orientation's -90
    EXPECT_EQ(PlatformRules::compensateAcceleration(v, 80, true), Vector3(-0.2f, 0.1f, 0.3f));
    EXPECT_EQ(PlatformRules::compensateAcceleration(v, -90, true), Vector3(0.2f, -0.1f, 0.3f));
    // a natural-landscape tablet shown in its natural landscape (Android rotation 0): its frame is
    // the screen's already, whatever Screen.orientation calls it
    EXPECT_EQ(PlatformRules::compensateAcceleration(v, 0, true), v);
    for (int rotation : {0, 90, 180, 270}) EXPECT_EQ(PlatformRules::compensateAcceleration(v, rotation, false), v);
    EXPECT_EQ(PlatformRules::rotationOf(AUTO), 0);
    EXPECT_EQ(PlatformRules::accelerationFromReaction(Vector3(0.0f, 0.0f, PlatformRules::STANDARD_GRAVITY)), Vector3(0.0f, 0.0f, -1.0f));
}

// "A disabled feature costs nothing": no read, no sensor; the first read starts it, reads (0, 0, 0)
// until its first sample, which the next latch takes; it stops after 3 s without a read
TEST_F(PlatformServicesTest, AccelerometerRunsOnlyWhileTheGameReadsIt) {
    Input::reset();
    system.accelerometer = true;
    auto frame = [](double unscaledSeconds) {
        Input::beginFrame(unscaledSeconds);
        Input::endFrame();
    };
    frame(0.1);
    EXPECT_TRUE(Input::hasAccelerometer());
    EXPECT_TRUE(system.accelerometerActive.empty()) << "asking hasAccelerometer starts nothing";
    EXPECT_EQ(system.accelerometerPolls, 0);
    EXPECT_FALSE(Input::isAccelerometerActive());

    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, 0.0f, 0.0f));
    ASSERT_EQ(system.accelerometerActive, std::vector<bool>{true});
    EXPECT_EQ(Input::getAccelerationEventCount(), 0);
    system.accelerometerSamples = {Vector3(0.2f, 0.0f, -0.9f), Vector3(0.5f, 0.0f, -0.866f)};
    frame(1.0 / 60.0);
    EXPECT_EQ(system.accelerometerPolls, 1);
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.5f, 0.0f, -0.866f));
    EXPECT_EQ(Input::getAccelerationEventCount(), 2);
    // a level: a frame without a sample keeps it
    frame(1.0 / 60.0);
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.5f, 0.0f, -0.866f));
    EXPECT_EQ(Input::getAccelerationEventCount(), 0);

    // compensateSensors: turned with the interface (LandscapeLeft: 90), or the device's frame
    system.displayRotation = 90;
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, 0.5f, -0.866f));
    Input::setCompensateSensors(false);
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.5f, 0.0f, -0.866f));
    EXPECT_EQ(Input::getDeviceAcceleration(), Vector3(0.5f, 0.0f, -0.866f));

    // unread for 3 s: it stops; a read starts it again
    const int polls = system.accelerometerPolls;
    frame(2.99);
    EXPECT_TRUE(Input::isAccelerometerActive());
    EXPECT_EQ(system.accelerometerPolls, polls + 1);
    frame(0.02);
    EXPECT_EQ(system.accelerometerActive, (std::vector<bool>{true, false}));
    EXPECT_FALSE(Input::isAccelerometerActive());
    frame(1.0 / 60.0);
    EXPECT_EQ(system.accelerometerPolls, polls + 1) << "a stopped sensor is not polled";
    Input::getAcceleration();
    EXPECT_EQ(system.accelerometerActive, (std::vector<bool>{true, false, true}));

    // Play stop: stopped, compensateSensors back to its default
    Input::reset();
    EXPECT_EQ(system.accelerometerActive, (std::vector<bool>{true, false, true, false}));
    EXPECT_TRUE(Input::getCompensateSensors());
    EXPECT_EQ(Input::getDeviceAcceleration(), Vector3(0.0f, 0.0f, 0.0f));
}

TEST_F(PlatformServicesTest, AccelerometerStopsWhileTheAppIsPaused) {
    Input::reset();
    system.accelerometer = true;
    EXPECT_EQ(Input::getAccelerationEventCount(), 0);
    ASSERT_EQ(system.accelerometerActive, std::vector<bool>{true});
    Engine::systemPause();
    EXPECT_EQ(system.accelerometerActive, (std::vector<bool>{true, false}));
    // a read while paused starts nothing
    Input::getAcceleration();
    EXPECT_EQ(system.accelerometerActive.size(), 2u);
    Engine::systemResume();
    EXPECT_EQ(system.accelerometerActive, (std::vector<bool>{true, false, true}));
    // A read while paused can itself request a restart. Resume must work without that read too.
    Engine::systemPause();
    Engine::systemResume();
    EXPECT_EQ(system.accelerometerActive, (std::vector<bool>{true, false, true, false, true}));
    Input::reset();

    // a sensor that never ran stays off across a pause
    system.accelerometerActive.clear();
    Engine::systemPause();
    Engine::systemResume();
    EXPECT_TRUE(system.accelerometerActive.empty());
    Input::reset();
}

TEST_F(PlatformServicesTest, AccelerometerOfDesktopsAndInjectedSamples) {
    Input::reset();
    // a desktop: none, (0, 0, 0)
    EXPECT_FALSE(Input::hasAccelerometer());
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, 0.0f, 0.0f));
    // a sample (an input script, the web's first devicemotion event) shows there is one
    Engine::systemAcceleration(0.0f, -1.0f, 0.0f);
    EXPECT_TRUE(Input::hasAccelerometer());
    EXPECT_TRUE(Input::hasAccelerationSample());
    Input::beginFrame();
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, -1.0f, 0.0f));
    // not a number: dropped
    Engine::systemAcceleration(std::nanf(""), 0.0f, 0.0f);
    Input::beginFrame();
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, -1.0f, 0.0f));
    Input::reset();
    EXPECT_FALSE(Input::hasAccelerometer());
}

TEST(PlatformRules, IosMasks) {
    // UIInterfaceOrientationMask: Portrait 2, PortraitUpsideDown 4, LandscapeRight 8, LandscapeLeft 16
    EXPECT_EQ(PlatformRules::iosOrientationMask(P), 2u);
    EXPECT_EQ(PlatformRules::iosOrientationMask(PU), 4u);
    EXPECT_EQ(PlatformRules::iosOrientationMask(LL), 8u);   // UIInterfaceOrientationMaskLandscapeRight
    EXPECT_EQ(PlatformRules::iosOrientationMask(LR), 16u);  // ...LandscapeLeft
    EXPECT_EQ(PlatformRules::iosSupportedMask(LL, platformServicesBits({P})), 8u);
    EXPECT_EQ(PlatformRules::iosSupportedMask(AUTO, platformServicesBits({LL, LR})), 24u);
    EXPECT_EQ(PlatformRules::orientationFromIos(3), LL);
    EXPECT_EQ(PlatformRules::orientationFromIos(4), LR);
    EXPECT_EQ(PlatformRules::iosInterfaceOrientation(LL), 3);
    EXPECT_EQ(PlatformRules::iosPlistOrientations(AUTO, platformServicesBits({P, LL, LR})),
              (std::vector<std::string>{"UIInterfaceOrientationPortrait", "UIInterfaceOrientationLandscapeRight",
                                        "UIInterfaceOrientationLandscapeLeft"}));
    EXPECT_EQ(PlatformRules::iosPlistOrientations(LR, platformServicesBits({P, LL, LR})),
              (std::vector<std::string>{"UIInterfaceOrientationLandscapeLeft"}));
}

TEST(PlatformRules, ResolveOrientationAndNames) {
    EXPECT_EQ(PlatformRules::resolveOrientation(P, LL, platformServicesBits({P})), LL);
    EXPECT_EQ(PlatformRules::resolveOrientation(LR, AUTO, platformServicesBits({LL, LR})), LR);
    EXPECT_EQ(PlatformRules::resolveOrientation(P, AUTO, platformServicesBits({LR, LL})), LL);
    EXPECT_EQ(PlatformRules::resolveOrientation(P, AUTO, platformServicesBits({PU, LR})), LR);
    EXPECT_EQ(PlatformRules::orientationFromSize(1920, 1080), LL);
    EXPECT_EQ(PlatformRules::orientationFromSize(1080, 1920), P);
    ScreenOrientation parsed;
    EXPECT_TRUE(PlatformRules::parseOrientationName("landscape_left", parsed));
    EXPECT_EQ(parsed, LL);
    EXPECT_TRUE(PlatformRules::parseOrientationName("Auto_Rotation", parsed));
    EXPECT_EQ(parsed, AUTO);
    EXPECT_FALSE(PlatformRules::parseOrientationName("sideways", parsed));
}

// ---- 4. frame pacing ---------------------------------------------------------------------------

TEST(PlatformRules, FramePacingTable) {
    auto pace = [](jasperengine::Platform platform, int target, int vsync, double refresh, int maxInterval = 4, bool canDisable = true) {
        return PlatformRules::computeFramePacing(platform, target, vsync, refresh, maxInterval, canDisable);
    };
    // Android: 60 by default, capped by the display, vSyncCount ignored
    EXPECT_EQ(pace(jasperengine::Platform::Android, -1, 1, 60).mobileFps, 60);
    EXPECT_EQ(pace(jasperengine::Platform::Android, 30, 0, 60).mobileFps, 30);
    EXPECT_EQ(pace(jasperengine::Platform::Android, 60, 2, 60).mobileFps, 60);
    EXPECT_EQ(pace(jasperengine::Platform::Android, 120, 1, 60).mobileFps, 60);
    EXPECT_EQ(pace(jasperengine::Platform::iOS, 120, 1, 120).mobileFps, 120);
    EXPECT_EQ(pace(jasperengine::Platform::iOS, -1, 1, 0).mobileFps, 60);  // unknown refresh = 60
    EXPECT_DOUBLE_EQ(pace(jasperengine::Platform::Android, 30, 0, 60).limiterFps, 0.0);
    // desktop with vsync: targetFrameRate ignored (Unity)
    FramePacing p = pace(jasperengine::Platform::Linux, 30, 1, 60);
    EXPECT_EQ(p.swapInterval, 1);
    EXPECT_DOUBLE_EQ(p.limiterFps, 0.0);
    // no vsync: the limiter at the target
    p = pace(jasperengine::Platform::Windows, 30, 0, 60);
    EXPECT_EQ(p.swapInterval, 0);
    EXPECT_DOUBLE_EQ(p.limiterFps, 30.0);
    p = pace(jasperengine::Platform::Linux, -1, 0, 60);
    EXPECT_EQ(p.swapInterval, 0);
    EXPECT_DOUBLE_EQ(p.limiterFps, 0.0);
    // GL / D3D11 present every 2nd vblank; Vulkan (interval 1 only) uses the limiter
    p = pace(jasperengine::Platform::Windows, -1, 2, 144);
    EXPECT_EQ(p.swapInterval, 2);
    EXPECT_DOUBLE_EQ(p.limiterFps, 0.0);
    p = pace(jasperengine::Platform::Linux, -1, 2, 60, 1);
    EXPECT_EQ(p.swapInterval, 1);
    EXPECT_DOUBLE_EQ(p.limiterFps, 30.0);
    // the macOS MTKView backend stays synchronized
    p = pace(jasperengine::Platform::MacOS, 30, 0, 60, 1, false);
    EXPECT_EQ(p.swapInterval, 1);
    EXPECT_DOUBLE_EQ(p.limiterFps, 30.0);
    // web: a limiter, vSyncCount ignored
    p = pace(jasperengine::Platform::Web, 30, 1, 60);
    EXPECT_DOUBLE_EQ(p.limiterFps, 30.0);
    EXPECT_DOUBLE_EQ(pace(jasperengine::Platform::Web, -1, 1, 60).limiterFps, 0.0);
}

TEST_F(PlatformServicesTest, EngineFrameRateSettersFollowUnity) {
    Engine::setTargetFrameRate(0);
    EXPECT_EQ(Engine::getTargetFrameRate(), -1);
    Engine::setTargetFrameRate(5000);
    EXPECT_EQ(Engine::getTargetFrameRate(), 1000);
    Engine::setVSyncCount(9);
    EXPECT_EQ(Engine::getVSyncCount(), 4);
    Engine::setVSyncCount(0);
    Engine::setTargetFrameRate(30);
    ASSERT_FALSE(system.pacings.empty());
    // the base System presents at most every vblank: no vsync, the limiter at 30
    EXPECT_EQ(system.pacings.back().swapInterval, 0);
    EXPECT_DOUBLE_EQ(system.pacings.back().limiterFps, 30.0);
    EXPECT_EQ(Engine::getFramePacing(), system.pacings.back());
}

// ---- 5. frame limiter --------------------------------------------------------------------------

TEST(FrameLimiter, PacesFramesAtTheRate) {
    FrameLimiter limiter;
    const auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < 21; frame++) {
        limiter.wait(50.0);
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    // 20 periods of 20 ms after the first frame; the upper bound is a wall-clock budget, which a
    // loaded host's sleeps can overrun (docs/testing.md)
    EXPECT_GT(seconds, 0.4 * 0.9);
    std::printf("[ bench ] 20 frames at 50 fps in %.3f s (budget %.3f)\n", seconds, 0.4 * 1.25);
    if (const double slack = editor::test::perfSlack(); slack > 0.0) {
        EXPECT_LT(seconds, 0.4 * 1.25 * slack);
    }
}

TEST(FrameLimiter, IsDueSkipsFramesBetweenDeadlines) {
    FrameLimiter limiter;
    EXPECT_TRUE(limiter.isDueAt(10.0, 10.0));   // the first frame
    EXPECT_FALSE(limiter.isDueAt(10.02, 10.0));
    EXPECT_TRUE(limiter.isDueAt(10.02, 0.0));  // no limit: always
}

// ---- 6. lifecycle --------------------------------------------------------------------------------

TEST_F(PlatformServicesTest, PauseAndResumeAreIdempotentAndFocusComesFirst) {
    std::vector<std::string> events;
    Engine::onPause.add("test_pause", [&events]() { events.push_back("pause"); });
    Engine::onResume.add("test_resume", [&events]() { events.push_back("resume"); });
    Engine::onFocus.add("test_focus", [&events](bool focused) { events.push_back(focused ? "focus" : "blur"); });

    EXPECT_TRUE(Engine::isFocused());
    Engine::systemPause();
    Engine::systemPause();
    EXPECT_TRUE(Engine::isPaused());
    EXPECT_FALSE(Engine::isFocused());
    // leaving: focus lost first
    EXPECT_EQ(events, (std::vector<std::string>{"blur", "pause"}));

    events.clear();
    // a platform that says "focused" before "resumed" still resumes first
    Engine::systemFocus(true);
    Engine::systemResume();
    Engine::systemFocus(true);
    EXPECT_EQ(events, (std::vector<std::string>{"resume", "focus"}));

    events.clear();
    // focus changes alone (a dialog over a running game) fire only on change
    Engine::systemFocus(false);
    Engine::systemFocus(false);
    Engine::systemFocus(true);
    EXPECT_EQ(events, (std::vector<std::string>{"blur", "focus"}));
    EXPECT_FALSE(Engine::isPaused());
}

// Pause On Focus Loss (text-entry-gamepad-cursor-back-button R20, D11): one request per focus loss,
// after onFocus(false); a pause the focus loss announced adds none; a pause alone asks "app_paused";
// the Gamepad scheme's pad going asks "gamepad_disconnected"; off, nothing (the menu case is the
// htmlui suite's DocumentBackTest.PauseRequestedOnlyWithoutMenu)
TEST_F(PlatformServicesTest, PauseRequestedOnlyWithoutMenu) {
    std::vector<std::string> events;
    Engine::onFocus.add("test_focus", [&events](bool focused) { events.push_back(focused ? "focus" : "blur"); });
    Engine::onPause.add("test_pause", [&events]() { events.push_back("pause"); });
    Engine::onPauseRequested.add("test_request", [&events](const std::string& reason) { events.push_back("request:" + reason); });

    Engine::setPauseOnFocusLoss(true);
    Engine::systemFocus(false);
    EXPECT_EQ(events, (std::vector<std::string>{"blur", "request:focus_lost"}));
    events.clear();
    Engine::systemPause();
    EXPECT_EQ(events, (std::vector<std::string>{"pause"})) << "the focus loss asked already";

    events.clear();
    Engine::systemResume();
    Engine::systemFocus(true);
    Engine::systemPause();
    EXPECT_EQ(events, (std::vector<std::string>{"focus", "blur", "pause", "request:app_paused"}));
    Engine::systemResume();
    Engine::systemFocus(true);

    // the pad that holds the Gamepad scheme disconnects
    events.clear();
    Engine::systemGamepadConnect(3, "Test Gamepad");
    Engine::systemGamepadButtonDown(3, D_GAMEPAD_BUTTON_X);
    Engine::systemGamepadButtonUp(3, D_GAMEPAD_BUTTON_X);
    InputSchemeTracker::latch();
    ASSERT_EQ(InputSchemeTracker::getCurrent(), InputScheme::Gamepad);
    Engine::systemGamepadDisconnect(3);
    EXPECT_EQ(events, (std::vector<std::string>{"request:gamepad_disconnected"}));
    InputSchemeTracker::reset(false);

    // off: nothing
    events.clear();
    Engine::setPauseOnFocusLoss(false);
    Engine::systemFocus(false);
    Engine::systemFocus(true);
    EXPECT_EQ(events, (std::vector<std::string>{"blur", "focus"}));
}

TEST_F(PlatformServicesTest, OrientationEventOnlyOnChangeAfterTheFirst) {
    std::vector<int> events;
    Engine::onOrientationChanged.add("test_orientation", [&events](int orientation) { events.push_back(orientation); });
    system.reportOrientation = true;
    system.orientation = P;
    Engine::systemOrientationChanged();  // where the view starts
    Engine::systemOrientationChanged();
    system.orientation = LL;
    Engine::systemOrientationChanged();
    Engine::systemOrientationChanged();
    system.orientation = LR;
    Engine::systemOrientationChanged();
    EXPECT_EQ(events, (std::vector<int>{(int)LL, (int)LR}));
}

TEST_F(PlatformServicesTest, QuarterTurnWaitsForTheCanvasAndHalfTurnDoesNot) {
    std::vector<std::string> events;
    Engine::onViewChanged.add("test_canvas", [&events]() { events.push_back("canvas"); });
    Engine::onOrientationChanged.add("test_orientation", [&events](int o) { events.push_back("orientation " + std::to_string(o)); });
    system.reportOrientation = true;
    system.orientation = P;
    system.width = 720;
    system.height = 1280;
    Engine::systemViewChanged();  // the baseline
    events.clear();

    // Android / the web: the rotation is known before the surface has its new size
    system.orientation = LL;
    Engine::systemOrientationChanged();
    EXPECT_TRUE(events.empty());
    system.width = 1280;
    system.height = 720;
    Engine::systemViewChanged();
    EXPECT_EQ(events, (std::vector<std::string>{"canvas", "orientation 3"}));

    // a half turn keeps the size: at once
    events.clear();
    system.orientation = LR;
    Engine::systemOrientationChanged();
    EXPECT_EQ(events, (std::vector<std::string>{"orientation 4"}));

    // a view that never changes shape (a fixed canvas in a page): after the timeout
    events.clear();
    system.orientation = P;
    EngineTestAccess::refreshOrientation([] { return 1.0; });
    EXPECT_TRUE(events.empty());
    EngineTestAccess::refreshOrientation([] { return 1.5; });
    EXPECT_EQ(events, (std::vector<std::string>{"orientation 1"}));
}

TEST_F(PlatformServicesTest, LowMemoryEventAndLifecycleClearing) {
    int lowMemory = 0;
    Engine::onLowMemory.add("test_low_memory", [&lowMemory]() { lowMemory++; });
    Engine::systemLowMemory();
    EXPECT_EQ(lowMemory, 1);
    // lifecycle events go with clearAllSubscriptions(true) and by tag, not with (false)
    Engine::clearAllSubscriptions(false);
    Engine::systemLowMemory();
    EXPECT_EQ(lowMemory, 2);
    Engine::removeSubscriptionsByTag("test_low");
    Engine::systemLowMemory();
    EXPECT_EQ(lowMemory, 2);
}

TEST_F(PlatformServicesTest, OpenUrlRefusesUnsafeUrls) {
    EXPECT_TRUE(system.openURL("https://play.google.com/store/apps/details?id=com.example"));
    EXPECT_TRUE(system.openURL("mailto:support@example.com"));
    EXPECT_TRUE(system.openURL("market://details?id=com.example"));
    EXPECT_FALSE(system.openURL("javascript:alert(1)"));
    EXPECT_FALSE(system.openURL("JavaScript:alert(1)"));
    EXPECT_FALSE(system.openURL("data:text/html,hi"));
    EXPECT_FALSE(system.openURL("file:///etc/passwd"));
    EXPECT_FALSE(system.openURL("vbscript:x"));
    EXPECT_FALSE(system.openURL("www.example.com"));
    EXPECT_FALSE(system.openURL(""));
    EXPECT_FALSE(system.openURL("https://example.com/\nx"));
    // a Windows drive path is no scheme: ShellExecute would run the program
    EXPECT_FALSE(system.openURL("C:\\Windows\\System32\\calc.exe"));
    EXPECT_FALSE(system.openURL("c:/Windows/System32/calc.exe"));
    // Windows protocol handlers that start programs, installers or searches of local files
    for (const char* url : {"ms-msdt:/id PCWDiagnostic", "search-ms:query=x&crumb=location:\\\\host\\share",
                            "search:query=x", "shell:startup", "ms-appinstaller:?source=https://x/app.msix",
                            "ms-officecmd:{}", "MS-MSDT:x", "ms-word:ofe|u|https://x/doc.docx"}) {
        EXPECT_FALSE(system.openURL(url)) << url;
    }
    EXPECT_FALSE(UrlRules::check("C:\\x.exe").empty());
    EXPECT_TRUE(UrlRules::check("itms-apps://apps.apple.com/app/id1").empty());
    EXPECT_TRUE(UrlRules::check("tel:+15551234").empty());
    EXPECT_EQ(system.opened, (std::vector<std::string>{"https://play.google.com/store/apps/details?id=com.example",
                                                       "mailto:support@example.com", "market://details?id=com.example"}));
}

// ---- 7. Screen ---------------------------------------------------------------------------------

TEST_F(PlatformServicesTest, ScreenAutorotateRules) {
    Screen::initialize(AUTO, platformServicesBits({P, LL, LR}), true);
    ASSERT_EQ(system.policies.size(), 1u);
    EXPECT_EQ(system.policies.back(), std::make_pair(AUTO, platformServicesBits({P, LL, LR})));
    // Keep Screen On is a phone and tablet setting (Unity): a desktop starts at the system's
    EXPECT_FALSE(Screen::isMobileSleepPolicy());
    EXPECT_EQ(system.keepScreenOn.back(), false);
    EXPECT_EQ(Screen::getSleepTimeout(), SleepTimeout::SystemSetting);
    // the Player settings are applied at once: the first frame has nothing left to ask
    Screen::applyPendingOrientation();
    EXPECT_EQ(system.policies.size(), 1u);

    // recorded (the getter reads it at once), applied once by the frame
    system.policies.clear();
    Screen::setAutorotate(P, false);
    EXPECT_FALSE(Screen::getAutorotate(P));
    EXPECT_TRUE(system.policies.empty());
    Screen::applyPendingOrientation();
    ASSERT_EQ(system.policies.size(), 1u);
    EXPECT_EQ(system.policies.back().second, platformServicesBits({LL, LR}));
    // nothing changed: nothing asked
    Screen::applyPendingOrientation();
    Screen::setAutorotate(LL, true);
    Screen::setAutorotate(P, true);
    Screen::setAutorotate(P, false);
    Screen::applyPendingOrientation();
    EXPECT_EQ(system.policies.size(), 1u);

    // every one off: the getters read what was set until the frame ends; then the last applied
    // set is kept, with a warning, and nothing is asked
    system.policies.clear();
    Screen::setAutorotate(LL, false);
    Screen::setAutorotate(LR, false);
    EXPECT_FALSE(Screen::getAutorotate(LR));
    EXPECT_EQ(Screen::getAllowedMask(), 0);
    Screen::applyPendingOrientation();
    EXPECT_TRUE(system.policies.empty());
    EXPECT_EQ(Screen::getAllowedMask(), platformServicesBits({LL, LR}));
    EXPECT_TRUE(Screen::getAutorotate(LR));
    EXPECT_EQ(system.warningCount("every orientation was turned off; auto-rotation keeps LandscapeLeft and LandscapeRight"), 1u);
    Screen::setAutorotate(LL, false);
    Screen::applyPendingOrientation();
    ASSERT_EQ(system.policies.size(), 1u);
    EXPECT_EQ(system.policies.back().second, platformServicesBits({LR}));

    // a fixed request: autorotateTo* is stored, not applied (Unity)
    Screen::setOrientation(LL);
    Screen::applyPendingOrientation();
    EXPECT_EQ(system.policies.back(), std::make_pair(LL, platformServicesBits({LR})));
    system.policies.clear();
    Screen::setAutorotate(P, true);
    Screen::applyPendingOrientation();
    EXPECT_TRUE(system.policies.empty());
    EXPECT_EQ(Screen::getRequestedOrientation(), LL);
    // back to auto-rotation: the stored set
    Screen::setOrientation(AUTO);
    Screen::applyPendingOrientation();
    EXPECT_EQ(system.policies.back(), std::make_pair(AUTO, platformServicesBits({P, LR})));
    // outside the enum: ignored
    system.policies.clear();
    Screen::setOrientation((ScreenOrientation)9);
    Screen::applyPendingOrientation();
    EXPECT_TRUE(system.policies.empty());

    // a fixed default is always allowed
    Screen::initialize(LR, platformServicesBits({P}), false);
    EXPECT_EQ(Screen::getAllowedMask(), platformServicesBits({P, LR}));
    EXPECT_EQ(Screen::getSleepTimeout(), SleepTimeout::SystemSetting);
    EXPECT_EQ(system.keepScreenOn.back(), false);
    // a script keeps it on everywhere
    Screen::setSleepTimeout(SleepTimeout::NeverSleep);
    EXPECT_EQ(system.keepScreenOn.back(), true);
}

// #1103: the four setters are set one by one; the platform is asked once, with the final set, in
// either order (each set in between is one Android cannot express, or none)
TEST_F(PlatformServicesTest, ScreenAutorotateSwapAsksThePlatformOnce) {
    const uint8_t portraits = platformServicesBits({P, PU});
    const uint8_t landscapes = platformServicesBits({LL, LR});
    struct Swap { const char* name; uint8_t from; uint8_t to; bool enableFirst; };
    const Swap swaps[] = {
        {"to portrait, enable first", landscapes, portraits, true},
        {"to portrait, disable first", landscapes, portraits, false},
        {"to landscape, enable first", portraits, landscapes, true},
        {"to landscape, disable first", portraits, landscapes, false},
    };
    for (const Swap& swap : swaps) {
        SCOPED_TRACE(swap.name);
        Screen::initialize(AUTO, swap.from, false);
        ::jasperengine::Logger::flush();
        system.policies.clear();
        system.warnings.clear();
        for (int step = 0; step < 2; step++) {
            const bool enable = (step == 0) == swap.enableFirst;
            for (ScreenOrientation o : {P, PU, LL, LR}) {
                const uint8_t bit = PlatformRules::orientationBit(o);
                if (enable && (swap.to & bit)) Screen::setAutorotate(o, true);
                if (!enable && (swap.from & bit)) Screen::setAutorotate(o, false);
            }
        }
        EXPECT_EQ(Screen::getAllowedMask(), swap.to);
        EXPECT_TRUE(system.policies.empty());
        Screen::applyPendingOrientation();
        ASSERT_EQ(system.policies.size(), 1u);
        EXPECT_EQ(system.policies.back(), std::make_pair(AUTO, swap.to));
        EXPECT_EQ(Screen::getAllowedMask(), swap.to);
        EXPECT_EQ(PlatformRules::androidOrientationWarning(AUTO, swap.to), "");
        EXPECT_EQ(system.warningCount("Screen.autorotateTo"), 0u);
        Screen::applyPendingOrientation();
        EXPECT_EQ(system.policies.size(), 1u);
    }

    // a final set Android cannot express is asked once (the Android player warns once for it)
    Screen::initialize(AUTO, landscapes, false);
    system.policies.clear();
    Screen::setAutorotate(P, true);
    Screen::setAutorotate(PU, true);
    Screen::setAutorotate(LL, false);
    Screen::applyPendingOrientation();
    ASSERT_EQ(system.policies.size(), 1u);
    EXPECT_EQ(system.policies.back(), std::make_pair(AUTO, platformServicesBits({P, PU, LR})));
    EXPECT_FALSE(PlatformRules::androidOrientationWarning(AUTO, system.policies.back().second).empty());

    // Screen.orientation in the same frame: the final values, whatever the order; a fixed
    // orientation replaced by AutoRotation in the frame is never asked for
    system.policies.clear();
    Screen::setOrientation(LL);
    Screen::setAutorotate(PU, false);
    Screen::setOrientation(AUTO);
    Screen::applyPendingOrientation();
    ASSERT_EQ(system.policies.size(), 1u);
    EXPECT_EQ(system.policies.back(), std::make_pair(AUTO, platformServicesBits({P, LR})));
}

// #1103: what a script sets in a frame is applied at that frame's end; what is set between frames
// (an input callback, the console) at the next frame's start, before its update
TEST_F(PlatformServicesTest, ScreenOrientationIsAppliedAtTheFrameBoundaries) {
    Screen::initialize(AUTO, platformServicesBits({LL, LR}), false);
    system.policies.clear();
    Engine::pauseGameEvents(false);
    size_t askedAtUpdate = 99;
    bool setInUpdate = true;
    Engine::onUpdate.add("PlatformServicesTest", std::function<void()>([&]() {
        if (setInUpdate) {
            Screen::setAutorotate(P, true);
            Screen::setAutorotate(PU, true);
            Screen::setAutorotate(LL, false);
            Screen::setAutorotate(LR, false);
            setInUpdate = false;
        }
        askedAtUpdate = system.policies.size();
    }));
    Engine::systemUpdate();
    EXPECT_EQ(askedAtUpdate, 0u) << "nothing is asked while the frame's scripts run";
    EXPECT_EQ(system.policies.size(), 1u) << "the frame that set it applies it";
    if (!system.policies.empty()) {
        EXPECT_EQ(system.policies.back(), std::make_pair(AUTO, platformServicesBits({P, PU})));
    }

    // between frames
    Screen::setOrientation(LL);
    Engine::systemUpdate();
    EXPECT_EQ(askedAtUpdate, 2u) << "applied before the next frame's update";
    if (!system.policies.empty()) {
        EXPECT_EQ(system.policies.back().first, LL);
    }
    // frames with nothing set ask nothing
    Engine::systemUpdate();
    Engine::systemUpdate();
    EXPECT_EQ(system.policies.size(), 2u);
    Engine::onUpdate.remove("PlatformServicesTest");
    Engine::pauseGameEvents(true);
}

TEST_F(PlatformServicesTest, ScreenSleepTimeoutAndOrientationOfTheSize) {
    Screen::setSleepTimeout(30);
    EXPECT_EQ(Screen::getSleepTimeout(), SleepTimeout::SystemSetting);
    Screen::setSleepTimeout(SleepTimeout::NeverSleep);
    EXPECT_EQ(Screen::getSleepTimeout(), SleepTimeout::NeverSleep);
    EXPECT_EQ(system.keepScreenOn.back(), true);
    // the base System: from the size, never AutoRotation
    system.width = 720;
    system.height = 1280;
    EXPECT_EQ(Screen::getOrientation(), P);
    system.width = 1280;
    system.height = 720;
    EXPECT_EQ(Screen::getOrientation(), LL);
}

// ---- 8. OS strings -------------------------------------------------------------------------------

TEST(OsRules, AndroidOperatingSystemMatchesTheGamesRegex) {
    const std::string os = OsRules::androidOperatingSystem("14", 34, "UP1A.231005.007", "10754064");
    EXPECT_EQ(os, "Android OS 14 / API-34 (UP1A.231005.007/10754064)");
    std::smatch match;
    ASSERT_TRUE(std::regex_search(os, match, std::regex("Android OS (\\d+)")));
    EXPECT_EQ(match[1].str(), "14");
    EXPECT_EQ(OsRules::windowsOperatingSystem(10, 0, 22631, true), "Windows 11 (10.0.22631) 64bit");
    EXPECT_EQ(OsRules::windowsOperatingSystem(10, 0, 19045, true), "Windows 10 (10.0.19045) 64bit");
    EXPECT_EQ(OsRules::parseBuildNumber("42"), 42);
    EXPECT_EQ(OsRules::parseBuildNumber("1.2"), 1);
    EXPECT_EQ(OsRules::parseBuildNumber("b7"), 7);
    EXPECT_EQ(OsRules::parseBuildNumber(""), 0);
    EXPECT_EQ(OsRules::parseBuildNumber("beta"), 0);
}

// ---- 9. project.yaml migration ---------------------------------------------------------------

TEST(PresentationSettings, AndroidOrientationMigrates) {
    struct Case { const char* android; ScreenOrientation orientation; uint8_t allowed; bool migrated; };
    const Case cases[] = {
        {"portrait", P, platformServicesBits({P}), true},
        {"landscape", LL, platformServicesBits({LL}), true},
        {"sensorPortrait", AUTO, platformServicesBits({P, PU}), true},
        {"sensorLandscape", AUTO, platformServicesBits({LL, LR}), true},
        {"fullSensor", AUTO, platformServicesBits({P, PU, LL, LR}), true},
        {"unspecified", AUTO, PlatformRules::DEFAULT_ALLOWED_ORIENTATIONS, false},
    };
    for (const Case& c : cases) {
        PresentationSettings presentation;
        EXPECT_EQ(Stream::migrateAndroidOrientation(c.android, presentation), c.migrated) << c.android;
        EXPECT_EQ(presentation.defaultOrientation, c.orientation) << c.android;
        EXPECT_EQ(presentation.allowedOrientations, c.allowed) << c.android;
    }
}

TEST(PresentationSettings, ProjectYamlRoundTripAndMigration) {
    Workspace workspace;
    {
        // an older project: the Android-only orientation and keepScreenOn
        Project project;
        YAML::Node node = YAML::Load("android:\n  orientation: sensorLandscape\n  keepScreenOn: false\n  minSdk: 26\n");
        Stream::decodeProject(&project, node, workspace);
        const PresentationSettings& presentation = project.getPresentationSettings();
        EXPECT_EQ(presentation.defaultOrientation, AUTO);
        EXPECT_EQ(presentation.allowedOrientations, platformServicesBits({LL, LR}));
        // dropped: builds always kept the screen on
        EXPECT_TRUE(presentation.keepScreenOn);
        EXPECT_EQ(project.getAndroidProjectSettings().minSdk, 26u);

        const YAML::Node saved = Stream::encodeProject(&project);
        ASSERT_TRUE(saved["presentation"]);
        EXPECT_FALSE(saved["presentation"]["defaultOrientation"]);  // the default
        ASSERT_TRUE(saved["presentation"]["allowedOrientations"].IsSequence());
        EXPECT_EQ(saved["presentation"]["allowedOrientations"].size(), 2u);
        EXPECT_EQ(saved["presentation"]["allowedOrientations"][0].as<std::string>(), "landscape_left");
        EXPECT_FALSE(saved["android"]["orientation"]);
        EXPECT_FALSE(saved["android"]["keepScreenOn"]);
    }
    {
        // presentation wins over a stale android.orientation
        Project project;
        YAML::Node node = YAML::Load(
            "presentation:\n  defaultOrientation: landscape_right\n  keepScreenOn: false\n  targetFrameRate: 30\n"
            "android:\n  orientation: portrait\n");
        Stream::decodeProject(&project, node, workspace);
        const PresentationSettings& presentation = project.getPresentationSettings();
        EXPECT_EQ(presentation.defaultOrientation, LR);
        EXPECT_EQ(presentation.allowedOrientations, PlatformRules::DEFAULT_ALLOWED_ORIENTATIONS);
        EXPECT_FALSE(presentation.keepScreenOn);
        EXPECT_EQ(presentation.targetFrameRate, 30);
        EXPECT_EQ(presentation.effectiveAllowedOrientations(), PlatformRules::DEFAULT_ALLOWED_ORIENTATIONS);

        const YAML::Node saved = Stream::encodeProject(&project);
        EXPECT_EQ(saved["presentation"]["defaultOrientation"].as<std::string>(), "landscape_right");
        EXPECT_FALSE(saved["presentation"]["keepScreenOn"].as<bool>());
        EXPECT_EQ(saved["presentation"]["targetFrameRate"].as<int>(), 30);
        EXPECT_FALSE(saved["presentation"]["allowedOrientations"]);
    }
    {
        // all defaults: nothing written
        Project project;
        Stream::decodeProject(&project, YAML::Load("canvasWidth: 1280\ncanvasHeight: 720\n"), workspace);
        EXPECT_FALSE(Stream::encodeProject(&project)["presentation"]);
    }
}

// text-entry-gamepad-cursor-back-button R28, R32: Player > Pause On Focus Loss and Input > Gamepad
// Cursor are additive project keys: absent, the defaults (and nothing written back); set, they
// round-trip and reach the engine
TEST(PresentationSettings, PauseOnFocusLossAndGamepadCursorRoundTrip) {
    Workspace workspace;
    {
        Project project;
        Stream::decodeProject(&project, YAML::Load("canvasWidth: 1280\ncanvasHeight: 720\n"), workspace);
        EXPECT_FALSE(project.getPresentationSettings().pauseOnFocusLoss);
        EXPECT_EQ(project.getGamepadCursorSettings(), GamepadCursorSettings());
        const YAML::Node saved = Stream::encodeProject(&project);
        EXPECT_FALSE(saved["presentation"]);
        EXPECT_FALSE(saved["input"]);
    }
    {
        Project project;
        Stream::decodeProject(&project, YAML::Load(
            "presentation:\n  pauseOnFocusLoss: true\n"
            "input:\n  gamepadCursor:\n    speed: 500\n    scrollSpeed: 10\n    graphic: ui/cursor.png\n    size: 48\n    hotSpot: [24, 24]\n"),
            workspace);
        EXPECT_TRUE(project.getPresentationSettings().pauseOnFocusLoss);
        const GamepadCursorSettings& cursor = project.getGamepadCursorSettings();
        EXPECT_EQ(cursor.speed, 500.0f);
        EXPECT_EQ(cursor.scrollSpeed, 10.0f);
        EXPECT_EQ(cursor.graphic, "ui/cursor.png");
        EXPECT_EQ(cursor.size, 48.0f);
        EXPECT_EQ(cursor.hotSpot, Vector2(24.0f, 24.0f));
        EXPECT_EQ(cursor.deadzone, 0.2f) << "unset: the default";
        EXPECT_EQ(GamepadCursor::getDefaults().speed, 500.0f) << "the engine has them";

        const YAML::Node saved = Stream::encodeProject(&project);
        EXPECT_TRUE(saved["presentation"]["pauseOnFocusLoss"].as<bool>());
        EXPECT_EQ(saved["input"]["gamepadCursor"]["speed"].as<float>(), 500.0f);
        EXPECT_FALSE(saved["input"]["gamepadCursor"]["deadzone"]);
        EXPECT_EQ(saved["input"]["gamepadCursor"]["hotSpot"][1].as<float>(), 24.0f);
        project.setGamepadCursorSettings(GamepadCursorSettings());
    }
}

// ---- editor device simulation -----------------------------------------------------------------

TEST(DeviceProfiles, SizesInsetsAndRotation) {
    const DeviceProfile* iphone = findDeviceProfile("iphone_15_pro");
    ASSERT_NE(iphone, nullptr);
    EXPECT_STREQ(iphone->model, "iPhone16,1");
    int width = 0, height = 0;
    profileSize(*iphone, LL, width, height);
    EXPECT_EQ(width, 2556);
    EXPECT_EQ(height, 1179);
    EXPECT_EQ(profileInsets(*iphone, P), EdgeInsets(0, 177, 0, 102));
    EXPECT_EQ(profileInsets(*iphone, LR), EdgeInsets(177, 0, 177, 63));
    // iPhones do not turn upside down
    EXPECT_FALSE(profileOrientationMask(*iphone) & PlatformRules::orientationBit(PU));
    EXPECT_EQ(nextProfileOrientation(*iphone, P, PlatformRules::ALL_ORIENTATIONS), LL);
    EXPECT_EQ(nextProfileOrientation(*iphone, LR, PlatformRules::ALL_ORIENTATIONS), P);
    EXPECT_EQ(nextProfileOrientation(*iphone, P, platformServicesBits({P})), P);

    const DeviceProfile* pixel = findDeviceProfile("pixel_8");
    ASSERT_NE(pixel, nullptr);
    // the punch hole on the left in Unity's LandscapeLeft (turned counter-clockwise)
    EXPECT_EQ(profileInsets(*pixel, LL), EdgeInsets(128, 0, 0, 0));
    EXPECT_EQ(profileInsets(*pixel, LR), EdgeInsets(0, 0, 128, 0));
    EXPECT_EQ(profileInsets(*pixel, PU), EdgeInsets(0, 0, 0, 128));
    EXPECT_EQ(nextProfileOrientation(*pixel, LR, PlatformRules::ALL_ORIENTATIONS), PU);
    EXPECT_EQ(findDeviceProfile("nokia_3310"), nullptr);
    for (const DeviceProfile& profile : deviceProfiles()) {
        EXPECT_GT(profile.dpi, 100.0f) << profile.id;
        EXPECT_GT(profile.width, 0) << profile.id;
        EXPECT_LT(profile.width, profile.height) << profile.id;
    }
}

TEST(EditorPlatform, SimulatedDeviceTurnsForTheGamesRequests) {
    Project project;
    editor::Platform platform(&project);
    const DeviceProfile* iphone = findDeviceProfile("iphone_13");
    ASSERT_NE(iphone, nullptr);
    editor::Platform::setSimulatedDevice(iphone, P);
    editor::Platform::setSimulatedLanguage("es_MX");
    EXPECT_EQ(platform.getDeviceModel(), "iPhone14,5");
    EXPECT_EQ(platform.getDeviceType(), DeviceType::Handheld);
    EXPECT_FLOAT_EQ(platform.getScreenDpi(), 460.0f);
    EXPECT_EQ(platform.getLocale(), "es-MX");
    EXPECT_EQ(platform.getRegionCode(), "MX");
    EXPECT_EQ(platform.getSystemLanguage(), SystemLanguage::Spanish);
    EXPECT_TRUE(platform.isEditor());

    // a fixed landscape request turns the portrait device
    platform.applyOrientationPolicy(LL, PlatformRules::DEFAULT_ALLOWED_ORIENTATIONS);
    EXPECT_EQ(editor::Platform::getSimulation().orientation, LL);
    EXPECT_EQ(platform.getDeviceOrientation(), DeviceOrientation::LandscapeLeft);
    // Screen.orientation follows the Game view's layout of it
    editor::Platform::setShownOrientation(LL);
    EXPECT_EQ(platform.getScreenOrientation(), LL);
    // auto-rotation that still allows it keeps it
    platform.applyOrientationPolicy(AUTO, platformServicesBits({LL, LR}));
    EXPECT_EQ(editor::Platform::getSimulation().orientation, LL);
    platform.applyOrientationPolicy(AUTO, platformServicesBits({LR}));
    EXPECT_EQ(editor::Platform::getSimulation().orientation, LR);
    // upside down: the iPhone cannot, it stays
    platform.applyOrientationPolicy(PU, platformServicesBits({PU}));
    EXPECT_EQ(editor::Platform::getSimulation().orientation, LR);

    // Play stop: the toolbar's orientation again, no request
    editor::Platform::endPlaySimulation();
    EXPECT_EQ(editor::Platform::getSimulation().orientation, P);
    EXPECT_EQ(editor::Platform::getRequestedOrientation(), AUTO);

    // URLs and vibrations are recorded
    editor::Platform::resetPlayRecords();
    const System* previous = SystemTestAccess::swap(&platform);
    EXPECT_FALSE(platform.vibrate(400));
    EXPECT_EQ(editor::Platform::getVibrationCount(), 1);
    SystemTestAccess::swap(const_cast<System*>(previous));

    editor::Platform::setSimulatedDevice(nullptr, P);
    editor::Platform::setSimulatedLanguage("");
    EXPECT_EQ(platform.getDeviceType(), DeviceType::Desktop);
    EXPECT_EQ(platform.getDeviceOrientation(), DeviceOrientation::Unknown);
}

// The Game view's Tilt: a simulated device has an accelerometer, lying face up until moved; the
// game's first read gets it, a later Tilt goes to the game while it reads
TEST(EditorPlatform, SimulatedDeviceHasAnAccelerometer) {
    const DeviceProfile* pixel = findDeviceProfile("pixel_8");
    ASSERT_NE(pixel, nullptr);
    Project project;
    editor::Platform platform(&project);
    System* previous = SystemTestAccess::swap(&platform);
    Input::reset();
    EXPECT_FALSE(platform.hasAccelerometer());
    EXPECT_EQ(platform.getDisplayRotation(), 0);
    editor::Platform::setSimulatedDevice(pixel, P);
    EXPECT_TRUE(Input::hasAccelerometer());
    editor::Platform::setShownOrientation(LL);
    EXPECT_EQ(platform.getDisplayRotation(), 90);
    editor::Platform::setShownOrientation(P);

    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, 0.0f, 0.0f));
    Input::beginFrame();
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.0f, 0.0f, -1.0f));
    editor::Platform::setSimulatedAcceleration(Vector3(0.5f, 0.0f, -0.866f));
    Input::beginFrame();
    EXPECT_EQ(Input::getAcceleration(), Vector3(0.5f, 0.0f, -0.866f));

    Input::reset();
    editor::Platform::setSimulatedAcceleration(Vector3(0.0f, 0.0f, -1.0f));
    editor::Platform::setSimulatedDevice(nullptr, P);
    SystemTestAccess::swap(previous);
}

// ---- the generated project's platform sources ------------------------------------------------

TEST(GeneratedProject, PlatformSourcesListEveryBackendFile) {
    // a project built outside an export (Play with C++ scripts, `build_project` desktop) compiles
    // the desktop backends from this list: every source of platform/<os> must be in it (a missing
    // one, as HostServices*, fails at link time), but the entry points, D3D11 (not offered there)
    // and the HTTP and video backends (the engine library compiles them: JASPERENGINE_HTTP_BACKEND,
    // JASPERENGINE_VIDEO_BACKEND)
    Generator generator;
    const std::string cmake = GeneratorTestAccess::platformCMake(generator);
    const std::filesystem::path platform = std::filesystem::path(JASPER_EDITOR_TEST_FIXTURES) / ".." / ".." / ".." / "engine" / "platform";
    ASSERT_TRUE(std::filesystem::is_directory(platform)) << platform;
    int checked = 0;
    for (const char* os : {"linux", "win", "mac"}) {
        for (const auto& entry : std::filesystem::directory_iterator(platform / os)) {
            const std::string name = entry.path().filename().string();
            const std::string extension = entry.path().extension().string();
            if (extension != ".cpp" && extension != ".mm") continue;
            if ((std::string(os) != "mac" && name == "main.cpp") || name == "D3D11Context.cpp" ||
                name.rfind("HttpBackend", 0) == 0 || name.rfind("FFmpegBackend", 0) == 0 || name.rfind("MediaFoundationBackend", 0) == 0) continue;
            EXPECT_NE(cmake.find(std::string("${JASPERENGINE_PLATFORM_DIR}/") + os + "/" + name), std::string::npos)
                << os << "/" << name << " is not in the generated platform sources";
            checked++;
        }
    }
    EXPECT_GE(checked, 18);
    // what HostServicesWin links
    EXPECT_NE(cmake.find("ole32 uuid advapi32"), std::string::npos);
}

}  // namespace PlatformServicesTest_cpp
