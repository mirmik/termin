#include "trent_helpers.hpp"
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <stdexcept>
#include <cstdio>
#include <tcbase/input_enums.hpp>
#include <tcbase/settings.h>
#include <tcbase/tc_log.hpp>
#include <tcbase/tc_resource.h>
#include <tcbase/tc_resource_load.hpp>
#include <tcbase/tc_string.h>
#include <utility>
#include <vector>

namespace nb = nanobind;

void bind_profiler(nb::module_& m);

static nb::callable g_py_callback;
static nb::callable g_resource_loader_callback;
static nb::callable g_capture_wakeup;

static void py_capture_wakeup(void*) {
    nb::gil_scoped_acquire acquire;
    try {
        g_capture_wakeup();
    } catch (const std::exception& error) {
        // The notification path cannot log through the queue it is waking.
        fprintf(stderr, "[ERROR] Log capture wakeup failed: %s\n", error.what());
        fflush(stderr);
    }
}

static void clear_capture_wakeup() {
    {
        // An in-flight native producer may be waiting to acquire the GIL.
        nb::gil_scoped_release release;
        tc_log_capture_set_wakeup(nullptr, nullptr);
    }
    g_capture_wakeup = nb::callable();
}

static bool py_resource_loader_wrapper(const char* uuid, void* user_data) {
    (void)user_data;
    // On free-threaded CPython this attaches a Python thread state; it does not
    // acquire a global interpreter lock or synchronize resource-loader state.
    // Future concurrent loader install/invoke/teardown needs separate locking.
    nb::gil_scoped_acquire acquire;
    if (!g_resource_loader_callback.is_valid()) {
        tc_log_error("Python resource loader bridge is not installed for '%s'", uuid ? uuid : "");
        return false;
    }

    try {
        return nb::cast<bool>(g_resource_loader_callback(uuid ? uuid : ""));
    } catch (const std::exception& e) {
        tc_log_error("Python resource loader failed for '%s': %s", uuid ? uuid : "", e.what());
        return false;
    }
}

static void bind_resource_loader(nb::module_& m) {
    m.def(
        "set_resource_loader",
        [](nb::callable callback) {
            g_resource_loader_callback = std::move(callback);
            tc_resource_set_loader(py_resource_loader_wrapper, nullptr);
        },
        nb::arg("callback"),
        "Install the process-wide UUID resource loader");

    m.def(
        "clear_resource_loader",
        []() {
            tc_resource_clear_loader();
            g_resource_loader_callback = nb::callable();
        },
        "Clear the process-wide UUID resource loader");

    m.def(
        "request_resource_load",
        [](const std::string& uuid) { return tc_resource_request_load(uuid.c_str()); },
        nb::arg("uuid"),
        "Request lazy resource loading by canonical UUID");
}

static void py_log_callback_wrapper(tc_log_level level, const char* message) {
    if (g_py_callback.is_valid()) {
        nb::gil_scoped_acquire acquire;
        try {
            g_py_callback(static_cast<int>(level), std::string(message));
        } catch (const std::exception&) {
            // Don't recurse if callback fails
        }
    }
}

// Helper to format Python exception
static std::string format_py_exception(nb::object exc, const std::string& context) {
    std::string exc_str;
    try {
        exc_str = nb::cast<std::string>(nb::str(exc));
    } catch (...) {
        exc_str = "<unknown exception>";
    }
    if (context.empty()) {
        return exc_str;
    }
    return context + ": " + exc_str;
}

static void bind_log(nb::module_& m) {
    nb::enum_<tc_log_level>(m, "Level")
        .value("DEBUG", TC_LOG_DEBUG)
        .value("INFO", TC_LOG_INFO)
        .value("WARN", TC_LOG_WARN)
        .value("ERROR", TC_LOG_ERROR)
        .export_values();

    m.def("set_level", &tc_log_set_level, nb::arg("level"), "Set minimum log level");

    m.def(
        "set_callback",
        [](nb::object callback) {
            if (callback.is_none()) {
                g_py_callback = nb::callable();
                tc_log_set_callback(nullptr);
            } else {
                g_py_callback = nb::cast<nb::callable>(callback);
                tc_log_set_callback(py_log_callback_wrapper);
            }
        },
        nb::arg("callback").none(),
        "Set callback for log interception. Callback signature: (level: int, message: str)");

    m.def(
        "capture_start",
        [](size_t capacity) {
            if (!tc_log_capture_start(capacity)) {
                throw std::runtime_error("Failed to allocate native log capture queue");
            }
        },
        nb::arg("capacity") = 2048,
        "Start or reset the bounded native log capture queue");

    m.def("capture_stop", []() {
        clear_capture_wakeup();
        tc_log_capture_stop();
    }, "Stop native log capture and discard queued records");

    m.def("capture_pending", &tc_log_capture_pending,
          "Return the number of queued capture records without consuming them");

    m.def("capture_set_wakeup", [](nb::object callback) {
        clear_capture_wakeup();
        if (!callback.is_none()) {
            g_capture_wakeup = nb::cast<nb::callable>(callback);
            nb::gil_scoped_release release;
            tc_log_capture_set_wakeup(py_capture_wakeup, nullptr);
        }
    }, nb::arg("callback").none(),
       "Owner-thread install/remove of a capture wake notification; do not drain or log inside it");

    m.def(
        "capture_drain",
        [](size_t max_records) {
            if (max_records == 0) {
                throw std::invalid_argument("max_records must be positive");
            }
            std::vector<tc_log_record> buffer(max_records);
            uint64_t dropped_count = 0;
            size_t count = tc_log_capture_drain(buffer.data(), buffer.size(), &dropped_count);
            nb::list records;
            for (size_t i = 0; i < count; ++i) {
                records.append(nb::make_tuple(buffer[i].level, std::string(buffer[i].message)));
            }
            return nb::make_tuple(records, dropped_count);
        },
        nb::arg("max_records") = 512,
        "Drain native log records and the overflow count since the previous drain");

    m.def(
        "debug",
        [](const std::string& msg) { tc_log_debug("%s", msg.c_str()); },
        nb::arg("message"),
        "Log debug message");

    m.def(
        "debug",
        [](nb::object exc, const std::string& context) {
            std::string msg = format_py_exception(exc, context);
            tc_log_debug("%s", msg.c_str());
        },
        nb::arg("exception"),
        nb::arg("context") = "",
        "Log debug with exception");

    m.def(
        "info", [](const std::string& msg) { tc_log_info("%s", msg.c_str()); }, nb::arg("message"), "Log info message");

    m.def(
        "info",
        [](nb::object exc, const std::string& context) {
            std::string msg = format_py_exception(exc, context);
            tc_log_info("%s", msg.c_str());
        },
        nb::arg("exception"),
        nb::arg("context") = "",
        "Log info with exception");

    m.def(
        "warn",
        [](const std::string& msg) { tc_log_warn("%s", msg.c_str()); },
        nb::arg("message"),
        "Log warning message");

    m.def(
        "warn",
        [](nb::object exc, const std::string& context) {
            std::string msg = format_py_exception(exc, context);
            tc_log_warn("%s", msg.c_str());
        },
        nb::arg("exception"),
        nb::arg("context") = "",
        "Log warning with exception");

    m.def(
        "error",
        [](const std::string& msg) { tc_log_error("%s", msg.c_str()); },
        nb::arg("message"),
        "Log error message");

    m.def(
        "error",
        [](nb::object exc, const std::string& context) {
            std::string msg = format_py_exception(exc, context);
            tc_log_error("%s", msg.c_str());
        },
        nb::arg("exception"),
        nb::arg("context") = "",
        "Log error with exception");

    // Alias for consistency with Python's logging module
    m.def(
        "warning",
        [](const std::string& msg) { tc_log_warn("%s", msg.c_str()); },
        nb::arg("message"),
        "Log warning message (alias for warn)");

    // Log error with exception traceback
    m.def(
        "exception",
        [](const std::string& msg) {
            nb::module_ traceback = nb::module_::import_("traceback");
            nb::object format_exc = traceback.attr("format_exc");
            std::string tb = nb::cast<std::string>(format_exc());
            tc_log_error("%s\n%s", msg.c_str(), tb.c_str());
        },
        nb::arg("message"),
        "Log error message with current exception traceback");

    // Log with optional exc_info
    m.def(
        "error",
        [](const std::string& msg, bool exc_info) {
            if (exc_info) {
                nb::module_ traceback = nb::module_::import_("traceback");
                nb::object format_exc = traceback.attr("format_exc");
                std::string tb = nb::cast<std::string>(format_exc());
                tc_log_error("%s\n%s", msg.c_str(), tb.c_str());
            } else {
                tc_log_error("%s", msg.c_str());
            }
        },
        nb::arg("message"),
        nb::arg("exc_info"),
        "Log error message with optional traceback");

    m.def(
        "warning",
        [](const std::string& msg, bool exc_info) {
            if (exc_info) {
                nb::module_ traceback = nb::module_::import_("traceback");
                nb::object format_exc = traceback.attr("format_exc");
                std::string tb = nb::cast<std::string>(format_exc());
                tc_log_warn("%s\n%s", msg.c_str(), tb.c_str());
            } else {
                tc_log_warn("%s", msg.c_str());
            }
        },
        nb::arg("message"),
        nb::arg("exc_info"),
        "Log warning message with optional traceback");
}

static nb::dict intern_stats_to_dict(tc_intern_string_stats stats) {
    nb::dict result;
    result["entry_count"] = stats.entry_count;
    result["bucket_count"] = stats.bucket_count;
    result["non_empty_bucket_count"] = stats.non_empty_bucket_count;
    result["max_bucket_depth"] = stats.max_bucket_depth;
    result["load_factor"] = stats.bucket_count == 0
                                ? 0.0
                                : static_cast<double>(stats.entry_count) / static_cast<double>(stats.bucket_count);
    return result;
}

static void
append_intern_string_info(const char* string, size_t bucket_index, size_t depth_in_bucket, void* user_data) {
    nb::list* rows = static_cast<nb::list*>(user_data);
    nb::dict row;
    row["string"] = string ? string : "";
    row["bucket"] = bucket_index;
    row["depth"] = depth_in_bucket;
    rows->append(row);
}

static void bind_intern_strings(nb::module_& m) {
    m.def(
        "intern_string_get_stats",
        []() { return intern_stats_to_dict(tc_intern_string_get_stats()); },
        "Return process-wide intern string table stats");

    m.def(
        "intern_string_get_all_info",
        []() {
            nb::list rows;
            tc_intern_string_foreach(append_intern_string_info, &rows);
            return rows;
        },
        "Return all interned strings with their bucket position");
}

NB_MODULE(_base_native, m) {
    m.doc() = "Base types shared between termin libraries";

    nb::enum_<tcbase::MouseButton>(m, "MouseButton", nb::is_arithmetic(), "Mouse button constants")
        .value("NONE", tcbase::MouseButton::NONE)
        .value("LEFT", tcbase::MouseButton::LEFT)
        .value("RIGHT", tcbase::MouseButton::RIGHT)
        .value("MIDDLE", tcbase::MouseButton::MIDDLE)
        .value("OTHER", tcbase::MouseButton::OTHER)
        .export_values();

    nb::enum_<tcbase::Action>(m, "Action", nb::is_arithmetic(), "Action constants")
        .value("RELEASE", tcbase::Action::RELEASE)
        .value("PRESS", tcbase::Action::PRESS)
        .value("REPEAT", tcbase::Action::REPEAT)
        .export_values();

    nb::enum_<tcbase::Mods>(m, "Mods", nb::is_arithmetic(), "Modifier key flags")
        .value("SHIFT", tcbase::Mods::SHIFT)
        .value("CTRL", tcbase::Mods::CTRL)
        .value("ALT", tcbase::Mods::ALT)
        .value("SUPER", tcbase::Mods::SUPER)
        .export_values();

    // Logging submodule
    auto log_module = m.def_submodule("log", "Logging module");
    bind_log(log_module);
    bind_intern_strings(m);
    bind_resource_loader(m);
    nb::enum_<tc_resource_load_result>(m, "ResourceLoadStatus")
        .value("LOADED", TC_LOAD_LOADED)
        .value("PENDING", TC_LOAD_PENDING)
        .value("FAILED", TC_LOAD_FAILED)
        .value("REENTRANT", TC_LOAD_REENTRANT)
        .value("NO_PROVIDER", TC_LOAD_NO_PROVIDER)
        .value("CANCELLED", TC_LOAD_CANCELLED);
    nb::class_<tc::load::Job>(m, "ResourceLoadJob")
        .def("__call__", &tc::load::Job::run, nb::call_guard<nb::gil_scoped_release>())
        .def("cancel", &tc::load::Job::cancel);

    // Profiler submodule — hierarchical CPU section timing backed by
    // tc_profiler. Lives here so non-termin standalone hosts and demos can
    // still push sections without pulling in termin-app.
    auto profiler_module = m.def_submodule("profiler", "Profiler module");
    bind_profiler(profiler_module);

    // Settings
    nb::class_<tc::Settings>(m, "Settings", "Persistent JSON-based settings")
        .def(nb::init<const std::string&>(),
             nb::arg("app_name"),
             "Create settings in the platform user configuration root")
        .def(
            "__init__",
            [](tc::Settings* self, const std::string& path, bool explicit_path) {
                new (self) tc::Settings(path, explicit_path);
            },
            nb::arg("path"),
            nb::arg("explicit_path"),
            "Create settings with explicit file path")
        .def(
            "get",
            [](const tc::Settings& s, const std::string& key, nb::object default_val) -> nb::object {
                const auto& val = s.get(key);
                if (val.is_nil()) {
                    return default_val;
                }
                return termin::trent_to_py(val);
            },
            nb::arg("key"),
            nb::arg("default") = nb::none(),
            "Get value by hierarchical key (e.g. 'a/b/c')")
        .def(
            "set",
            [](tc::Settings& s, const std::string& key, nb::object val) { s.set(key, termin::py_to_trent(val)); },
            nb::arg("key"),
            nb::arg("value"),
            "Set value by hierarchical key")
        .def("remove", &tc::Settings::remove, nb::arg("key"), "Remove a key")
        .def("contains", &tc::Settings::contains, nb::arg("key"), "Check if key exists")
        .def("begin_group", &tc::Settings::begin_group, nb::arg("name"), "Push group prefix")
        .def("end_group", &tc::Settings::end_group, "Pop group prefix")
        .def("save", &tc::Settings::save, "Save to disk")
        .def("load", &tc::Settings::load, "Load from disk")
        .def_prop_ro("path", &tc::Settings::path, "File path");
}
