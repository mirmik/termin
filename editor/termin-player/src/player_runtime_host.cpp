#define PY_SSIZE_T_CLEAN
#include "termin/player/player_runtime_host.hpp"

#include <Python.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <tcbase/tc_log.h>
#include <tcbase/trent/json.h>

#include <termin/bootstrap/bootstrap.hpp>
#include <termin/engine/engine_core.hpp>
#include <termin/input/window_input_bridge.hpp>
#include <termin/modules/term_modules_integration.hpp>
#include <termin/platform/offscreen_render_surface.hpp>
#include <termin/platform/sdl_backend_window.hpp>
#include <termin/profiler_remote/desktop_target.hpp>
#include <termin/python_host/python_host.hpp>
#include <termin/render/rendering_manager.hpp>
#include <termin/render/tc_display_handle.hpp>
#include <termin/runtime/runtime_package.hpp>
#include <termin/scene/scene_manager.hpp>
#include <termin/scene/tc_scene_render_ext.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/graphics_host.hpp>

#include <termin_modules/module_cpp_backend.hpp>
#include <termin_modules/module_python_backend.hpp>

#include <core/tc_scene.h>
#include <render/tc_render_target.h>
#include <render/tc_viewport.h>
#include <render/tc_viewport_input_manager.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <linux/limits.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace termin::player {

    PlayerRuntimeHost::Impl* g_active_host = nullptr;
    std::mutex g_active_host_mutex;

    namespace {

        std::atomic<int> g_requested_shutdown_signal{0};

        class PythonGilScope {
        public:
            PythonGilScope()
                : state_(PyGILState_Ensure()) {}

            ~PythonGilScope() {
                PyGILState_Release(state_);
            }

            PythonGilScope(const PythonGilScope&) = delete;
            PythonGilScope& operator=(const PythonGilScope&) = delete;

        private:
            PyGILState_STATE state_;
        };

        const char* native_build_type() {
#ifdef NDEBUG
            return "Release";
#else
            return "Debug";
#endif
        }

        int exit_code_for_signal(int signum) {
            return 128 + signum;
        }

#ifdef _WIN32
        BOOL WINAPI player_console_ctrl_handler(DWORD ctrl_type) {
            switch (ctrl_type) {
            case CTRL_C_EVENT:
            case CTRL_BREAK_EVENT:
            case CTRL_CLOSE_EVENT:
            case CTRL_SHUTDOWN_EVENT:
                g_requested_shutdown_signal.store(SIGINT);
                return TRUE;
            default:
                return FALSE;
            }
        }
#else
        void player_signal_handler(int signum) {
            g_requested_shutdown_signal.store(signum);
        }
#endif

        void install_player_signal_handlers() {
#ifdef _WIN32
            SetConsoleCtrlHandler(player_console_ctrl_handler, TRUE);
#else
            std::signal(SIGINT, player_signal_handler);
            std::signal(SIGTERM, player_signal_handler);
#endif
        }

        fs::path get_executable_dir() {
#ifdef _WIN32
            char path[MAX_PATH];
            GetModuleFileNameA(NULL, path, MAX_PATH);
            return fs::path(path).parent_path();
#else
            char path[PATH_MAX];
            ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
            if (len != -1) {
                path[len] = '\0';
                return fs::path(path).parent_path();
            }
            return fs::current_path();
#endif
        }

        std::string env_path_separator() {
#ifdef _WIN32
            return ";";
#else
            return ":";
#endif
        }

        void set_env_value(const char* name, const std::string& value) {
#ifdef _WIN32
            _putenv_s(name, value.c_str());
#else
            setenv(name, value.c_str(), 1);
#endif
        }

        void set_env_if_missing(const char* name, const fs::path& value) {
            if (std::getenv(name) != nullptr) {
                return;
            }
            set_env_value(name, value.string());
        }

        void prepend_env_path(const char* name, const fs::path& value) {
            if (value.empty()) {
                return;
            }
            std::string next = value.string();
            const char* current = std::getenv(name);
            if (current != nullptr && current[0] != '\0') {
                next += env_path_separator();
                next += current;
            }
            set_env_value(name, next);
        }

        void configure_bundle_runtime_paths(const fs::path& bundle_root, const fs::path& exe_dir) {
            prepend_env_path("PATH", exe_dir);
            prepend_env_path("PATH", bundle_root);
            prepend_env_path("PATH", bundle_root / "bin");
            prepend_env_path("PATH", bundle_root / "lib");
        }

        fs::path resolve_bundle_root(const fs::path& exe_dir) {
            std::error_code ec;
            if (fs::exists(exe_dir / "app.json", ec)) {
                return exe_dir;
            }

            fs::path parent = exe_dir.parent_path();
            if (!parent.empty() && fs::exists(parent / "app.json", ec)) {
                return parent;
            }

            return parent.empty() ? exe_dir : parent;
        }

        std::string read_text_file(const fs::path& path) {
            std::ifstream in(path, std::ios::binary);
            if (!in) {
                throw std::runtime_error("failed to open file: " + path.string());
            }
            std::ostringstream out;
            out << in.rdbuf();
            if (!in.good() && !in.eof()) {
                throw std::runtime_error("failed to read file: " + path.string());
            }
            return out.str();
        }

        const nos::trent* dict_get(const nos::trent& t, const char* key) {
            if (!t.is_dict()) {
                return nullptr;
            }
            return t._get(key);
        }

        std::string string_field(const nos::trent& t, const char* key, const std::string& def = "") {
            const nos::trent* value = dict_get(t, key);
            if (!value || !value->is_string()) {
                return def;
            }
            return value->as_string();
        }

        bool bool_field(const nos::trent& t, const char* key, bool def = false) {
            const nos::trent* value = dict_get(t, key);
            if (!value || !value->is_bool()) {
                return def;
            }
            return value->as_bool();
        }

        std::optional<termin::runtime::RuntimePackageWorldControllerSelection>
        required_world_controller_selection(const nos::trent& owner, const std::string& context) {
            const nos::trent* value = dict_get(owner, "world_controller");
            if (!value) {
                throw std::runtime_error(context + " must be explicitly defined as null or {module, type}");
            }
            if (value->is_nil()) {
                return std::nullopt;
            }
            if (!value->is_dict()) {
                throw std::runtime_error(context + " must be null or an object");
            }
            if (value->as_dict().size() != 2 || !dict_get(*value, "module") || !dict_get(*value, "type")) {
                throw std::runtime_error(context + " requires exactly module and type");
            }
            const std::string module = string_field(*value, "module");
            const std::string type = string_field(*value, "type");
            const auto trimmed_nonempty = [](const std::string& text) {
                return !text.empty() &&
                       !std::isspace(static_cast<unsigned char>(text.front())) &&
                       !std::isspace(static_cast<unsigned char>(text.back()));
            };
            if (!trimmed_nonempty(module) || !trimmed_nonempty(type)) {
                throw std::runtime_error(context + " module and type must be non-empty trimmed strings");
            }
            return termin::runtime::RuntimePackageWorldControllerSelection{module, type};
        }

        bool vector_contains(const std::vector<std::string>& values, const std::string& value);
        std::string canonical_backend_name(const std::string& value);

        std::vector<std::string>
        required_backend_list(const nos::trent& owner, const char* field, const std::string& context) {
            const nos::trent* values = dict_get(owner, field);
            if (!values || !values->is_list() || values->as_list().empty()) {
                throw std::runtime_error(context + " must be a non-empty list");
            }
            std::vector<std::string> result;
            size_t index = 0;
            for (const nos::trent& item : values->as_list()) {
                if (!item.is_string() || item.as_string().empty()) {
                    throw std::runtime_error(context + "[" + std::to_string(index) + "] must be a non-empty string");
                }
                const std::string backend = canonical_backend_name(item.as_string());
                const tgfx::BackendType type = tgfx::backend_from_name(backend);
                if (type == tgfx::BackendType::Null) {
                    throw std::runtime_error(context + " contains unsupported backend '" + item.as_string() + "'");
                }
                if (vector_contains(result, backend)) {
                    throw std::runtime_error(context + " contains duplicate backend '" + backend + "'");
                }
                result.push_back(backend);
                ++index;
            }
            return result;
        }

        struct RuntimePackageManifestContract {
            std::vector<std::string> runtime_backends;
            std::optional<termin::runtime::RuntimePackageWorldControllerSelection> world_controller;
        };

        RuntimePackageManifestContract load_runtime_package_manifest_contract(
            const fs::path& manifest_path) {
            if (!fs::is_regular_file(manifest_path)) {
                throw std::runtime_error("package manifest not found: " + manifest_path.string());
            }

            const nos::trent root = nos::json::parse(read_text_file(manifest_path));
            if (!root.is_dict()) {
                throw std::runtime_error("package manifest root is not an object: " + manifest_path.string());
            }
            const nos::trent* version = dict_get(root, "version");
            if (!version || !version->is_numer() ||
                version->as_numer() !=
                    static_cast<double>(termin::runtime::RUNTIME_PACKAGE_SCHEMA_VERSION)) {
                throw std::runtime_error(
                    "package manifest requires schema version " +
                    std::to_string(termin::runtime::RUNTIME_PACKAGE_SCHEMA_VERSION));
            }
            const nos::trent* requirements = dict_get(root, "target_requirements");
            if (!requirements || !requirements->is_dict()) {
                throw std::runtime_error("package manifest target_requirements must be an object");
            }
            return RuntimePackageManifestContract{
                required_backend_list(
                    *requirements,
                    "backends",
                    "package manifest target_requirements.backends"),
                required_world_controller_selection(
                    root,
                    "package manifest world_controller"),
            };
        }

        bool vector_contains(const std::vector<std::string>& values, const std::string& value) {
            return std::find(values.begin(), values.end(), value) != values.end();
        }

        std::string join_strings(const std::vector<std::string>& values, const char* separator) {
            std::ostringstream stream;
            for (size_t index = 0; index < values.size(); ++index) {
                if (index != 0) {
                    stream << separator;
                }
                stream << values[index];
            }
            return stream.str();
        }

        std::string lowercase(std::string value) {
            for (char& ch : value) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return value;
        }

        std::string canonical_backend_name(const std::string& value) {
            const std::string lowered = lowercase(value);
            tgfx::BackendType backend = tgfx::backend_from_name(lowered);
            if (backend != tgfx::BackendType::Null || lowered == "null") {
                return tgfx::backend_name(backend);
            }
            return lowered;
        }

        fs::path relative_to_root(const fs::path& root, const std::string& value) {
            fs::path path(value);
            if (path.is_absolute()) {
                return path;
            }
            return root / path;
        }

        fs::path find_python_stdlib(const fs::path& bundle_root) {
#ifdef _WIN32
            fs::path lib_dir = bundle_root / "python" / "Lib";
            if (fs::exists(lib_dir / "os.py")) {
                return lib_dir;
            }
            return {};
#else
            fs::path lib_dir = bundle_root / "lib";
            if (!fs::exists(lib_dir)) {
                return {};
            }
            for (const auto& entry : fs::directory_iterator(lib_dir)) {
                if (!entry.is_directory()) {
                    continue;
                }
                const std::string name = entry.path().filename().string();
                if (name.rfind("python3.", 0) == 0 && fs::exists(entry.path() / "os.py")) {
                    return entry.path();
                }
            }
            return {};
#endif
        }

        std::string python_string_literal(const fs::path& path) {
            std::string src = path.string();
            std::string out = "'";
            for (char ch : src) {
                if (ch == '\\' || ch == '\'') {
                    out.push_back('\\');
                }
                out.push_back(ch);
            }
            out.push_back('\'');
            return out;
        }

        struct CliOptions {
            fs::path app_manifest_override;
            std::string backend;
            int width = 0;
            int height = 0;
            int exit_after_frames = 0;
            std::optional<bool> fullscreen;
            bool mcp_enabled = false;
            nos::trent mcp_options{nos::trent::type::dict};
            std::vector<std::string> python_argv;
        };

        int parse_int_arg(const std::string& arg, const char* name) {
            try {
                size_t consumed = 0;
                int value = std::stoi(arg, &consumed);
                if (consumed != arg.size() || value <= 0) {
                    throw std::invalid_argument("invalid");
                }
                return value;
            } catch (const std::exception&) {
                throw std::runtime_error(std::string("termin_player: ") + name + " requires a positive integer");
            }
        }

        int parse_mcp_port(const std::string& arg) {
            int port = 0;
            const auto parsed = std::from_chars(arg.data(), arg.data() + arg.size(), port);
            if (arg.empty() || arg.front() == '-' || parsed.ec != std::errc{} ||
                parsed.ptr != arg.data() + arg.size() || port > 65535) {
                throw std::runtime_error("termin_player: --mcp-port requires an integer in 0..65535");
            }
            return port;
        }

        bool parse_mcp_option(const std::string& arg, int& index, int argc, char** argv, nos::trent& options) {
            const std::pair<const char*, const char*> flags[] = {
                {"--mcp-host", "host"},
                {"--mcp-port", "port"},
                {"--mcp-token", "token"},
                {"--mcp-session-file", "session_file"},
            };
            for (const auto& [flag, key] : flags) {
                const std::string prefix = std::string(flag) + "=";
                if (arg != flag && arg.rfind(prefix, 0) != 0) {
                    continue;
                }
                std::string value;
                if (arg == flag) {
                    if (index + 1 >= argc || std::string(argv[index + 1]).rfind("--", 0) == 0) {
                        throw std::runtime_error(std::string("termin_player: ") + flag + " requires a value");
                    }
                    value = argv[++index];
                } else {
                    value = arg.substr(prefix.size());
                }
                if (value.empty()) {
                    throw std::runtime_error(std::string("termin_player: ") + flag + " requires a value");
                }
                if (std::strcmp(key, "port") == 0) {
                    options[key] = parse_mcp_port(value);
                } else {
                    options[key] = std::move(value);
                }
                return true;
            }
            return false;
        }

        CliOptions parse_cli(int argc, char** argv, const fs::path& default_bundle_root) {
            CliOptions options;
            options.python_argv.emplace_back("termin.player");

            for (int i = 1; i < argc; ++i) {
                std::string arg = argv[i];
                if (arg == "--backend") {
                    if (i + 1 >= argc) {
                        throw std::runtime_error("termin_player: --backend requires a value");
                    }
                    options.backend = argv[++i];
                    continue;
                }
                const std::string backend_prefix = "--backend=";
                if (arg.rfind(backend_prefix, 0) == 0) {
                    options.backend = arg.substr(backend_prefix.size());
                    continue;
                }
                if (arg == "--width" || arg == "-W") {
                    if (i + 1 >= argc) {
                        throw std::runtime_error("termin_player: --width requires a value");
                    }
                    options.width = parse_int_arg(argv[++i], "--width");
                    continue;
                }
                if (arg == "--height" || arg == "-H") {
                    if (i + 1 >= argc) {
                        throw std::runtime_error("termin_player: --height requires a value");
                    }
                    options.height = parse_int_arg(argv[++i], "--height");
                    continue;
                }
                if (arg == "--windowed") {
                    options.fullscreen = false;
                    continue;
                }
                if (arg == "--fullscreen") {
                    options.fullscreen = true;
                    continue;
                }
                if (arg == "--mcp") {
                    options.mcp_enabled = true;
                    continue;
                }
                if (parse_mcp_option(arg, i, argc, argv, options.mcp_options)) {
                    continue;
                }
                if (arg == "--exit-after-frames") {
                    if (i + 1 >= argc) {
                        throw std::runtime_error("termin_player: --exit-after-frames requires a value");
                    }
                    options.exit_after_frames = parse_int_arg(argv[++i], "--exit-after-frames");
                    continue;
                }
                const std::string exit_after_frames_prefix = "--exit-after-frames=";
                if (arg.rfind(exit_after_frames_prefix, 0) == 0) {
                    options.exit_after_frames =
                        parse_int_arg(arg.substr(exit_after_frames_prefix.size()), "--exit-after-frames");
                    continue;
                }
                if (arg == "--bundle" || arg == "--app") {
                    if (i + 1 >= argc) {
                        throw std::runtime_error("termin_player: " + arg + " requires a value");
                    }
                    options.app_manifest_override = argv[++i];
                    continue;
                }
                const std::string bundle_prefix = "--bundle=";
                if (arg.rfind(bundle_prefix, 0) == 0) {
                    options.app_manifest_override = arg.substr(bundle_prefix.size());
                    continue;
                }
                const std::string app_prefix = "--app=";
                if (arg.rfind(app_prefix, 0) == 0) {
                    options.app_manifest_override = arg.substr(app_prefix.size());
                    continue;
                }
                options.python_argv.push_back(std::move(arg));
            }

            if (options.app_manifest_override.empty()) {
                options.app_manifest_override = default_bundle_root / "app.json";
            }
            options.python_argv.push_back("--bundle");
            options.python_argv.push_back(options.app_manifest_override.string());
            return options;
        }

        void apply_smoke_env(CliOptions& options) {
            if (options.exit_after_frames > 0) {
                return;
            }
            const char* value = std::getenv("TERMIN_PLAYER_EXIT_AFTER_FRAMES");
            if (value == nullptr || value[0] == '\0') {
                return;
            }
            options.exit_after_frames = parse_int_arg(value, "TERMIN_PLAYER_EXIT_AFTER_FRAMES");
        }

        struct PlayerWindowSettings {
            int width = 1280;
            int height = 720;
            bool fullscreen = true;
            bool vsync = true;
        };

        int positive_window_int_field(const nos::trent& t, const char* key, int def, const char* context) {
            const nos::trent* value = dict_get(t, key);
            if (!value) {
                return def;
            }
            if (!value->is_numer()) {
                tc_log_warn("termin_player: %s.%s must be a positive integer, using %d", context, key, def);
                return def;
            }
            const double numeric = value->as_numer_default(def);
            const int64_t parsed = value->as_integer_default(def);
            if (static_cast<double>(parsed) != numeric || parsed <= 0 || parsed > INT32_MAX) {
                tc_log_warn("termin_player: %s.%s must be a positive integer, using %d", context, key, def);
                return def;
            }
            return static_cast<int>(parsed);
        }

        bool window_bool_field(const nos::trent& t, const char* key, bool def, const char* context) {
            const nos::trent* value = dict_get(t, key);
            if (!value) {
                return def;
            }
            if (!value->is_bool()) {
                tc_log_warn("termin_player: %s.%s must be a boolean, using %s", context, key, def ? "true" : "false");
                return def;
            }
            return value->as_bool();
        }

        PlayerWindowSettings player_window_settings_from_manifest(const nos::trent& root) {
            PlayerWindowSettings settings;
            const nos::trent* runtime = dict_get(root, "runtime");
            if (!runtime) {
                return settings;
            }
            if (!runtime->is_dict()) {
                tc_log_warn(
                    "termin_player: app manifest runtime field must be an object; using default window settings");
                return settings;
            }
            const nos::trent* window = dict_get(*runtime, "window");
            if (!window) {
                return settings;
            }
            if (!window->is_dict()) {
                tc_log_warn("termin_player: app manifest runtime.window field must be an object; using default window "
                            "settings");
                return settings;
            }

            settings.width = positive_window_int_field(*window, "width", settings.width, "runtime.window");
            settings.height = positive_window_int_field(*window, "height", settings.height, "runtime.window");
            settings.fullscreen = window_bool_field(*window, "fullscreen", settings.fullscreen, "runtime.window");
            settings.vsync = window_bool_field(*window, "vsync", settings.vsync, "runtime.window");
            return settings;
        }

        struct AppManifest {
            fs::path bundle_root;
            fs::path app_manifest_path;
            fs::path package_root;
            fs::path package_manifest_path;
            fs::path project_modules_root;
            fs::path project_python_root;
            fs::path module_manifest_path;
            std::vector<std::string> runtime_backends;
            std::string project_name = "Termin Player";
            std::string mcp_options_json = "{}";
            PlayerWindowSettings window;
            std::optional<termin::runtime::RuntimePackageWorldControllerSelection> world_controller;
            bool modules_enabled = false;
        };

        AppManifest load_app_manifest(const fs::path& app_manifest_path) {
            if (!fs::is_regular_file(app_manifest_path)) {
                throw std::runtime_error("app manifest not found: " + app_manifest_path.string());
            }

            AppManifest manifest;
            manifest.app_manifest_path = fs::absolute(app_manifest_path).lexically_normal();
            manifest.bundle_root = manifest.app_manifest_path.parent_path();

            const nos::trent root = nos::json::parse(read_text_file(manifest.app_manifest_path));
            if (!root.is_dict()) {
                throw std::runtime_error("app manifest root must be an object: " + manifest.app_manifest_path.string());
            }
            const nos::trent* version = dict_get(root, "version");
            if (!version || !version->is_numer() || version->as_numer() != 2.0) {
                throw std::runtime_error("app manifest requires schema version 2");
            }
            if (string_field(root, "format") != "termin.desktop_bundle") {
                throw std::runtime_error("app manifest format must be 'termin.desktop_bundle'");
            }

            manifest.project_name = string_field(root, "project_name", "Termin Player");
            manifest.window = player_window_settings_from_manifest(root);

            const nos::trent* package = dict_get(root, "package");
            if (!package || !package->is_dict()) {
                throw std::runtime_error("app manifest field 'package' must be an object");
            }
            manifest.package_root = relative_to_root(manifest.bundle_root, string_field(*package, "root", "package"));
            manifest.package_manifest_path =
                relative_to_root(manifest.bundle_root, string_field(*package, "manifest", "package/manifest.json"));
            const nos::trent* runtime = dict_get(root, "runtime");
            if (!runtime || !runtime->is_dict()) {
                throw std::runtime_error("app manifest field 'runtime' must be an object");
            }
            manifest.runtime_backends = required_backend_list(*runtime, "backends", "app manifest runtime.backends");
            manifest.world_controller = required_world_controller_selection(
                *runtime, "app manifest runtime.world_controller");
            const nos::trent* mcp = dict_get(*runtime, "mcp");
            if (mcp != nullptr) {
                if (!mcp->is_dict()) {
                    tc_log_warn("termin_player: app manifest runtime.mcp must be an object; "
                                "using environment/CLI MCP configuration only");
                } else {
                    manifest.mcp_options_json = nos::json::dump(*mcp);
                }
            }
            const RuntimePackageManifestContract package_contract =
                load_runtime_package_manifest_contract(manifest.package_manifest_path);
            if (manifest.runtime_backends != package_contract.runtime_backends) {
                throw std::runtime_error("app manifest runtime.backends does not match package manifest "
                                         "target_requirements.backends");
            }
            if (manifest.world_controller != package_contract.world_controller) {
                throw std::runtime_error(
                    "app manifest runtime.world_controller does not match package manifest world_controller");
            }
            const nos::trent* modules = runtime && runtime->is_dict() ? dict_get(*runtime, "modules") : nullptr;
            if (modules && modules->is_dict()) {
                manifest.modules_enabled = bool_field(*modules, "enabled", false);
                manifest.project_modules_root =
                    relative_to_root(manifest.bundle_root, string_field(*modules, "root", "package/modules"));
                manifest.project_python_root = manifest.project_modules_root / "python";
                manifest.module_manifest_path = relative_to_root(
                    manifest.bundle_root, string_field(*modules, "manifest", "package/modules/modules.json"));
            }
            return manifest;
        }

        PyObject* native_request_quit(PyObject*, PyObject* args);
        PyObject* native_should_quit(PyObject*, PyObject*);
        PyObject* native_exit_code(PyObject*, PyObject*);
        PyObject* native_engine_capsule(PyObject*, PyObject*);
        PyObject* native_scene_handle(PyObject*, PyObject*);
        PyObject* native_display_handle(PyObject*, PyObject*);
        PyObject* native_viewport_handle(PyObject*, PyObject*);
        PyObject* native_window_framebuffer_size(PyObject*, PyObject*);
        PyObject* native_window_should_close(PyObject*, PyObject*);
        PyObject* native_set_window_should_close(PyObject*, PyObject* args);
        PyObject* native_project_path(PyObject*, PyObject*);
        PyObject* native_scene_name(PyObject*, PyObject*);

        PyMethodDef native_methods[] = {
            {"request_quit", native_request_quit, METH_VARARGS, "Request player shutdown."},
            {"should_quit", native_should_quit, METH_NOARGS, "Return whether shutdown was requested."},
            {"exit_code", native_exit_code, METH_NOARGS, "Return requested player exit code."},
            {"engine_capsule", native_engine_capsule, METH_NOARGS, "Return the borrowed EngineCore capsule."},
            {"scene_handle", native_scene_handle, METH_NOARGS, "Return the live scene generation handle."},
            {"display_handle", native_display_handle, METH_NOARGS, "Return the live display generation handle."},
            {"viewport_handle", native_viewport_handle, METH_NOARGS, "Return the primary viewport generation handle."},
            {"window_framebuffer_size",
             native_window_framebuffer_size,
             METH_NOARGS,
             "Return the live window framebuffer size."},
            {"window_should_close", native_window_should_close, METH_NOARGS, "Return the live window close flag."},
            {"set_window_should_close",
             native_set_window_should_close,
             METH_VARARGS,
             "Set the live window close flag."},
            {"project_path", native_project_path, METH_NOARGS, "Return the packaged player bundle path."},
            {"scene_name", native_scene_name, METH_NOARGS, "Return the active packaged scene identity."},
            {nullptr, nullptr, 0, nullptr},
        };

#if PY_VERSION_HEX >= 0x030D0000
        PyModuleDef_Slot native_slots[] = {
            {Py_mod_multiple_interpreters, Py_MOD_MULTIPLE_INTERPRETERS_NOT_SUPPORTED},
            {Py_mod_gil, Py_MOD_GIL_NOT_USED},
            {0, nullptr},
        };
#endif

        PyModuleDef native_module = {
            PyModuleDef_HEAD_INIT,
            "_termin_player_native",
            "Native bridge for packaged termin_player.",
            0,
            native_methods,
#if PY_VERSION_HEX >= 0x030D0000
            native_slots,
#else
            nullptr,
#endif
            nullptr,
            nullptr,
            nullptr,
        };

        PyObject* init_native_module() {
            return PyModuleDef_Init(&native_module);
        }

        void ensure_native_module_registered() {
            static bool registered = false;
            if (registered) {
                return;
            }
            if (PyImport_AppendInittab("_termin_player_native", init_native_module) != 0) {
                throw std::runtime_error("failed to register builtin module _termin_player_native");
            }
            registered = true;
        }

        void bootstrap_python_player_runtime() {
            PyObject* module = PyImport_ImportModule("termin.bootstrap");
            if (module == nullptr) {
                PyErr_Print();
                throw std::runtime_error("failed to import termin.bootstrap");
            }

            PyObject* bootstrap_player = PyObject_GetAttrString(module, "bootstrap_player");
            if (bootstrap_player == nullptr || !PyCallable_Check(bootstrap_player)) {
                PyErr_Print();
                Py_XDECREF(bootstrap_player);
                Py_DECREF(module);
                throw std::runtime_error("termin.bootstrap.bootstrap_player is unavailable");
            }

            PyObject* result = PyObject_CallNoArgs(bootstrap_player);
            Py_DECREF(bootstrap_player);
            Py_DECREF(module);
            if (result == nullptr) {
                PyErr_Print();
                throw std::runtime_error("termin.bootstrap.bootstrap_player failed");
            }
            Py_DECREF(result);
        }

        std::string module_event_name(termin_modules::ModuleEventKind kind) {
            switch (kind) {
            case termin_modules::ModuleEventKind::Discovered:
                return "discovered";
            case termin_modules::ModuleEventKind::Loading:
                return "loading";
            case termin_modules::ModuleEventKind::Loaded:
                return "loaded";
            case termin_modules::ModuleEventKind::Unloading:
                return "unloading";
            case termin_modules::ModuleEventKind::Unloaded:
                return "unloaded";
            case termin_modules::ModuleEventKind::Reloading:
                return "reloading";
            case termin_modules::ModuleEventKind::Failed:
                return "failed";
            case termin_modules::ModuleEventKind::CleanupFailed:
                return "cleanup-failed";
            }
            return "unknown";
        }

    } // namespace

    struct PlayerRuntimeHost::Impl {
        CliOptions cli;
        AppManifest manifest;
        fs::path exe_dir;
        fs::path bundle_root;
        fs::path python_stdlib;
        bool python_initialized = false;
        std::atomic<bool> quit_requested{false};
        std::atomic<int> exit_code{0};

        std::unique_ptr<EngineCore> engine;
        std::shared_ptr<profiler_remote::RemoteProfilerTarget> remote_profiler;
        EngineFrameCompletionConnection remote_profiler_connection;
        std::unique_ptr<WindowedGraphicsSession> graphics_session;
        BackendWindowPtr window;
        std::optional<TcDisplay> display;
        termin::runtime::RuntimePackageLoadResult package;
        TcSceneRef scene;
        std::string scene_name;
        WorldContext world_context;
        std::vector<SceneKey> registered_scene_keys;
        std::vector<tc_viewport_handle> viewports;
        std::vector<tc_viewport_input_manager*> viewport_input_managers;
        std::vector<std::string> backend_attempts;

        termin_modules::ModuleRuntime modules_runtime;
        TermModulesIntegration modules_integration;
        bool modules_configured = false;
        bool module_live_scene_sync_enabled = false;
        bool modules_loaded = false;
        bool runtime_bootstrapped = false;
        PyObject* automation_session = nullptr;

        int run(int argc, char** argv) {
            try {
                exe_dir = get_executable_dir();
                bundle_root = resolve_bundle_root(exe_dir);
                if (argc == 2 && std::strcmp(argv[1], "--termin-python-layout-smoke") == 0) {
                    return run_python_layout_smoke(argv[0]);
                }
                cli = parse_cli(argc, argv, bundle_root);
                apply_smoke_env(cli);
                manifest = load_app_manifest(cli.app_manifest_override);
                bundle_root = manifest.bundle_root;

                configure_backend_attempts();

                set_env_if_missing("TERMIN_SDK", bundle_root);
                configure_bundle_runtime_paths(bundle_root, exe_dir);
                g_requested_shutdown_signal.store(0);

                python_stdlib = find_python_stdlib(bundle_root);
                if (python_stdlib.empty()) {
                    throw std::runtime_error("bundled Python stdlib was not found under " + bundle_root.string());
                }

                initialize_python();
                install_player_signal_handlers();
                bootstrap_python_player_runtime();
                runtime_bootstrapped = true;

                engine = std::make_unique<EngineCore>();
                remote_profiler =
                    profiler_remote::start_desktop_target_from_environment("termin_player", native_build_type());
                if (remote_profiler) {
                    remote_profiler_connection = engine->attach_frame_completion_callback(
                        [target = remote_profiler]() { target->pump_frame_thread(); });
                }
                load_project_modules();
                begin_runtime_session();
                load_package();
                register_scenes();
                enable_module_live_scene_sync();
                initialize_window_and_rendering();
                activate_initial_scene();
                activate_native_bridge();
                start_automation_session();
                run_loop();
                shutdown();
                return exit_code.load();
            } catch (const std::exception& ex) {
                tc_log_error("termin_player: %s", ex.what());
                std::cerr << "termin_player: " << ex.what() << "\n";
                shutdown();
                return 1;
            }
        }

        int run_python_layout_smoke(const char* executable) {
            set_env_if_missing("TERMIN_SDK", bundle_root);
            configure_bundle_runtime_paths(bundle_root, exe_dir);
            python_stdlib = find_python_stdlib(bundle_root);
            if (python_stdlib.empty()) {
                throw std::runtime_error("bundled Python stdlib was not found under " + bundle_root.string());
            }
            cli.python_argv = {executable};
            const char* smoke_code = R"(
import json
import sys
import sysconfig
import _termin_player_native
print(json.dumps({
    "module": _termin_player_native.__name__,
    "soabi": sysconfig.get_config_var("SOABI"),
    "free_threaded": bool(sysconfig.get_config_var("Py_GIL_DISABLED")),
    "gil_enabled": sys._is_gil_enabled(),
}))
)";
            for (int cycle = 0; cycle < 2; ++cycle) {
                initialize_python();
                const int script_result = PyRun_SimpleString(smoke_code);
                if (script_result != 0) {
                    PyErr_Print();
                    tc_log_error("termin_player: Python layout smoke script failed on cycle %d", cycle);
                }
                const int finalize_result = termin::python_host::finalize();
                python_initialized = false;
                if (finalize_result != 0) {
                    tc_log_error("termin_player: Python finalization failed on smoke cycle %d", cycle);
                }
                if (script_result != 0 || finalize_result != 0) {
                    return 1;
                }
            }
            return 0;
        }

        void request_quit(int requested_exit_code) {
            if (requested_exit_code != 0) {
                int clean_exit = 0;
                (void)exit_code.compare_exchange_strong(clean_exit, requested_exit_code);
            }
            quit_requested.store(true);
            if (engine) {
                engine->stop();
            }
        }

        void configure_backend_attempts() {
            std::string explicit_backend;
            const char* override_source = nullptr;
            if (!cli.backend.empty()) {
                explicit_backend = canonical_backend_name(cli.backend);
                override_source = "--backend";
            } else {
                const char* environment_backend = std::getenv("TERMIN_BACKEND");
                if (environment_backend != nullptr && environment_backend[0] != '\0') {
                    explicit_backend = canonical_backend_name(environment_backend);
                    override_source = "TERMIN_BACKEND";
                }
            }

            if (override_source != nullptr) {
                if (!vector_contains(manifest.runtime_backends, explicit_backend)) {
                    throw std::runtime_error(std::string(override_source) + " selects backend '" + explicit_backend +
                                             "', which is not packaged; available backends: " +
                                             join_strings(manifest.runtime_backends, ", "));
                }
                backend_attempts = {explicit_backend};
                set_env_value("TERMIN_BACKEND", explicit_backend);
                tc_log_info("termin_player: explicit %s override selects packaged backend '%s' without fallback",
                            override_source,
                            explicit_backend.c_str());
                return;
            }

            backend_attempts = manifest.runtime_backends;
            set_env_value("TERMIN_BACKEND", backend_attempts.front());
            tc_log_info("termin_player: packaged backend initialization order: %s",
                        join_strings(backend_attempts, ", ").c_str());
        }

        bool consume_shutdown_signal() {
            int signum = g_requested_shutdown_signal.exchange(0);
            if (signum == 0) {
                return false;
            }
            tc_log_info("termin_player: shutdown requested by signal %d", signum);
            request_quit(exit_code_for_signal(signum));
            return true;
        }

        void initialize_python() {
            ensure_native_module_registered();

            termin::python_host::Config config;
            config.host_name = "termin_player";
            config.argv = cli.python_argv;
            config.isolated = true;
            config.use_environment = false;
            config.home =
#ifdef _WIN32
                python_stdlib.parent_path();
#else
                bundle_root;
#endif
            const termin::python_host::InitResult initialized = termin::python_host::initialize(config);
            if (!initialized.ok) {
                throw std::runtime_error(initialized.error);
            }
            python_initialized = true;

            fs::path site_packages = python_stdlib / "site-packages";
            fs::path project_python = manifest.project_python_root;
            std::string code = "import sys\n"
                               "site_packages = " +
                               python_string_literal(site_packages) +
                               "\n"
                               "project_python = " +
                               python_string_literal(project_python) +
                               "\n"
                               "for p in (site_packages, project_python):\n"
                               "    if p and p not in sys.path:\n"
                               "        sys.path.insert(0, p)\n";

            if (PyRun_SimpleString(code.c_str()) != 0) {
                PyErr_Print();
                throw std::runtime_error("failed to configure Python sys.path");
            }
        }

        void activate_native_bridge() {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host != nullptr && g_active_host != this) {
                throw std::runtime_error("another native player host is already active");
            }
            g_active_host = this;
        }

        void start_automation_session() {
            if (!python_initialized) {
                return;
            }

            const std::string cli_options_json = nos::json::dump(cli.mcp_options);
            PyGILState_STATE gil = PyGILState_Ensure();
            PyObject* module = PyImport_ImportModule("termin.player.native_runtime");
            PyObject* bridge = PyImport_ImportModule("_termin_player_native");
            PyObject* factory =
                module == nullptr ? nullptr : PyObject_GetAttrString(module, "create_native_player_session");
            PyObject* explicit_mcp = PyBool_FromLong(cli.mcp_enabled ? 1 : 0);
            PyObject* options_json = PyUnicode_FromString(manifest.mcp_options_json.c_str());
            PyObject* cli_options = PyUnicode_FromString(cli_options_json.c_str());
            if (module != nullptr && bridge != nullptr && factory != nullptr && explicit_mcp != nullptr &&
                options_json != nullptr && cli_options != nullptr) {
                automation_session =
                    PyObject_CallFunctionObjArgs(factory, bridge, explicit_mcp, options_json, cli_options, nullptr);
            }
            Py_XDECREF(cli_options);
            Py_XDECREF(options_json);
            Py_XDECREF(explicit_mcp);
            Py_XDECREF(factory);
            Py_XDECREF(bridge);
            Py_XDECREF(module);
            if (automation_session == nullptr) {
                PyErr_Print();
                PyGILState_Release(gil);
                throw std::runtime_error("failed to create native player automation session");
            }
            PyGILState_Release(gil);
        }

        void process_automation_pending() {
            if (!python_initialized || automation_session == nullptr) {
                return;
            }
            PyGILState_STATE gil = PyGILState_Ensure();
            PyObject* result = PyObject_CallMethod(automation_session, "process_pending", nullptr);
            if (result == nullptr) {
                PyErr_Print();
                tc_log_error("termin_player: failed to process pending MCP work");
            } else {
                Py_DECREF(result);
            }
            PyGILState_Release(gil);
        }

        void stop_automation_session() {
            if (!python_initialized || automation_session == nullptr) {
                return;
            }
            PyGILState_STATE gil = PyGILState_Ensure();
            PyObject* result = PyObject_CallMethod(automation_session, "close", nullptr);
            if (result == nullptr) {
                PyErr_Print();
                tc_log_error("termin_player: failed to stop native player automation session");
            } else {
                Py_DECREF(result);
            }
            Py_DECREF(automation_session);
            automation_session = nullptr;
            PyGILState_Release(gil);
        }

        void load_package() {
            tgfx::set_builtin_shader_root(nullptr);
            termin::runtime::RuntimePackageLoader loader;
            termin::runtime::RuntimePackageLoadOptions options;
            options.scene_extensions = termin::default_scene_extension_ids();
            package = loader.load(manifest.package_root.string(), options);
            if (!package.ok) {
                throw std::runtime_error("failed to load runtime package: " + package.message);
            }
            if (package.world_controller != manifest.world_controller) {
                throw std::runtime_error(
                    "app manifest runtime.world_controller does not match package manifest world_controller");
            }
            tgfx::set_builtin_shader_root(package.shader_runtime.builtin_shader_root.c_str());
            engine->rendering_manager.render_engine()->configure_shader_artifacts(
                package.shader_runtime.artifact_root,
                package.shader_runtime.cache_root,
                package.shader_runtime.compiler_path,
                package.shader_runtime.dev_compile_enabled);
            scene = package.scene;
            if (!scene.valid()) {
                throw std::runtime_error("runtime package returned invalid scene");
            }
            scene_name = package.entry_scene_identity;
        }

        termin_modules::ModuleEnvironment make_module_environment(bool sync_live_scenes) const {
            termin_modules::ModuleEnvironment environment;
            environment.sdk_prefix = bundle_root;
            environment.cmake_prefix_path = bundle_root;
            environment.lib_dir = bundle_root / "lib";
            environment.project_root = manifest.project_modules_root;
            environment.project_venv_path = fs::path();
            environment.python_executable = "";
            environment.use_project_venv = false;
            environment.allow_python_package_install = false;
            environment.sync_live_scenes = sync_live_scenes;
            return environment;
        }

        void configure_modules_runtime(bool sync_live_scenes) {
            if (modules_configured && module_live_scene_sync_enabled == sync_live_scenes) {
                return;
            }

            termin_modules::ModuleEnvironment environment = make_module_environment(sync_live_scenes);
            modules_integration.set_environment(environment);
            modules_runtime.set_environment(environment);
            modules_integration.configure_runtime(modules_runtime);

            if (!modules_configured) {
                modules_runtime.register_backend(std::make_shared<termin_modules::CppModuleBackend>());
                modules_runtime.register_backend(std::make_shared<termin_modules::PythonModuleBackend>());
                modules_runtime.set_event_callback([](const termin_modules::ModuleEvent& event) {
                    if (event.kind == termin_modules::ModuleEventKind::Failed ||
                        event.kind == termin_modules::ModuleEventKind::CleanupFailed) {
                        tc_log_error("termin_player: module %s %s: %s",
                                     event.module_id.c_str(),
                                     module_event_name(event.kind).c_str(),
                                     event.message.c_str());
                        return;
                    }
                    tc_log_info(
                        "termin_player: module %s %s", event.module_id.c_str(), module_event_name(event.kind).c_str());
                });
                modules_runtime.set_build_output_callback([](const std::string& module_id, const std::string& line) {
                    tc_log_info("termin_player: [%s] %s", module_id.c_str(), line.c_str());
                });
            }

            modules_configured = true;
            module_live_scene_sync_enabled = sync_live_scenes;
        }

        void load_project_modules() {
            if (manifest.world_controller.has_value() && !manifest.modules_enabled) {
                throw std::runtime_error(
                    "selected WorldController '" + manifest.world_controller->type +
                    "' requires packaged owner module '" + manifest.world_controller->module +
                    "', but project modules are disabled");
            }
            if (!manifest.modules_enabled) {
                return;
            }
            if (!fs::is_directory(manifest.project_modules_root)) {
                throw std::runtime_error(
                    "bundled project modules are enabled but their directory is missing: " +
                    manifest.project_modules_root.string());
            }
            if (!fs::is_regular_file(manifest.module_manifest_path)) {
                throw std::runtime_error(
                    "bundled project modules are enabled but their manifest is missing: " +
                    manifest.module_manifest_path.string());
            }

            configure_modules_runtime(false);
            if (!modules_runtime.discover(manifest.project_modules_root)) {
                const std::string detail = modules_runtime.last_error().empty()
                                               ? "module runtime did not provide an error"
                                               : modules_runtime.last_error();
                throw std::runtime_error(
                    "failed to discover bundled project modules under '" +
                    manifest.project_modules_root.string() + "': " + detail);
            }

            if (!modules_runtime.load_all()) {
                const std::string detail = modules_runtime.last_error().empty()
                                               ? "module runtime did not provide an error"
                                               : modules_runtime.last_error();
                throw std::runtime_error(
                    "failed to load bundled project module closure from '" +
                    manifest.project_modules_root.string() + "' (manifest '" +
                    manifest.module_manifest_path.string() + "'): " + detail);
            }
            modules_loaded = true;
        }

        void begin_runtime_session() {
            if (!engine) {
                throw std::runtime_error("cannot begin RuntimeSession without EngineCore");
            }
            if (!manifest.world_controller.has_value()) {
                if (!engine->begin_session()) {
                    throw std::runtime_error(
                        "EngineCore refused to begin a controller-free RuntimeSession");
                }
                return;
            }

            const auto& selection = *manifest.world_controller;
            PythonGilScope gil;
            std::string error;
            WorldControllerInstance controller = WorldControllerInstance::create(
                selection.type.c_str(), selection.module.c_str(), error);
            if (!controller) {
                throw std::runtime_error(
                    "failed to create selected WorldController '" + selection.type +
                    "' from module '" + selection.module + "': " + error);
            }
            const bool started = engine->begin_session(std::move(controller));
            if (!started) {
                throw std::runtime_error(
                    "EngineCore refused to start selected WorldController '" + selection.type +
                    "' from module '" + selection.module + "'");
            }
        }

        void enable_module_live_scene_sync() {
            if (modules_configured) {
                configure_modules_runtime(true);
            }
        }

        void unload_project_modules() {
            if (!modules_configured) {
                return;
            }
            if (!modules_runtime.shutdown()) {
                tc_log_error(
                    "termin_player: project module shutdown failed: %s",
                    modules_runtime.last_error().c_str());
                if (exit_code.load() == 0) {
                    exit_code.store(1);
                }
            }
            modules_loaded = false;
        }

        void register_scenes() {
            SceneManager* manager = &engine->scene_manager;
            std::string classification_error;
            if (!manager->configure_entity_classification(
                    package.layer_names, package.flag_names, &classification_error)) {
                throw std::runtime_error(
                    "failed to configure packaged entity classification: " + classification_error);
            }
            for (const termin::runtime::RuntimePackageScene& packaged_scene : package.scenes) {
                const SceneKey key{packaged_scene.identity, SceneRole::Runtime};
                if (!manager->register_scene(key, packaged_scene.scene.handle())) {
                    throw std::runtime_error(
                        "failed to register packaged scene '" + packaged_scene.identity + "'");
                }
                manager->set_scene_path(key, packaged_scene.scene.source_path());
                manager->set_mode(key, TC_SCENE_MODE_INACTIVE);
                registered_scene_keys.push_back(key);
            }
            for (const termin::runtime::RuntimePackageScene& packaged_scene : package.scenes) {
                if (!engine->bind_runtime_scene(packaged_scene.scene.handle())) {
                    throw std::runtime_error(
                        "failed to bind packaged scene '" + packaged_scene.identity +
                        "' to the active RuntimeSession");
                }
            }
            world_context = WorldContext::require_from_scene(
                scene.handle(), "packaged player entry scene");
        }

        tc_display_handle display_factory(const std::string& requested_name) {
            if (!display || !display->is_valid()) {
                tc_log_error("termin_player: display requested before display initialization");
                return TC_DISPLAY_HANDLE_INVALID;
            }
            display->set_name(requested_name.empty() ? "Main" : requested_name);
            return display->handle();
        }

        void initialize_window_and_rendering() {
            const int window_width = cli.width > 0 ? cli.width : manifest.window.width;
            const int window_height = cli.height > 0 ? cli.height : manifest.window.height;
            const bool fullscreen = cli.fullscreen.value_or(manifest.window.fullscreen);
            const tgfx::PresentationMode presentation_mode =
                manifest.window.vsync ? tgfx::PresentationMode::VSync : tgfx::PresentationMode::Immediate;

            for (const std::string& backend : backend_attempts) {
                if (!tgfx::backend_is_compiled(tgfx::backend_from_name(backend))) {
                    tc_log_error("termin_player: packaged backend '%s' is not compiled into this player",
                                 backend.c_str());
                    continue;
                }
                set_env_value("TERMIN_BACKEND", backend);
                tc_log_info("termin_player: initializing packaged backend '%s'", backend.c_str());
                try {
                    std::unique_ptr<WindowedGraphicsSession> candidate_session = create_native_windowed_graphics();
                    BackendWindowPtr candidate_window = candidate_session->create_window(WindowConfig{
                        manifest.project_name,
                        window_width,
                        window_height,
                        presentation_mode,
                    });
                    graphics_session = std::move(candidate_session);
                    window = std::move(candidate_window);
                    tc_log_info("termin_player: initialized packaged backend '%s'", backend.c_str());
                    break;
                } catch (const std::exception& error) {
                    tc_log_error(
                        "termin_player: backend '%s' initialization failed: %s", backend.c_str(), error.what());
                }
            }
            if (!graphics_session || !window) {
                throw std::runtime_error(
                    "failed to initialize any requested packaged backend with presentation mode '" +
                    std::string(manifest.window.vsync ? "vsync" : "immediate") + "'");
            }
            engine->rendering_manager.render_engine()->set_graphics_host(graphics_session->graphics());
            if (fullscreen) {
                window->set_fullscreen(true);
            }

            auto [width, height] = window->framebuffer_size();
            if (width <= 0 || height <= 0) {
                width = window_width;
                height = window_height;
            }
            tc_display_handle handle =
                create_offscreen_display(&graphics_session->graphics().device(), width, height, "Main");
            if (!tc_display_handle_valid(handle)) {
                throw std::runtime_error("failed to create offscreen display");
            }
            display.emplace(handle);

            RenderingManager& manager = engine->rendering_manager;
            manager.set_display_factory([this](const std::string& name) { return display_factory(name); });
            manager.set_pipeline_factory(nullptr);
        }

        const termin::runtime::RuntimePackageScene* find_packaged_scene(
            tc_scene_handle handle) const noexcept {
            for (const termin::runtime::RuntimePackageScene& packaged_scene : package.scenes) {
                if (tc_scene_handle_eq(packaged_scene.scene.handle(), handle)) {
                    return &packaged_scene;
                }
            }
            return nullptr;
        }

        void activate_initial_scene() {
            if (!world_context || !scene.valid()) {
                throw std::runtime_error(
                    "cannot activate the packaged entry scene without a live WorldContext");
            }
            const tc_scene_handle entry = scene.handle();
            if (!world_context.transition_to(scene_name, SceneResourcePolicy::skip())) {
                throw std::runtime_error(
                    "RuntimeSession refused packaged entry scene '" + scene_name + "'");
            }

            // Initial activation uses the same EngineCore safe point as every
            // later controller/component request. The warm-up frame completes
            // before the automation facade is published, so its live scene and
            // viewport properties are valid from the first external request.
            (void)engine->tick_and_render(0.0);
            const tc_scene_handle primary = world_context.primary_scene();
            if (!tc_scene_handle_eq(primary, entry) ||
                !engine->render_topology.is_attached(entry) ||
                tc_scene_get_mode(entry) != TC_SCENE_MODE_PLAY) {
                throw std::runtime_error(
                    "failed to activate packaged entry scene '" + scene_name +
                    "' through EngineCore RuntimeSession");
            }
            reconcile_active_scene(true);
        }

        void reconcile_active_scene(bool required) {
            const tc_scene_handle primary = world_context.primary_scene();
            if (!tc_scene_handle_valid(primary)) {
                if (required) {
                    throw std::runtime_error(
                        "RuntimeSession has no published primary packaged scene");
                }
                return;
            }
            if (scene.valid() && tc_scene_handle_eq(scene.handle(), primary) &&
                !viewports.empty()) {
                return;
            }

            const termin::runtime::RuntimePackageScene* packaged_scene =
                find_packaged_scene(primary);
            if (packaged_scene == nullptr) {
                throw std::runtime_error(
                    "RuntimeSession published a primary scene outside the packaged scene table");
            }
            if (!engine->render_topology.is_attached(primary)) {
                throw std::runtime_error(
                    "RuntimeSession primary scene '" + packaged_scene->identity +
                    "' has no render attachment");
            }

            std::vector<tc_viewport_handle> next_viewports =
                engine->render_topology.viewports(primary);
            if (next_viewports.empty()) {
                throw std::runtime_error(
                    "RuntimeSession primary scene '" + packaged_scene->identity +
                    "' has no attachable viewport config");
            }
            const std::size_t viewport_count = next_viewports.size();

            clear_input();
            disable_unrenderable_unused_render_targets(
                engine->rendering_manager, next_viewports);
            setup_input(engine->rendering_manager, next_viewports);

            // The raw bridge may be queried by free-threaded Python while the
            // frame thread publishes a completed RuntimeSession transition.
            // Publish scene identity, handle and viewport as one snapshot, but
            // never hold this mutex across lifecycle callbacks or render/input
            // operations: project Python is allowed to call the bridge there.
            {
                std::lock_guard<std::mutex> lock(g_active_host_mutex);
                scene = packaged_scene->scene;
                scene_name = packaged_scene->identity;
                viewports = std::move(next_viewports);
            }
            tc_log_info(
                "termin_player: primary packaged scene is '%s': %zu viewport(s)",
                packaged_scene->identity.c_str(),
                viewport_count);
        }

        void setup_input(
            RenderingManager& manager,
            const std::vector<tc_viewport_handle>& active_scene_viewports) {
            if (!display || !display->is_valid()) {
                tc_log_error("termin_player: cannot set up input without display");
                return;
            }

            tc_input_manager* router = manager.display_input_endpoint(display->handle());
            if (router == nullptr) {
                tc_log_error("termin_player: failed to create display input router");
                return;
            }

            if (window) {
                attach_window_input_display(*window, display->handle());
            }

            int active_viewports = 0;
            for (tc_viewport_handle viewport : active_scene_viewports) {
                if (!tc_viewport_handle_valid(viewport)) {
                    continue;
                }

                const char* raw_mode = tc_viewport_get_input_mode(viewport);
                std::string mode = raw_mode && raw_mode[0] != '\0' ? raw_mode : "simple";
                if (mode == "none" || mode == "editor") {
                    continue;
                }
                const char* viewport_name = tc_viewport_get_name(viewport);
                if (mode != "simple" && mode != "basic") {
                    tc_log_warn("termin_player: unknown viewport input mode '%s' for viewport '%s'",
                                mode.c_str(),
                                viewport_name ? viewport_name : "");
                    continue;
                }

                if (tc_viewport_get_input_manager(viewport) != nullptr) {
                    ++active_viewports;
                    continue;
                }

                tc_viewport_input_manager* input = tc_viewport_input_manager_new(viewport);
                if (input == nullptr) {
                    tc_log_error("termin_player: failed to create input manager for viewport '%s'",
                                 viewport_name ? viewport_name : "");
                    continue;
                }
                viewport_input_managers.push_back(input);
                ++active_viewports;
            }

            tc_log_info("termin_player: input configured for %d viewport(s)", active_viewports);
        }

        void clear_input() {
            if (window) {
                if (display && display->is_valid()) {
                    tc_display_dispatch_focus_lost(display->handle());
                    tc_display_set_input_platform_services(display->handle(), nullptr);
                }
                attach_window_input_display(*window, TC_DISPLAY_HANDLE_INVALID);
            }
            for (tc_viewport_input_manager* input : viewport_input_managers) {
                tc_viewport_input_manager_free(input);
            }
            viewport_input_managers.clear();
        }

        void disable_unrenderable_unused_render_targets(
            RenderingManager& manager,
            const std::vector<tc_viewport_handle>& active_scene_viewports) {
            std::vector<tc_render_target_handle> viewport_targets;
            viewport_targets.reserve(active_scene_viewports.size());
            for (tc_viewport_handle viewport : active_scene_viewports) {
                tc_render_target_handle rt = tc_viewport_get_render_target(viewport);
                if (tc_render_target_handle_valid(rt)) {
                    viewport_targets.push_back(rt);
                }
            }

            for (tc_render_target_handle rt : manager.managed_render_targets()) {
                if (!tc_render_target_handle_valid(rt)) {
                    continue;
                }
                bool used_by_viewport = std::any_of(
                    viewport_targets.begin(), viewport_targets.end(), [rt](tc_render_target_handle candidate) {
                        return tc_render_target_handle_eq(candidate, rt);
                    });
                if (used_by_viewport) {
                    continue;
                }
                if (tc_render_target_get_camera(rt) != nullptr &&
                    tc_pipeline_handle_valid(tc_render_target_get_pipeline(rt))) {
                    continue;
                }
                tc_render_target_set_enabled(rt, false);
                const char* name = tc_render_target_get_name(rt);
                tc_log_warn("termin_player: disabled unused render target '%s' because it has no camera or pipeline",
                            name ? name : "");
            }
        }

        void sync_surface_size() {
            if (!window || !display) {
                return;
            }
            auto [width, height] = window->framebuffer_size();
            if (width <= 0 || height <= 0) {
                return;
            }
            auto [current_width, current_height] = display->get_size();
            if (width == current_width && height == current_height) {
                return;
            }
            if (!display->resize(width, height)) {
                tc_log_error("termin_player: display surface resize failed");
            }
        }

        void run_loop() {
            auto loop_connection = engine->attach_loop_client(EngineLoopClient{
                .poll_events =
                    [this]() {
                        if (consume_shutdown_signal() || quit_requested.load()) {
                            return;
                        }
                        reconcile_active_scene(true);
                        if (window) {
                            window->poll_events();
                        }
                        sync_surface_size();
                        process_automation_pending();
                    },
                .should_continue =
                    [this]() {
                        consume_shutdown_signal();
                        return !quit_requested.load() && window && !window->should_close();
                    },
                .on_shutdown = []() {},
            });
            engine->scene_manager.request_render();

            int presented_frames = 0;
            engine->scene_manager.set_on_after_render([this, &presented_frames]() {
                render_present();
                if (cli.exit_after_frames > 0) {
                    // Test harness hook: let packaged runtime prove that rendering
                    // and shutdown work without relying on an external SIGTERM.
                    ++presented_frames;
                    if (presented_frames >= cli.exit_after_frames) {
                        request_quit(0);
                    }
                }
            });

            tc_log_info("termin_player: starting native C++ runtime host");
            engine->run();
            render_present();
            loop_connection.detach();
        }

        void render_present() {
            if (!window || !display || !display->is_valid()) {
                return;
            }
            window->present(tgfx::TextureHandle{display->color_texture_id()});
        }

        void shutdown() {
            remote_profiler_connection.detach();
            if (remote_profiler) {
                remote_profiler->stop();
                remote_profiler.reset();
            }
            stop_automation_session();
            {
                std::lock_guard<std::mutex> lock(g_active_host_mutex);
                if (g_active_host == this) {
                    g_active_host = nullptr;
                }
            }

            RenderingManager* manager = engine ? &engine->rendering_manager : nullptr;
            if (manager != nullptr) {
                clear_input();
            }

            if (engine && engine->has_runtime_session()) {
                bool clean = false;
                if (python_initialized) {
                    PythonGilScope gil;
                    clean = engine->end_session();
                } else {
                    clean = engine->end_session();
                }
                if (!clean) {
                    tc_log_error("termin_player: RuntimeSession shutdown reported lifecycle failures");
                    if (exit_code.load() == 0) {
                        exit_code.store(1);
                    }
                }
            }
            world_context = WorldContext();

            if (manager != nullptr) {
                manager->set_display_factory(nullptr);
                if (display && display->is_valid()) {
                    manager->remove_display(display->handle());
                }
            }

            if (display && display->is_valid()) {
                display->destroy();
            }
            display.reset();

            if (engine) {
                for (const SceneKey& registered_key : registered_scene_keys) {
                    engine->scene_manager.unregister_scene(registered_key);
                }
            }
            registered_scene_keys.clear();
            scene = TcSceneRef();
            scene_name.clear();
            viewports.clear();
            package.destroy();
            tgfx::set_builtin_shader_root(nullptr);

            if (engine) {
                engine->scene_manager.set_on_after_render(nullptr);
                if (!engine->shutdown()) {
                    tc_log_error("termin_player: EngineCore shutdown reported lifecycle failures");
                    if (exit_code.load() == 0) {
                        exit_code.store(1);
                    }
                }
                engine.reset();
            }

            // Project code remains loaded until its controller, scenes,
            // components and engine-owned render objects are all gone.
            unload_project_modules();

            if (window) {
                window->close();
                window.reset();
            }
            if (graphics_session) {
                graphics_session->close();
                graphics_session.reset();
            }

            if (runtime_bootstrapped) {
                termin::bootstrap::shutdown_runtime();
                runtime_bootstrapped = false;
            }

            // Deliberately do not call Py_FinalizeEx() here. The editor follows the
            // same rule: native destructors and callbacks can still touch Python, and
            // finalization was the old player shutdown crash boundary.
            python_initialized = Py_IsInitialized();
        }
    };

    namespace {

        PyObject* native_request_quit(PyObject*, PyObject* args) {
            int exit_code = 0;
            if (!PyArg_ParseTuple(args, "|i", &exit_code)) {
                return nullptr;
            }
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host != nullptr) {
                g_active_host->request_quit(exit_code);
            }
            Py_RETURN_NONE;
        }

        PyObject* native_should_quit(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr) {
                Py_RETURN_FALSE;
            }
            if (g_active_host->quit_requested.load()) {
                Py_RETURN_TRUE;
            }
            Py_RETURN_FALSE;
        }

        PyObject* native_exit_code(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            int exit_code = g_active_host == nullptr ? 0 : g_active_host->exit_code.load();
            return PyLong_FromLong(exit_code);
        }

        PyObject* native_engine_capsule(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || !g_active_host->engine) {
                PyErr_SetString(PyExc_RuntimeError, "native player EngineCore is not available");
                return nullptr;
            }
            return PyCapsule_New(g_active_host->engine.get(), "termin.EngineCore.borrowed", nullptr);
        }

        PyObject* native_scene_handle(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || !g_active_host->scene.valid()) {
                PyErr_SetString(PyExc_RuntimeError, "native player scene is not available");
                return nullptr;
            }
            const tc_scene_handle handle = g_active_host->scene.handle();
            return Py_BuildValue("(II)", handle.index, handle.generation);
        }

        PyObject* native_display_handle(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || !g_active_host->display || !g_active_host->display->is_valid()) {
                PyErr_SetString(PyExc_RuntimeError, "native player display is not available");
                return nullptr;
            }
            const tc_display_handle handle = g_active_host->display->handle();
            return Py_BuildValue("(II)", handle.index, handle.generation);
        }

        PyObject* native_viewport_handle(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || g_active_host->viewports.empty() ||
                !tc_viewport_handle_valid(g_active_host->viewports.front())) {
                PyErr_SetString(PyExc_RuntimeError, "native player viewport is not available");
                return nullptr;
            }
            const tc_viewport_handle handle = g_active_host->viewports.front();
            return Py_BuildValue("(II)", handle.index, handle.generation);
        }

        PyObject* native_window_framebuffer_size(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || !g_active_host->window) {
                PyErr_SetString(PyExc_RuntimeError, "native player window is not available");
                return nullptr;
            }
            const auto [width, height] = g_active_host->window->framebuffer_size();
            return Py_BuildValue("(ii)", width, height);
        }

        PyObject* native_window_should_close(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || !g_active_host->window) {
                PyErr_SetString(PyExc_RuntimeError, "native player window is not available");
                return nullptr;
            }
            return PyBool_FromLong(g_active_host->window->should_close() ? 1 : 0);
        }

        PyObject* native_set_window_should_close(PyObject*, PyObject* args) {
            int value = 0;
            if (!PyArg_ParseTuple(args, "p", &value)) {
                return nullptr;
            }
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr || !g_active_host->window) {
                PyErr_SetString(PyExc_RuntimeError, "native player window is not available");
                return nullptr;
            }
            g_active_host->window->set_should_close(value != 0);
            Py_RETURN_NONE;
        }

        PyObject* native_project_path(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr) {
                PyErr_SetString(PyExc_RuntimeError, "native player host is not available");
                return nullptr;
            }
            return PyUnicode_FromString(g_active_host->bundle_root.string().c_str());
        }

        PyObject* native_scene_name(PyObject*, PyObject*) {
            std::lock_guard<std::mutex> lock(g_active_host_mutex);
            if (g_active_host == nullptr) {
                PyErr_SetString(PyExc_RuntimeError, "native player host is not available");
                return nullptr;
            }
            return PyUnicode_FromString(g_active_host->scene_name.c_str());
        }

    } // namespace

    PlayerRuntimeHost::PlayerRuntimeHost()
        : impl_(new Impl()) {}

    PlayerRuntimeHost::~PlayerRuntimeHost() {
        if (impl_ != nullptr) {
            impl_->shutdown();
            delete impl_;
            impl_ = nullptr;
        }
    }

    int PlayerRuntimeHost::run(int argc, char** argv) {
        return impl_->run(argc, argv);
    }

    void PlayerRuntimeHost::request_quit(int exit_code) {
        impl_->request_quit(exit_code);
    }

} // namespace termin::player
