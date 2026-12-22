// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "McpInstances.h"

#include <deque>
#include <fstream>

namespace jasperengine::editor::mcp::detail {

template <class Timer>
static std::string probeLostEditor(int pid, const std::filesystem::path& editorLog, std::chrono::milliseconds wait, Timer& timer) {
    const std::string who = "\nthe editor (pid " + std::to_string(pid) + ")";
    const auto until = timer.now() + wait;
    while (editorProcessAlive(pid)) {
        if (timer.now() >= until) {
            return who + " is still running" + (wait.count() > 0 ? " " + std::to_string(wait.count() / 1000) + " s after the connection closed" : std::string());
        }
        timer.pause(std::chrono::milliseconds(50));
    }
    std::string text = who + " is no longer running";
    std::ifstream log(editorLog);
    std::deque<std::string> tail;
    std::string line;
    while (log && std::getline(log, line)) {
        tail.push_back(line);
        if (tail.size() > 15) tail.pop_front();
    }
    if (!tail.empty()) {
        text += "; " + editorLog.generic_string() + " ends:";
        for (const std::string& item : tail) text += "\n" + item;
    }
    return text;
}

} // namespace jasperengine::editor::mcp::detail
