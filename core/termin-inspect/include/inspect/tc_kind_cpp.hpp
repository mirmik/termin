// tc_kind_cpp.hpp - C++ layer for kind serialization
// Works standalone without Python. Python support is in tc_kind_python.hpp.
#pragma once

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4251) // STL members in dllexport classes
#endif

#include <any>
#include <cerrno>
#include <cstdlib>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" {
#include "inspect/tc_inspect.h"
#include "inspect/tc_kind.h"
#include <tcbase/tc_log.h>
}

// DLL export/import macros for termin-inspect C++ core
#ifdef _WIN32
#ifdef TERMIN_INSPECT_CPP_EXPORTS
#define TC_KIND_CPP_API __declspec(dllexport)
#else
#define TC_KIND_CPP_API __declspec(dllimport)
#endif
#else
#define TC_KIND_CPP_API __attribute__((visibility("default")))
#endif

namespace tc {

    // C++ kind handler - uses std::any and tc_value for serialization
    struct KindCpp {
        std::string name;
        std::function<tc_value(const std::any&)> serialize;
        std::function<std::any(const tc_value*, void*)> deserialize;
        bool is_handle = false;

        bool is_valid() const {
            return serialize && deserialize;
        }
    };

    // C++ Kind Registry - manages C++ serialization handlers
    // This is separate from the C tc_kind_handler system.
    // Python layer (KindPython) can be added on top.
    class TC_KIND_CPP_API KindRegistryCpp {
        std::unordered_map<std::string, KindCpp> _kinds;

    public:
        // Singleton - defined in tc_kind_cpp.cpp
        static KindRegistryCpp& instance();

        // Register C++ handler
        void register_kind(const std::string& name,
                           std::function<tc_value(const std::any&)> serialize,
                           std::function<std::any(const tc_value*, void*)> deserialize);

        // Get handler (returns nullptr if not found)
        KindCpp* get(const std::string& name);
        const KindCpp* get(const std::string& name) const;

        bool has(const std::string& name) const;
        void mark_handle_kind(const std::string& name);

        // Get all registered kind names
        std::vector<std::string> kinds() const;
        // Borrow keys until the registry changes (tc_kind_list_fn contract).
        size_t list_names(const char** out_names, size_t max_count) const;

        // Clear registered C++ handlers.
        void clear();

        // Serialize value (caller owns returned tc_value)
        tc_value serialize(const std::string& kind_name, const std::any& value) const;

        // Serialize a registered field while retaining schema context for diagnostics.
        tc_value serialize_field(const std::string& kind_name,
                                 const std::any& value,
                                 const std::string& type_name,
                                 const std::string& path) const;

        // Deserialize value
        std::any deserialize(const std::string& kind_name, const tc_value* data, void* context = nullptr) const;
    };

    TC_KIND_CPP_API void reset_kind_registry_cpp();

    // Helper to get int from tc_value (handles both INT and DOUBLE)
    inline int tc_value_to_int(const tc_value* v) {
        if (v->type == TC_VALUE_INT &&
            v->data.i >= std::numeric_limits<int>::min() && v->data.i <= std::numeric_limits<int>::max()) {
            return static_cast<int>(v->data.i);
        }
        if (v->type == TC_VALUE_DOUBLE || v->type == TC_VALUE_FLOAT) {
            const double number = v->type == TC_VALUE_DOUBLE ? v->data.d : v->data.f;
            if (number >= std::numeric_limits<int>::min() && number <= std::numeric_limits<int>::max())
                return static_cast<int>(number);
        }
        if (v->type == TC_VALUE_STRING && v->data.s) {
            char* end = nullptr;
            errno = 0;
            long parsed = std::strtol(v->data.s, &end, 10);
            if (end != v->data.s && *end == '\0' && errno != ERANGE && parsed >= std::numeric_limits<int>::min() &&
                parsed <= std::numeric_limits<int>::max()) {
                return static_cast<int>(parsed);
            }
            tc_log(TC_LOG_ERROR, "[Inspect] Cannot convert string '%s' to int", v->data.s);
            throw std::invalid_argument("cannot convert tc_value string to int");
        }
        tc_log(TC_LOG_ERROR, "[Inspect] Cannot convert tc_value type %d to int", v->type);
        throw std::invalid_argument("cannot convert tc_value to int");
    }

    // Helper to get double from tc_value
    inline double tc_value_to_double(const tc_value* v) {
        if (v->type == TC_VALUE_DOUBLE)
            return v->data.d;
        if (v->type == TC_VALUE_FLOAT)
            return static_cast<double>(v->data.f);
        if (v->type == TC_VALUE_INT)
            return static_cast<double>(v->data.i);
        return 0.0;
    }

    // Helper to get string from tc_value
    inline std::string tc_value_to_string(const tc_value* v) {
        if (v->type == TC_VALUE_STRING && v->data.s)
            return v->data.s;
        return "";
    }

    inline bool tc_value_is_numeric(const tc_value* value) {
        return value->type == TC_VALUE_INT || value->type == TC_VALUE_DOUBLE || value->type == TC_VALUE_FLOAT;
    }

    // Register builtin C++ kinds.
    inline void register_builtin_cpp_kinds() {
        auto& reg = KindRegistryCpp::instance();
        const auto decode_bool = [](const tc_value* v, void*) -> std::any {
            if (v->type == TC_VALUE_BOOL)
                return v->data.b;
            if (v->type == TC_VALUE_INT && (v->data.i == 0 || v->data.i == 1))
                return v->data.i != 0;
            return {};
        };
        const auto decode_float = [](const tc_value* v, void*) -> std::any {
            if (!tc_value_is_numeric(v))
                return {};
            return static_cast<float>(tc_value_to_double(v));
        };
        const auto decode_string = [](const tc_value* v, void*) -> std::any {
            if (v->type != TC_VALUE_STRING)
                return {};
            return tc_value_to_string(v);
        };
        const auto numeric_channels = [](const tc_value* value, size_t count) {
            if (value->type != TC_VALUE_LIST || value->data.list.count < count)
                return false;
            for (size_t i = 0; i < count; ++i) {
                if (!tc_value_is_numeric(&value->data.list.items[i]))
                    return false;
            }
            return true;
        };
        const auto decode_vec3 = [numeric_channels](const tc_value* value, tc_vec3& result) {
            if (!numeric_channels(value, 3))
                return false;
            const auto* channels = value->data.list.items;
            result = {tc_value_to_double(&channels[0]),
                      tc_value_to_double(&channels[1]),
                      tc_value_to_double(&channels[2])};
            return true;
        };

        // bool
        reg.register_kind(
            "bool",
            [](const std::any& v) { return tc_value_bool(std::any_cast<bool>(v)); },
            decode_bool);
        reg.register_kind(
            "checkbox",
            [](const std::any& v) { return tc_value_bool(std::any_cast<bool>(v)); },
            decode_bool);

        // int
        reg.register_kind(
            "int",
            [](const std::any& v) { return tc_value_int(std::any_cast<int>(v)); },
            [](const tc_value* v, void*) -> std::any { return tc_value_to_int(v); });
        reg.register_kind(
            "uint32",
            [](const std::any& v) { return tc_value_int(static_cast<int64_t>(std::any_cast<unsigned int>(v))); },
            [](const tc_value* v, void*) -> std::any {
                uint64_t parsed = 0;
                if (v->type == TC_VALUE_INT && v->data.i >= 0) {
                    parsed = static_cast<uint64_t>(v->data.i);
                } else if (v->type == TC_VALUE_STRING && v->data.s) {
                    char* end = nullptr;
                    errno = 0;
                    const unsigned long long raw = std::strtoull(v->data.s, &end, 10);
                    if (end == v->data.s || *end != '\0' || errno == ERANGE) {
                        tc_log(TC_LOG_ERROR, "[Inspect] Cannot convert string '%s' to uint32", v->data.s);
                        return std::any{};
                    }
                    parsed = static_cast<uint64_t>(raw);
                } else {
                    tc_log(TC_LOG_ERROR, "[Inspect] Cannot convert tc_value type %d to uint32", v->type);
                    return std::any{};
                }
                if (parsed > static_cast<uint64_t>(std::numeric_limits<unsigned int>::max())) {
                    tc_log(TC_LOG_ERROR, "[Inspect] uint32 value is out of range");
                    return std::any{};
                }
                return static_cast<unsigned int>(parsed);
            });
        reg.register_kind(
            "slider_int",
            [](const std::any& v) { return tc_value_int(std::any_cast<int>(v)); },
            [](const tc_value* v, void*) -> std::any { return tc_value_to_int(v); });
        // enum (C++ uses int for enum-like fields with choices)
        reg.register_kind(
            "enum",
            [](const std::any& v) { return tc_value_int(std::any_cast<int>(v)); },
            [](const tc_value* v, void*) -> std::any { return tc_value_to_int(v); });
        // navmesh_area is stored as an int; projects provide display names.
        reg.register_kind(
            "navmesh_area",
            [](const std::any& v) { return tc_value_int(std::any_cast<int>(v)); },
            [](const tc_value* v, void*) -> std::any { return tc_value_to_int(v); });

        // float
        reg.register_kind(
            "float",
            [](const std::any& v) { return tc_value_float(std::any_cast<float>(v)); },
            decode_float);
        reg.register_kind(
            "slider",
            [](const std::any& v) { return tc_value_float(std::any_cast<float>(v)); },
            decode_float);
        reg.register_kind(
            "drag_float",
            [](const std::any& v) { return tc_value_float(std::any_cast<float>(v)); },
            decode_float);

        reg.register_kind(
            "list[float]",
            [](const std::any& v) {
                tc_value list = tc_value_list_new();
                for (float item : std::any_cast<const std::vector<float>&>(v))
                    tc_value_list_push(&list, tc_value_float(item));
                return list;
            },
            [numeric_channels](const tc_value* v, void*) -> std::any {
                if (!numeric_channels(v, tc_value_list_size(v)))
                    return {};
                std::vector<float> result;
                result.reserve(v->data.list.count);
                for (size_t i = 0; i < v->data.list.count; ++i)
                    result.push_back(static_cast<float>(tc_value_to_double(&v->data.list.items[i])));
                return result;
            });

        // double
        reg.register_kind(
            "double",
            [](const std::any& v) { return tc_value_double(std::any_cast<double>(v)); },
            [](const tc_value* v, void*) -> std::any {
                if (!tc_value_is_numeric(v))
                    return {};
                return tc_value_to_double(v);
            });

        // string
        reg.register_kind(
            "string",
            [](const std::any& v) { return tc_value_string(std::any_cast<std::string>(v).c_str()); },
            decode_string);
        reg.register_kind(
            "text",
            [](const std::any& v) { return tc_value_string(std::any_cast<std::string>(v).c_str()); },
            decode_string);
        reg.register_kind(
            "multiline_text",
            [](const std::any& v) { return tc_value_string(std::any_cast<std::string>(v).c_str()); },
            decode_string);

        reg.register_kind(
            "list[string]",
            [](const std::any& v) -> tc_value {
                const auto& strings = std::any_cast<const std::vector<std::string>&>(v);
                tc_value list = tc_value_list_new();
                for (const auto& item : strings) {
                    tc_value_list_push(&list, tc_value_string(item.c_str()));
                }
                return list;
            },
            [](const tc_value* v, void*) -> std::any {
                if (v->type != TC_VALUE_LIST)
                    return {};
                std::vector<std::string> result;
                result.reserve(v->data.list.count);
                for (size_t i = 0; i < v->data.list.count; ++i) {
                    const auto* item = &v->data.list.items[i];
                    if (item->type != TC_VALUE_STRING)
                        return {};
                    result.push_back(tc_value_to_string(item));
                }
                return result;
            });

        reg.register_kind(
            "clip_selector",
            [](const std::any& v) { return tc_value_string(std::any_cast<std::string>(v).c_str()); },
            decode_string);

        // agent_type (string-based, used for navmesh agent type selection)
        reg.register_kind(
            "agent_type",
            [](const std::any& v) { return tc_value_string(std::any_cast<std::string>(v).c_str()); },
            decode_string);

        reg.register_kind(
            "color",
            [](const std::any& v) -> tc_value {
                const auto color = std::any_cast<tc_vec4>(v);
                tc_value channels = tc_value_list_new();
                for (int i = 0; i < 4; ++i)
                    tc_value_list_push(&channels, tc_value_double(color[i]));
                return channels;
            },
            [](const tc_value* v, void*) -> std::any {
                if (v->type != TC_VALUE_LIST || (v->data.list.count != 3 && v->data.list.count != 4))
                    return {};
                tc_vec4 color{1.0, 1.0, 1.0, 1.0};
                for (size_t i = 0; i < v->data.list.count; ++i) {
                    const tc_value* channel = &v->data.list.items[i];
                    if (!tc_value_is_numeric(channel))
                        return {};
                    color[static_cast<int>(i)] = tc_value_to_double(channel);
                }
                return color;
            });

        // vec3 - serialized as list [x, y, z]
        reg.register_kind(
            "vec3",
            [](const std::any& v) -> tc_value {
                auto vec = std::any_cast<tc_vec3>(v);
                tc_value list = tc_value_list_new();
                tc_value_list_push(&list, tc_value_double(vec.x));
                tc_value_list_push(&list, tc_value_double(vec.y));
                tc_value_list_push(&list, tc_value_double(vec.z));
                return list;
            },
            [decode_vec3](const tc_value* v, void*) -> std::any {
                tc_vec3 result;
                if (!decode_vec3(v, result))
                    return {};
                return result;
            });

        reg.register_kind(
            "list[vec3]",
            [](const std::any& v) -> tc_value {
                const auto& points = std::any_cast<const std::vector<tc_vec3>&>(v);
                tc_value list = tc_value_list_new();
                for (const tc_vec3& point : points) {
                    tc_value item = tc_value_list_new();
                    tc_value_list_push(&item, tc_value_double(point.x));
                    tc_value_list_push(&item, tc_value_double(point.y));
                    tc_value_list_push(&item, tc_value_double(point.z));
                    tc_value_list_push(&list, item);
                }
                return list;
            },
            [decode_vec3](const tc_value* v, void*) -> std::any {
                if (v->type != TC_VALUE_LIST)
                    return {};
                std::vector<tc_vec3> result;
                result.reserve(v->data.list.count);
                for (size_t i = 0; i < v->data.list.count; ++i) {
                    tc_vec3 point;
                    if (!decode_vec3(&v->data.list.items[i], point))
                        return {};
                    result.push_back(point);
                }
                return result;
            });

        // quat - serialized as list [w, x, y, z]
        reg.register_kind(
            "quat",
            [](const std::any& v) -> tc_value {
                auto q = std::any_cast<tc_quat>(v);
                tc_value list = tc_value_list_new();
                tc_value_list_push(&list, tc_value_double(q.w));
                tc_value_list_push(&list, tc_value_double(q.x));
                tc_value_list_push(&list, tc_value_double(q.y));
                tc_value_list_push(&list, tc_value_double(q.z));
                return list;
            },
            [numeric_channels](const tc_value* v, void*) -> std::any {
                if (!numeric_channels(v, 4))
                    return {};
                const auto* channels = v->data.list.items;
                return tc_quat{tc_value_to_double(&channels[1]),
                               tc_value_to_double(&channels[2]),
                               tc_value_to_double(&channels[3]),
                               tc_value_to_double(&channels[0])};
            });
    }

    // Helper to register handle types that have serialize_to_value() and deserialize_from() methods
    template <typename H> void register_cpp_handle_kind(const std::string& kind_name);

} // namespace tc

#ifdef _MSC_VER
#pragma warning(pop)
#endif
