#include "core/tc_component.h"
#include <termin/entity/component_registry_python.hpp>

#include <cstring>

#include <inspect/tc_inspect_python.hpp>
#include <tcbase/tc_log.hpp>

namespace termin {

    namespace nb = nanobind;

    constexpr const char* kPythonClassProjectionBinding = "termin.python.component_class_projection";

    struct PythonComponentFactoryContext {
        nb::object cls;
        std::string type_name;
    };

    static void destroy_python_component_factory_context(void* context) {
        if (!context)
            return;
        nb::gil_scoped_acquire gil;
        delete static_cast<PythonComponentFactoryContext*>(context);
    }

    // Python component factory trampoline
    static bool python_component_factory(void* context, const void*, void* out_result) {
        auto* factory = static_cast<PythonComponentFactoryContext*>(context);
        if (!factory || !out_result) {
            tc::Log::error("python_component_factory: invalid owned factory context");
            return false;
        }
        *static_cast<tc_component**>(out_result) = nullptr;
        // Native components can request a Python dependency from a detached engine loop.
        nb::gil_scoped_acquire gil;
        try {
            nb::object py_obj = factory->cls();
            uintptr_t ptr = nb::cast<uintptr_t>(py_obj.attr("c_component_ptr")());
            tc_component* tc = reinterpret_cast<tc_component*>(ptr);
            if (!tc) {
                tc::Log::error("python_component_factory: %s returned null c_component_ptr",
                               factory->type_name.c_str());
                return false;
            }
            Py_INCREF(py_obj.ptr());
            tc->factory_retained = true;
            *static_cast<tc_component**>(out_result) = tc;
            return true;
        } catch (const nb::python_error& e) {
            tc::Log::error(e, "python_component_factory: failed to create %s", factory->type_name.c_str());
            PyErr_Clear();
        }

        return false;
    }

    bool ComponentRegistryPython::register_python(const std::string& name,
                                                  nb::object cls,
                                                  const std::string& owner,
                                                  const char* parent,
                                                  nb::dict fields,
                                                  nb::dict metadata,
                                                  const std::string& category,
                                                  const std::string& display_name,
                                                  nb::list requirements,
                                                  nb::list capabilities) {
        if (tc_component_registry_has(name.c_str()) &&
            tc_component_registry_get_kind(name.c_str()) == TC_CXX_COMPONENT) {
            tc::Log::error("[ComponentRegistry] refusing Python registration for native component %s", name.c_str());
            return false;
        }
        if (owner.empty()) {
            tc::Log::error("[ComponentRegistry] refusing ownerless Python component %s", name.c_str());
            return false;
        }
        const char* existing_owner = tc_runtime_type_registry_get_owner(name.c_str());
        const bool allow_same_owner_replacement = existing_owner && owner == existing_owner;
        if (tc_component_registry_has(name.c_str()) && !allow_same_owner_replacement) {
            tc::Log::error("[ComponentRegistry] refusing duplicate Python component registration for %s", name.c_str());
            return false;
        }

        auto* factory_context = new PythonComponentFactoryContext{std::move(cls), name};
        tc_runtime_owned_factory factory = tc_runtime_owned_factory_make(
            python_component_factory, factory_context, destroy_python_component_factory_context);

        ComponentTypeDescriptorBuilder descriptor(
            name.c_str(), owner.c_str(), parent, factory, TC_PYTHON_COMPONENT, false, allow_same_owner_replacement);
        descriptor.runtime_binding(kPythonClassProjectionBinding, factory_context, nullptr);
        descriptor.category(category).display_name(display_name);
        for (nb::handle item : requirements) {
            descriptor.require(nb::cast<std::string>(item));
        }
        for (nb::handle item : capabilities) {
            descriptor.capability(nb::cast<tc_component_cap_id>(item));
        }
        auto inspect = tc::build_python_inspect_facet(name, std::move(fields));
        tc_value metadata_value = tc::nb_to_tc_value(std::move(metadata));
        const bool metadata_ok = inspect.set_metadata(&metadata_value);
        tc_value_free(&metadata_value);
        if (!metadata_ok)
            return false;
        descriptor.set_inspect(std::move(inspect));
        return descriptor.commit();
    }

    bool ComponentRegistryPython::unregister_python(const std::string& name) {
        if (!tc_component_registry_has(name.c_str()))
            return true;
        if (tc_component_registry_get_kind(name.c_str()) != TC_PYTHON_COMPONENT) {
            tc::Log::error("[ComponentRegistry] refusing Python unregister for native component %s", name.c_str());
            return false;
        }
        return tc_runtime_type_registry_unregister_type_with_context(name.c_str(), nullptr);
    }

    tc_component* ComponentRegistryPython::create_tc_component(const std::string& name) {
        return tc_component_registry_create(name.c_str());
    }

    nb::object ComponentRegistryPython::get_class(const std::string& name) {
        void* context = tc_runtime_type_registry_get_binding(name.c_str(), kPythonClassProjectionBinding);
        if (context) {
            return static_cast<PythonComponentFactoryContext*>(context)->cls;
        }
        return nb::none();
    }

    bool ComponentRegistryPython::bind_class_projection(const std::string& name, nb::object cls) {
        if (!tc_component_registry_has(name.c_str())) {
            tc::Log::error("[ComponentRegistry] cannot bind Python projection for unknown component %s", name.c_str());
            return false;
        }
        if (!PyType_Check(cls.ptr())) {
            tc::Log::error("[ComponentRegistry] Python projection for %s is not a class", name.c_str());
            return false;
        }
        auto* projection = new PythonComponentFactoryContext{std::move(cls), name};
        return tc_runtime_type_registry_set_binding(
            name.c_str(), kPythonClassProjectionBinding, projection, destroy_python_component_factory_context);
    }

    void ComponentRegistryPython::clear_class_projections() {
        size_t count = tc_component_registry_type_count();
        for (size_t i = 0; i < count; ++i) {
            const char* name = tc_component_registry_type_at(i);
            if (name && tc_component_registry_get_kind(name) == TC_CXX_COMPONENT) {
                tc_runtime_type_registry_remove_binding(name, kPythonClassProjectionBinding);
            }
        }
    }

    std::vector<std::string> ComponentRegistryPython::list_python() {
        std::vector<std::string> result;
        size_t count = tc_component_registry_type_count();
        for (size_t i = 0; i < count; i++) {
            const char* name = tc_component_registry_type_at(i);
            if (name && tc_component_registry_get_kind(name) == TC_PYTHON_COMPONENT) {
                result.push_back(name);
            }
        }
        std::sort(result.begin(), result.end());
        return result;
    }

} // namespace termin
