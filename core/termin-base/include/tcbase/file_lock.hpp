#pragma once

#include <tcbase/tcbase_api.h>

#include <filesystem>
#include <system_error>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/types.h>
#endif

namespace tc {
    // Exclusive process lock. Keep the lock file in place: deleting it would
    // allow another writer to lock a different file under the same name.
    class TCBASE_API FileLock {
    private:
#ifdef _WIN32
        void* handle_ = nullptr;
#elif !defined(__EMSCRIPTEN__)
        int fd_ = -1;
        pid_t owner_pid_ = 0;
#endif

    public:
        enum class Mode { Wait, Try };

        FileLock() = default;
        ~FileLock();
        FileLock(const FileLock&) = delete;
        FileLock& operator=(const FileLock&) = delete;

        // Creates parent directories. Try reports a busy lock as
        // std::errc::resource_unavailable_try_again on every platform.
        [[nodiscard]] std::error_code acquire(const std::filesystem::path& path, Mode mode);

    private:
        void close();
    };
}
