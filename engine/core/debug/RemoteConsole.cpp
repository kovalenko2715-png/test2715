// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "RemoteConsole.h"
#ifdef JASPERENGINE_TEST_RECEIPTS
    #include "../../tests/core/support/AsyncReceipts.h"
#endif

// (the whole file: a build without JASPERENGINE_REMOTE_CONSOLE, as the Xcode workspace, compiles nothing)
#if JASPERENGINE_REMOTE_CONSOLE

#include "ConsoleCommands.h"

#include "Log.h"
#include "thread/ThreadUtil.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#elif !defined(__EMSCRIPTEN__)
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

using namespace jasperengine;

namespace jasperengine::console::remote {

nlohmann::json handle(const nlohmann::json& request){
    const nlohmann::json id = request.is_object() && request.contains("id") ? request["id"] : nlohmann::json(nullptr);
    if (request.is_object() && request.contains("command") && request["command"].is_string()){
        const Result result = execute(request["command"].get<std::string>(), Source::Agent);
        return {{"id", id}, {"result", resultJson(result)}};
    }
    if (request.is_object() && request.contains("complete") && request["complete"].is_string()){
        const std::string line = request["complete"].get<std::string>();
        size_t cursor = line.size();
        if (request.contains("cursor") && request["cursor"].is_number_unsigned())
            cursor = std::min(line.size(), request["cursor"].get<size_t>());
        return {{"id", id}, {"completion", completionJson(complete(line, cursor))}};
    }
    return {{"id", id}, {"error", "a request is {\"id\", \"command\"} or {\"id\", \"complete\", \"cursor\"}"}};
}

}  // namespace jasperengine::console::remote

#if defined(__EMSCRIPTEN__)

// The web player's entry (R17): the page's reporter calls it with a request the editor's web server
// handed it, between frames on the main thread; the answer stays valid until the next call
extern "C" EMSCRIPTEN_KEEPALIVE const char* jasperengine_remote_console(const char* json){
    static std::string answer;
    const nlohmann::json request = nlohmann::json::parse(json ? json : "", nullptr, false);
    answer = jasperengine::console::remote::handle(request.is_discarded() ? nlohmann::json(nullptr) : request).dump();
    return answer.c_str();
}

namespace jasperengine::console::remote {

bool start(const std::string&, std::string* error){
    if (error)
        *error = "a web player has no socket: its page relays the requests";
    return false;
}
void stop(){}
bool running(){ return false; }
bool takeTokenFile(const std::string&, std::string&, std::string& problem){
    problem.clear();
    return false;
}
int port(){ return 0; }
bool pending(){ return false; }
void serviceRequests(){}
#ifdef JASPERENGINE_TEST_RECEIPTS
void setQueueWaitForTests(int, const RequestQueued*){}
int goneClientLinesForTests(){ return 0; }
#endif

}

#else

namespace jasperengine::console::remote {

namespace {

#if defined(_WIN32)
    using RemoteSocket = SOCKET;
    using RemoteIoLength = int;
    const RemoteSocket REMOTE_NO_SOCKET = INVALID_SOCKET;
    void remoteClose(RemoteSocket s){ ::closesocket(s); }
    int remoteSendFlags(){ return 0; }
#else
    using RemoteIoLength = size_t;
    using RemoteSocket = int;
    const RemoteSocket REMOTE_NO_SOCKET = -1;
    void remoteClose(RemoteSocket s){ ::close(s); }
    // a client gone while we answer must not end the game (SIGPIPE)
    int remoteSendFlags(){
#if defined(MSG_NOSIGNAL)
        return MSG_NOSIGNAL;
#else
        return 0;
#endif
    }
#endif

    constexpr int REMOTE_ACCEPT_WAIT_MS = 200;
    // a client that says nothing this long is closed (the editor connects per request)
    constexpr int REMOTE_CLIENT_IDLE_MS = 60000;
    // a client must say the token this soon after it connects: one that trickles bytes cannot
    // hold the listener, which serves one client at a time
    constexpr int REMOTE_HANDSHAKE_MS = 2000;
    // how long a request may wait for the main thread to take it (a breakpoint, a long load, an
    // app in the background); past it the request is dropped and the answer says it did not run.
    // Shorter than the editor's wait (DeviceRuns::CONSOLE_TIMEOUT_MS), so that answer reaches it:
    // the answer is authoritative, a line reported as not run never runs later
#ifdef JASPERENGINE_TEST_RECEIPTS
    std::atomic<int> remoteQueueWaitMs{5000};
    std::atomic<const RequestQueued*> remoteQueued{nullptr};
    std::atomic<int> remoteGoneClientLines{0};
#else
    constexpr int remoteQueueWaitMs = 5000;
#endif

    struct RemoteWaiting {
        uint64_t serial = 0;
        nlohmann::json request;
        // open while the request waits: its listener thread holds it until remoteAsk returns
        RemoteSocket client = REMOTE_NO_SOCKET;
    };

    struct RemoteServer {
        std::string token;
        RemoteSocket listener = REMOTE_NO_SOCKET;
        std::atomic<int> port{0};
        std::atomic<bool> running{false};
        std::thread thread;
        std::mutex mutex;
        std::condition_variable answered;
        std::deque<RemoteWaiting> waiting;
        std::map<uint64_t, nlohmann::json> answers;
        // requests the main thread took whose client went before the answer: their answers are
        // dropped when they come
        std::set<uint64_t> abandoned;
        uint64_t nextSerial = 1;
#ifdef JASPERENGINE_TEST_RECEIPTS
        std::shared_ptr<std::atomic<int>> stalledHandshakeMs = std::move(nextStalledHandshakeMs);
#endif
    };

    RemoteServer* remoteServer = nullptr;
    std::atomic<bool> remoteRequestsWaiting{false};

    // -1 error, 0 timeout, 1 readable
    int remoteWaitReadable(RemoteSocket s, int timeoutMs){
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        timeval timeout;
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_usec = (timeoutMs % 1000) * 1000;
#if defined(_WIN32)
        return ::select(0, &set, nullptr, nullptr, &timeout);
#else
        return ::select(s + 1, &set, nullptr, nullptr, &timeout);
#endif
    }

    bool remoteSendAll(RemoteSocket s, const std::string& data){
        size_t sent = 0;
        while (sent < data.size()){
            const auto n = ::send(s, data.data() + sent, static_cast<RemoteIoLength>(data.size() - sent), remoteSendFlags());
            if (n <= 0)
                return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    // one line from the client (without the newline); false when it went, said nothing for
    // REMOTE_CLIENT_IDLE_MS, sent no whole line before `deadlineMs` (0: none), sent a line past
    // MAX_REQUEST_BYTES, or the server stops
    bool remoteReadLine(RemoteServer& server, RemoteSocket client, std::string& buffer, std::string& line, bool& tooLong, int deadlineMs = 0){
        tooLong = false;
        int idle = 0;
#ifdef JASPERENGINE_TEST_RECEIPTS
        auto elapsedMs = std::move(server.stalledHandshakeMs);
        const auto now = [&](){
            using Clock = std::chrono::steady_clock;
            return elapsedMs ? Clock::time_point{} + std::chrono::milliseconds(elapsedMs->load()) : Clock::now();
        };
        const auto waitReadable = [&](RemoteSocket socket, int ms){
            // Receive the partial token over TCP. Only advance a wait that would block after it.
            if (!elapsedMs || buffer.empty()) return remoteWaitReadable(socket, ms);
            const int ready = remoteWaitReadable(socket, 0);
            if (ready == 0) *elapsedMs += ms;
            return ready;
        };
#else
        const auto now = [](){ return std::chrono::steady_clock::now(); };
        const auto waitReadable = remoteWaitReadable;
#endif
        const auto deadline = now() + std::chrono::milliseconds(deadlineMs);
        while (true){
            if (deadlineMs > 0 && now() >= deadline)
                return false;
            const size_t newline = buffer.find('\n');
            if (newline != std::string::npos){
                line = buffer.substr(0, newline);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                buffer.erase(0, newline + 1);
                return true;
            }
            if (buffer.size() > MAX_REQUEST_BYTES){
                tooLong = true;
                return false;
            }
            if (!server.running.load())
                return false;
            const int ready = waitReadable(client, REMOTE_ACCEPT_WAIT_MS);
            if (ready < 0)
                return false;
            if (ready == 0){
                idle += REMOTE_ACCEPT_WAIT_MS;
                if (idle >= REMOTE_CLIENT_IDLE_MS)
                    return false;
                continue;
            }
            char chunk[4096];
            const auto n = ::recv(client, chunk, static_cast<RemoteIoLength>(sizeof(chunk)), 0);
            if (n <= 0)
                return false;
            buffer.append(chunk, static_cast<size_t>(n));
            idle = 0;
        }
    }

    // the same length and bytes, in a time that does not tell where they differ
    bool remoteSameToken(const std::string& given, const std::string& expected){
        if (given.size() != expected.size())
            return false;
        unsigned char difference = 0;
        for (size_t i = 0; i < given.size(); i++)
            difference |= static_cast<unsigned char>(given[i] ^ expected[i]);
        return difference == 0;
    }

    // the client closed its end (a read would give 0 bytes); data it sent is left in place
    bool remoteClientGone(RemoteSocket client){
        if (remoteWaitReadable(client, 0) <= 0)
            return false;
        char byte = 0;
        return ::recv(client, &byte, 1, MSG_PEEK) <= 0;
    }

    // (lock held) takes the request back if the main thread has not; true when it was still waiting
    bool remoteWithdraw(RemoteServer& server, uint64_t serial){
        for (auto it = server.waiting.begin(); it != server.waiting.end(); ++it){
            if (it->serial == serial){
                server.waiting.erase(it);
                remoteRequestsWaiting.store(!server.waiting.empty());
                return true;
            }
        }
        return false;
    }

    // A request to the main thread and its answer back. Not taken within remoteQueueWaitMs, or
    // its client gone first: withdrawn, and it never runs ({"error"} says so; null when the
    // client went). Taken: the answer, however long the line runs (unless the client goes, when
    // the answer is dropped on arrival, or the server stops).
    nlohmann::json remoteAsk(RemoteServer& server, RemoteSocket client, nlohmann::json request){
        const nlohmann::json id = request.contains("id") ? request["id"] : nlohmann::json(nullptr);
        std::unique_lock<std::mutex> lock(server.mutex);
        const uint64_t serial = server.nextSerial++;
        server.waiting.push_back({serial, std::move(request), client});
        remoteRequestsWaiting.store(true);
#ifdef JASPERENGINE_TEST_RECEIPTS
        if (const auto* queued = remoteQueued.load()) (*queued)(static_cast<uintptr_t>(client));
#endif
        const int waitMs = remoteQueueWaitMs;
        const auto queuedUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
        while (true){
            server.answered.wait_for(lock, std::chrono::milliseconds(REMOTE_ACCEPT_WAIT_MS), [&server, serial](){
                return server.answers.count(serial) > 0 || !server.running.load();
            });
            if (server.answers.count(serial)){
                nlohmann::json answer = std::move(server.answers[serial]);
                server.answers.erase(serial);
                return answer;
            }
            const bool stopping = !server.running.load();
            const bool gone = !stopping && remoteClientGone(client);
            const bool late = std::chrono::steady_clock::now() >= queuedUntil;
            if (stopping || gone || late){
                if (remoteWithdraw(server, serial)){
                    if (gone){
#ifdef JASPERENGINE_TEST_RECEIPTS
                        remoteGoneClientLines++;
#endif
                        return nlohmann::json();
                    }
                    return {{"id", id}, {"error", std::string("the game did not take the line in ") + std::to_string(waitMs / 1000) +
                                                  " s (its main thread is held: a breakpoint, a load, the app in the background, or the game is "
                                                  "quitting); it did not run"}};
                }
                // taken: it runs now; only a client gone or the end of the server stop the wait
                if (stopping || gone){
                    server.abandoned.insert(serial);
                    return gone ? nlohmann::json() : nlohmann::json{{"id", id}, {"error", "the game stopped while the line ran"}};
                }
            }
        }
    }

    void remoteServeClient(RemoteServer& server, RemoteSocket client){
        std::string buffer, line;
        bool tooLong = false;
        // the token first, and soon
        if (!remoteReadLine(server, client, buffer, line, tooLong, REMOTE_HANDSHAKE_MS))
            return;
        const nlohmann::json hello = nlohmann::json::parse(line, nullptr, false);
        const bool trusted = hello.is_object() && hello.contains("token") && hello["token"].is_string() &&
                             remoteSameToken(hello["token"].get<std::string>(), server.token);
        if (!trusted){
            remoteSendAll(client, nlohmann::json({{"ok", false}, {"error", "bad token"}}).dump() + "\n");
            return;
        }
        if (!remoteSendAll(client, nlohmann::json({{"ok", true}}).dump() + "\n"))
            return;
        while (server.running.load()){
            if (!remoteReadLine(server, client, buffer, line, tooLong)){
                if (tooLong)
                    remoteSendAll(client, nlohmann::json({{"id", nullptr}, {"error", "a request line holds at most 64 KB"}}).dump() + "\n");
                return;
            }
            if (line.empty())
                continue;
            nlohmann::json request = nlohmann::json::parse(line, nullptr, false);
            nlohmann::json answer;
            if (request.is_discarded() || !request.is_object()){
                answer = {{"id", nullptr}, {"error", "a request is one JSON object a line"}};
            }else{
                answer = remoteAsk(server, client, std::move(request));
                // its client went: nothing to say, nobody to say it to
                if (answer.is_null())
                    return;
            }
            if (!remoteSendAll(client, answer.dump() + "\n"))
                return;
        }
    }

    void remoteAcceptLoop(RemoteServer* server){
        while (server->running.load()){
            const int ready = remoteWaitReadable(server->listener, REMOTE_ACCEPT_WAIT_MS);
            if (ready <= 0)
                continue;
            const RemoteSocket client = ::accept(server->listener, nullptr, nullptr);
            if (client == REMOTE_NO_SOCKET)
                continue;
#if defined(__APPLE__)
            int one = 1;
            ::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
            remoteServeClient(*server, client);
            remoteClose(client);
        }
    }

    bool remoteOpenListener(RemoteServer& server, std::string& error){
#if defined(_WIN32)
        WSADATA data;
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0){
            error = "Winsock did not start";
            return false;
        }
        server.listener = ::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
#elif defined(SOCK_CLOEXEC)
        server.listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#else
        server.listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (server.listener != REMOTE_NO_SOCKET)
            ::fcntl(server.listener, F_SETFD, FD_CLOEXEC);
#endif
        if (server.listener == REMOTE_NO_SOCKET){
#if defined(_WIN32)
            error = "no socket (" + std::to_string(::WSAGetLastError()) + ")";
            ::WSACleanup();
#else
            error = "no socket (errno " + std::to_string(errno) + ")";
#endif
            return false;
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        // loopback only: never reachable from another machine
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (::bind(server.listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || ::listen(server.listener, 4) != 0){
            error = "cannot listen on 127.0.0.1";
            remoteClose(server.listener);
            server.listener = REMOTE_NO_SOCKET;
#if defined(_WIN32)
            ::WSACleanup();
#endif
            return false;
        }
        sockaddr_in bound{};
#if defined(_WIN32)
        int length = sizeof(bound);
#else
        socklen_t length = sizeof(bound);
#endif
        ::getsockname(server.listener, reinterpret_cast<sockaddr*>(&bound), &length);
        server.port = ntohs(bound.sin_port);
        return true;
    }

}

bool start(const std::string& token, std::string* error){
    std::string why;
    if (remoteServer){
        why = "it is already listening";
    }else if (token.size() < 16){
        why = "the token is too short (16 characters or more)";
    }else{
        auto* server = new RemoteServer();
        server->token = token;
        if (remoteOpenListener(*server, why)){
            server->running = true;
            remoteServer = server;
            server->thread = thread::spawnNamed("je-remote-console", [server](){ remoteAcceptLoop(server); });
            Log::print("%s%d", LISTENING_PREFIX, server->port.load());
            return true;
        }
        delete server;
    }
    // the editor fails its request at once on this line (CANNOT_LISTEN_PREFIX)
    Log::error("%s%s", CANNOT_LISTEN_PREFIX, why.c_str());
    if (error)
        *error = why;
    return false;
}

void stop(){
    RemoteServer* server = remoteServer;
    if (!server)
        return;
    {
        std::lock_guard<std::mutex> lock(server->mutex);
        server->running = false;
    }
    server->answered.notify_all();
    if (server->thread.joinable())
        server->thread.join();
    remoteClose(server->listener);
#if defined(_WIN32)
    ::WSACleanup();
#endif
    remoteServer = nullptr;
    remoteRequestsWaiting.store(false);
    delete server;
}

bool running(){
    return remoteServer && remoteServer->running.load();
}

bool takeTokenFile(const std::string& path, std::string& token, std::string& problem){
    problem.clear();
#if defined(_WIN32)
    (void)path;
    (void)token;
    return false;
#else
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0)
        return false;
    bool ok = false;
    if (!S_ISREG(info.st_mode)){
        problem = "the token file is not a plain file";
    }else if (info.st_uid != ::getuid()){
        problem = "the token file belongs to another user";
    }else if ((info.st_mode & 077) != 0){
        problem = "the token file may be read by others (mode " + std::to_string(info.st_mode & 0777) + ")";
    }else{
        const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        char text[256];
        const ssize_t n = fd >= 0 ? ::read(fd, text, sizeof(text) - 1) : -1;
        if (fd >= 0)
            ::close(fd);
        if (n > 0){
            token.assign(text, static_cast<size_t>(n));
            while (!token.empty() && (token.back() == '\n' || token.back() == '\r' || token.back() == ' '))
                token.pop_back();
            ok = token.size() >= 16;
        }
        if (!ok)
            problem = "the token file is empty or unreadable";
    }
    // used once, whatever it held
    ::unlink(path.c_str());
    return ok;
#endif
}

int port(){
    return remoteServer ? remoteServer->port.load() : 0;
}

bool pending(){
    return remoteRequestsWaiting.load(std::memory_order_relaxed);
}

#ifdef JASPERENGINE_TEST_RECEIPTS
void setQueueWaitForTests(int ms, const RequestQueued* queued){
    remoteQueueWaitMs = ms > 0 ? ms : 5000;
    remoteQueued = queued;
}

int goneClientLinesForTests(){
    return remoteGoneClientLines.load();
}
#endif

void serviceRequests(){
    RemoteServer* server = remoteServer;
    if (!server)
        return;
    for (int i = 0; i < REQUESTS_PER_FRAME; i++){
        RemoteWaiting next;
        {
            std::lock_guard<std::mutex> lock(server->mutex);
            if (server->waiting.empty()){
                remoteRequestsWaiting.store(false);
                return;
            }
            next = std::move(server->waiting.front());
            server->waiting.pop_front();
            remoteRequestsWaiting.store(!server->waiting.empty());
            // its client closed before we took it: it never runs. The listener only looks every
            // REMOTE_ACCEPT_WAIT_MS, and a frame comes sooner; a null answer ends that client
            if (remoteClientGone(next.client)){
                server->answers[next.serial] = nlohmann::json();
#ifdef JASPERENGINE_TEST_RECEIPTS
                remoteGoneClientLines++;
#endif
                server->answered.notify_all();
                continue;
            }
        }
        // (outside the lock: a command may log, and a log line must not wait for a client)
        nlohmann::json answer = handle(next.request);
        {
            std::lock_guard<std::mutex> lock(server->mutex);
            // a client that went while its line ran leaves no answer behind
            if (!server->abandoned.erase(next.serial))
                server->answers[next.serial] = std::move(answer);
        }
        server->answered.notify_all();
    }
}

}  // namespace jasperengine::console::remote

#endif

#endif // JASPERENGINE_REMOTE_CONSOLE
