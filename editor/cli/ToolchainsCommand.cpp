// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ToolchainsCommand.h"

#include "AppSettings.h"
#include "toolchains/Toolchains.h"
#include "util/FileUtils.h"

#include "json.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace jasperengine::editor;
namespace tc = jasperengine::editor::toolchains;
using ordered_json = nlohmann::ordered_json;

namespace {

    std::atomic<bool> toolchainsInterrupted{false};

    void onToolchainsInterrupt(int) {
        toolchainsInterrupted.store(true);
    }

    void attachToolchainsConsole() {
#if defined(_WIN32)
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* out = nullptr;
            FILE* err = nullptr;
            FILE* in = nullptr;
            (void)freopen_s(&out, "CONOUT$", "w", stdout);
            (void)freopen_s(&err, "CONOUT$", "w", stderr);
            (void)freopen_s(&in, "CONIN$", "r", stdin);
        }
#endif
    }

    ordered_json probeJson(const tc::Probe& p) {
        ordered_json item = {{"tool", p.tool}, {"name", p.displayName}, {"status", tc::statusCode(p.status)}, {"pinned", p.pinned}};
        if (!p.requiredVersion.empty()) item["required"] = p.requiredVersion;
        if (!p.foundVersion.empty()) item["found"] = p.foundVersion;
        if (!p.path.empty()) item["path"] = FileUtils::pathToUtf8(p.path);
        if (!p.message.empty()) item["message"] = p.message;
        if (p.action != tc::Action::None) item["action"] = tc::actionCode(p.action);
        if (!p.next.empty()) item["next"] = p.next;
        if (p.downloadBytes) item["download_bytes"] = p.downloadBytes;
        return item;
    }

    void printProbe(const tc::Probe& p) {
        std::printf("tool: %s %s%s %s%s\n", p.tool.c_str(), tc::statusCode(p.status), p.pinned ? "" : " (yours, unpinned)",
                    p.displayName.c_str(), p.path.empty() ? "" : (" " + FileUtils::pathToUtf8(p.path)).c_str());
        if (!p.message.empty()) std::printf("  why: %s\n", p.message.c_str());
        if (!p.next.empty()) std::printf("  next: %s\n", p.next.c_str());
    }

    // y/yes accepts; anything else, or the end of the input, declines
    bool askLicence(const tc::LicenceText& licence) {
        std::fprintf(stderr, "\n---- %s ----\n%s\n---- end of %s ----\n", licence.id.c_str(), licence.text.c_str(), licence.id.c_str());
        std::fprintf(stderr, "Accept the licence %s? (y/N): ", licence.id.c_str());
        std::fflush(stderr);
        std::string answer;
        if (!std::getline(std::cin, answer)) {
            std::fprintf(stderr, "\n(no answer: declined)\n");
            return false;
        }
        while (!answer.empty() && (answer.back() == '\r' || answer.back() == ' ')) answer.pop_back();
        return answer == "y" || answer == "Y" || answer == "yes" || answer == "Yes";
    }

}

int ToolchainsCommand::run(int argc, char** argv, const char* executableName) {
    attachToolchainsConsole();
    std::string action;
    std::vector<std::string> operands;
    tc::ProbeContext context;
    bool json = false, reinstall = false;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            std::string tools, groups;
            for (const std::string& id : tc::toolIds()) tools += " " + id;
            for (const std::string& id : tc::groupNames()) groups += " " + id;
            std::printf("Usage: %s toolchains list | install <tool|group>... | remove <tool> [--target-sdk N] [--reinstall] [--json]\n"
                        "The toolchains native builds need: the pinned ones the editor installs (verified against the SHA-256\n"
                        "compiled into it) and the vendor ones it checks (Visual Studio, Xcode).\n"
                        "Tools:%s\nGroups:%s\n"
                        "install shows each Android SDK licence and reads your answer from stdin (y accepts).\n",
                        executableName, tools.c_str(), groups.c_str());
            return 0;
        } else if (arg == "--json") {
            json = true;
        } else if (arg == "--reinstall") {
            reinstall = true;
        } else if (arg == "--target-sdk") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "toolchains: --target-sdk needs an API level\n");
                return 2;
            }
            context.androidTargetSdk = static_cast<unsigned int>(std::strtoul(argv[++i], nullptr, 10));
        } else if (action.empty()) {
            action = arg;
        } else {
            operands.push_back(arg);
        }
    }
    // Preferences > External Tools: the user's own tools and the Linux compiler choice
    AppSettings::initialize();
    if (action == "list") {
        std::vector<std::string> all = operands;
        if (all.empty()) all = tc::toolIds();
        const std::vector<tc::Probe> probes = tc::probeAll(all, context);
        if (json) {
            ordered_json list = ordered_json::array();
            for (const tc::Probe& p : probes) list.push_back(probeJson(p));
            std::printf("%s\n", ordered_json{{"root", FileUtils::pathToUtf8(tc::toolchainsRoot())}, {"tools", list}}.dump(2).c_str());
        } else {
            std::printf("root: %s\n", FileUtils::pathToUtf8(tc::toolchainsRoot()).c_str());
            for (const tc::Probe& p : probes) printProbe(p);
        }
        return 0;
    }
    if (action == "remove") {
        if (operands.size() != 1) {
            std::fprintf(stderr, "toolchains remove: needs one tool\n");
            return 2;
        }
        std::string error;
        if (!tc::remove(operands[0], context, error)) {
            std::fprintf(stderr, "toolchains remove: %s\n", error.c_str());
            return 1;
        }
        std::printf("removed: %s\n", operands[0].c_str());
        return 0;
    }
    if (action != "install") {
        std::fprintf(stderr, "toolchains: list, install or remove (try --help)\n");
        return 2;
    }
    if (operands.empty()) {
        std::fprintf(stderr, "toolchains install: name a tool or group (try --help)\n");
        return 2;
    }
    std::signal(SIGINT, onToolchainsInterrupt);
    tc::InstallOptions options;
    options.context = context;
    options.reinstall = reinstall;
    options.cancel = &toolchainsInterrupted;
    options.licences = askLicence;
    std::mutex printing;
    auto lastPrint = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    std::string lastStep;
    options.progress = [&](const tc::InstallProgress& progress) {
        std::lock_guard<std::mutex> lock(printing);
        const auto now = std::chrono::steady_clock::now();
        const std::string step = progress.tool + " " + progress.step;
        if (step == lastStep && now - lastPrint < std::chrono::seconds(2)) return;
        lastStep = step;
        lastPrint = now;
        if (progress.total) std::fprintf(stderr, "%s: %llu / %llu MB\n", step.c_str(),
                                                 static_cast<unsigned long long>(progress.done >> 20),
                                                 static_cast<unsigned long long>(progress.total >> 20));
        else std::fprintf(stderr, "%s\n", step.c_str());
    };
    options.output = [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(printing);
        std::fprintf(stderr, "%s\n", line.c_str());
    };
    const tc::InstallResult result = tc::install(operands, options);
    std::signal(SIGINT, SIG_DFL);
    if (json) {
        ordered_json after = ordered_json::array();
        for (const tc::Probe& p : result.after) after.push_back(probeJson(p));
        ordered_json out = {{"ok", result.ok}, {"cancelled", result.cancelled}, {"installed", result.installed}, {"tools", after}};
        if (!result.error.empty()) out["error"] = result.error;
        std::printf("%s\n", out.dump(2).c_str());
    } else {
        for (const std::string& tool : result.installed) std::printf("installed: %s\n", tool.c_str());
        for (const tc::Probe& p : result.after) printProbe(p);
    }
    if (!result.ok) {
        std::fprintf(stderr, "toolchains install: %s\n", result.error.c_str());
        return 1;
    }
    for (const tc::Probe& p : result.after)
        if (!p.ok()) return 1;
    return 0;
}
