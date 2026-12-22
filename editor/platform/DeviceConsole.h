// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor's side of the remote console (docs/specs/console-variables-and-remote-console.md
// R18-R23): a fresh token per device run, the player's port from its log, one request over a
// loopback connection, and the Console window's device command field (completion and history).
// The player's side is engine/core/debug/RemoteConsole.h.

#include "json.hpp"

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor::platform::deviceconsole {

    // 32 random hex characters (128 bits) from the system's random source
    std::string makeToken();

    // a device's log line: the port the player listens on ("Remote console: listening on
    // 127.0.0.1:<port>"), and whether it is a release player's "no remote console" line
    std::optional<int> listeningPort(const std::string& line);
    bool releaseLine(const std::string& line);

    // Connects to 127.0.0.1:port, sends the token, then the request ({"command"} or {"complete",
    // "cursor"}, an id added), and reads its answer within timeoutMs. False with the reason.
    bool request(int port, const std::string& token, nlohmann::json request, nlohmann::json& answer, int timeoutMs, std::string& error);

    // the console result of an answer ({"result": {...}}), or the error it carries
    bool resultOf(const nlohmann::json& answer, nlohmann::json& result, std::string& error);

    // The Console window's command field of one device run: the overlay's keys (dev-console R14)
    // over a channel that answers later. Tab asks the device; its answer applies when the line did
    // not change meanwhile; a Tab that changes nothing, or a second within 1 s, lists the candidates.
    class CommandField {
    public:
        static constexpr size_t HISTORY_LINES = 32;
        static constexpr double DOUBLE_TAB_SECONDS = 1.0;

        // Enter: the line to send ("" when blank); it joins the history
        std::string submit(const std::string& line);
        // Up (-1) / Down (+1): the line to show; past the newest, what was being typed
        std::string walk(int direction, const std::string& current);

        // Tab at `now` (seconds) on `line` with the cursor at `cursor` bytes: whether a completion
        // must be asked for (false while one is pending)
        bool tab(const std::string& line, size_t cursor, double now);
        bool completionPending() const { return pending; }
        // the device's completion ({replacement, candidates, start}) for the Tab asked: the new
        // line (and its cursor) when it applies, and the candidates line to print ("" none)
        struct Applied {
            bool changed = false;
            std::string line;
            size_t cursor = 0;
            std::string listed;
        };
        Applied completed(const nlohmann::json& completion, const std::string& lineNow);
        void cancelCompletion() { pending = false; }

    private:
        std::vector<std::string> history;
        size_t historyAt = 0;
        std::string draft;
        bool pending = false;
        std::string askedLine;
        size_t askedCursor = 0;
        double lastTab = -10.0;
        bool again = false;
    };

}
