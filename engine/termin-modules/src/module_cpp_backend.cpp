#include "termin_modules/module_cpp_backend.hpp"
#include "termin_modules/native_module_validation.hpp"
#include "termin_modules/text_encoding.hpp"

#include <tcbase/file_lock.hpp>
#include <tcbase/tc_log.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <tcbase/detail/win32_process.hpp>
#else
#include <csignal>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace termin_modules {
    namespace {

        constexpr auto kAbandonedShadowAge = std::chrono::hours(24);

        // A clean command can delete the entire build tree. Keep the lock in
        // its parent and never unlink it: all contenders must use the same file.
        class ModuleBuildLock {
        private:
            tc::FileLock _file;

        public:
            bool acquire(ModuleRecord& record, const CppModuleConfig& config) {
                if (config.build_command.empty() && config.clean_command.empty())
                    return true; // Prebuilt modules can reside in a read-only installation.
                const auto path = record.spec.descriptor_path.parent_path() / ".termin" / "module-build.lock";
                const auto ec = _file.acquire(path, tc::FileLock::Mode::Try);
                if (!ec)
                    return true;
                const bool busy = ec == std::errc::resource_unavailable_try_again;
                record.error_message = "Module '" + record.spec.id + "' " +
                    (busy ? "build directory is busy. Retry after the other operation completes: "
                          : "cannot acquire build lock (" + ec.message() + "): ") + path.string();
                tc::Log::error("CppModuleBackend: %s", record.error_message.c_str());
                return false;
            }
        };

        std::filesystem::path pending_build(const ModuleRecord& record) {
            const auto& descriptor = record.spec.descriptor_path;
            return descriptor.parent_path() / ".termin" / (descriptor.filename().string() + ".pending");
        }

        enum class SdkMatch { Unchecked, Current, Stale, MissingDescriptor };

        // Check the exported constant without opening the library. Even the
        // standalone ABI validator executes static initializers on dlopen.
        SdkMatch match_sdk(const ModuleEnvironment& environment, const std::filesystem::path& artifact) {
            if (environment.sdk_prefix.empty())
                return SdkMatch::Unchecked;
            if (std::filesystem::exists(environment.sdk_prefix / ".termin-module-sdk-installing"))
                throw std::runtime_error("SDK installation in progress or incomplete: " +
                                         environment.sdk_prefix.string() + ". Finish installing the SDK first.");
            const auto header = environment.sdk_prefix / "include" / "termin_modules" / "sdk_header_id.h";
            if (!std::filesystem::exists(header)) {
                if (std::filesystem::exists(header.parent_path() / "native_module_abi.h"))
                    throw std::runtime_error("Missing SDK header identity: " + header.string() + ". Reinstall the SDK.");
                return SdkMatch::Unchecked; // Build tree or packaged runtime without SDK headers.
            }
            std::ifstream input(header);
            std::string directive, name, id;
            if (!(input >> directive >> name >> std::quoted(id)) || directive != "#define" ||
                name != "TERMIN_SDK_HEADER_ID" || id.size() != 64 ||
                id.find_first_not_of("0123456789abcdef") != std::string::npos)
                throw std::runtime_error("Invalid SDK header identity: " + header.string());

            const std::string expected = TERMIN_MODULE_SDK_ID_PREFIX + id;
            std::ifstream binary(artifact, std::ios::binary);
            if (!binary)
                throw std::runtime_error("Cannot read native module: " + artifact.string());
            std::array<char, 64 * 1024> buffer;
            size_t retained = 0;
            bool descriptor = false;
            while (binary) {
                binary.read(buffer.data() + retained, buffer.size() - retained);
                const std::string_view chunk(buffer.data(), retained + binary.gcount());
                if (chunk.find(expected) != std::string_view::npos)
                    return SdkMatch::Current;
                descriptor |= chunk.find(TERMIN_NATIVE_MODULE_DESCRIPTOR_SYMBOL) != std::string_view::npos;
                // Preserve a marker split across two reads.
                retained = std::min(chunk.size(), expected.size() - 1);
                std::memmove(buffer.data(), chunk.data() + chunk.size() - retained, retained);
            }
            if (binary.bad())
                throw std::runtime_error("Cannot read native module: " + artifact.string());
            return descriptor ? SdkMatch::Stale : SdkMatch::MissingDescriptor;
        }

        void require_module_sdk(const ModuleEnvironment& environment, const std::filesystem::path& artifact,
                                bool require_installed_sdk) {
            const auto match = match_sdk(environment, artifact);
            if (match == SdkMatch::Unchecked) {
                if (require_installed_sdk)
                    throw std::runtime_error("Missing SDK header identity in " + environment.sdk_prefix.string() +
                                             ". Reinstall the SDK.");
                return;
            }
            if (match != SdkMatch::Current) {
                const std::string reason = match == SdkMatch::Stale ? "Native module SDK header mismatch: "
                                                                   : "Missing native module descriptor: ";
                throw std::runtime_error(reason + artifact.string() +
                                         ". Rebuild the module from clean sources against this SDK.");
            }
        }

        bool check_module_sdk(ModuleRecord& record, const ModuleEnvironment& environment,
                              const std::filesystem::path& artifact) {
            try {
                require_module_sdk(environment, artifact, false);
                return true;
            } catch (const std::exception& e) {
                record.error_message = e.what();
                return false;
            }
        }

        bool same_artifact_contents(const std::filesystem::path& artifact,
                                    const std::filesystem::path& loaded_shadow) {
            if (std::filesystem::file_size(artifact) != std::filesystem::file_size(loaded_shadow))
                return false;

            std::ifstream current(artifact, std::ios::binary);
            std::ifstream loaded(loaded_shadow, std::ios::binary);
            if (!current.is_open() || !loaded.is_open())
                throw std::runtime_error("Cannot open native artifact or loaded shadow for comparison");
            std::array<char, 64 * 1024> current_bytes;
            std::array<char, 64 * 1024> loaded_bytes;
            do {
                current.read(current_bytes.data(), current_bytes.size());
                loaded.read(loaded_bytes.data(), loaded_bytes.size());
                if (current.bad() || loaded.bad())
                    throw std::runtime_error("Cannot read native artifact or loaded shadow for comparison");
                if (current.gcount() != loaded.gcount() ||
                    !std::equal(current_bytes.begin(), current_bytes.begin() + current.gcount(), loaded_bytes.begin()))
                    return false;
            } while (!current.eof() && !loaded.eof());
            return current.eof() && loaded.eof();
        }

        void native_module_host_log(void*, int level, const char* message) {
            const char* text = message ? message : "";
            switch (level) {
            case TERMIN_NATIVE_MODULE_LOG_DEBUG:
                tc::Log::debug("[NativeModule] %s", text);
                break;
            case TERMIN_NATIVE_MODULE_LOG_INFO:
                tc::Log::info("[NativeModule] %s", text);
                break;
            case TERMIN_NATIVE_MODULE_LOG_WARN:
                tc::Log::warn("[NativeModule] %s", text);
                break;
            default:
                tc::Log::error("[NativeModule] %s", text);
                break;
            }
        }

        std::string native_module_error_message(int32_t status, const char* phase, const char* buffer) {
            std::string result = std::string(phase) + " failed with status " + std::to_string(status);
            if (buffer && buffer[0])
                result += ": " + std::string(buffer);
            return result;
        }

        uint64_t process_id() {
#ifdef _WIN32
            return static_cast<uint64_t>(GetCurrentProcessId());
#else
            return static_cast<uint64_t>(getpid());
#endif
        }

        bool process_is_alive(uint64_t pid) {
#ifdef _WIN32
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
            if (process == nullptr) {
                return false;
            }
            DWORD exit_code = 0;
            const bool alive = GetExitCodeProcess(process, &exit_code) != 0 && exit_code == STILL_ACTIVE;
            CloseHandle(process);
            return alive;
#else
            if (kill(static_cast<pid_t>(pid), 0) == 0) {
                return true;
            }
            return errno == EPERM;
#endif
        }

        std::optional<uint64_t> shadow_session_process_id(const std::filesystem::path& path) {
            const std::string name = path.filename().string();
            constexpr const char* prefix = "session-";
            if (!name.starts_with(prefix)) {
                return std::nullopt;
            }
            const size_t begin = std::char_traits<char>::length(prefix);
            const size_t end = name.find('-', begin);
            if (end == std::string::npos) {
                return std::nullopt;
            }
            try {
                return std::stoull(name.substr(begin, end - begin));
            } catch (...) {
                return std::nullopt;
            }
        }

        bool is_dynamic_library_file(const std::filesystem::path& path) {
            std::string name = path.filename().string();
#ifdef _WIN32
            for (char& ch : name) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return path.extension() == ".dll" || name.ends_with(".dll");
#elif defined(__APPLE__)
            return name.ends_with(".dylib");
#else
            const size_t so = name.find(".so");
            return so != std::string::npos && (so + 3 == name.size() || name[so + 3] == '.');
#endif
        }

        bool is_default_cpp_rebuild_input(const std::filesystem::path& path) {
            const std::string filename = path.filename().string();
            if (filename == "CMakeLists.txt" || filename == "CMakePresets.json" || filename == "meson.build" ||
                filename == "meson_options.txt" || filename == "Makefile" || filename == "makefile" ||
                filename == "GNUmakefile" || filename == "BUILD" || filename == "BUILD.bazel" ||
                filename == "WORKSPACE" || filename == "WORKSPACE.bazel") {
                return true;
            }

            std::string extension = path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            return extension == ".c" || extension == ".cc" || extension == ".cpp" || extension == ".cxx" ||
                   extension == ".m" || extension == ".mm" || extension == ".h" || extension == ".hh" ||
                   extension == ".hpp" || extension == ".hxx" || extension == ".inl" || extension == ".ipp" ||
                   extension == ".ixx" || extension == ".cppm" || extension == ".cu" || extension == ".cuh" ||
                   extension == ".cmake";
        }

        // A successful incremental build may relink only one of several targets.
        // Only a successful invocation of the whole build can acknowledge all inputs.
        std::filesystem::path build_stamp(const ModuleRecord& record, const CppModuleConfig& config) {
            if (config.build_command.empty())
                return {};
            const auto& descriptor = record.spec.descriptor_path;
            const auto suffix = config.additional_outputs.empty() ? ".last_incremental_build" : ".last_successful_build";
            return descriptor.parent_path() / "build" / ".termin" / (descriptor.filename().string() + suffix);
        }

        // libc++ can use 128-bit file clock ticks. Keep the decimal stamp in
        // the clock's own representation, without narrowing through long long.
        using FileTicks = std::filesystem::file_time_type::duration::rep;
        constexpr int kMaxTickChars = std::numeric_limits<FileTicks>::digits10 + 2; // extra digit and sign

        std::filesystem::file_time_type single_output_time(const CppModuleConfig& config,
                                                           const std::filesystem::path& stamp) {
            const auto modified = std::filesystem::last_write_time(config.artifact_path);
            if (stamp.empty() || !std::filesystem::is_regular_file(stamp))
                return modified;
            // Only acknowledge the library that the incremental command left in place.
            // An external build (or a restored older binary) has its own timestamp.
            std::ifstream file(stamp);
            std::string text;
            file >> std::setw(kMaxTickChars) >> text >> std::ws;
            FileTicks previous{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), previous);
            if (!file.eof() || file.bad() || error != std::errc{} || end != text.data() + text.size()) {
                tc::Log::warn("Cannot read incremental build stamp '%s'", stamp.string().c_str());
                return modified;
            }
            return previous == modified.time_since_epoch().count() ? std::filesystem::last_write_time(stamp) : modified;
        }

        bool invalidate_build_stamp(ModuleRecord& record, const std::filesystem::path& stamp) {
            if (stamp.empty())
                return true;
            std::error_code ec;
            std::filesystem::remove(stamp, ec);
            if (!ec)
                return true;
            record.error_message = "Cannot invalidate build stamp '" + stamp.string() + "': " + ec.message();
            return false;
        }

        bool publish_build_stamp(ModuleRecord& record, const CppModuleConfig& config, const std::filesystem::path& stamp,
                                 std::filesystem::file_time_type started) {
            auto temporary = stamp;
            temporary += ".tmp-" + std::to_string(process_id());
            try {
                const auto modified = std::filesystem::last_write_time(config.artifact_path);
                if (config.additional_outputs.empty() && modified >= started)
                    return true; // The library itself records the successful build.
                std::filesystem::create_directories(stamp.parent_path());
                std::ofstream file(temporary);
                if (config.additional_outputs.empty()) {
                    char text[kMaxTickChars];
                    const auto [end, error] =
                        std::to_chars(text, text + sizeof(text), modified.time_since_epoch().count());
                    if (error == std::errc{})
                        file.write(text, end - text).put('\n');
                    else
                        file.setstate(std::ios::failbit);
                }
                file.close();
                if (!file) {
                    record.error_message = "Cannot create build stamp '" + temporary.string() + "'";
                    return false;
                }
                // Changes made while the command ran must still trigger the next build.
                std::filesystem::last_write_time(temporary, started);
                std::filesystem::rename(temporary, stamp);
                return true;
            } catch (const std::filesystem::filesystem_error& e) {
                record.error_message = "Cannot publish build stamp '" + stamp.string() + "': " + e.what();
                std::error_code ec;
                std::filesystem::remove(temporary, ec);
                if (ec)
                    tc::Log::warn("Cannot remove temporary build stamp '%s': %s", temporary.string().c_str(),
                                  ec.message().c_str());
                return false;
            }
        }

        bool outputs_present(const CppModuleConfig& config, ModuleRecord* diagnostic = nullptr) {
            const auto check = [diagnostic](const std::filesystem::path& path, const char* field) {
                std::error_code ec;
                if (std::filesystem::is_regular_file(path, ec))
                    return true;
                if (diagnostic) {
                    diagnostic->error_message = "Missing " + std::string(field) + " file for module '" +
                                                diagnostic->spec.id + "': " + path.string();
                    if (ec)
                        diagnostic->error_message += " (" + ec.message() + ")";
                }
                return false;
            };
            if (!check(config.artifact_path, "build.output")) {
                if (diagnostic && config.additional_outputs.empty())
                    diagnostic->error_message = "Artifact not found: " + config.artifact_path.string();
                return false;
            }
            for (const auto& output : config.additional_outputs) {
                if (!check(output, "build.additional_outputs"))
                    return false;
            }
            return true;
        }

        bool is_generated_output(const CppModuleConfig& config, const std::filesystem::path& path) {
            if (config.additional_outputs.empty())
                return false;
            // Discovery and explicit inputs can use different roots for the same file.
            const auto normalized = std::filesystem::absolute(path).lexically_normal();
            return normalized == std::filesystem::absolute(config.artifact_path).lexically_normal() ||
                   std::find(config.additional_outputs.begin(), config.additional_outputs.end(), normalized) !=
                       config.additional_outputs.end();
        }

        bool path_is_newer_than(const std::filesystem::path& input, const CppModuleConfig& config,
                                const std::filesystem::file_time_type artifact_time) {
            std::error_code ec;
            const bool exists = std::filesystem::exists(input, ec);
            if (ec || !exists) {
                tc::Log::warn("CppModuleBackend: declared rebuild input '%s' is unavailable; assuming rebuild needed",
                              input.string().c_str());
                return true;
            }

            if (std::filesystem::is_regular_file(input, ec)) {
                if (ec) {
                    tc::Log::warn("CppModuleBackend: cannot inspect rebuild input '%s'; assuming rebuild needed",
                                  input.string().c_str());
                    return true;
                }
                return std::filesystem::last_write_time(input) > artifact_time &&
                       !is_generated_output(config, input);
            }
            if (!std::filesystem::is_directory(input, ec) || ec) {
                tc::Log::warn(
                    "CppModuleBackend: rebuild input '%s' is neither a file nor a directory; assuming rebuild needed",
                    input.string().c_str());
                return true;
            }

            for (const auto& entry : std::filesystem::recursive_directory_iterator(input)) {
                if (entry.is_regular_file() && entry.last_write_time() > artifact_time &&
                    !is_generated_output(config, entry.path())) {
                    return true;
                }
            }
            return false;
        }

        void prune_abandoned_shadow_sessions(const std::filesystem::path& base_dir) {
            std::error_code ec;
            std::filesystem::directory_iterator it(base_dir, ec);
            if (ec) {
                tc::Log::error("CppModuleBackend: failed to enumerate native shadow root '%s': %s",
                               base_dir.string().c_str(),
                               ec.message().c_str());
                return;
            }

            const auto now = std::filesystem::file_time_type::clock::now();
            for (const auto& entry : it) {
                if (!entry.is_directory(ec) || ec) {
                    ec.clear();
                    continue;
                }

                const std::optional<uint64_t> owner_pid = shadow_session_process_id(entry.path());
                if (!owner_pid.has_value() || process_is_alive(*owner_pid)) {
                    continue;
                }

                const auto modified = entry.last_write_time(ec);
                if (ec) {
                    tc::Log::warn("CppModuleBackend: cannot inspect abandoned shadow session '%s': %s",
                                  entry.path().string().c_str(),
                                  ec.message().c_str());
                    ec.clear();
                    continue;
                }
                if (now - modified < kAbandonedShadowAge) {
                    continue;
                }

                std::filesystem::remove_all(entry.path(), ec);
                if (ec) {
                    tc::Log::error("CppModuleBackend: failed to remove abandoned shadow session '%s': %s",
                                   entry.path().string().c_str(),
                                   ec.message().c_str());
                    ec.clear();
                } else {
                    tc::Log::info("CppModuleBackend: removed abandoned native shadow session '%s'",
                                  entry.path().string().c_str());
                }
            }
        }

        std::string shell_quote(const std::filesystem::path& path) {
#ifdef _WIN32
            const auto text = path.u8string();
            std::string result = "\"";
            for (char8_t ch : text) {
                if (ch == '"') {
                    result += "\\\"";
                } else {
                    result += static_cast<char>(ch);
                }
            }
            result += "\"";
            return result;
#else
            const std::string text = path.string();
            std::string result = "'";
            for (char ch : text) {
                if (ch == '\'') {
                    result += "'\\''";
                } else {
                    result += ch;
                }
            }
            result += "'";
            return result;
#endif
        }

        std::filesystem::path native_validator_path(const ModuleEnvironment& environment,
                                                    const std::filesystem::path& artifact_path) {
            if (environment.sdk_prefix.empty()) {
                return {};
            }

#ifdef _WIN32
            const std::filesystem::path installed =
                environment.sdk_prefix / "bin" / "termin_module_native_validator.exe";
            if (std::filesystem::exists(installed)) {
                return installed;
            }

            // A Windows desktop bundle keeps executables beside the runtime DLLs at its root.
            const auto bundled = environment.sdk_prefix / "termin_module_native_validator.exe";
            if (std::filesystem::is_regular_file(bundled)) {
                return bundled;
            }

            // CMake multi-config build trees place runtime tools in bin/<config>.
            // Accept that layout only when it resolves unambiguously; installed SDKs
            // continue to use the canonical flat bin directory above.
            std::vector<std::filesystem::path> multi_config_candidates;
            std::error_code iteration_error;
            const std::filesystem::path bin_dir = environment.sdk_prefix / "bin";
            for (std::filesystem::directory_iterator it(bin_dir, iteration_error), end; !iteration_error && it != end;
                 it.increment(iteration_error)) {
                if (!it->is_directory()) {
                    continue;
                }
                const std::filesystem::path candidate = it->path() / "termin_module_native_validator.exe";
                if (std::filesystem::is_regular_file(candidate)) {
                    multi_config_candidates.push_back(candidate);
                }
            }
            if (multi_config_candidates.size() == 1) {
                return multi_config_candidates.front();
            }
            return artifact_path.parent_path() / "termin_module_native_validator.exe";
#else
            return environment.sdk_prefix / "bin" / "termin_module_native_validator";
#endif
        }

        // Keep the working directory local to the child. The editor and its
        // callbacks can be using relative paths throughout the build.
        std::string run_shell_process(const std::string& command,
                                      const std::filesystem::path& working_dir,
                                      const std::function<void(std::string_view)>& consume) {
#ifdef _WIN32
            // cmd /s removes one pair of outer quotes, preserving a quoted
            // executable and its arguments even in a compound command.
            const auto* shell = _wgetenv(L"COMSPEC");
            std::wstring line = L"cmd.exe /d /s /c \"";
            const size_t start = line.size();
            line.resize(start + command.size());
            const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, command.data(),
                                                  static_cast<int>(command.size()), line.data() + start,
                                                  static_cast<int>(command.size()));
            if (count == 0)
                return "contains invalid UTF-8";
            line.resize(start + count);
            line.push_back(L'"');
            const auto child = tc::detail::run_win32_process(shell, std::move(line),
                                                              working_dir.empty() ? nullptr : working_dir.c_str(),
                                                              consume);
            if (child.error)
                return "failed: " + std::system_category().message(child.error);
            const DWORD exit_code = child.exit_code;
#else
            // Redirect the shell itself so diagnostics before the last && are
            // also captured. Never rewrite a command from a module descriptor.
            std::string script = "exec 2>&1\n";
            if (!working_dir.empty())
                script += "cd " + shell_quote(std::filesystem::absolute(working_dir)) + " || exit 1\n";
            script += command;
            FILE* pipe = popen(script.c_str(), "r");
            if (!pipe)
                return std::string("failed to start: ") + std::strerror(errno);

            std::exception_ptr failure;
            int read_error = 0;
            char buffer[4096];
            for (;;) {
                const auto n = ::read(fileno(pipe), buffer, sizeof(buffer));
                if (n == 0)
                    break;
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    read_error = errno;
                    break;
                }
                // A failed listener must not leave the child blocked on a full
                // pipe or release the module lock while it is still writing.
                if (!failure) {
                    try {
                        consume({buffer, static_cast<size_t>(n)});
                    } catch (...) {
                        failure = std::current_exception();
                    }
                }
            }
            const int result = pclose(pipe);
            if (failure)
                std::rethrow_exception(failure);
            if (read_error)
                return std::string("output read failed: ") + std::strerror(read_error);
            if (result == -1)
                return std::string("wait failed: ") + std::strerror(errno);
            if (WIFSIGNALED(result))
                return "terminated by signal " + std::to_string(WTERMSIG(result));
            if (!WIFEXITED(result))
                return "terminated without an exit code";
            const int exit_code = WEXITSTATUS(result);
#endif
            if (exit_code != 0)
                return "failed with exit code " + std::to_string(exit_code);
            return {};
        }

        bool run_shell_command_capture(const std::string& command,
                                       const std::filesystem::path& working_dir,
                                       std::string& output,
                                       std::string& error,
                                       const std::string& module_id = {},
                                       const BuildOutputCallback& on_line = {}) {
            output.clear();
            error.clear();
            size_t line_start = 0;
            auto emit = [&](size_t end) {
                if (end > line_start && output[end - 1] == '\r')
                    --end;
                if (end > line_start)
                    on_line(module_id, sanitize_external_text(output.substr(line_start, end - line_start)));
            };
            try {
                error = run_shell_process(command, working_dir, [&](std::string_view bytes) {
                    const auto previous = output.size();
                    output.append(bytes);
                    if (!on_line)
                        return;
                    // A read can end inside a multi-byte character or contain many lines.
                    for (auto end = output.find('\n', previous); end != std::string::npos;
                         end = output.find('\n', line_start)) {
                        emit(end);
                        line_start = end + 1;
                    }
                });
                if (on_line && line_start < output.size())
                    emit(output.size());
                output = sanitize_external_text(output);
            } catch (...) {
                tc::Log::error("CppModuleBackend: failed to process command output for '%s'", module_id.c_str());
                throw;
            }
            if (!error.empty()) {
                error.insert(0, module_id.empty() ? "Command " : "Build command ");
                return false;
            }
            return true;
        }

        std::string relocation_diagnostics_for_linux(const std::filesystem::path& artifact_path) {
#ifdef _WIN32
            (void)artifact_path;
            return {};
#else
            std::string output;
            std::string error;
            const std::string command = "ldd -r " + shell_quote(artifact_path) + " 2>&1 | c++filt";
            if (!run_shell_command_capture(command, artifact_path.parent_path(), output, error)) {
                if (output.empty()) {
                    return "ldd -r diagnostics unavailable: " + error + "\n";
                }
            }

            std::istringstream lines(output);
            std::ostringstream filtered;
            std::string line;
            while (std::getline(lines, line)) {
                if (line.find("undefined symbol:") != std::string::npos ||
                    line.find("symbol lookup error:") != std::string::npos ||
                    line.find("not found") != std::string::npos) {
                    filtered << line << '\n';
                }
            }

            std::string result = filtered.str();
            if (result.empty() && !output.empty()) {
                result = output;
            }
            return result;
#endif
        }

        bool validate_native_artifact(ModuleRecord& record,
                                      const ModuleEnvironment& environment,
                                      const std::filesystem::path& artifact_path) {
            const std::filesystem::path validator = native_validator_path(environment, artifact_path);
            if (validator.empty()) {
                return true;
            }

            if (!std::filesystem::exists(validator)) {
                record.error_message = "Native module validator not found: " + validator.string();
                return false;
            }

            std::string output;
            std::string error;
            std::string command = shell_quote(validator) + " " + shell_quote(artifact_path) + " " +
                                  shell_quote(std::filesystem::path(record.spec.id));
#ifdef __linux__
            // The validator is a separate process. Unlike the engine, it has not
            // already loaded the SDK libraries on which a project module depends.
            command = "LD_LIBRARY_PATH=" + shell_quote(std::filesystem::absolute(environment.sdk_prefix) / "lib") +
                      "${LD_LIBRARY_PATH:+:\"$LD_LIBRARY_PATH\"} " + command;
#endif
            if (run_shell_command_capture(command, artifact_path.parent_path(), output, error)) {
                return true;
            }

            std::ostringstream message;
            message << "Native artifact validation failed for " << artifact_path.string();
            if (!output.empty()) {
                message << ": " << output;
            } else if (!error.empty()) {
                message << ": " << error;
            }
            record.error_message = message.str();

            const std::string relocation_diagnostics = relocation_diagnostics_for_linux(artifact_path);
            if (!relocation_diagnostics.empty()) {
                record.diagnostics += "\n[Native artifact relocation diagnostics]\n";
                record.diagnostics += relocation_diagnostics;
            }
            return false;
        }

        void* load_shared_library(const std::filesystem::path& path,
                                  const std::filesystem::path& artifact_dir,
                                  const std::filesystem::path& sdk_bin_dir,
                                  std::string& error) {
#ifdef _WIN32
            std::filesystem::path load_path = std::filesystem::absolute(path);
            load_path.make_preferred();
            std::vector<DLL_DIRECTORY_COOKIE> dependency_cookies;
            for (const auto& directory : {artifact_dir, sdk_bin_dir}) {
                if (directory.empty()) {
                    continue;
                }
                std::filesystem::path dependency_path = std::filesystem::absolute(directory);
                dependency_path.make_preferred();
                DLL_DIRECTORY_COOKIE cookie = AddDllDirectory(dependency_path.c_str());
                if (cookie == nullptr) {
                    const DWORD error_code = GetLastError();
                    for (DLL_DIRECTORY_COOKIE added_cookie : dependency_cookies) {
                        RemoveDllDirectory(added_cookie);
                    }
                    std::ostringstream ss;
                    ss << "AddDllDirectory failed for " << dependency_path.string() << " with error code "
                       << error_code;
                    error = ss.str();
                    return nullptr;
                }
                dependency_cookies.push_back(cookie);
            }
            HMODULE handle = LoadLibraryExW(load_path.c_str(),
                                            nullptr,
                                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                                LOAD_LIBRARY_SEARCH_USER_DIRS);
            const DWORD load_error_code = handle == nullptr ? GetLastError() : ERROR_SUCCESS;
            for (DLL_DIRECTORY_COOKIE cookie : dependency_cookies) {
                RemoveDllDirectory(cookie);
            }
            if (handle == nullptr) {
                std::ostringstream ss;
                ss << "LoadLibraryEx failed for " << load_path.string() << " with error code " << load_error_code;
                error = ss.str();
                return nullptr;
            }
            return reinterpret_cast<void*>(handle);
#else
            (void)artifact_dir;
            (void)sdk_bin_dir;
            void* handle = dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
            if (handle == nullptr) {
                error = dlerror();
                return nullptr;
            }
            return handle;
#endif
        }

        void unload_shared_library(void* handle) {
            if (handle == nullptr) {
                return;
            }

#ifdef _WIN32
            FreeLibrary(reinterpret_cast<HMODULE>(handle));
#else
            dlclose(handle);
#endif
        }

        void* resolve_symbol(void* handle, const char* name) {
            if (handle == nullptr) {
                return nullptr;
            }

#ifdef _WIN32
            return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#else
            return dlsym(handle, name);
#endif
        }

    } // namespace

    void CppModuleBackend::validate_artifact_sdk(const std::filesystem::path& sdk_prefix,
                                                 const std::filesystem::path& artifact) {
        ModuleEnvironment environment;
        environment.sdk_prefix = sdk_prefix;
        require_module_sdk(environment, artifact, true);
    }

    CppModuleBackend::~CppModuleBackend() noexcept {
        if (_shadow_session_dir.empty()) {
            return;
        }

        std::error_code ec;
        const bool removed = std::filesystem::remove(_shadow_session_dir, ec);
        if (ec) {
            tc::Log::error("CppModuleBackend: failed to remove native shadow session directory '%s': %s",
                           _shadow_session_dir.string().c_str(),
                           ec.message().c_str());
            return;
        }
        const bool still_exists = std::filesystem::exists(_shadow_session_dir, ec);
        if (ec) {
            tc::Log::error("CppModuleBackend: failed to inspect native shadow session directory '%s': %s",
                           _shadow_session_dir.string().c_str(),
                           ec.message().c_str());
            return;
        }
        if (!removed && still_exists) {
            tc::Log::error("CppModuleBackend: native shadow session directory is not empty at destruction: '%s'",
                           _shadow_session_dir.string().c_str());
            return;
        }

        std::filesystem::remove(_shadow_base_dir, ec);
    }

    bool CppModuleBackend::ensure_shadow_session(const ModuleEnvironment& environment, std::string& error) {
        std::lock_guard<std::mutex> lock(_shadow_mutex);
        if (!_shadow_session_dir.empty()) {
            return true;
        }

        std::error_code ec;
        _shadow_base_dir = environment.native_shadow_root.empty()
                               ? std::filesystem::temp_directory_path(ec) / "termin-modules-shadow"
                               : environment.native_shadow_root;
        if (ec) {
            error = "Failed to resolve native shadow root: " + ec.message();
            return false;
        }

        std::filesystem::create_directories(_shadow_base_dir, ec);
        if (ec) {
            error = "Failed to create native shadow root '" + _shadow_base_dir.string() + "': " + ec.message();
            return false;
        }
        prune_abandoned_shadow_sessions(_shadow_base_dir);

        static std::atomic<uint64_t> session_counter{0};
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        for (size_t attempt = 0; attempt < 100; ++attempt) {
            const uint64_t sequence = session_counter.fetch_add(1, std::memory_order_relaxed);
            const std::string name =
                "session-" + std::to_string(process_id()) + "-" + std::to_string(now) + "-" + std::to_string(sequence);
            const std::filesystem::path candidate = _shadow_base_dir / name;
            if (std::filesystem::create_directory(candidate, ec)) {
                _shadow_session_dir = candidate;
                return true;
            }
            if (ec) {
                error = "Failed to create native shadow session '" + candidate.string() + "': " + ec.message();
                return false;
            }
        }

        error = "Failed to allocate a collision-free native shadow session under '" + _shadow_base_dir.string() + "'";
        return false;
    }

    std::filesystem::path CppModuleBackend::next_shadow_path(const std::filesystem::path& artifact_path,
                                                             const ModuleEnvironment& environment,
                                                             std::string& error) {
        if (!ensure_shadow_session(environment, error)) {
            return {};
        }

        const uint64_t sequence = _shadow_counter.fetch_add(1, std::memory_order_relaxed);
        const std::filesystem::path load_dir = _shadow_session_dir / ("load-" + std::to_string(sequence));
        std::error_code ec;
        if (!std::filesystem::create_directory(load_dir, ec)) {
            error = "Failed to create native shadow load directory '" + load_dir.string() +
                    "': " + (ec ? ec.message() : "path already exists");
            return {};
        }
        return load_dir / artifact_path.filename();
    }

    bool CppModuleBackend::stage_runtime_files(ModuleRecord& record,
                                               const CppModuleConfig& config,
                                               const std::filesystem::path& load_dir) {
        const auto directory = config.artifact_path.parent_path();
        auto files = config.runtime_files;
        std::error_code ec;
#ifndef _WIN32
        if (files.empty()) {
            // Existing modules may rely on adjacent shared libraries discovered during load.
            std::filesystem::directory_iterator it(directory, ec);
            if (ec) {
                record.error_message = "Failed to enumerate native module dependency directory '" +
                                       directory.string() + "': " + ec.message();
                return false;
            }
            for (const auto& entry : it) {
                if (entry.path() != config.artifact_path && is_dynamic_library_file(entry.path()) &&
                    entry.is_regular_file(ec)) {
                    files.push_back(entry.path().filename().string());
                }
            }
        }
#endif
        for (const auto& file : files) {
#ifdef _WIN32
            // AddDllDirectory resolves adjacent DLLs in place. A DLL retained by a Python
            // extension must not keep this module's private shadow directory alive.
            if (is_dynamic_library_file(file))
                continue;
#endif
            const auto source = directory / file;
            std::filesystem::copy_file(source, load_dir / file, std::filesystem::copy_options::none, ec);
            if (ec) {
                record.error_message = "Failed to stage native module file '" + source.string() + "': " + ec.message();
                return false;
            }
        }
        return true;
    }

    bool CppModuleBackend::remove_shadow_artifacts(ModuleRecord& record, const std::filesystem::path& path) {
        if (path.empty()) {
            return true;
        }

        std::error_code ec;
        const std::filesystem::path load_dir = path.parent_path();
        std::filesystem::remove_all(load_dir, ec);
        if (!ec) {
            return true;
        }

        const std::string cleanup_error =
            "Failed to remove native shadow load directory '" + load_dir.string() + "': " + ec.message();
        tc::Log::error("CppModuleBackend: %s", cleanup_error.c_str());
        if (record.error_message.empty()) {
            record.error_message = cleanup_error;
        } else {
            record.error_message += "; " + cleanup_error;
        }
        return false;
    }

    NativeModuleSymbols::NativeModuleSymbols(const std::shared_ptr<CppModuleHandle>& handle)
        : _handle(handle), _module_id(handle->module_id) {}

    NativeModuleCall::NativeModuleCall(std::shared_ptr<CppModuleHandle> handle, uintptr_t address)
        : _handle(std::move(handle)), _address(address) {}

    NativeModuleCall::~NativeModuleCall() { release(); }

    void NativeModuleCall::release() {
        if (!_handle) return;
        auto handle = std::move(_handle);
        std::lock_guard<std::mutex> lock(handle->symbols_mutex);
        --handle->active_symbol_calls;
        _address = 0;
    }

    bool NativeModuleSymbols::valid() const {
        const auto handle = _handle.lock();
        if (!handle) return false;
        std::lock_guard<std::mutex> lock(handle->symbols_mutex);
        return handle->symbols_available && handle->native_handle;
    }

    uintptr_t NativeModuleSymbols::resolve(const std::string& name) const {
        const auto call = acquire(name);
        return call->address();
    }

    std::shared_ptr<NativeModuleCall> NativeModuleSymbols::acquire(const std::string& name) const {
        const auto handle = _handle.lock();
        std::unique_lock<std::mutex> lock;
        if (handle) lock = std::unique_lock<std::mutex>(handle->symbols_mutex);
        if (!handle || !handle->symbols_available || !handle->native_handle) {
            const std::string error = "Native module binding has been unloaded: " + _module_id;
            tc::Log::error("NativeModuleSymbols: %s", error.c_str());
            throw std::runtime_error(error);
        }
        void* symbol = resolve_symbol(handle->native_handle, name.c_str());
        if (!symbol) {
            const std::string error = "Native symbol not found: " + _module_id + ":" + name;
            tc::Log::error("NativeModuleSymbols: %s", error.c_str());
            throw std::runtime_error(error);
        }
        auto call = std::make_shared<NativeModuleCall>(handle, reinterpret_cast<uintptr_t>(symbol));
        ++handle->active_symbol_calls;
        return call;
    }

    bool CppModuleBackend::needs_rebuild(const ModuleRecord& record, const ModuleEnvironment& environment) {
        const auto config = std::dynamic_pointer_cast<CppModuleConfig>(record.spec.config);
        if (!config)
            return false;
        if (config->artifact_path.empty())
            return true;
        try {
            if (!outputs_present(*config))
                return true;
            if (!config->build_command.empty() && std::filesystem::exists(pending_build(record)))
                return true;
            if (!config->additional_outputs.empty() && config->build_command.empty())
                return false; // Prebuilt set, no build invocation to timestamp.
            const auto stamp = build_stamp(record, *config);
            if (!config->additional_outputs.empty() && !std::filesystem::is_regular_file(stamp))
                return true;
            const auto build_time = config->additional_outputs.empty() ? single_output_time(*config, stamp)
                                                                       : std::filesystem::last_write_time(stamp);
            if (!environment.sdk_prefix.empty() && !config->build_command.empty()) {
                const auto match = match_sdk(environment, config->artifact_path);
                if (match == SdkMatch::Stale)
                    return true;
                if (match == SdkMatch::Unchecked) {
                    const auto version = environment.sdk_prefix / "include" / "tcbase" / "tc_version.h";
                    if (std::filesystem::exists(version) && std::filesystem::last_write_time(version) > build_time)
                        return true;
                }
            }
            if (record.inputs_changed_at && *record.inputs_changed_at >= build_time)
                return true;
            const std::filesystem::path module_dir = record.spec.descriptor_path.parent_path();
            if (!std::filesystem::exists(module_dir))
                return true;
            if (std::filesystem::last_write_time(record.spec.descriptor_path) > build_time) {
                return true;
            }
            for (const std::filesystem::path& input : config->rebuild_inputs) {
                if (path_is_newer_than(input, *config, build_time)) {
                    return true;
                }
            }

            for (auto it = std::filesystem::recursive_directory_iterator(module_dir);
                 it != std::filesystem::recursive_directory_iterator();
                 ++it) {
                const auto& entry = *it;

                if (entry.is_directory()) {
                    std::string dirname = entry.path().filename().string();
                    if (dirname == "build" || dirname == "__pycache__" || (!dirname.empty() && dirname[0] == '.')) {
                        it.disable_recursion_pending();
                        continue;
                    }
                    continue;
                }

                if (!entry.is_regular_file())
                    continue;

                if (is_default_cpp_rebuild_input(entry.path()) && entry.last_write_time() > build_time &&
                    !is_generated_output(*config, entry.path())) {
                    return true;
                }
            }
        } catch (const std::exception& e) {
            tc::Log::warn(e, "CppModuleBackend::needs_rebuild: filesystem iteration failed, assuming rebuild needed");
            return true;
        } catch (...) {
            tc::Log::warn(
                "CppModuleBackend::needs_rebuild: unknown error during filesystem iteration, assuming rebuild needed");
            return true;
        }

        return false;
    }

    bool CppModuleBackend::needs_reload(const ModuleRecord& record, const ModuleEnvironment& environment) {
        (void)environment;
        // A failed replacement must remain pending on the next Play attempt.
        // Intentionally unloaded and undiscovered generations are not changes.
        if (record.state == ModuleState::Failed || record.state == ModuleState::CleanupFailed)
            return true;
        if (record.state != ModuleState::Loaded)
            return false;
        const auto config = std::dynamic_pointer_cast<CppModuleConfig>(record.spec.config);
        const auto handle = std::dynamic_pointer_cast<CppModuleHandle>(record.handle);
        if (!config || !handle || !handle->symbols_available)
            return true;
        if (config->artifact_path != handle->artifact_path)
            return true;
        try {
            // The immutable shadow is the exact loaded-version snapshot. Compare
            // bytes instead of mtimes: external tools can preserve size and time.
            return !same_artifact_contents(config->artifact_path, handle->loaded_path);
        } catch (const std::exception& e) {
            tc::Log::warn(e, "CppModuleBackend::needs_reload: cannot compare artifact for '%s', reload required",
                          record.spec.id.c_str());
            return true;
        }
    }

    void CppModuleBackend::set_output_callback(BuildOutputCallback callback) {
        _output_callback = std::move(callback);
    }

    static ModuleCleanResult clean_locked(CppModuleBackend& backend, ModuleRecord& record,
                                          const ModuleEnvironment& environment, const CppModuleConfig& config) {
        record.diagnostics.clear();
        record.error_message.clear();
        if (!invalidate_build_stamp(record, build_stamp(record, config)))
            return ModuleCleanResult::Failed;

        std::string output;
        std::string error;
        if (!backend.run_build_command(record.spec.id,
                                       config.clean_command,
                                       record.spec.descriptor_path.parent_path(),
                                       environment,
                                       output,
                                       error)) {
            record.diagnostics = output;
            record.error_message = error;
            return ModuleCleanResult::Failed;
        }
        record.diagnostics = output;
        return ModuleCleanResult::Succeeded;
    }

    static bool build_locked(CppModuleBackend& backend, ModuleRecord& record,
                             const ModuleEnvironment& environment, const CppModuleConfig& config) {
        record.diagnostics.clear();
        record.error_message.clear();

        if (config.build_command.empty()) {
            return config.additional_outputs.empty() || outputs_present(config, &record);
        }

        try {
            if (std::filesystem::is_regular_file(config.artifact_path) &&
                match_sdk(environment, config.artifact_path) == SdkMatch::Stale) {
                // An incremental build can retain objects compiled against
                // newer-dated copies of the old SDK headers.
                if (config.clean_command.empty()) {
                    record.error_message = "Native module SDK header mismatch for " + record.spec.id +
                                           ". Clean the old build or provide build.clean_command.";
                    return false;
                }
                tc::Log::info("SDK headers changed, rebuilding C++ module '%s' from scratch", record.spec.id.c_str());
                if (clean_locked(backend, record, environment, config) != ModuleCleanResult::Succeeded)
                    return false;
            }
        } catch (const std::exception& e) {
            record.error_message = e.what();
            return false;
        }

        const auto stamp = build_stamp(record, config);
        if (!invalidate_build_stamp(record, stamp))
            return false;
        // A failed command can leave a newly dated but incomplete single output.
        // Keep the marker until all checks and stamp publication have succeeded.
        const auto pending = pending_build(record);
        if (!std::ofstream(pending)) {
            record.error_message = "Cannot mark incomplete build: " + pending.string();
            return false;
        }
        std::string output;
        std::string error;
        const auto input_revision = record.input_revision;
        const auto started = std::filesystem::file_time_type::clock::now();
        if (!backend.run_build_command(record.spec.id,
                                       config.build_command,
                                       record.spec.descriptor_path.parent_path(),
                                       environment,
                                       output,
                                       error)) {
            record.diagnostics = output;
            record.error_message = error;
            return false;
        }
        record.diagnostics = output;
        if (!outputs_present(config, &record) || !check_module_sdk(record, environment, config.artifact_path))
            return false;
        if (!stamp.empty() && !publish_build_stamp(record, config, stamp, started))
            return false;
        if (!invalidate_build_stamp(record, pending))
            return false;
        if (record.input_revision == input_revision)
            record.inputs_changed_at.reset();
        return true;
    }

    bool CppModuleBackend::build(ModuleRecord& record, const ModuleEnvironment& environment) {
        const auto config = std::dynamic_pointer_cast<CppModuleConfig>(record.spec.config);
        if (!config) {
            record.error_message = "Invalid C++ module config";
            return false;
        }
        ModuleBuildLock lock;
        return lock.acquire(record, *config) && build_locked(*this, record, environment, *config);
    }

    bool CppModuleBackend::load(ModuleRecord& record, const ModuleEnvironment& environment) {
        record.error_message.clear();
        const auto config = std::dynamic_pointer_cast<CppModuleConfig>(record.spec.config);
        if (!config) {
            record.error_message = "Invalid C++ module config";
            return false;
        }
        ModuleBuildLock lock;
        if (!lock.acquire(record, *config))
            return false;
        if (needs_rebuild(record, environment) && !build_locked(*this, record, environment, *config))
            return false;

        if (!outputs_present(*config, &record)) {
            return false;
        }

        for (const auto& filename : config->runtime_files) {
            const auto source = config->artifact_path.parent_path() / filename;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(source, ec)) {
                record.error_message = "Missing runtime file for module '" + record.spec.id + "': " + source.string();
                return false;
            }
        }

        if (!check_module_sdk(record, environment, config->artifact_path) ||
            !validate_native_artifact(record, environment, config->artifact_path)) {
            return false;
        }

        // Copy the artifact into this backend's private session directory to avoid
        // loader caching without polluting the project build tree.
        std::string shadow_error;
        const std::filesystem::path load_path = next_shadow_path(config->artifact_path, environment, shadow_error);
        if (load_path.empty()) {
            record.error_message = shadow_error;
            return false;
        }
        try {
            std::filesystem::copy_file(config->artifact_path, load_path, std::filesystem::copy_options::none);
        } catch (const std::exception& e) {
            record.error_message = "Failed to copy artifact for loading: ";
            record.error_message += e.what();
            remove_shadow_artifacts(record, load_path);
            return false;
        }
        // An external build may have replaced the artifact since validation.
        if (!check_module_sdk(record, environment, load_path) ||
            !stage_runtime_files(record, *config, load_path.parent_path())) {
            remove_shadow_artifacts(record, load_path);
            return false;
        }

        std::string error;
        const std::filesystem::path sdk_bin_dir =
            environment.sdk_prefix.empty() ? std::filesystem::path{} : environment.sdk_prefix / "bin";
        void* native_handle = load_shared_library(load_path, config->artifact_path.parent_path(), sdk_bin_dir, error);
        if (native_handle == nullptr) {
            record.error_message = "Failed to load shared library: " + error;
            remove_shadow_artifacts(record, load_path);
            return false;
        }

        const auto* descriptor = reinterpret_cast<const termin_native_module_descriptor_v1_data*>(
            resolve_symbol(native_handle, TERMIN_NATIVE_MODULE_DESCRIPTOR_SYMBOL));
        const NativeModuleValidationResult descriptor_validation =
            validate_native_module_descriptor_v1(descriptor, record.spec.id);
        if (!descriptor_validation.compatible) {
            record.error_message = descriptor_validation.error;
            unload_shared_library(native_handle);
            remove_shadow_artifacts(record, load_path);
            return false;
        }

        auto handle = std::make_shared<CppModuleHandle>();
        handle->artifact_path = config->artifact_path;
        handle->loaded_path = load_path;
        handle->native_handle = native_handle;
        handle->module_id = record.spec.id;
        handle->host_api = make_native_module_host_v1(handle->module_id.c_str(), handle.get());
        handle->host_api.log = native_module_host_log;
        handle->descriptor = descriptor;

        bool init_scope_started = false;
        auto end_init_scope = [&]() {
            if (init_scope_started && environment.after_cpp_module_init) {
                environment.after_cpp_module_init(record);
            }
            init_scope_started = false;
        };
        char error_buffer[2048] = {};
        termin_native_module_error init_error{sizeof(termin_native_module_error), error_buffer, sizeof(error_buffer)};
        int32_t init_status = -1;
        try {
            if (environment.before_cpp_module_init) {
                init_scope_started = true;
                environment.before_cpp_module_init(record);
            }
            init_status = descriptor->init(&handle->host_api, &init_error);
            end_init_scope();
        } catch (const std::exception& e) {
            end_init_scope();
            record.error_message = std::string("native module init crossed C ABI with exception: ") + e.what();
        } catch (...) {
            end_init_scope();
            record.error_message = "native module init crossed C ABI with unknown exception";
        }
        if (init_status != 0 || !record.error_message.empty()) {
            if (record.error_message.empty()) {
                record.error_message = native_module_error_message(init_status, "native module init", error_buffer);
            }
            char shutdown_buffer[2048] = {};
            termin_native_module_error shutdown_error{
                sizeof(termin_native_module_error), shutdown_buffer, sizeof(shutdown_buffer)};
            try {
                const int32_t shutdown_status = descriptor->shutdown(&handle->host_api, &shutdown_error);
                handle->shutdown_called = shutdown_status == 0;
                if (!handle->shutdown_called) {
                    record.diagnostics += "\n" + native_module_error_message(shutdown_status,
                                                                             "cleanup after failed native module init",
                                                                             shutdown_buffer);
                }
            } catch (...) {
                record.diagnostics += "\ncleanup after failed native module init threw across C ABI";
            }
            bool contributions_clean = true;
            std::string contribution_cleanup_error;
            if (environment.on_cpp_module_load_failure) {
                contributions_clean =
                    environment.on_cpp_module_load_failure(record, record.error_message, contribution_cleanup_error);
            }
            if (!contributions_clean) {
                if (contribution_cleanup_error.empty()) {
                    contribution_cleanup_error = "owner contribution cleanup failed after native module init failure";
                }
                record.error_message += "; " + contribution_cleanup_error;
            }
            if (!handle->shutdown_called || !contributions_clean) {
                record.handle = handle;
                return false;
            }
            unload_shared_library(native_handle);
            handle->native_handle = nullptr;
            handle->descriptor = nullptr;
            remove_shadow_artifacts(record, load_path);
            return false;
        }

        handle->symbols_available = true;
        record.handle = handle;
        return true;
    }

    bool CppModuleBackend::unload(ModuleRecord& record, const ModuleEnvironment& environment) {
        if (!begin_unload(record, environment)) {
            return false;
        }
        return finish_unload(record, environment);
    }

    bool CppModuleBackend::begin_unload(ModuleRecord& record, const ModuleEnvironment& environment) {
        (void)environment;

        auto handle = std::dynamic_pointer_cast<CppModuleHandle>(record.handle);
        if (!handle) {
            return true;
        }
        {
            std::lock_guard<std::mutex> lock(handle->symbols_mutex);
            if (handle->active_symbol_calls != 0) {
                record.error_message = "Native module still has active bound calls: " + record.spec.id;
                tc::Log::error("CppModuleBackend: %s", record.error_message.c_str());
                return false;
            }
            handle->symbols_available = false;
        }
        if (handle->shutdown_called) {
            return true;
        }

        if (!handle->descriptor || !handle->descriptor->shutdown) {
            record.error_message = "native module handle lost its ABI descriptor before shutdown";
            return false;
        }
        char error_buffer[2048] = {};
        termin_native_module_error shutdown_error{
            sizeof(termin_native_module_error), error_buffer, sizeof(error_buffer)};
        int32_t status = -1;
        try {
            status = handle->descriptor->shutdown(&handle->host_api, &shutdown_error);
        } catch (const std::exception& e) {
            record.error_message = std::string("native module shutdown crossed C ABI with exception: ") + e.what();
            return false;
        } catch (...) {
            record.error_message = "native module shutdown crossed C ABI with unknown exception";
            return false;
        }
        if (status != 0) {
            record.error_message = native_module_error_message(status, "native module shutdown", error_buffer);
            return false;
        }
        handle->shutdown_called = true;
        return true;
    }

    bool CppModuleBackend::finish_unload(ModuleRecord& record, const ModuleEnvironment& environment) {
        (void)environment;

        auto handle = std::dynamic_pointer_cast<CppModuleHandle>(record.handle);
        if (!handle) {
            return true;
        }

        void* native_handle;
        {
            std::lock_guard<std::mutex> lock(handle->symbols_mutex);
            native_handle = handle->native_handle;
            handle->native_handle = nullptr;
            handle->descriptor = nullptr;
        }
        unload_shared_library(native_handle);
        return remove_shadow_artifacts(record, handle->loaded_path);
    }

    ModuleCleanResult CppModuleBackend::clean(ModuleRecord& record, const ModuleEnvironment& environment) {
        const auto config = std::dynamic_pointer_cast<CppModuleConfig>(record.spec.config);
        if (!config) {
            record.error_message = "Invalid C++ module config";
            return ModuleCleanResult::Failed;
        }

        if (config->clean_command.empty()) {
            return ModuleCleanResult::NotSupported;
        }

        ModuleBuildLock lock;
        if (!lock.acquire(record, *config))
            return ModuleCleanResult::Failed;
        return clean_locked(*this, record, environment, *config);
    }

    bool CppModuleBackend::run_build_command(const std::string& module_id,
                                             const std::string& command,
                                             const std::filesystem::path& working_dir,
                                             const ModuleEnvironment& environment,
                                             std::string& output,
                                             std::string& error) const {
        const std::filesystem::path prefix_path =
            !environment.cmake_prefix_path.empty() ? environment.cmake_prefix_path : environment.sdk_prefix;
        std::string full_command;
        if (!prefix_path.empty()) {
#ifdef _WIN32
            const auto path = prefix_path.u8string();
            full_command = "set \"CMAKE_PREFIX_PATH=" + std::string(path.begin(), path.end()) + "\" && ";
#else
            full_command = "export CMAKE_PREFIX_PATH=" + shell_quote(prefix_path) + "\n";
#endif
        }
        full_command += command;
        return run_shell_command_capture(full_command, working_dir, output, error, module_id, _output_callback);
    }

} // namespace termin_modules
