// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "DeviceConsole.h"

#include "debug/RemoteConsole.h"
#include "mcp/McpSocket.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <random>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <stdlib.h>
#elif defined(__ANDROID__)
// getrandom() is only declared from API 34 in Bionic; /dev/urandom is the same source
#include <fcntl.h>
#include <unistd.h>
#else
#include <sys/random.h>
#include <sys/types.h>
#endif

namespace jasperengine::editor::platform::deviceconsole {

namespace net = jasperengine::editor::mcp::net;

namespace {

    // 16 bytes from the operating system's cryptographic source (std::random_device is not
    // guaranteed to be one); false when it gave none
    bool systemRandom(unsigned char* bytes, size_t count) {
#if defined(_WIN32)
        return BCryptGenRandom(nullptr, bytes, static_cast<ULONG>(count), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__APPLE__)
        arc4random_buf(bytes, count);
        return true;
#elif defined(__ANDROID__)
        const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        size_t got = 0;
        while (got < count) {
            const ssize_t n = read(fd, bytes + got, count - got);
            if (n < 0) {
                if (errno == EINTR) continue;
                close(fd);
                return false;
            }
            if (n == 0) {
                close(fd);
                return false;
            }
            got += static_cast<size_t>(n);
        }
        close(fd);
        return true;
#else
        size_t got = 0;
        while (got < count) {
            const ssize_t n = getrandom(bytes + got, count - got, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            got += static_cast<size_t>(n);
        }
        return true;
#endif
    }

}

std::string makeToken() {
    unsigned char bytes[16] = {};
    if (!systemRandom(bytes, sizeof(bytes))) {
        // (never on the editor's platforms) the standard source, rather than no token
        std::random_device random;
        for (unsigned char& byte : bytes) byte = static_cast<unsigned char>(random());
    }
    std::string token;
    for (unsigned char byte : bytes) {
        char text[4];
        std::snprintf(text, sizeof(text), "%02x", byte);
        token += text;
    }
    return token;
}

std::optional<int> listeningPort(const std::string& line) {
    const std::string prefix = console::remote::LISTENING_PREFIX;
    const size_t at = line.find(prefix);
    if (at == std::string::npos) return std::nullopt;
    int port = 0;
    size_t i = at + prefix.size();
    for (; i < line.size() && line[i] >= '0' && line[i] <= '9' && port <= 65535; i++) port = port * 10 + (line[i] - '0');
    if (i == at + prefix.size() || port <= 0 || port > 65535) return std::nullopt;
    return port;
}

bool releaseLine(const std::string& line) {
    return line.find(console::remote::RELEASE_LINE) != std::string::npos;
}

namespace {

    // one line within the time left; false when the peer went or the time ran out
    bool consoleReadLine(net::Handle socket, std::string& buffer, std::string& line, std::chrono::steady_clock::time_point until) {
        while (buffer.find('\n') == std::string::npos) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            if (left <= 0 || net::waitReadable(socket, static_cast<int>(left)) <= 0) return false;
            if (net::receive(socket, buffer) <= 0) return false;
        }
        const size_t newline = buffer.find('\n');
        line = buffer.substr(0, newline);
        buffer.erase(0, newline + 1);
        return true;
    }

}

bool request(int port, const std::string& token, nlohmann::json body, nlohmann::json& answer, int timeoutMs, std::string& error) {
    if (!net::initialize()) {
        error = "could not initialize sockets";
        return false;
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const net::Handle socket = net::connectLoopback(port, timeoutMs, error);
    if (socket == net::INVALID) {
        error = "cannot reach its remote console (127.0.0.1:" + std::to_string(port) + ", " + error + ")";
        return false;
    }
    std::string buffer, line;
    bool ok = net::sendAll(socket, nlohmann::json({{"token", token}}).dump() + "\n") && consoleReadLine(socket, buffer, line, until);
    if (ok) {
        const nlohmann::json hello = nlohmann::json::parse(line, nullptr, false);
        if (!hello.is_object() || !hello.value("ok", false)) {
            error = "its remote console refused the token (another run's player answers on that port)";
            ok = false;
        }
    } else {
        error = "its remote console did not answer";
    }
    if (ok) {
        if (!body.contains("id")) body["id"] = 1;
        ok = net::sendAll(socket, body.dump() + "\n") && consoleReadLine(socket, buffer, line, until);
        // the player says within 5 s when it did not take a line (and then it never runs); silence
        // past that means the game took it and is still running it
        if (!ok) error = "the game took the line but gave no answer in " + std::to_string(timeoutMs / 1000) +
                         " s: it may still be running it (read_console categories [\"device\"] for its log)";
    }
    net::close(socket);
    if (!ok) return false;
    answer = nlohmann::json::parse(line, nullptr, false);
    if (answer.is_discarded() || !answer.is_object()) {
        error = "its remote console answered something that is not JSON";
        return false;
    }
    return true;
}

bool resultOf(const nlohmann::json& answer, nlohmann::json& result, std::string& error) {
    if (answer.is_object() && answer.contains("result") && answer["result"].is_object()) {
        result = answer["result"];
        return true;
    }
    error = answer.is_object() && answer.contains("error") && answer["error"].is_string() ? answer["error"].get<std::string>()
                                                                                         : "the answer has no result";
    return false;
}

// ------------------------------------------------------------------ the command field

std::string CommandField::submit(const std::string& line) {
    if (line.find_first_not_of(" \t") == std::string::npos) return std::string();
    if (history.empty() || history.back() != line) {
        history.push_back(line);
        if (history.size() > HISTORY_LINES) history.erase(history.begin());
    }
    historyAt = history.size();
    draft.clear();
    pending = false;
    return line;
}

std::string CommandField::walk(int direction, const std::string& current) {
    if (history.empty()) return current;
    historyAt = std::min(historyAt, history.size());
    if (historyAt == history.size()) draft = current;
    if (direction < 0) {
        if (historyAt == 0) return history.front();
        historyAt--;
    } else {
        if (historyAt == history.size()) return current;
        historyAt++;
    }
    return historyAt == history.size() ? draft : history[historyAt];
}

bool CommandField::tab(const std::string& line, size_t cursor, double now) {
    if (pending) return false;
    again = now - lastTab <= DOUBLE_TAB_SECONDS;
    lastTab = now;
    pending = true;
    askedLine = line;
    askedCursor = std::min(cursor, line.size());
    return true;
}

CommandField::Applied CommandField::completed(const nlohmann::json& completion, const std::string& lineNow) {
    Applied out;
    out.line = lineNow;
    out.cursor = lineNow.size();
    const bool wasPending = pending;
    pending = false;
    // typed on meanwhile: the answer is for another line
    if (!wasPending || lineNow != askedLine || !completion.is_object()) return out;
    const std::string replacement = completion.value("replacement", "");
    const size_t start = std::min<size_t>(completion.value("start", askedCursor), askedCursor);
    const std::string line = askedLine.substr(0, start) + replacement + askedLine.substr(askedCursor);
    out.changed = line != askedLine;
    if (out.changed) {
        out.line = line;
        out.cursor = start + replacement.size();
    }
    std::vector<std::string> candidates;
    if (completion.contains("candidates") && completion["candidates"].is_array())
        for (const nlohmann::json& candidate : completion["candidates"])
            if (candidate.is_string()) candidates.push_back(candidate.get<std::string>());
    if ((!out.changed || again) && !candidates.empty()) {
        for (const std::string& candidate : candidates) out.listed += (out.listed.empty() ? "" : "  ") + candidate;
    }
    return out;
}

}  // namespace jasperengine::editor::platform::deviceconsole
