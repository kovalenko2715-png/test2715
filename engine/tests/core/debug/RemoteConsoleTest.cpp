// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The remote console's player side (docs/specs/console-variables-and-remote-console.md AC10):
// one request's answer, and the loopback listener that needs the run's token and hands its
// requests to the main thread.

#include "debug/ConsoleCommands.h"
#include "debug/RemoteConsole.h"

#include "Log.h"

#include "AllocationCounter.h"
#include "LogCapture.h"
#include "support/AsyncReceipts.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#if defined(_WIN32)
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
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace RemoteConsoleTest_cpp {

using namespace jasperengine;
using namespace jasperengine::console;
using jasperengine::test::LogCapture;

#if JASPERENGINE_REMOTE_CONSOLE

namespace {

    class RemoteConsole : public ::testing::Test {
    protected:
        void SetUp() override{
            console::reset();
            console::setCommandsEnabled(true);
            remote::setQueueWaitForTests(0, &queued);
            CommandSpec ping;
            ping.name = "ping";
            ping.args = {ArgSpec{"times", ArgType::Int, true, "1", 1, 5, {}}};
            ping.run = [](Call& call){
                call.print("pong x" + std::to_string(call.args()[0].i));
                call.setValue(call.args()[0].i);
            };
            ASSERT_TRUE(console::add(ping));
            CommandSpec count;
            count.name = "count";
            count.run = [this](Call&){ counted++; };
            ASSERT_TRUE(console::add(count));
        }
        void TearDown() override{
            remote::stop();
            remote::setQueueWaitForTests(0);
            console::reset();
        }
        int counted = 0;
        jobs::Semaphore wake;
        remote::RequestQueued queued = [this](uintptr_t){ wake.release(); };
        std::atomic<bool> done{false};

        void serveWhile(std::thread& client){
            while (!done.load()){
                wake.acquire();
                if (remote::pending()) remote::serviceRequests();
            }
            client.join();
        }
    };

#if defined(_WIN32)
    using ClientSocket = SOCKET;
    const ClientSocket NO_CLIENT = INVALID_SOCKET;
    void closeClient(ClientSocket s){ closesocket(s); }
    int shutdownClientSend(ClientSocket s){ return ::shutdown(s, SD_SEND); }
#else
    using ClientSocket = int;
    const ClientSocket NO_CLIENT = -1;
    void closeClient(ClientSocket s){ close(s); }
    int shutdownClientSend(ClientSocket s){ return ::shutdown(s, SHUT_WR); }
#endif

    // a client of the listener: one line out, one line in
    struct Client {
        ClientSocket socket = NO_CLIENT;
        std::string buffer;

        bool connectTo(int port){
            socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(static_cast<uint16_t>(port));
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            return socket != NO_CLIENT && ::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
        }
        void send(const std::string& line){
            const std::string data = line + "\n";
            ::send(socket, data.data(), static_cast<int>(data.size()), 0);
        }
        // a half-close: the server reads the end of the stream after what was sent
        int shutdownSend(){ return shutdownClientSend(socket); }
        // the next line, "" at the end of the stream
        std::string receive(){
            while (buffer.find('\n') == std::string::npos){
                char chunk[1024];
                const auto n = ::recv(socket, chunk, static_cast<int>(sizeof(chunk)), 0);
                if (n <= 0)
                    return std::string();
                buffer.append(chunk, static_cast<size_t>(n));
            }
            const size_t newline = buffer.find('\n');
            const std::string line = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            return line;
        }
        ~Client(){
            if (socket != NO_CLIENT)
                closeClient(socket);
        }
    };

    const std::string token = "0123456789abcdef0123456789abcdef";

    // set by waitForClientClose: the server's socket for a queued line read the end of the stream
    std::atomic<bool> serverSawClientClose{false};

    // (the queued hook: listener thread, lock held) the main thread can take the line only once the
    // server's socket reports the client's close, as on a slow loopback (macOS) it may not yet. The
    // listener has read the whole line, so the socket holds nothing more: readable means the end of
    // the stream. Bounded by the test's 5 s deadline
    void waitForClientClose(uintptr_t client){
        const auto server = static_cast<ClientSocket>(client);
        fd_set set;
        FD_ZERO(&set);
        FD_SET(server, &set);
        timeval timeout{};
        timeout.tv_sec = 5;
#if defined(_WIN32)
        const int ready = ::select(0, &set, nullptr, nullptr, &timeout);
#else
        const int ready = ::select(server + 1, &set, nullptr, nullptr, &timeout);
#endif
        char byte = 0;
        serverSawClientClose = ready > 0 && ::recv(server, &byte, 1, MSG_PEEK) == 0;
    }

}

// AC10: a command answers {id, result} with the console's result, a completion {id, completion},
// anything else {id, error}; the gate applies (the source is Agent)
TEST_F(RemoteConsole, HandleRunsCommandsAndCompletes){
    nlohmann::json answer = remote::handle({{"id", 3}, {"command", "ping 2"}});
    EXPECT_EQ(answer["id"], 3);
    EXPECT_EQ(answer["result"]["status"], "ok");
    EXPECT_EQ(answer["result"]["lines"], (nlohmann::json{"pong x2"}));
    EXPECT_EQ(answer["result"]["value"], 2);
    answer = remote::handle({{"id", 4}, {"command", "ping 9"}});
    EXPECT_EQ(answer["result"]["status"], "usage");
    EXPECT_EQ(answer["result"]["usage"], "ping [times=1]");

    answer = remote::handle({{"id", 5}, {"complete", "pi"}, {"cursor", 2}});
    EXPECT_EQ(answer["completion"]["replacement"], "ping ");
    EXPECT_EQ(answer["completion"]["start"], 0);
    answer = remote::handle({{"id", 6}, {"complete", "pi"}});
    EXPECT_EQ(answer["completion"]["candidates"], (nlohmann::json{"ping"})) << "no cursor: the end";

    answer = remote::handle({{"id", 7}, {"nonsense", true}});
    EXPECT_TRUE(answer.contains("error"));
    EXPECT_EQ(answer["id"], 7);

    console::setCommandsEnabled(false);
    answer = remote::handle({{"id", 8}, {"command", "ping"}});
    EXPECT_EQ(answer["result"]["status"], "disabled") << "Console Commands gates the remote console";
}

// AC10: the listener says its port (never the token), closes a client with another token, and
// answers one holding the token once the main thread serviced its request
TEST_F(RemoteConsole, LoopbackListenerNeedsTheToken){
    LogCapture log;
    std::string error;
    EXPECT_FALSE(remote::start("short", &error));
    EXPECT_NE(error.find("too short"), std::string::npos);
    EXPECT_FALSE(remote::running());
    log = LogCapture();

    ASSERT_TRUE(remote::start(token, &error)) << error;
    ASSERT_TRUE(remote::running());
    const int port = remote::port();
    ASSERT_GT(port, 0);
    EXPECT_TRUE(log.contains(std::string(remote::LISTENING_PREFIX) + std::to_string(port)));
    EXPECT_FALSE(log.contains(token)) << "the token is never logged";
    EXPECT_FALSE(remote::pending());

    {
        Client stranger;
        ASSERT_TRUE(stranger.connectTo(port));
        stranger.send(nlohmann::json({{"token", "ffffffffffffffffffffffffffffffff"}}).dump());
        const nlohmann::json refused = nlohmann::json::parse(stranger.receive(), nullptr, false);
        EXPECT_EQ(refused.value("ok", true), false);
        EXPECT_EQ(refused.value("error", ""), "bad token");
        EXPECT_EQ(stranger.receive(), "") << "then the connection closes";
    }
    EXPECT_FALSE(remote::pending()) << "nothing reached the main thread";

    nlohmann::json hello, answer, completion, malformed;
    std::thread client([&](){
        Client editor;
        if (editor.connectTo(port)){
            editor.send(nlohmann::json({{"token", token}}).dump());
            hello = nlohmann::json::parse(editor.receive(), nullptr, false);
            editor.send(nlohmann::json({{"id", 1}, {"command", "ping 3"}}).dump());
            answer = nlohmann::json::parse(editor.receive(), nullptr, false);
            editor.send(nlohmann::json({{"id", 2}, {"complete", "pin"}, {"cursor", 3}}).dump());
            completion = nlohmann::json::parse(editor.receive(), nullptr, false);
            editor.send("not json");
            malformed = nlohmann::json::parse(editor.receive(), nullptr, false);
        }
        done = true;
        wake.release();
    });
    serveWhile(client);
    EXPECT_EQ(hello, (nlohmann::json{{"ok", true}}));
    EXPECT_EQ(answer["id"], 1);
    EXPECT_EQ(answer["result"]["lines"], (nlohmann::json{"pong x3"}));
    EXPECT_EQ(answer["result"]["ok"], true);
    EXPECT_EQ(completion["completion"]["replacement"], "ping ");
    EXPECT_TRUE(malformed.contains("error")) << malformed.dump();

    remote::stop();
    EXPECT_FALSE(remote::running());
    EXPECT_EQ(remote::port(), 0);
    Client late;
    EXPECT_FALSE(late.connectTo(port) && !late.receive().empty()) << "nothing listens once stopped";
}

// review finding 2: an answer is authoritative. A line the main thread does not take in time is
// dropped and reported as not run, and never runs later; a line whose client went is dropped too.
TEST_F(RemoteConsole, HeldMainThreadOrGoneClientDropsTheLine){
    remote::setQueueWaitForTests(300);
    ASSERT_TRUE(remote::start(token));
    const int port = remote::port();
    nlohmann::json answer;
    std::thread held([&](){
        Client editor;
        if (editor.connectTo(port)){
            editor.send(nlohmann::json({{"token", token}}).dump());
            editor.receive();
            editor.send(nlohmann::json({{"id", 9}, {"command", "count"}}).dump());
            answer = nlohmann::json::parse(editor.receive(), nullptr, false);
        }
    });
    // the main thread is held (no serviceRequests) past the queue wait
    held.join();
    EXPECT_EQ(answer["id"], 9);
    ASSERT_TRUE(answer.contains("error")) << answer.dump();
    EXPECT_NE(answer["error"].get<std::string>().find("it did not run"), std::string::npos) << answer.dump();
    EXPECT_FALSE(remote::pending()) << "withdrawn";
    remote::serviceRequests();
    EXPECT_EQ(counted, 0) << "a line reported as not run never runs";

    // a client that sends and goes: its line is dropped, never run, while the main thread keeps
    // servicing every frame (it may take the line before the listener looks at the client)
    serverSawClientClose = false;
    queued = [this](uintptr_t client){
        waitForClientClose(client);
        wake.release();
    };
    remote::setQueueWaitForTests(5000, &queued);
    const int dropped = remote::goneClientLinesForTests();
    Client gone;
    ASSERT_TRUE(gone.connectTo(port));
    gone.send(nlohmann::json({{"token", token}}).dump());
    ASSERT_FALSE(gone.receive().empty());
    gone.send(nlohmann::json({{"id", 10}, {"command", "count"}}).dump());
    ASSERT_EQ(gone.shutdownSend(), 0);
    std::string reply;
    std::thread closing([&](){
        reply = gone.receive();
        done = true;
        wake.release();
    });
    serveWhile(closing);
    EXPECT_TRUE(serverSawClientClose.load()) << "the server's socket never read the client's close within 5 s";
    EXPECT_TRUE(reply.empty());
    EXPECT_EQ(remote::goneClientLinesForTests(), dropped + 1) << "the gone client's line was dropped";
    EXPECT_FALSE(remote::pending());
    EXPECT_EQ(counted, 0) << "a line whose client went never runs";
}

// review finding 6: a client that never says its token cannot hold the listener past the handshake
TEST_F(RemoteConsole, StalledClientCannotHoldTheListener){
    auto elapsedMs = std::make_shared<std::atomic<int>>(0);
    remote::nextStalledHandshakeMs = elapsedMs;
    const bool started = remote::start(token);
    remote::nextStalledHandshakeMs.reset();
    ASSERT_TRUE(started);
    const int port = remote::port();
    Client staller, editor;
    ASSERT_TRUE(staller.connectTo(port));
    // Queue the editor before the partial token starts advancing the staller's clock.
    ASSERT_TRUE(editor.connectTo(port));
    editor.send(nlohmann::json({{"token", token}}).dump());
    // one byte, never a whole line (Client::send would end it with a newline)
    ASSERT_EQ(::send(staller.socket, "{", 1, 0), 1);
    nlohmann::json answer;
    int heldMs = 0;
    std::thread client([&](){
        editor.receive();
        heldMs = elapsedMs->load();
        editor.send(nlohmann::json({{"id", 1}, {"command", "ping"}}).dump());
        answer = nlohmann::json::parse(editor.receive(), nullptr, false);
        done = true;
        wake.release();
    });
    serveWhile(client);
    EXPECT_EQ(heldMs, 2000) << "the editor waited for the staller's token deadline";
    EXPECT_EQ(answer["result"]["lines"], (nlohmann::json{"pong x1"})) << answer.dump();
}

// R26: one console line over the loopback listener, the main thread servicing at once: at most
// 50 ms (enforced with JASPER_TEST_PERF_SLACK)
TEST_F(RemoteConsole, LoopbackRoundTripBudget){
    ASSERT_TRUE(remote::start(token));
    const int port = remote::port();
    constexpr int trips = 20;
    double ms = 0.0;
    int ok = 0;
    std::thread client([&](){
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < trips; i++){
            Client editor;
            if (!editor.connectTo(port))
                break;
            editor.send(nlohmann::json({{"token", token}}).dump());
            editor.receive();
            editor.send(nlohmann::json({{"id", i}, {"command", "help"}}).dump());
            const nlohmann::json answer = nlohmann::json::parse(editor.receive(), nullptr, false);
            ok += answer.contains("result") ? 1 : 0;
        }
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / trips;
        done = true;
        wake.release();
    });
    serveWhile(client);
    EXPECT_EQ(ok, trips);
    std::printf("[bench] remote console loopback round trip of help: %.3f ms (budget 50)\n", ms);
    if (testsupport::perfSlack() > 0.0){
        EXPECT_LE(ms, 50.0 * testsupport::perfSlack());
    }
}

#if !defined(_WIN32)
// review finding 1: on Android the token is a file in the app's own folder; the player takes it only
// when no other user may read it, and deletes it whatever it held
TEST_F(RemoteConsole, TokenFileOnlyWhenPrivate){
    const std::string path = ::testing::TempDir() + "je-remote-console-token-test";
    std::string token, problem;
    ::unlink(path.c_str());
    EXPECT_FALSE(remote::takeTokenFile(path, token, problem));
    EXPECT_TRUE(problem.empty()) << "no file: a run the editor did not start";

    auto write = [&path](const char* text, mode_t mode){
        const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        ASSERT_GE(fd, 0);
        ASSERT_EQ(::write(fd, text, std::strlen(text)), static_cast<ssize_t>(std::strlen(text)));
        ::close(fd);
        ASSERT_EQ(::chmod(path.c_str(), mode), 0);
    };
    write("0123456789abcdef0123456789abcdef\n", 0600);
    EXPECT_TRUE(remote::takeTokenFile(path, token, problem)) << problem;
    EXPECT_EQ(token, "0123456789abcdef0123456789abcdef");
    EXPECT_NE(::access(path.c_str(), F_OK), 0) << "deleted once read";

    token.clear();
    write("0123456789abcdef0123456789abcdef\n", 0644);
    EXPECT_FALSE(remote::takeTokenFile(path, token, problem));
    EXPECT_NE(problem.find("may be read by others"), std::string::npos) << problem;
    EXPECT_TRUE(token.empty());
    EXPECT_NE(::access(path.c_str(), F_OK), 0) << "a file others could read is deleted, not used";
}
#endif

#endif

}  // namespace RemoteConsoleTest_cpp
