// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The editor's side of the remote console (docs/specs/console-variables-and-remote-console.md
// AC12): the player's port and release lines read from a device log, a fresh token per run, one
// request over loopback, and the Console window's device command field (completion and history).

#include <gtest/gtest.h>

#include "mcp/McpSocket.h"
#include "platform/DeviceConsole.h"

#include <atomic>
#include <set>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace DeviceConsoleTest_cpp {

using namespace jasperengine::editor::platform;
namespace net = jasperengine::editor::mcp::net;

TEST(DeviceConsole, PortLineAndReleaseLine) {
    EXPECT_EQ(deviceconsole::listeningPort("Remote console: listening on 127.0.0.1:41234"), 41234);
    EXPECT_EQ(deviceconsole::listeningPort("[Pixel 7] (INFO) Remote console: listening on 127.0.0.1:5005 more"), 5005) << "anywhere in a line";
    EXPECT_FALSE(deviceconsole::listeningPort("Remote console: listening on 127.0.0.1:"));
    EXPECT_FALSE(deviceconsole::listeningPort("Remote console: listening on 127.0.0.1:99999"));
    EXPECT_FALSE(deviceconsole::listeningPort("Engine ready: every scene loaded"));
    EXPECT_TRUE(deviceconsole::releaseLine("(WARN) Remote console: this is a release player; it has no remote console"));
    EXPECT_FALSE(deviceconsole::releaseLine("Remote console: listening on 127.0.0.1:1"));
}

TEST(DeviceConsole, TokensAreFreshAndLong) {
    std::set<std::string> seen;
    for (int i = 0; i < 64; i++) {
        const std::string token = deviceconsole::makeToken();
        EXPECT_EQ(token.size(), 32u);
        EXPECT_EQ(token.find_first_not_of("0123456789abcdef"), std::string::npos) << token;
        seen.insert(token);
    }
    EXPECT_EQ(seen.size(), 64u) << "every run its own";
}

// a one-connection stand-in for a player's listener: the token first, then one answer
TEST(DeviceConsole, RequestOverLoopbackNeedsTheToken) {
    ASSERT_TRUE(net::initialize());
#ifdef _WIN32
    SOCKET server = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    int server = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ASSERT_EQ(::bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    ASSERT_EQ(::listen(server, 4), 0);
#ifdef _WIN32
    int length = sizeof(address);
#else
    socklen_t length = sizeof(address);
#endif
    ::getsockname(server, reinterpret_cast<sockaddr*>(&address), &length);
    const int port = ntohs(address.sin_port);
    const std::string token = deviceconsole::makeToken();
    std::atomic<int> served{0};
    std::thread player([&]() {
        for (int connection = 0; connection < 2; connection++) {
            const auto client = ::accept(server, nullptr, nullptr);
            const net::Handle handle = static_cast<net::Handle>(client);
            std::string buffer;
            while (buffer.find('\n') == std::string::npos && net::receive(handle, buffer) > 0) {}
            const nlohmann::json hello = nlohmann::json::parse(buffer.substr(0, buffer.find('\n')), nullptr, false);
            buffer.erase(0, buffer.find('\n') + 1);
            if (hello.value("token", "") != token) {
                net::sendAll(handle, "{\"ok\": false, \"error\": \"bad token\"}\n");
                net::close(handle);
                continue;
            }
            net::sendAll(handle, "{\"ok\": true}\n");
            while (buffer.find('\n') == std::string::npos && net::receive(handle, buffer) > 0) {}
            const nlohmann::json request = nlohmann::json::parse(buffer.substr(0, buffer.find('\n')), nullptr, false);
            net::sendAll(handle, nlohmann::json({{"id", request.value("id", 0)}, {"result", {{"status", "ok"}, {"lines", {request.value("command", "")}}}}}).dump() + "\n");
            net::close(handle);
            served++;
        }
    });
    nlohmann::json answer;
    std::string error;
    EXPECT_FALSE(deviceconsole::request(port, "not-the-token", {{"command", "help"}}, answer, 5000, error));
    EXPECT_NE(error.find("refused the token"), std::string::npos) << error;
    ASSERT_TRUE(deviceconsole::request(port, token, {{"command", "help"}}, answer, 5000, error)) << error;
    player.join();
    net::close(static_cast<net::Handle>(server));
    EXPECT_EQ(served.load(), 1);
    nlohmann::json result;
    ASSERT_TRUE(deviceconsole::resultOf(answer, result, error)) << error;
    EXPECT_EQ(result["lines"], (nlohmann::json{"help"}));
    EXPECT_EQ(answer["id"], 1) << "an id is added";
    EXPECT_FALSE(deviceconsole::resultOf({{"id", 1}, {"error", "a request is ..."}}, result, error));
    EXPECT_EQ(error, "a request is ...");
}

// R23: the overlay's keys over a channel that answers later
TEST(DeviceConsole, CommandFieldCompletionAndHistory) {
    deviceconsole::CommandField field;
    // Tab asks once; a second Tab while the answer is out asks nothing
    EXPECT_TRUE(field.tab("give g", 6, 10.0));
    EXPECT_FALSE(field.tab("give g", 6, 10.2));
    deviceconsole::CommandField::Applied applied =
        field.completed({{"replacement", "g"}, {"candidates", {"gem", "gold"}}, {"start", 5}}, "give g");
    EXPECT_FALSE(applied.changed);
    EXPECT_EQ(applied.listed, "gem  gold") << "a Tab that changes nothing lists the candidates";
    EXPECT_FALSE(field.completionPending());

    EXPECT_TRUE(field.tab("tim", 3, 20.0));
    applied = field.completed({{"replacement", "timescale "}, {"candidates", {"timescale"}}, {"start", 0}}, "tim");
    EXPECT_TRUE(applied.changed);
    EXPECT_EQ(applied.line, "timescale ");
    EXPECT_EQ(applied.cursor, 10u);
    EXPECT_EQ(applied.listed, "") << "a first Tab that changes the line lists nothing";

    // a second Tab within a second lists the candidates even when it changed the line
    EXPECT_TRUE(field.tab("pick a", 6, 20.5));
    applied = field.completed({{"replacement", "alpha"}, {"candidates", {"alpha1", "alpha2"}}, {"start", 5}}, "pick a");
    EXPECT_EQ(applied.line, "pick alpha");
    EXPECT_EQ(applied.listed, "alpha1  alpha2");

    // typed on meanwhile: the answer is for another line
    EXPECT_TRUE(field.tab("giv", 3, 40.0));
    applied = field.completed({{"replacement", "give "}, {"candidates", {"give"}}, {"start", 0}}, "give x");
    EXPECT_FALSE(applied.changed);
    EXPECT_EQ(applied.line, "give x");

    // the text after the cursor stays
    EXPECT_TRUE(field.tab("gi gold", 2, 50.0));
    applied = field.completed({{"replacement", "give "}, {"candidates", {"give"}}, {"start", 0}}, "gi gold");
    EXPECT_EQ(applied.line, "give  gold");
    EXPECT_EQ(applied.cursor, 5u);

    // history: the newest 32, a repeat stored once, past the newest the line being typed
    EXPECT_EQ(field.submit("   "), "") << "a blank line sends nothing";
    for (int i = 0; i < 34; i++) EXPECT_EQ(field.submit("noop " + std::to_string(i)), "noop " + std::to_string(i));
    field.submit("noop 33");
    EXPECT_EQ(field.walk(-1, "draft"), "noop 33");
    EXPECT_EQ(field.walk(-1, "noop 33"), "noop 32");
    std::string shown = "noop 32";
    for (int i = 0; i < 40; i++) shown = field.walk(-1, shown);
    EXPECT_EQ(shown, "noop 2") << "the oldest of the last 32";
    shown = field.walk(1, shown);
    EXPECT_EQ(shown, "noop 3");
    for (int i = 0; i < 40; i++) shown = field.walk(1, shown);
    EXPECT_EQ(shown, "draft");
}

}  // namespace DeviceConsoleTest_cpp
