#include "../src/scene_resource_fields.hpp"
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <termin/tc_scene.hpp>

namespace nb = nanobind;

namespace termin {
    namespace {
        tc_graphics_resource reference(nb::handle value) {
            if (nb::isinstance<TcMaterial>(value))
                return resource_ref(nb::cast<const TcMaterial&>(value));
            if (nb::isinstance<TcMesh>(value))
                return resource_ref(nb::cast<const TcMesh&>(value));
            if (nb::isinstance<TcTexture>(value))
                return resource_ref(nb::cast<const TcTexture&>(value));
            throw nb::type_error("Expected TcMesh, TcMaterial or TcTexture");
        }

        nb::object wrap(tc_graphics_resource ref) {
            switch (ref.kind) {
            case TC_GRAPHICS_MESH:
                return nb::cast(TcMesh(ref.handle));
            case TC_GRAPHICS_MATERIAL:
                return nb::cast(TcMaterial(ref.handle));
            case TC_GRAPHICS_TEXTURE:
                return nb::cast(TcTexture(ref.handle));
            }
            throw nb::type_error("Unknown resource registry");
        }

        bool inspect_python(nb::handle object, const char* type, tc_resource_set* set) {
            return detail::visit_resource_fields(
                type, object.ptr(), tc::TypeBackend::Python, [set](const auto& adapter, bool list, const auto& raw) {
                    auto add = [&](nb::handle item) {
                        if (item.is_none())
                            return true;
                        auto ref = reference(item);
                        return adapter.kind == ref.kind &&
                               (tc_handle_is_invalid(ref.handle) || tc_resource_set_add(set, ref));
                    };
                    const auto& value = std::any_cast<const nb::object&>(raw);
                    if (!list || value.is_none())
                        return add(value);
                    for (auto item : nb::borrow<nb::iterable>(value))
                        if (!add(item))
                            return false;
                    return true;
                });
        }

        bool collect_python(tc_component* component, tc_resource_set* set, bool inspect_only) {
            nb::gil_scoped_acquire gil;
            if (!component->body)
                return false;
            nb::handle obj(static_cast<PyObject*>(component->body));
            try {
                if (!inspect_only) {
                    nb::object method = nb::getattr(obj, "collect_resources", nb::none());
                    if (!method.is_none()) {
                        nb::object result = method();
                        for (auto item : nb::borrow<nb::iterable>(result))
                            if (!tc_resource_set_add(set, reference(item)))
                                return false;
                        return true;
                    }
                }
                return inspect_python(obj, tc_component_type_name(component), set);
            } catch (const std::exception& e) {
                tc_log(TC_LOG_ERROR, "[resources] Python %s: %s", tc_component_type_name(component), e.what());
                return false;
            }
        }
    } // namespace

    void bind_scene_resources(nb::module_& m) {
        detail::install_python_resource_collector(collect_python);
        nb::module_::import_("termin.base._base_native");
        nb::class_<ResourcePreload>(m, "ResourcePreload")
            .def_prop_ro("status", &ResourcePreload::status)
            .def_prop_ro("error", &ResourcePreload::error)
            .def("wait", &ResourcePreload::wait, nb::call_guard<nb::gil_scoped_release>())
            .def("cancel", &ResourcePreload::cancel)
            .def(
                "on_complete",
                [](ResourcePreload& op, nb::callable callback) {
                    auto* fn = new nb::callable(std::move(callback));
                    if (!tc_resource_preload_on_complete(
                            op.get(),
                            [](tc_resource_load_result result, void* user) {
                                nb::gil_scoped_acquire gil;
                                std::unique_ptr<nb::callable> owned(static_cast<nb::callable*>(user));
                                try {
                                    (*owned)(result);
                                } catch (const std::exception& e) {
                                    tc_log(TC_LOG_ERROR, "[resources] Python preload callback failed: %s", e.what());
                                }
                            },
                            fn)) {
                        delete fn;
                        throw nb::value_error("Preload already has a callback");
                    }
                },
                nb::arg("callback"));
        nb::class_<ResourceSet>(m, "ResourceSet")
            .def(nb::init<>())
            .def("__len__", &ResourceSet::size)
            .def("__contains__",
                 [](const ResourceSet& set, nb::handle value) {
                     return tc_resource_set_contains(set.get(), reference(value));
                 })
            .def("add",
                 [](ResourceSet& set, nb::handle value) {
                     if (!tc_resource_set_add(set.get(), reference(value)))
                         throw nb::value_error("Cannot retain an invalid resource");
                 })
            .def("discard",
                 [](ResourceSet& set, nb::handle value) { tc_resource_set_remove(set.get(), reference(value)); })
            .def("__iter__", [](const ResourceSet& set) {
                nb::list snapshot;
                for (size_t i = 0; i < set.size(); ++i)
                    snapshot.append(wrap(set.at(i)));
                return snapshot.attr("__iter__")();
            });
        m.def("preload_resources", &preload_resources, nb::arg("resources"));
        m.def(
            "collect_scene_resources",
            [](const TcSceneRef& scene) { return collect_scene_resources(scene.handle()); },
            nb::arg("scene"));
        m.def(
            "collect_inspect_resources",
            [](nb::handle component) {
                ResourceSet result;
                auto type = nb::cast<std::string>(component.attr("type_name")());
                if (tc_component_registry_get_kind(type.c_str()) != TC_PYTHON_COMPONENT ||
                    !inspect_python(component, type.c_str(), result.get()))
                    throw nb::value_error("Cannot collect inspect fields of this Python component");
                return result;
            },
            nb::arg("component"));
    }
} // namespace termin
