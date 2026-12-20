#include <tcbase/file_lock.hpp>
#include <tcbase/tc_log.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace tc {
    FileLock::~FileLock() {
#ifdef _WIN32
        if (handle_) {
            OVERLAPPED range{};
            if (!UnlockFileEx(handle_, 0, 1, 0, &range))
                tc_log_error("FileLock: cannot unlock file (error %lu)", GetLastError());
        }
#elif !defined(__EMSCRIPTEN__)
        // A concurrent fork inherits the open file description until exec.
        // Only the acquiring process may release the shared flock explicitly.
        if (fd_ >= 0 && owner_pid_ == ::getpid()) {
            while (::flock(fd_, LOCK_UN) != 0) {
                if (errno == EINTR)
                    continue;
                tc_log_error("FileLock: cannot unlock file: %s", std::strerror(errno));
                break;
            }
        }
#endif
        close();
    }

    void FileLock::close() {
#ifdef _WIN32
        if (handle_ && !CloseHandle(handle_))
            tc_log_error("FileLock: cannot close lock handle (error %lu)", GetLastError());
        handle_ = nullptr;
#elif !defined(__EMSCRIPTEN__)
        if (fd_ >= 0 && ::close(fd_) != 0)
            tc_log_error("FileLock: cannot close lock file: %s", std::strerror(errno));
        fd_ = -1;
#endif
    }

    std::error_code FileLock::acquire(const std::filesystem::path& path, Mode mode) {
#ifdef __EMSCRIPTEN__
        return std::make_error_code(std::errc::operation_not_supported);
#else
        std::error_code ec;
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec)
                return ec;
        }
#ifdef _WIN32
        if (handle_)
            return std::make_error_code(std::errc::device_or_resource_busy);
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error == ERROR_SHARING_VIOLATION)
                return std::make_error_code(std::errc::resource_unavailable_try_again);
            return {static_cast<int>(error), std::system_category()};
        }
        handle_ = file;
        OVERLAPPED range{};
        const DWORD flags = LOCKFILE_EXCLUSIVE_LOCK | (mode == Mode::Try ? LOCKFILE_FAIL_IMMEDIATELY : 0);
        if (LockFileEx(file, flags, 0, 1, 0, &range))
            return {};
        const DWORD error = GetLastError();
        ec = error == ERROR_LOCK_VIOLATION ? std::make_error_code(std::errc::resource_unavailable_try_again)
                                           : std::error_code(static_cast<int>(error), std::system_category());
#else
        if (fd_ >= 0)
            return std::make_error_code(std::errc::device_or_resource_busy);
        fd_ = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0666);
        if (fd_ < 0)
            return {errno, std::generic_category()};
        const int flags = LOCK_EX | (mode == Mode::Try ? LOCK_NB : 0);
        while (::flock(fd_, flags) != 0) {
            if (errno == EINTR)
                continue;
            ec = errno == EWOULDBLOCK ? std::make_error_code(std::errc::resource_unavailable_try_again)
                                      : std::error_code(errno, std::generic_category());
            break;
        }
        if (!ec)
            owner_pid_ = ::getpid();
#endif
        if (ec)
            close();
        return ec;
#endif
    }
}
