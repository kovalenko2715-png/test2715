// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// je_vcs_process_helper <mode> [args...]: the child ProcessExecTest runs (docs/specs/
// S29-version-control.md AC1-AC3).
//   args <a>...        writes each argument followed by a NUL to stdout
//   env <NAME>...      writes each variable's value (or "<unset>") followed by a NUL
//   late <bytes>       writes that many 'L' bytes and exits at once
//   stdin              reads stdin to its end, writes how many bytes came
//   flood <bytes>      writes that many 'x' bytes to stdout
//   tree <pid file>    starts a grandchild, writes both pids and waits for termination
//   hold [ready]       signals readiness if asked, then waits for termination
//   exit <code>        exits with that code
//   lines <n>          writes "line <i>" lines to stdout and "progress <i>%" to stderr, ending
//                      them with \r (as git and FFmpeg draw progress) on stderr (S27 ProcessStream)
// On Windows tree and hold also take the test process id as the last argument.
// With JE_VCS_HELPER_MARKER set it first creates that file, whatever the mode: a copy planted as
// `git` in a project shows whether it ran.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace {

    void writeAll(const char* data, size_t size) {
        while (size > 0) {
            const size_t written = std::fwrite(data, 1, size, stdout);
            if (written == 0) return;
            data += written;
            size -= written;
        }
    }

    long long currentPid() {
#ifdef _WIN32
        return static_cast<long long>(GetCurrentProcessId());
#else
        return static_cast<long long>(getpid());
#endif
    }

}

int main(int argc, char* argv[]) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    if (const char* marker = std::getenv("JE_VCS_HELPER_MARKER"); marker && *marker) {
        std::ofstream out(marker, std::ios::trunc);
        out << "ran\n";
    }
    if (argc < 2) return 64;
    const std::string mode = argv[1];
    if (mode == "args") {
#ifdef _WIN32
        // the arguments as they arrived, from the UTF-16 command line: argv holds them in the system's
        // code page (this program has no UTF-8 manifest), which can't hold every character
        int count = 0;
        LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
        for (int i = 2; wide && i < count; i++) {
            const int length = static_cast<int>(wcslen(wide[i]));
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide[i], length, nullptr, 0, nullptr, nullptr);
            std::string utf8(static_cast<size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide[i], length, utf8.data(), bytes, nullptr, nullptr);
            writeAll(utf8.c_str(), utf8.size() + 1);
        }
        LocalFree(wide);
#else
        for (int i = 2; i < argc; i++) writeAll(argv[i], std::strlen(argv[i]) + 1);
#endif
        return 0;
    }
    if (mode == "env") {
        for (int i = 2; i < argc; i++) {
            const char* value = std::getenv(argv[i]);
            const std::string text = value ? value : "<unset>";
            writeAll(text.c_str(), text.size() + 1);
        }
        return 0;
    }
    if (mode == "late" && argc >= 3) {
        const std::string block(static_cast<size_t>(std::atoll(argv[2])), 'L');
        writeAll(block.data(), block.size());
        std::fflush(stdout);
        // no wait for the parent: exits right after the write
        std::_Exit(0);
    }
    if (mode == "lines" && argc >= 3) {
        const int count = std::atoi(argv[2]);
        for (int i = 0; i < count; i++) {
            const std::string out = "line " + std::to_string(i) + "\n";
            writeAll(out.data(), out.size());
            const std::string err = "progress " + std::to_string(i) + "%\r";
            std::fwrite(err.data(), 1, err.size(), stderr);
            std::fflush(stderr);
        }
        return 0;
    }
    if (mode == "stdin") {
        size_t total = 0;
        char buffer[4096];
        size_t n = 0;
        while ((n = std::fread(buffer, 1, sizeof(buffer), stdin)) > 0) total += n;
        std::printf("%zu", total);
        return 0;
    }
    if (mode == "flood" && argc >= 3) {
        long long left = std::atoll(argv[2]);
        const std::string chunk(64 * 1024, 'x');
        while (left > 0) {
            const size_t size = static_cast<size_t>(std::min<long long>(left, static_cast<long long>(chunk.size())));
            writeAll(chunk.data(), size);
            left -= static_cast<long long>(size);
        }
        return 0;
    }
    if (mode == "exit" && argc >= 3) {
        return std::atoi(argv[2]);
    }
    if ((mode != "tree" && mode != "hold") || argc < 3) return 64;
#ifdef _WIN32
    // Also release a missed child if the test process itself exits.
    const DWORD ownerId = std::strtoul(argv[argc - 1], nullptr, 10);
    HANDLE owner = OpenProcess(SYNCHRONIZE, FALSE, ownerId);
    if (!owner) return 65;
#endif
    if (mode == "tree") {
        long long grandchild = -1;
#ifdef _WIN32
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring commandLine = L"\"" + std::wstring(self) + L"\" hold " + std::to_wstring(ownerId);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(self, commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
            grandchild = static_cast<long long>(process.dwProcessId);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
#else
        // The helper and its child keep one write end each until exit. A failed
        // test closes the reader, releasing even a child the runner missed.
        const int writer = ::open((std::string(argv[2]) + ".alive").c_str(), O_WRONLY | O_NONBLOCK);
        if (writer < 0) return 65;
        pollfd lifetime{writer, 0, 0};
        const pid_t pid = fork();
        if (pid == 0) {
            ::poll(&lifetime, 1, 30000);
            _exit(0);
        }
        grandchild = static_cast<long long>(pid);
#endif
        {
            std::ofstream out(argv[2], std::ios::trunc);
            out << currentPid() << " " << grandchild << "\n";
        }
#ifdef _WIN32
        WaitForSingleObject(owner, 30000);
#else
        ::poll(&lifetime, 1, 30000);
#endif
    } else {
#ifdef _WIN32
        if (argc >= 4) {
            HANDLE ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, argv[2]);
            HANDLE release = OpenEventA(SYNCHRONIZE, FALSE, (std::string(argv[2]) + "-release").c_str());
            if (!ready || !release) return 65;
            const bool signalled = SetEvent(ready) != FALSE;
            CloseHandle(ready);
            if (!signalled) return 65;
            const HANDLE lifetime[] = {owner, release};
            WaitForMultipleObjects(2, lifetime, FALSE, 20000);
            CloseHandle(release);
        } else {
            WaitForSingleObject(owner, 30000);
        }
#else
        const int ready = ::open(argv[2], O_WRONLY | O_NONBLOCK);
        if (ready < 0 || ::write(ready, "R", 1) != 1) return 65;
        pollfd lifetime{ready, 0, 0};
        ::poll(&lifetime, 1, 20000);
#endif
    }
#ifdef _WIN32
    CloseHandle(owner);
#endif
    return 0;
}
