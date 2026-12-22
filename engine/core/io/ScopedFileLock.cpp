// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScopedFileLock.h"

#include <cerrno>
#include <fstream>
#include <iterator>
#include <system_error>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/file.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace jasperengine::io {

namespace {

#if defined(_WIN32)
    // Past any owner text: readers of the file are never blocked by the locked range
    constexpr DWORD kLockOffsetLow = 1u << 30;
#endif

#if !defined(__EMSCRIPTEN__)
    // How many times a lock taken on a file deleted meanwhile is taken again before giving up
    constexpr int kReplacedRetries = 50;
#endif

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    // Whether the path still names the file `fd` has open (false once it was deleted or replaced)
    bool namesLockedFile(const fs::path& path, int fd){
        struct stat opened{};
        struct stat named{};
        if (::fstat(fd, &opened) != 0)
            return true;
        if (::stat(path.c_str(), &named) != 0)
            return false;
        return opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
    }
#endif

    std::string pathText(const fs::path& path){
        const auto utf8 = path.u8string();
        return std::string(utf8.begin(), utf8.end());
    }

}

ScopedFileLock::ScopedFileLock(const fs::path& lockFile, Mode mode, bool wait): path(lockFile) {
    std::error_code ec;
    if (lockFile.has_parent_path())
        fs::create_directories(lockFile.parent_path(), ec);

#if defined(__EMSCRIPTEN__)
    (void)mode;
    (void)wait;
    status = Status::Locked;
#elif defined(_WIN32)
    for (int attempt = 0;; attempt++){
        HANDLE h = ::CreateFileW(lockFile.c_str(), GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE){
            const DWORD error = ::GetLastError();
            // a file its owner is deleting (releaseAndRemove) refuses opens until its last handle closes
            std::error_code existsEc;
            if (error == ERROR_ACCESS_DENIED && attempt < kReplacedRetries && fs::exists(lockFile, existsEc)){
                ::Sleep(10);
                continue;
            }
            status = (error == ERROR_WRITE_PROTECT || error == ERROR_ACCESS_DENIED) ? Status::Unsupported : Status::Failed;
            reason = "could not open '" + pathText(lockFile) + "': " + std::system_category().message((int)error);
            return;
        }
        OVERLAPPED overlapped{};
        overlapped.Offset = kLockOffsetLow;
        const DWORD flags = (mode == Mode::Exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0) | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY);
        if (!::LockFileEx(h, flags, 0, 1, 0, &overlapped)){
            const DWORD error = ::GetLastError();
            if (error == ERROR_LOCK_VIOLATION || error == ERROR_IO_PENDING)
                status = Status::Busy;
            else if (error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION)
                status = Status::Unsupported;
            else
                status = Status::Failed;
            reason = "could not lock '" + pathText(lockFile) + "': " + std::system_category().message((int)error);
            ::CloseHandle(h);
            return;
        }
        // the file its last owner deleted while this one waited: the lock goes with it
        FILE_STANDARD_INFO info{};
        if (::GetFileInformationByHandleEx(h, FileStandardInfo, &info, sizeof(info)) && info.DeletePending){
            ::UnlockFileEx(h, 0, 1, 0, &overlapped);
            ::CloseHandle(h);
            if (attempt < kReplacedRetries){
                ::Sleep(1);
                continue;
            }
            status = Status::Failed;
            reason = "could not lock '" + pathText(lockFile) + "': the file kept being deleted";
            return;
        }
        handle = h;
        break;
    }
    status = Status::Locked;
#else
    int flags = O_CREAT | O_RDWR;
    #ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
    #endif
    const int operation = (mode == Mode::Exclusive ? LOCK_EX : LOCK_SH) | (wait ? 0 : LOCK_NB);
    for (int attempt = 0;; attempt++){
        fd = ::open(lockFile.c_str(), flags, 0644);
        if (fd < 0){
            const int error = errno;
            status = (error == EROFS || error == EACCES || error == ENOTSUP) ? Status::Unsupported : Status::Failed;
            reason = "could not open '" + pathText(lockFile) + "': " + std::generic_category().message(error);
            return;
        }
        int result;
        do {
            result = ::flock(fd, operation);
        } while (result != 0 && errno == EINTR);
        if (result != 0){
            const int error = errno;
            if (error == EWOULDBLOCK)
                status = Status::Busy;
            else if (error == ENOLCK || error == ENOTSUP || error == EOPNOTSUPP)
                status = Status::Unsupported;
            else
                status = Status::Failed;
            reason = "could not lock '" + pathText(lockFile) + "': " + std::generic_category().message(error);
            ::close(fd);
            fd = -1;
            return;
        }
        // opened before its last owner deleted it (releaseAndRemove): a lock on a file no path
        // names, which the next opener would not see; again on the file the path names now
        if (namesLockedFile(lockFile, fd))
            break;
        ::close(fd);
        fd = -1;
        if (attempt >= kReplacedRetries){
            status = Status::Failed;
            reason = "could not lock '" + pathText(lockFile) + "': the file kept being replaced";
            return;
        }
    }
    status = Status::Locked;
#endif
}

ScopedFileLock::~ScopedFileLock(){
    release();
}

void ScopedFileLock::release(){
#if defined(_WIN32)
    if (handle){
        OVERLAPPED overlapped{};
        overlapped.Offset = kLockOffsetLow;
        ::UnlockFileEx((HANDLE)handle, 0, 1, 0, &overlapped);
        ::CloseHandle((HANDLE)handle);
        handle = nullptr;
    }
#elif !defined(__EMSCRIPTEN__)
    if (fd >= 0){
        ::close(fd);
        fd = -1;
    }
#endif
    if (status == Status::Locked)
        status = Status::Failed;
}

void ScopedFileLock::releaseAndRemove(){
#if defined(_WIN32)
    if (handle){
        // deleted when its last handle closes: this one's below, a reader's when it is done
        HANDLE deleter = ::CreateFileW(path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (deleter != INVALID_HANDLE_VALUE){
            BY_HANDLE_FILE_INFORMATION locked{};
            BY_HANDLE_FILE_INFORMATION named{};
            if (::GetFileInformationByHandle((HANDLE)handle, &locked) && ::GetFileInformationByHandle(deleter, &named) &&
                locked.dwVolumeSerialNumber == named.dwVolumeSerialNumber && locked.nFileIndexHigh == named.nFileIndexHigh &&
                locked.nFileIndexLow == named.nFileIndexLow){
                FILE_DISPOSITION_INFO disposition{};
                disposition.DeleteFile = TRUE;
                ::SetFileInformationByHandle(deleter, FileDispositionInfo, &disposition, sizeof(disposition));
            }
            ::CloseHandle(deleter);
        }
    }
#elif !defined(__EMSCRIPTEN__)
    if (fd >= 0 && status == Status::Locked && namesLockedFile(path, fd))
        ::unlink(path.c_str());
#endif
    release();
}

bool ScopedFileLock::writeOwnerInfo(const std::string& text){
    if (!isLocked())
        return false;
#if defined(__EMSCRIPTEN__)
    // no lock file is opened in the browser: nobody else could read it
    (void)text;
    return false;
#elif defined(_WIN32)
    HANDLE h = (HANDLE)handle;
    LARGE_INTEGER zero{};
    if (!::SetFilePointerEx(h, zero, nullptr, FILE_BEGIN) || !::SetEndOfFile(h))
        return false;
    DWORD written = 0;
    return ::WriteFile(h, text.data(), (DWORD)text.size(), &written, nullptr) && written == text.size();
#else
    if (::ftruncate(fd, 0) != 0)
        return false;
    size_t done = 0;
    while (done < text.size()){
        const ssize_t n = ::pwrite(fd, text.data() + done, text.size() - done, (off_t)done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        done += (size_t)n;
    }
    return true;
#endif
}

std::string ScopedFileLock::readOwnerInfo(const fs::path& lockFile){
    std::ifstream in(lockFile, std::ios::binary);
    if (!in)
        return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace jasperengine::io
