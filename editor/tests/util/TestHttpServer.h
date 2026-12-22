// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A small HTTP/1.1 server on 127.0.0.1 (an ephemeral port) for the HTTP client's tests
// (HttpTest.cpp): one thread per connection, "Connection: close" after each response.
//
// Routes:
//   /text                 "hello http" (text/plain)
//   /json                 {"name":"jasper","n":3,"list":[1,2],"nested":{"ok":true}}
//   /badjson              "{not json"
//   /status/{code}        that status, body "status {code}"
//   /redirect/{n}         302 to /redirect/{n-1}; /redirect/0 is 200 "redirected"
//   /redirect-code/{code}?to=PATH   that redirect status to PATH (absolute URL or path)
//   /slow/{ms}            waits, then 200 "slow" (counted: slowReplies)
//   /held                 waits for releaseHeld(), then 200 "slow"
//   /bytes/{n}[?etag=X]   n bytes (byte i = i % 251) with Content-Length and ETag "X" ("v1");
//                         honours Range: bytes=N- (with If-Range: a 200 when it is not the ETag)
//   /chunked/{n}          the same bytes, chunked
//   /trickle/{n}/{ms}     n bytes in 16 KiB chunks, `ms` between chunks (Content-Length)
//                         ?stages=1 or 2 holds after chunk one (releaseHeld) and two (releaseTail)
//   /echo                 JSON {method, path, query, headers (lowercase), body_hex, body_size}
//   /gzip                 "gzip body " x 100, Content-Encoding: gzip
//   /png                  a 4x2 RGBA PNG
//   /cookies              two Set-Cookie headers
//   /count/{ms}           counts the requests running at once (maxConcurrent), waits, 200
//   /drop                 closes the connection without answering
//   /file/{name}          a file given to addFile (video tests): ETag and Last-Modified, a matching
//                         If-None-Match is 304, Range: bytes=N- is 206; ?trickle=MS sends it in
//                         4 KiB chunks MS apart, ?cut=N closes the connection after N body bytes
//                         ?hold=1 withholds the final quarter until releaseHeld()
#pragma once

#include "jobs/Primitives.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jaspertest {

    // Drain queued callbacks, parking between HTTP deliveries. False once no work can satisfy done.
    bool waitForHttp(const std::function<bool()>& done, int* frames = nullptr);

    class TestHttpServer {
    public:
        TestHttpServer();
        ~TestHttpServer();
        TestHttpServer(const TestHttpServer&) = delete;
        TestHttpServer& operator=(const TestHttpServer&) = delete;

        bool started() const { return listenSocket >= 0; }
        int port() const { return boundPort; }
        // "http://127.0.0.1:<port>" + path
        std::string url(const std::string& path) const;

        // requests seen per path (without the query)
        int requests(const std::string& path) const;
        int totalRequests() const;
        int maxConcurrent() const { return maxActive.load(); }
        // the /slow replies sent so far
        int slowReplies() const { return slowSent.load(); }
        // a header (lowercase name) of the last request to `path`, "" when absent
        std::string lastHeader(const std::string& path, const std::string& name) const;
        void resetCounters();

        // One receipt per /held request. Teardown releases any cancelled transfers.
        void waitForHeld() { arrived.acquire(); }
        void releaseHeld() { released.set(); }
        void holdNext() { released.reset(); }
        void releaseTail() { tailReleased.set(); }

        // the bytes /bytes/{n} sends
        static std::string pattern(size_t n, size_t offset = 0);

        // a file /file/{name} serves, with its ETag ("" for none)
        void addFile(const std::string& name, std::string bytes, std::string etag);
        // the next request of /file/{name} closes after `bytes` body bytes (a broken download)
        void cutNext(const std::string& name, size_t bytes);

    private:
        int listenSocket = -1;
        int boundPort = 0;
        jasperengine::jobs::Event stopping, released, tailReleased;
        jasperengine::jobs::Semaphore arrived;
        std::thread acceptThread;
        std::mutex mutex;
        std::vector<std::thread> connections;
        mutable std::mutex countMutex;
        std::map<std::string, int> counts;
        struct File { std::string bytes; std::string etag; size_t cutNext = 0; };
        std::map<std::string, File> files;
        std::map<std::string, std::vector<std::pair<std::string, std::string>>> lastHeaders;
        std::atomic<int> active{0};
        std::atomic<int> maxActive{0};
        std::atomic<int> slowSent{0};

        void acceptLoop();
        void serve(int socket);
    };

}
