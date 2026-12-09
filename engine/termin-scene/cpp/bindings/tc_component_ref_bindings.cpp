// tc_component_ref_bindings.cpp - TcComponentRef class binding
#include <termin/bindings/entity_helpers.hpp>
#include <termin/bindings/tc_component_ref_bindings.hpp>

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>

#include "core/tc_component.h"
#include "inspect/tc_inspect.h"
#include "inspect/tc_inspect_component_adapter.h"
#include "inspect/tc_inspect_context.h"
#include "inspect/tc_inspect_python.hpp"
#include "inspect/tc_kind_python.hpp"
#include <cstring>
#include <stdexcept>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component.hpp>
#include <termin/entity/entity.hpp>
#include <termin/tc_scene.hpp>

namespace nb = nanobind;

namespace termin {

    // Non-owning reference to a tc_component - allows working with components
    // without requiring Python bindings for their specific type
    class TcComponentRef {
    public:
        tc_component* _c = nullptr;

        TcComponentRef() = default;
        explicit TcComponentRef(tc_component* c)
            : _c(c) {}

        bool valid() const {
            return _c != nullptr;
        }

        const char* type_name() const {
            return _c ? tc_component_type_name(_c) : "";
        }

        bool enabled() const {
            return tc_component_get_enabled(_c);
        }
        void set_enabled(bool v) {
            tc_component_set_enabled(_c, v);
        }

        bool active_in_editor() const {
            return tc_component_get_active_in_editor(_c);
        }
        void set_active_in_editor(bool v) {
            tc_component_set_active_in_editor(_c, v);
        }

        std::string display_name() const {
            return _c ? tc_component_get_display_name(_c) : "";
        }

        void set_display_name(const std::string& v) {
            if (_c)
                tc_component_set_display_name(_c, v.c_str());
        }

        std::string source_id() const {
            return _c ? tc_component_get_source_id(_c) : "";
        }

        void set_source_id(const std::string& value) {
            if (_c)
                tc_component_set_source_id(_c, value.c_str());
        }

        // is_drawable moved to termin-render bindings

        // Call on_destroy via vtable
        void on_destroy() {
            tc_component_on_destroy(_c);
        }

        tc_component_kind kind() const {
            return _c ? _c->kind : TC_CXX_COMPONENT;
        }

        // Try to get typed Python object (may return None if no bindings available)
        nb::object to_python() const {
            if (!_c)
                return nb::none();
            try {
                return tc_component_to_python(_c);
            } catch (const std::runtime_error& e) {
                tc::Log::debug("[TcComponentRef] no typed Python projection for %s: %s", type_name(), e.what());
                return nb::none();
            }
        }

        // Get owner entity
        Entity entity() const {
            if (!_c || !tc_entity_handle_valid(_c->owner))
                return Entity();
            return Entity(_c->owner);
        }

        // Serialize component data using tc_inspect
        nb::object serialize_data() const {
            if (!_c)
                return nb::none();

            tc_value v = serialize_component_data(_c);
            nb::object result = tc_value_to_py(&v);
            tc_value_free(&v);
            return result;
        }

        // Full serialize (type + data)
        nb::object serialize() const {
            if (!_c)
                return nb::none();

            // Special case for UnknownComponent
            const char* tname = type_name();
            if (tname && strcmp(tname, "UnknownComponent") == 0 && _c->kind == TC_CXX_COMPONENT) {
                CxxComponent* cxx = CxxComponent::from_tc(_c);
                if (cxx) {
                    tc_value orig_type = tc_inspect_get(cxx, "UnknownComponent", "original_type");
                    tc_value orig_data = tc_inspect_get(cxx, "UnknownComponent", "original_data");

                    nb::dict result;
                    result["source_id"] = source_id();
                    if (orig_type.type == TC_VALUE_STRING && orig_type.data.s && orig_type.data.s[0]) {
                        result["type"] = orig_type.data.s;
                    } else {
                        result["type"] = "UnknownComponent";
                    }
                    result["data"] = tc_value_to_py(&orig_data);

                    tc_value_free(&orig_type);
                    tc_value_free(&orig_data);
                    return result;
                }
            }

            // For Python components, check if they have a custom serialize method
            if (_c->native_language == TC_LANGUAGE_PYTHON && _c->body) {
                nb::object py_obj = nb::borrow<nb::object>(reinterpret_cast<PyObject*>(_c->body));
                if (nb::hasattr(py_obj, "serialize")) {
                    nb::object result = py_obj.attr("serialize")();
                    if (!result.is_none()) {
                        return result;
                    }
                }
            }

            nb::dict result;
            result["source_id"] = source_id();
            result["type"] = type_name();
            result["data"] = serialize_data();
            return result;
        }

        // Deserialize data into component with explicit scene context
        void deserialize_data(nb::object data, TcSceneRef scene = TcSceneRef()) {
            tc_scene_handle scene_handle = scene.handle();
            if (!_c) {
                tc::Log::warn("[Inspect] deserialize_data called on invalid component reference");
                return;
            }
            if (data.is_none()) {
                tc::Log::warn("[Inspect] deserialize_data called with None data for %s", tc_component_type_name(_c));
                return;
            }

            if (nb::isinstance<nb::dict>(data)) {
                nb::dict dict = nb::cast<nb::dict>(data);
                if (dict.contains("source_id") && !dict["source_id"].is_none()) {
                    set_source_id(nb::cast<std::string>(dict["source_id"]));
                }
                if (dict.contains("display_name") && !dict["display_name"].is_none()) {
                    set_display_name(nb::cast<std::string>(dict["display_name"]));
                }
                if (dict.contains("enabled") && !dict["enabled"].is_none()) {
                    set_enabled(nb::cast<bool>(dict["enabled"]));
                }
                if (dict.contains("active_in_editor") && !dict["active_in_editor"].is_none()) {
                    set_active_in_editor(nb::cast<bool>(dict["active_in_editor"]));
                }
            }

            if (_c->kind == TC_CXX_COMPONENT) {
                CxxComponent* cxx = CxxComponent::from_tc(_c);
                if (!cxx) {
                    tc::Log::warn("[Inspect] deserialize_data: null C++ object for %s", tc_component_type_name(_c));
                    return;
                }
                tc_value v = py_to_tc_value(data);
                cxx->deserialize_data(&v, scene_handle);
                tc_value_free(&v);
                return;
            } else {
                void* obj_ptr = _c->body;
                if (!obj_ptr) {
                    tc::Log::warn("[Inspect] deserialize_data: null object pointer for %s", tc_component_type_name(_c));
                    return;
                }
                tc_value v = py_to_tc_value(data);
                tc_scene_inspect_context inspect_ctx = tc_scene_inspect_context_make(scene_handle);
                tc_inspect_deserialize(obj_ptr, tc_component_type_name(_c), &v, &inspect_ctx);
                tc_value_free(&v);
            }
        }

        nb::object field_value_or_throw(const std::string& field_name) const {
            if (!_c) {
                throw std::runtime_error("Cannot read field '" + field_name + "' from an invalid component reference");
            }
            if (field_name == "display_name") {
                return nb::str(tc_component_get_display_name(_c));
            }
            if (field_name == "enabled") {
                return nb::bool_(_c->enabled);
            }
            if (field_name == "active_in_editor") {
                return nb::bool_(_c->active_in_editor);
            }

            void* obj_ptr = nullptr;
            if (_c->kind == TC_CXX_COMPONENT) {
                obj_ptr = CxxComponent::from_tc(_c);
            } else {
                obj_ptr = _c->body;
            }
            if (!obj_ptr) {
                throw std::runtime_error("Component '" + std::string(type_name()) + "' has no inspectable object");
            }

            return tc::InspectRegistry_get(
                tc::InspectRegistry::instance(), obj_ptr, tc_component_type_name(_c), field_name);
        }

        // Get field value by name, preserving the historical optional lookup contract.
        nb::object get_field(const std::string& field_name) const {
            if (!_c)
                return nb::none();

            try {
                return field_value_or_throw(field_name);
            } catch (const std::exception& e) {
                tc::Log::debug("[TcComponentRef] get_field(%s) on %s failed: %s",
                               field_name.c_str(),
                               tc_component_type_name(_c),
                               e.what());
                return nb::none();
            } catch (...) {
                tc::Log::debug("[TcComponentRef] get_field(%s) on %s failed with unknown exception",
                               field_name.c_str(),
                               tc_component_type_name(_c));
                return nb::none();
            }
        }

        // Strict field lookup for scripts where a missing field is an automation error.
        nb::object require_field(const std::string& field_name) const {
            try {
                return field_value_or_throw(field_name);
            } catch (const std::exception& e) {
                tc::Log::error(
                    "[TcComponentRef] require_field(%s) on %s failed: %s", field_name.c_str(), type_name(), e.what());
                throw;
            } catch (...) {
                tc::Log::error("[TcComponentRef] require_field(%s) on %s failed with unknown exception",
                               field_name.c_str(),
                               type_name());
                throw std::runtime_error("Failed to read required field '" + field_name + "' from component '" +
                                         std::string(type_name()) + "'");
            }
        }

    private:
        bool apply_field(const std::string& field_name, nb::object value, TcSceneRef scene) {
            if (field_name == "display_name") {
                set_display_name(nb::cast<std::string>(value));
                return true;
            }
            if (field_name == "enabled") {
                set_enabled(nb::cast<bool>(value));
                return true;
            }
            if (field_name == "active_in_editor") {
                set_active_in_editor(nb::cast<bool>(value));
                return true;
            }

            nb::object to_convert = value;

            // Check if value type is registered in kind system
            auto& kinds = tc::KindRegistry::instance();
            std::string kind = kinds.kind_for_object(value);
            if (!kind.empty()) {
                nb::object serialized = kinds.serialize_python(kind, value);
                if (!serialized.is_none()) {
                    to_convert = serialized;
                }
            }

            tc_value v = py_to_tc_value(to_convert);
            tc_scene_inspect_context inspect_ctx = tc_scene_inspect_context_make(scene.handle());
            const bool applied = (v.type != TC_VALUE_NIL || to_convert.is_none()) &&
                tc_component_inspect_set_checked(_c, field_name.c_str(), v, &inspect_ctx);
            tc_value_free(&v);
            return applied;
        }

    public:
        void set_field(const std::string& field_name, nb::object value, TcSceneRef scene) {
            if (_c && !value.is_none()) {
                (void)apply_field(field_name, value, scene);
            }
        }

        void set_field_checked(const std::string& field_name, nb::object value, TcSceneRef scene) {
            try {
                if (!_c) {
                    throw std::invalid_argument("invalid component reference");
                }
                if (field_name.empty() || field_name.find('\0') != std::string::npos) {
                    throw std::invalid_argument("field name must be nonempty and contain no NUL characters");
                }
                if (!tc_scene_handle_valid(scene.handle())) {
                    scene = entity().scene();
                }
                if (apply_field(field_name, value, scene)) {
                    return;
                }
                tc_field_info field{};
                if (!tc_inspect_find_field_info(type_name(), field_name.c_str(), &field)) {
                    throw std::invalid_argument("unknown inspect field");
                }
                const auto* native_field = tc::InspectRegistry::instance().find_field(type_name(), field_name);
                if (native_field && !native_field->setter) {
                    throw std::invalid_argument("field is read-only");
                }
                throw std::invalid_argument("setter rejected the value (kind '" +
                                            std::string(field.kind) + "')");
            } catch (const std::exception& error) {
                const std::string message = "Cannot set field '" + field_name + "' on component '" +
                                            type_name() + "': " + error.what();
                tc::Log::error("[TcComponentRef] %s", message.c_str());
                throw nb::value_error(message.c_str());
            }
        }

        void action_field(const std::string& field_name) {
            if (!_c)
                return;

            void* obj_ptr = (_c->kind == TC_CXX_COMPONENT) ? static_cast<void*>(CxxComponent::from_tc(_c)) : _c->body;
            if (!obj_ptr)
                return;

            tc::InspectContext inspect_ctx;
            tc::InspectRegistry::instance().action_field(obj_ptr, tc_component_type_name(_c), field_name, inspect_ctx);
        }

        bool operator==(const TcComponentRef& other) const {
            return _c == other._c;
        }
        bool operator!=(const TcComponentRef& other) const {
            return _c != other._c;
        }
    };

    void bind_tc_component_ref(nb::module_& m) {
        nb::enum_<tc_component_kind>(m, "TcComponentKind")
            .value("CXX", TC_CXX_COMPONENT)
            .value("PYTHON", TC_PYTHON_COMPONENT);

        nb::class_<TcComponentRef>(m, "TcComponentRef")
            .def(nb::init<>())
            .def(
                "__init__",
                [](TcComponentRef& self, uintptr_t ptr) {
                    new (&self) TcComponentRef(reinterpret_cast<tc_component*>(ptr));
                },
                nb::arg("ptr"))
            .def("__bool__", &TcComponentRef::valid)
            .def_prop_ro("valid", &TcComponentRef::valid)
            .def("__eq__", &TcComponentRef::operator==)
            .def("__ne__", &TcComponentRef::operator!=)
            .def("__repr__",
                 [](const TcComponentRef& self) {
                     if (!self.valid())
                         return std::string("<TcComponentRef: invalid>");
                     return std::string("<TcComponentRef: ") + self.type_name() + ">";
                 })
            .def_prop_ro("type_name", &TcComponentRef::type_name)
            .def_prop_rw("source_id", &TcComponentRef::source_id, &TcComponentRef::set_source_id)
            .def_prop_rw("enabled", &TcComponentRef::enabled, &TcComponentRef::set_enabled)
            .def_prop_rw("active_in_editor", &TcComponentRef::active_in_editor, &TcComponentRef::set_active_in_editor)
            .def_prop_rw("display_name", &TcComponentRef::display_name, &TcComponentRef::set_display_name)
            // is_drawable moved to termin-render bindings
            .def_prop_ro("tc_component_ptr",
                         [](TcComponentRef& self) -> uintptr_t { return reinterpret_cast<uintptr_t>(self._c); })
            .def("on_destroy", &TcComponentRef::on_destroy, "Call on_destroy lifecycle method")
            .def_prop_ro("kind", &TcComponentRef::kind)
            .def_prop_ro("entity", &TcComponentRef::entity)
            .def("to_python",
                 &TcComponentRef::to_python,
                 "Try to get typed Python component object. Returns None if no bindings available.")
            .def("serialize", &TcComponentRef::serialize, "Serialize component to dict with 'type' and 'data' keys.")
            .def("serialize_data", &TcComponentRef::serialize_data, "Serialize component data (fields only) to dict.")
            .def(
                "deserialize_data",
                [](TcComponentRef& self, nb::object data, std::optional<TcSceneRef> scene) {
                    self.deserialize_data(data, scene.value_or(TcSceneRef{}));
                },
                nb::arg("data"),
                nb::arg("scene").none() = nb::none(),
                "Deserialize data dict into component fields. Pass scene for resolution.")
            .def("get_field",
                 &TcComponentRef::get_field,
                 nb::arg("field_name"),
                 "Get field value by name. Returns None if field not found.")
            .def("require_field",
                 &TcComponentRef::require_field,
                 nb::arg("field_name"),
                 "Get field value by name. Raises and logs when the field cannot be read.")
            .def(
                "set_field",
                [](TcComponentRef& self,
                   const std::string& field_name,
                   nb::object value,
                   std::optional<TcSceneRef> scene) {
                    self.set_field(field_name, value, scene.value_or(TcSceneRef{}));
                },
                nb::arg("field_name"),
                nb::arg("value"),
                nb::arg("scene").none() = nb::none(),
                "Set field value by name.")
            .def(
                "set_field_checked",
                [](TcComponentRef& self,
                   const std::string& field_name,
                   nb::object value,
                   std::optional<TcSceneRef> scene) {
                    self.set_field_checked(field_name, value, scene.value_or(TcSceneRef{}));
                },
                nb::arg("field_name"),
                nb::arg("value").none(),
                nb::arg("scene").none() = nb::none(),
                "Set a field or raise ValueError. Uses the owner's scene unless scene is supplied.")
            .def("action_field",
                 &TcComponentRef::action_field,
                 nb::arg("field_name"),
                 "Invoke an inspect action field by name.");
    }

} // namespace termin
