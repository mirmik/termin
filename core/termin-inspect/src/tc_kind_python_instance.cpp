// tc_kind_python_instance.cpp - KindRegistryPython and KindRegistry singleton implementation
// Compiled into termin_inspect_python to ensure a single instance across Python modules.

#include <algorithm>
#include <atomic>

#include "inspect/tc_kind_python.hpp"
#include "tc_kind_names.hpp"

extern "C" {
#include "inspect/tc_kind.h"
}

namespace tc {

    // Global callback for lazy list handler creation
    // Set by inspect_bindings.cpp at Python module init
    EnsureListHandlerFn g_ensure_list_handler = nullptr;

    // ============================================================================
    // Python language vtable callbacks for C dispatcher
    // ============================================================================

    static bool python_has(const char* kind_name, void* ctx) {
        (void)ctx;
        return KindRegistryPython::instance().has(kind_name);
    }

    static tc_value python_serialize(const char* kind_name, const tc_value* input, void* ctx) {
        (void)ctx;
        (void)kind_name;
        // For Python kinds, actual serialization is done via KindRegistryPython::serialize()
        // which works with nb::object. This callback is pass-through.
        if (!input)
            return tc_value_nil();
        return tc_value_copy(input);
    }

    static tc_value python_deserialize(const char* kind_name, const tc_value* input, void* context, void* ctx) {
        (void)ctx;
        (void)kind_name;
        (void)context;
        // For Python kinds, actual deserialization is done via KindRegistryPython::deserialize()
        // which works with nb::object. This callback is pass-through.
        if (!input)
            return tc_value_nil();
        return tc_value_copy(input);
    }

    static size_t python_list(const char** out_names, size_t max_count, void* ctx) {
        (void)ctx;
        return KindRegistryPython::instance().list_names(out_names, max_count);
    }

    static std::atomic_bool g_python_cleanup_registered{false};

    static void ensure_python_cleanup_registered() {
        if (g_python_cleanup_registered.exchange(true))
            return;

        nb::object atexit_mod = nb::module_::import_("atexit");
        nb::object cleanup_fn = nb::cpp_function([]() { KindRegistryPython::instance().clear(); });
        atexit_mod.attr("register")(cleanup_fn);
    }

    void init_python_lang_vtable() {
        if (tc_kind_get_lang_registry(TC_KIND_LANG_PYTHON))
            return;

        static tc_kind_lang_registry python_registry = {
            python_has, python_serialize, python_deserialize, python_list, nullptr};

        tc_kind_set_lang_registry(TC_KIND_LANG_PYTHON, &python_registry);
    }

    void reset_kind_registry_python() {
        // Both register_kind and register_type install cleanup before storing
        // Python references. A native host may link this library without ever
        // touching CPython. Check that flag before querying the interpreter.
        if (!g_python_cleanup_registered || !Py_IsInitialized())
            return;
        nb::gil_scoped_acquire gil;
        KindRegistryPython::instance().clear();
    }

    // ============================================================================
    // KindRegistryPython methods
    // ============================================================================

    KindRegistryPython& KindRegistryPython::instance() {
        static KindRegistryPython inst;
        return inst;
    }

    void KindRegistryPython::register_kind(const std::string& name, nb::object serialize, nb::object deserialize) {
        ensure_python_cleanup_registered();

        KindPython kind;
        kind.name = name;
        kind.serialize = std::move(serialize);
        kind.deserialize = std::move(deserialize);
        _kinds[name] = std::move(kind);
    }

    void KindRegistryPython::unregister_kind(const std::string& name) {
        auto it = _kinds.find(name);
        if (it == _kinds.end()) {
            return;
        }

        it->second.serialize = nb::object();
        it->second.deserialize = nb::object();
        _kinds.erase(it);
    }

    KindPython* KindRegistryPython::get(const std::string& name) {
        auto it = _kinds.find(name);
        return it != _kinds.end() ? &it->second : nullptr;
    }

    const KindPython* KindRegistryPython::get(const std::string& name) const {
        auto it = _kinds.find(name);
        return it != _kinds.end() ? &it->second : nullptr;
    }

    bool KindRegistryPython::has(const std::string& name) const {
        return _kinds.find(name) != _kinds.end();
    }

    std::vector<std::string> KindRegistryPython::kinds() const {
        std::vector<std::string> result;
        result.reserve(_kinds.size());
        for (const auto& [name, _] : _kinds) {
            result.push_back(name);
        }
        return result;
    }

    size_t KindRegistryPython::list_names(const char** out_names, size_t max_count) const {
        return detail::list_names(_kinds, out_names, max_count);
    }

    nb::object KindRegistryPython::serialize(const std::string& kind_name, nb::object obj) const {
        auto* kind = get(kind_name);
        if (kind && kind->serialize.ptr()) {
            return kind->serialize(obj);
        }
        return nb::none();
    }

    nb::object KindRegistryPython::deserialize(const std::string& kind_name, nb::object data, void* context) const {
        auto* kind = get(kind_name);
        if (kind && kind->deserialize.ptr()) {
            try {
                return kind->deserialize(data, nb::int_(reinterpret_cast<uintptr_t>(context)));
            } catch (const nb::python_error& e) {
                if (!e.matches(PyExc_TypeError)) {
                    throw;
                }
                PyErr_Clear();
            }
            return kind->deserialize(data);
        }
        return nb::none();
    }

    void KindRegistryPython::register_type(nb::handle type, const std::string& kind_name) {
        ensure_python_cleanup_registered();

        _type_to_kind.emplace_back(nb::borrow(type), kind_name);
    }

    void KindRegistryPython::unregister_type_mappings_for_kind(const std::string& kind_name) {
        _type_to_kind.erase(std::remove_if(_type_to_kind.begin(),
                                           _type_to_kind.end(),
                                           [&kind_name](const auto& item) { return item.second == kind_name; }),
                            _type_to_kind.end());
    }

    std::string KindRegistryPython::kind_for_object(nb::handle obj) const {
        PyObject* obj_type = (PyObject*)Py_TYPE(obj.ptr());
        for (const auto& [type, kind_name] : _type_to_kind) {
            if (type.ptr() == obj_type)
                return kind_name;
        }
        return "";
    }

    void KindRegistryPython::clear() {
        for (auto& [name, kind] : _kinds) {
            kind.serialize = nb::object();
            kind.deserialize = nb::object();
        }
        _kinds.clear();
        _type_to_kind.clear();
    }

    // ============================================================================
    // KindRegistry methods
    // ============================================================================

    KindRegistry& KindRegistry::instance() {
        static KindRegistry inst;
        return inst;
    }

    bool KindRegistry::has_cpp(const std::string& name) const {
        return KindRegistryCpp::instance().has(name);
    }

    bool KindRegistry::has_python(const std::string& name) const {
        return KindRegistryPython::instance().has(name);
    }

    std::vector<std::string> KindRegistry::kinds() const {
        std::vector<std::string> result;

        // Add C++ kinds
        for (const auto& name : KindRegistryCpp::instance().kinds()) {
            result.push_back(name);
        }

        // Add Python kinds (if not already present)
        for (const auto& name : KindRegistryPython::instance().kinds()) {
            bool found = false;
            for (const auto& existing : result) {
                if (existing == name) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                result.push_back(name);
            }
        }

        return result;
    }

    void KindRegistry::register_cpp(const std::string& name,
                                    std::function<tc_value(const std::any&)> serialize,
                                    std::function<std::any(const tc_value*, void*)> deserialize) {
        KindRegistryCpp::instance().register_kind(name, serialize, deserialize);
    }

    void KindRegistry::register_python(const std::string& name, nb::object serialize, nb::object deserialize) {
        KindRegistryPython::instance().register_kind(name, serialize, deserialize);
    }

    void KindRegistry::unregister_python(const std::string& name) {
        KindRegistryPython::instance().unregister_kind(name);
        KindRegistryPython::instance().unregister_type_mappings_for_kind(name);
    }

    tc_value KindRegistry::serialize_cpp(const std::string& kind_name, const std::any& value) const {
        return KindRegistryCpp::instance().serialize(kind_name, value);
    }

    std::any KindRegistry::deserialize_cpp(const std::string& kind_name, const tc_value* data, void* context) const {
        return KindRegistryCpp::instance().deserialize(kind_name, data, context);
    }

    nb::object KindRegistry::serialize_python(const std::string& kind_name, nb::object obj) const {
        return KindRegistryPython::instance().serialize(kind_name, obj);
    }

    nb::object KindRegistry::deserialize_python(const std::string& kind_name, nb::object data) const {
        return KindRegistryPython::instance().deserialize(kind_name, data);
    }

    nb::object KindRegistry::deserialize_python(const std::string& kind_name, nb::object data, void* context) const {
        return KindRegistryPython::instance().deserialize(kind_name, data, context);
    }

    void KindRegistry::register_type(nb::handle type, const std::string& kind_name) {
        KindRegistryPython::instance().register_type(type, kind_name);
    }

    std::string KindRegistry::kind_for_object(nb::handle obj) const {
        return KindRegistryPython::instance().kind_for_object(obj);
    }

    void KindRegistry::clear_python() {
        KindRegistryPython::instance().clear();
    }

    KindRegistryCpp& KindRegistry::cpp() {
        return KindRegistryCpp::instance();
    }
    const KindRegistryCpp& KindRegistry::cpp() const {
        return KindRegistryCpp::instance();
    }

    KindRegistryPython& KindRegistry::python() {
        return KindRegistryPython::instance();
    }
    const KindRegistryPython& KindRegistry::python() const {
        return KindRegistryPython::instance();
    }

} // namespace tc
