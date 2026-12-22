// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef REMOTECONSOLE_H
#define REMOTECONSOLE_H

// The remote console (docs/specs/console-variables-and-remote-console.md R15-R18): console lines
// from the editor into a running development player. Started with a token (--remote-console or the
// JASPERENGINE_REMOTE_CONSOLE environment variable), the player listens on 127.0.0.1 at a port of
// the system's choosing and says it in its log; a client sends {"token"} first, then requests
// {"id", "command"} or {"id", "complete", "cursor"}, one JSON object a line, and gets one answer a
// line. The lines run on the main thread, once a frame, as console::execute(line, Source::Agent),
// so Console Commands gates them. An answer is authoritative: a line the main thread did not take
// in time, or whose client went first, is dropped and never runs. A web player has no socket: its page calls
// jasperengine_remote_console(json) for the requests the editor's web server hands it.
// Compiled only with JASPERENGINE_REMOTE_CONSOLE (the editor, the tests, Debug and Development
// Builds): a release player has none of it.

#include "Export.h"

#include "json.hpp"

#include <string>

namespace jasperengine::console::remote {

    // the line a player logs once it listens (the port follows), the one a release player logs
    // when it is given a token, and the environment variable that carries the token
    inline constexpr const char* LISTENING_PREFIX = "Remote console: listening on 127.0.0.1:";
    inline constexpr const char* RELEASE_LINE = "Remote console: this is a release player; it has no remote console";
    inline constexpr const char* TOKEN_VARIABLE = "JASPERENGINE_REMOTE_CONSOLE";
    // what a development player logs when it cannot listen (Android without INTERNET...): the
    // editor fails at once instead of waiting for a port
    inline constexpr const char* CANNOT_LISTEN_PREFIX = "Remote console: cannot listen: ";
    // Android: the file in the app's own files folder the editor writes the token into (run-as, so
    // only the app's user can read it) and the player deletes once read
    inline constexpr const char* ANDROID_TOKEN_FILE = ".je-remote-console";
    // a request line longer than this is refused
    inline constexpr size_t MAX_REQUEST_BYTES = 64 * 1024;
    // the requests the main thread runs in one frame
    inline constexpr int REQUESTS_PER_FRAME = 8;

#if JASPERENGINE_REMOTE_CONSOLE

    // one request (main thread): {"id", "result": {...}} for a command, {"id", "completion": {...}}
    // for a completion, {"id", "error"} for anything else
    JASPERENGINE_API nlohmann::json handle(const nlohmann::json& request);

    // listens on 127.0.0.1 (an ephemeral port) for clients holding `token`; logs the port line.
    // False (with the reason, also logged) when it cannot listen or the token is shorter than 16
    JASPERENGINE_API bool start(const std::string& token, std::string* error = nullptr);
    // closes the listener and any client, joins its thread (Engine::systemShutdown)
    JASPERENGINE_API void stop();
    JASPERENGINE_API bool running();
    // Android: the token the editor left in `path` (the app's own files folder), read once and the
    // file deleted. Taken only when the file is this process's user's and nobody else may read it
    // (no group or other bits); else `problem` says why and nothing is taken. False with problem
    // empty when there is no file (a run the editor did not start).
    JASPERENGINE_API bool takeTokenFile(const std::string& path, std::string& token, std::string& problem);
    // 0 when not listening
    JASPERENGINE_API int port();
    // a request waits for the main thread: one atomic load, the frame's whole cost
    JASPERENGINE_API bool pending();
    // Engine::runFrame: runs up to REQUESTS_PER_FRAME waiting requests and hands their answers back
    JASPERENGINE_API void serviceRequests();

#endif

}

#endif // REMOTECONSOLE_H
