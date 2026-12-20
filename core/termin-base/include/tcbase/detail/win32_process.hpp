#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace tc::detail {
    struct Win32ProcessResult {
        DWORD error = ERROR_SUCCESS;
        DWORD exit_code = 127;
    };

    // The caller supplies the complete command line, including argv[0].
    // A consumer receives ordered chunks from the shared stdout/stderr pipe.
    inline Win32ProcessResult run_win32_process(const wchar_t* application,
                                                std::wstring command_line,
                                                const wchar_t* directory,
                                                const std::function<void(std::string_view)>& consume) {
        using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
        Handle reader(nullptr, CloseHandle);
        PROCESS_INFORMATION info{};
        {
            // Inheriting every handle would also pass other jobs' pipe writers
            // to this child, delaying their EOF until this process terminates.
            STARTUPINFOEXW startup{};
            auto& stdio = startup.StartupInfo;
            Handle input(nullptr, CloseHandle), output(nullptr, CloseHandle), error(nullptr, CloseHandle);
            auto copy_standard = [](DWORD id, Handle& copy) {
                HANDLE source = GetStdHandle(id);
                if (!source || source == INVALID_HANDLE_VALUE)
                    return true; // GUI processes can have no standard streams.
                HANDLE child_copy;
                if (!DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &child_copy, 0, TRUE,
                                     DUPLICATE_SAME_ACCESS))
                    return false;
                copy.reset(child_copy);
                return true;
            };
            if (!copy_standard(STD_INPUT_HANDLE, input))
                return {GetLastError()};
            if (consume) {
                HANDLE read_end, write_end;
                if (!CreatePipe(&read_end, &write_end, nullptr, 0))
                    return {GetLastError()};
                reader.reset(read_end);
                output.reset(write_end);
                if (!SetHandleInformation(output.get(), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
                    return {GetLastError()};
            } else if (!copy_standard(STD_OUTPUT_HANDLE, output) || !copy_standard(STD_ERROR_HANDLE, error)) {
                return {GetLastError()};
            }
            stdio.hStdInput = input.get();
            stdio.hStdOutput = output.get();
            stdio.hStdError = consume ? output.get() : error.get();
            HANDLE inherited[3];
            SIZE_T count = 0;
            for (auto handle : {input.get(), output.get(), error.get()}) {
                if (handle)
                    inherited[count++] = handle;
            }
            std::vector<unsigned char> storage;
            using Attributes = std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                                               decltype(&DeleteProcThreadAttributeList)>;
            Attributes attributes(nullptr, DeleteProcThreadAttributeList);
            if (count) {
                SIZE_T size = 0;
                InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
                if (!size)
                    return {GetLastError()};
                storage.resize(size);
                startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
                if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size))
                    return {GetLastError()};
                attributes.reset(startup.lpAttributeList);
                if (!UpdateProcThreadAttribute(attributes.get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                               count * sizeof(HANDLE), nullptr, nullptr))
                    return {GetLastError()};
                stdio.dwFlags = STARTF_USESTDHANDLES;
            }
            stdio.cb = count ? sizeof(startup) : sizeof(stdio);
            if (!CreateProcessW(application, command_line.data(), nullptr, nullptr, count != 0,
                                count ? EXTENDED_STARTUPINFO_PRESENT : 0, nullptr, directory, &stdio, &info))
                return {GetLastError()};
        }
        Handle process(info.hProcess, CloseHandle);
        CloseHandle(info.hThread);

        Win32ProcessResult result;
        std::exception_ptr failure;
        if (reader) {
            // Even after a listener throws, keep draining until the child can
            // exit. Waiting first deadlocks as soon as its output fills the pipe.
            char buffer[4096];
            DWORD count = 0;
            while (ReadFile(reader.get(), buffer, sizeof(buffer), &count, nullptr)) {
                if (!failure) {
                    try {
                        consume({buffer, count});
                    } catch (...) {
                        failure = std::current_exception();
                    }
                }
            }
            const DWORD error = GetLastError();
            if (error != ERROR_BROKEN_PIPE)
                result.error = error;
            reader.reset();
        }
        if (WaitForSingleObject(process.get(), INFINITE) == WAIT_FAILED ||
            !GetExitCodeProcess(process.get(), &result.exit_code))
            result.error = GetLastError();
        if (failure)
            std::rethrow_exception(failure);
        return result;
    }
}
#endif
