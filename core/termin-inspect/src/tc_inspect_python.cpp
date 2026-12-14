// tc_inspect_python.cpp - InspectRegistryPythonExt implementation
// Python-specific extensions for tc_inspect

#include "inspect/tc_inspect_python.hpp"

#include "inspect/tc_kind_python.hpp"
#include <optional>
#include <tcbase/tc_log.hpp>

namespace tc {

    namespace {

        std::optional<nb::object> python_attr(nb::handle object, const char* name) {
            PyObject* value = PyObject_GetAttrString(object.ptr(), name);
            if (value) {
                return nb::steal<nb::object>(value);
            }
            if (PyErr_ExceptionMatches(PyExc_AttributeError)) {
                PyErr_Clear();
                return std::nullopt;
            }
            throw nb::python_error();
        }

    } // namespace

    static bool python_inspect_has_type(const char* type_name, void* ctx) {
        (void)ctx;
        if (!type_name)
            return false;
        InspectRegistry& reg = InspectRegistry::instance();
        return reg.has_type(type_name) && reg.get_type_backend(type_name) == TypeBackend::Python;
    }

    static const char* python_inspect_get_parent(const char* type_name, void* ctx) {
        (void)ctx;
        return InspectRegistry::instance().get_type_parent_symbol(type_name ? type_name : "");
    }

    static size_t python_inspect_field_count(const char* type_name, void* ctx) {
        (void)ctx;
        return InspectRegistry::instance().all_fields_count(type_name ? type_name : "");
    }

    static bool python_inspect_get_field(const char* type_name, size_t index, tc_field_info* out, void* ctx) {
        (void)ctx;
        const InspectFieldInfo* info =
            InspectRegistry::instance().get_field_by_index(type_name ? type_name : "", index);
        if (!info)
            return false;
        info->fill_c_info(out);
        return true;
    }

    static bool python_inspect_find_field(const char* type_name, const char* path, tc_field_info* out, void* ctx) {
        (void)ctx;
        const InspectFieldInfo* info =
            InspectRegistry::instance().find_field(type_name ? type_name : "", path ? path : "");
        if (!info)
            return false;
        info->fill_c_info(out);
        return true;
    }

    static tc_value python_inspect_get(void* obj, const char* type_name, const char* path, void* ctx) {
        (void)ctx;
        nb::gil_scoped_acquire gil;
        try {
            return InspectRegistry::instance().get_tc_value(obj, type_name ? type_name : "", path ? path : "");
        } catch (const std::exception& e) {
            tc::Log::error(e,
                           "[Inspect] Python get failed for type '%s' field '%s'",
                           type_name ? type_name : "",
                           path ? path : "");
        }
        return tc_value_nil();
    }

    static bool
    python_inspect_set(void* obj, const char* type_name, const char* path, tc_value value, void* context, void* ctx) {
        (void)ctx;
        nb::gil_scoped_acquire gil;
        try {
            const bool applied = InspectRegistry::instance().set_tc_value(
                obj, type_name ? type_name : "", path ? path : "", value, context);
            if (!applied) {
                tc_log(TC_LOG_ERROR,
                       "[Inspect] Python setter rejected value for type '%s' field '%s'",
                       type_name ? type_name : "",
                       path ? path : "");
            }
            return applied;
        } catch (const std::exception& e) {
            tc::Log::error(e,
                           "[Inspect] Python set failed for type '%s' field '%s'",
                           type_name ? type_name : "",
                           path ? path : "");
        }
        return false;
    }

    static void python_inspect_action(void* obj, const char* type_name, const char* path, void* ctx) {
        (void)ctx;
        nb::gil_scoped_acquire gil;
        try {
            InspectContext inspect_context;
            InspectRegistry::instance().action_field(
                obj, type_name ? type_name : "", path ? path : "", inspect_context);
        } catch (const std::exception& e) {
            tc::Log::error(e,
                           "[Inspect] Python action failed for type '%s' field '%s'",
                           type_name ? type_name : "",
                           path ? path : "");
        }
    }

    static tc_value python_inspect_get_type_metadata(const char* type_name, void* ctx) {
        (void)ctx;
        return InspectRegistry::instance().type_metadata(type_name ? type_name : "");
    }

    void init_python_inspect_vtable() {
        static tc_inspect_lang_vtable python_vtable = {python_inspect_has_type,
                                                       python_inspect_get_parent,
                                                       python_inspect_field_count,
                                                       python_inspect_get_field,
                                                       python_inspect_find_field,
                                                       python_inspect_get,
                                                       python_inspect_set,
                                                       python_inspect_action,
                                                       python_inspect_get_type_metadata,
                                                       nullptr};

        tc_inspect_set_lang_vtable(TC_INSPECT_LANG_PYTHON, &python_vtable);
    }

    InspectFacetBuilder InspectRegistryPythonExt::build_python_fields(const std::string& type_name,
                                                                      nb::dict fields_dict) {
        InspectFacetBuilder builder(type_name);
        if (!builder.set_backend(TypeBackend::Python)) {
            throw std::runtime_error(builder.error());
        }

        for (auto item : fields_dict) {
            std::string field_name = nb::cast<std::string>(item.first);
            nb::object field_obj = nb::borrow<nb::object>(item.second);

            InspectFieldInfo info;
            info.type_name = type_name;

            // Extract attributes
            info.path = field_name;
            if (auto attr = python_attr(field_obj, "path"); attr && !attr->is_none()) {
                info.path = nb::cast<std::string>(*attr);
            }

            info.label = field_name;
            if (auto attr = python_attr(field_obj, "label"); attr && !attr->is_none()) {
                info.label = nb::cast<std::string>(*attr);
            }

            info.kind = "float";
            if (auto attr = python_attr(field_obj, "kind")) {
                info.kind = nb::cast<std::string>(*attr);
            }

            if (auto attr = python_attr(field_obj, "min"); attr && !attr->is_none()) {
                info.min = nb::cast<double>(*attr);
            }
            if (auto attr = python_attr(field_obj, "max"); attr && !attr->is_none()) {
                info.max = nb::cast<double>(*attr);
            }
            if (auto attr = python_attr(field_obj, "step"); attr && !attr->is_none()) {
                info.step = nb::cast<double>(*attr);
            } else {
                info.step = default_inspect_step(info.kind);
            }

            // is_serializable (default true, can be set via is_serializable=False or legacy non_serializable=True)
            if (auto attr = python_attr(field_obj, "is_serializable")) {
                info.is_serializable = nb::cast<bool>(*attr);
            } else if (auto legacy_attr = python_attr(field_obj, "non_serializable")) {
                info.is_serializable = !nb::cast<bool>(*legacy_attr);
            }

            // is_inspectable (default true)
            if (auto attr = python_attr(field_obj, "is_inspectable")) {
                info.is_inspectable = nb::cast<bool>(*attr);
            }

            // Choices for enum
            if (auto attr = python_attr(field_obj, "choices"); attr && !attr->is_none()) {
                for (auto c : *attr) {
                    nb::tuple t = nb::cast<nb::tuple>(c);
                    if (t.size() >= 2) {
                        EnumChoice choice;
                        // Convert value to string (handles ints, enums, strings)
                        nb::object val_obj = nb::borrow<nb::object>(t[0]);
                        if (nb::isinstance<nb::str>(val_obj)) {
                            choice.value = nb::cast<std::string>(val_obj);
                        } else if (nb::isinstance<nb::int_>(val_obj)) {
                            choice.value = std::to_string(nb::cast<int64_t>(val_obj));
                        } else {
                            // Fallback: use Python str()
                            choice.value = nb::cast<std::string>(nb::str(val_obj));
                        }
                        choice.label = nb::cast<std::string>(t[1]);
                        info.choices.push_back(choice);
                    }
                }
            }

            // Action for button — wrap Python callable into unified action
            if (auto attr = python_attr(field_obj, "action"); attr && !attr->is_none()) {
                nb::object py_action = *attr;
                info.action = [py_action](void* obj, const InspectContext&) {
                    if (!obj)
                        return;
                    nb::object py_obj = nb::borrow<nb::object>(nb::handle(static_cast<PyObject*>(obj)));
                    py_action(py_obj);
                };
            }

            // Custom getter/setter from Python InspectField
            nb::object py_getter = nb::none();
            nb::object py_setter = nb::none();
            if (auto attr = python_attr(field_obj, "getter"); attr && !attr->is_none()) {
                py_getter = *attr;
            }
            if (auto attr = python_attr(field_obj, "setter"); attr && !attr->is_none()) {
                py_setter = *attr;
            }

            std::string path_copy = info.path;
            std::string kind_copy = info.kind;

            auto read = [path_copy, py_getter](void* obj) -> nb::object {
                // obj is PyObject* for Python types
                nb::object py_obj = nb::borrow<nb::object>(nb::handle(static_cast<PyObject*>(obj)));

                nb::object result;
                if (!py_getter.is_none()) {
                    result = py_getter(py_obj);
                } else {
                    // Use getattr for path resolution
                    result = py_obj;
                    size_t start = 0, end;
                    while ((end = path_copy.find('.', start)) != std::string::npos) {
                        result = nb::getattr(result, path_copy.substr(start, end - start).c_str());
                        start = end + 1;
                    }
                    result = nb::getattr(result, path_copy.substr(start).c_str());
                }

                return result;
            };
            info.raw_getter = read;
            info.getter = [read, kind_copy](void* obj) -> tc_value {
                nb::object result = read(obj);
                // Serialize through kind handler if available
                ensure_list_handler(kind_copy);
                auto& py_reg = KindRegistryPython::instance();
                if (py_reg.has(kind_copy)) {
                    result = py_reg.serialize(kind_copy, result);
                }
                return nb_to_tc_value(result);
            };

            info.setter = [path_copy, kind_copy, py_setter](void* obj, tc_value value, void* context) {
                try {
                    // obj is PyObject* for Python types
                    nb::object py_obj = nb::borrow<nb::object>(nb::handle(static_cast<PyObject*>(obj)));

                    // Convert tc_value to Python object
                    nb::object py_value = tc_value_to_nb(&value);

                    // Deserialize through kind handler if available
                    ensure_list_handler(kind_copy);
                    auto& py_reg = KindRegistryPython::instance();
                    if (py_reg.has(kind_copy)) {
                        py_value = py_reg.deserialize(kind_copy, py_value, context);
                    }

                    if (!py_setter.is_none()) {
                        py_setter(py_obj, py_value);
                        return true;
                    }

                    // Use setattr for path resolution
                    nb::object target = py_obj;
                    std::vector<std::string> parts;
                    size_t start = 0, end;
                    while ((end = path_copy.find('.', start)) != std::string::npos) {
                        parts.push_back(path_copy.substr(start, end - start));
                        start = end + 1;
                    }
                    parts.push_back(path_copy.substr(start));

                    for (size_t i = 0; i < parts.size() - 1; ++i) {
                        target = nb::getattr(target, parts[i].c_str());
                    }
                    nb::setattr(target, parts.back().c_str(), py_value);
                    return true;
                } catch (const std::exception& e) {
                    tc::Log::warn(e, "[Inspect] Python setter error for field '%s'", path_copy.c_str());
                    return false;
                }
            };

            if (!builder.add_field(std::move(info))) {
                throw std::runtime_error(builder.error());
            }
        }

        return builder;
    }

    nb::object InspectRegistryPythonExt::get(InspectRegistry& reg,
                                             void* obj,
                                             const std::string& type_name,
                                             const std::string& field_path) {
        const InspectFieldInfo* f = reg.find_field(type_name, field_path);
        if (!f) {
            throw nb::attribute_error(("Field not found: " + field_path).c_str());
        }
        if (!f->getter) {
            throw nb::type_error(("No getter for field: " + field_path).c_str());
        }
        tc_value val = f->getter(obj);
        nb::object result = tc_value_to_nb(&val);
        tc_value_free(&val);
        return result;
    }

    void InspectRegistryPythonExt::set(InspectRegistry& reg,
                                       void* obj,
                                       const std::string& type_name,
                                       const std::string& field_path,
                                       nb::object value,
                                       void* context) {
        const InspectFieldInfo* f = reg.find_field(type_name, field_path);
        if (!f) {
            throw nb::attribute_error(("Field not found: " + field_path).c_str());
        }
        if (!f->setter) {
            throw nb::type_error(("No setter for field: " + field_path).c_str());
        }
        tc_value val = nb_to_tc_value(value);
        const bool applied = f->setter(obj, val, context);
        tc_value_free(&val);
        if (!applied) {
            throw nb::value_error(("Setter rejected value for field: " + field_path).c_str());
        }
    }

    void InspectRegistryPythonExt::deserialize_all_py(
        InspectRegistry& reg, void* obj, const std::string& type_name, const nb::dict& data, void* context) {
        for (const auto& f : reg.all_fields(type_name)) {
            if (!f.is_serializable)
                continue;
            if (!f.setter)
                continue;

            nb::str key(f.path.c_str());
            if (!data.contains(key))
                continue;

            nb::object field_data = data[key];
            if (field_data.is_none())
                continue;

            tc_value val = nb_to_tc_value(field_data);
            f.setter(obj, val, context);
            tc_value_free(&val);
        }
    }

    void InspectRegistryPythonExt::deserialize_component_fields_over_python(InspectRegistry& reg,
                                                                            void* ptr,
                                                                            nb::object obj,
                                                                            const std::string& type_name,
                                                                            const nb::dict& data,
                                                                            void* context) {
        // For C++ components ptr is the object, for Python components obj.ptr() is used
        void* target = (reg.get_type_backend(type_name) == TypeBackend::Cpp) ? ptr : obj.ptr();
        deserialize_all_py(reg, target, type_name, data, context);
    }

} // namespace tc
