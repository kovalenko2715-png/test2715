// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor's one toolchain install at a time (Preferences > External Tools > Toolchains, a build's Install button):
// toolchains::install on a worker thread, its progress and Cancel, and the SDK licence dialog it waits on
// (docs/specs/S103-android-compile-in-editor.md R1: the user accepts the licence, the editor never does).

#include "toolchains/Toolchains.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace jasperengine::editor::toolchains {

    class ToolchainInstallTask {
    public:
        static ToolchainInstallTask& get();
        ~ToolchainInstallTask();

        // false when one already runs
        bool start(const std::vector<std::string>& toolsOrGroups, const ProbeContext& context);
        bool running() const;
        void cancel();

        struct Snapshot {
            bool running = false;
            std::vector<std::string> tools;
            InstallProgress progress;
            std::string lastLine;
            std::optional<InstallResult> result;   // the last install's, once it ended
        };
        Snapshot snapshot() const;

        // Main thread, every frame: the licence dialog while the install waits on it, and the progress modal
        void drawModals();

        // the licence the worker waits on (tests answer it as the dialog does)
        std::optional<LicenceText> pendingLicence() const;
        void answerLicence(bool accepted);

    private:
        ToolchainInstallTask() = default;
        bool askLicence(const LicenceText& licence);

        mutable std::mutex mutex;
        std::condition_variable answered;
        std::thread worker;
        std::atomic<bool> cancelRequested{false};
        bool busy = false;
        std::vector<std::string> tools;
        InstallProgress progress;
        std::string lastLine;
        std::optional<InstallResult> result;
        std::optional<LicenceText> licence;
        std::optional<bool> licenceAnswer;
    };

}
