// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPER_TEST_SYSTEM_H
#define JASPER_TEST_SYSTEM_H

#include "System.h"
#include "input/TextEntry.h"

#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace jasperengine { namespace test {

    // The engine's System for the test binaries: a settable screen size, the target's asset
    // directory as the asset root (TestPaths), user data and caches in the build directory,
    // and a copy of every log line so tests can assert on errors and warnings (LogCapture).
    class TestSystem : public System {
    public:
        struct LogEntry {
            int type;               // D_LOG_VERBOSE, D_LOG_DEBUG, D_LOG_WARN, D_LOG_ERROR, 0 = print
            std::string message;    // formatted, without the priority prefix
        };

        TestSystem();

        // the engine's system instance (Engine::systemInit is called once, in main)
        static TestSystem& get();

        // What a test seam that swaps System's instance (SystemTestAccess::swap) holds: the log
        // thread holds it too while platformLog reads the instance and forwards a line, so a swap
        // neither races that read nor lands inside the forward to the System it takes out
        static std::mutex& instanceMutex();

        void setScreenSize(int width, int height);

        int getScreenWidth() override;
        int getScreenHeight() override;

        // a phone or tablet for the tests that ask (the debug overlay's scale); off by default
        bool touchDevice = false;
        float screenDpi = 0.0f;
        bool isTouchDevice() override { return touchDevice; }
        // the device's languages (the localisation tests); empty: the base's {"en-US"}
        std::vector<std::string> preferredLocales;
        std::vector<std::string> getPreferredLocales() override {
            return preferredLocales.empty() ? System::getPreferredLocales() : preferredLocales;
        }
        float getScreenDpi() override { return screenDpi; }

        // a window with nothing to draw into (minimized), on any backend: the swapchain reported
        // invalid with its size and formats still set, as VulkanContext and D3D11Context report it
        bool swapchainInvalid = false;
        sg_swapchain getSokolSwapchain() override;

#if defined(SOKOL_VULKAN) && defined(JASPER_TEST_HAS_GPU)
        // the device of the headless VulkanContext; the swapchain is never acquired (invalid), so
        // nothing is ever presented
        sg_environment getSokolEnvironment() override;
#elif defined(SOKOL_METAL) && defined(JASPER_TEST_HAS_GPU)
        // the headless Metal device; no swapchain pass is ever begun (frames render into the
        // GpuEnvironment target)
        sg_environment getSokolEnvironment() override;
#endif

        std::string getAssetPath() override;      // TestPaths::assetDir, or the override
        // another asset root (absolute; "" = TestPaths::assetDir): a test that loads a fixture
        // directory as a project's assets directory (phase-2 golden pages: their import manifest)
        void setAssetPath(const std::string& path);
        std::string getUserDataPath() override;   // <binary>/userdata, or the override
        void setUserDataPath(const std::string& path);  // empty: back to the default
        // Live paths ahead of the overrides (editor tests on a headless Project: its assets,
        // Lua and user data folders, read on every call as the editor's Platform reads them);
        // an empty function: the overrides / defaults. clearPathProvider resets all three.
        struct PathProvider {
            std::function<std::string()> assets;
            std::function<std::string()> lua;
            std::function<std::string()> userData;
        };
        void setPathProvider(PathProvider provider);
        void clearPathProvider();
        bool syncFileSystem() override;           // counts the calls
        int fileSystemSyncs = 0;
        // the folders excludeFromBackup was given (recorded: nothing is marked)
        void excludeFromBackup(const std::string& folder) override { backupExclusions.push_back(folder); }
        std::vector<std::string> backupExclusions;
        // the URLs System::openURL handed to the platform (recorded, nothing opens; taken as opened)
        std::vector<std::string> openedUrls;
        std::string getCachePath() override;      // <binary>/userdata
        std::string getCrashReportPath() override;   // "": the unit tests install no crash handler
        std::string getLuaPath() override;        // TestPaths::assetDir
        std::string getShaderPath() override;     // <binary>/shaders (empty: runtime compilation)
        bool isUserDataLoaded() override;

        void platformLog(const int type, const char* fmt, va_list args) override;

    protected:
        bool platformOpenURL(const std::string& url) override;

    public:
        // the engine's log reaches platformLog through a PlatformSink; the readers below
        // flush the logger first, so what was logged before them is there
        void installLogSinks() override;

        // recorded for the input tests (phase 1): the base clipboard is kept
        void showVirtualKeyboard(std::wstring text = L"") override;
        // also counted in virtualKeyboardShows (text-entry spec part A)
        void showVirtualKeyboard(const std::wstring& text, const TextEntryTraits& traits) override;
        void hideVirtualKeyboard() override;
        void updateVirtualKeyboardText(const std::wstring& text, int selectionStart, int selectionEnd) override;
        // a phone's keyboard that keeps the text (the resync tests); off by default
        bool keepsKeyboardText = false;
        bool keepsVirtualKeyboardText() override { return keepsKeyboardText; }
        void setTextInputArea(float x, float y, float width, float height) override;
        void setMouseCursor(CursorType type) override;
        int virtualKeyboardShows = 0;
        int virtualKeyboardHides = 0;
        std::wstring virtualKeyboardText;
        // the traits of the last show (the defaults after a text-only show)
        TextEntryTraits virtualKeyboardTraits;
        // what the platform was told by updateVirtualKeyboardText
        int virtualKeyboardUpdates = 0;
        std::wstring virtualKeyboardUpdateText;
        int virtualKeyboardSelection[2] = {0, 0};
        float textInputArea[4] = {0, 0, 0, 0};
        int textInputAreaCalls = 0;
        CursorType mouseCursor = CursorType::ARROW;

        // the log since the running test started (TestMain clears it then) or the last clearLogs
        std::vector<LogEntry> getLogs() const;
        // entries of that type whose message contains `text` (all of the type when empty)
        size_t countLogs(int type, const std::string& text = "") const;
        void clearLogs();

        // lines logged since the process started, clearLogs included: a position for getLogsSince
        size_t getLogSequence() const;
        // the entries logged at or after that position that clearLogs has not removed
        std::vector<LogEntry> getLogsSince(size_t sequence) const;

    private:
        int screenWidth = 640;
        int screenHeight = 360;
        std::string assetPathOverride;
        std::string userDataPathOverride;
        PathProvider pathProvider;

        mutable std::mutex logMutex;
        std::vector<LogEntry> logs;
        size_t clearedLogs = 0;     // entries clearLogs removed: logs[0] is entry number clearedLogs
    };

} }

#endif //JASPER_TEST_SYSTEM_H
