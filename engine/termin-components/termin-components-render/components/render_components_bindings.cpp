#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/set.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/unordered_map.h>
#include <nanobind/stl/vector.h>

#include <tgfx/tgfx_material_handle.hpp>

#include <algorithm>
#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <tcbase/trent/json.h>
#include <termin/bindings/entity_helpers.hpp>
#include <termin/camera/camera.hpp>
#include <termin/camera/camera_component.hpp>
#include <termin/lighting/light_component.hpp>
#include <termin/lighting/light_probe_volume.hpp>
#include <termin/render/depth_pass.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/line_renderer.hpp>
#include <termin/render/material_pass.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/normal_pass.hpp>
#include <termin/render/skeleton_controller.hpp>
#include <termin/render/skinned_mesh_renderer.hpp>
#include <termin/render/sprite_animation_clip.hpp>
#include <termin/render/sprite_animator_2d.hpp>
#include <termin/render/sprite_asset.hpp>
#include <termin/render/sprite_renderer_2d.hpp>
#include <termin/render/world_text_component.hpp>
#include <termin/xr/xr_interaction_components.hpp>
#include <termin/xr/xr_origin_component.hpp>
#include <termin/xr/xr_thumbstick_locomotion_component.hpp>

#include "orbit_camera_bindings.hpp"
#include "tile_map_bindings.hpp"

namespace nb = nanobind;

namespace termin {

    static void validate_world_text_phase(const std::string& mark) {
        if (!mark.empty() && !tc_phase_name_is_valid(mark.data(), mark.size()))
            throw nb::value_error(("invalid text phase name (maximum " + std::to_string(TC_PHASE_MARK_MAX - 1) +
                                   " ASCII characters)").c_str());
    }

    template <typename T> void init_pass_from_python(T* self, const char* type_name) {
        self->link_to_type_registry(type_name);
        nb::object wrapper = nb::cast(self, nb::rv_policy::reference);
        self->set_language_body(wrapper.ptr(), TC_LANGUAGE_PYTHON);
    }

    template <typename T> nb::object init_pass_from_deserialize(T* pass, const char* type_name) {
        pass->link_to_type_registry(type_name);
        nb::object wrapper = nb::cast(pass, nb::rv_policy::take_ownership);
        pass->set_language_body(wrapper.ptr(), TC_LANGUAGE_PYTHON);
        return wrapper;
    }

    static Rect2i tuple_to_rect(nb::tuple rect_py) {
        Rect2i rect;
        rect.x = nb::cast<int>(rect_py[0]);
        rect.y = nb::cast<int>(rect_py[1]);
        rect.width = nb::cast<int>(rect_py[2]);
        rect.height = nb::cast<int>(rect_py[3]);
        return rect;
    }

    static tc_scene_handle object_to_scene_handle(nb::object scene_py) {
        if (scene_py.is_none())
            return TC_SCENE_HANDLE_INVALID;
        return nb::cast<tc_scene_handle>(scene_py.attr("scene_handle")());
    }

    template <typename T> void bind_cxx_component_common(nb::class_<T, CxxComponent>& binding) {
        binding.def("__init__", [](nb::handle self) { cxx_component_init<T>(self); })
            .def("c_component_ptr",
                 [](T& component) -> uintptr_t { return reinterpret_cast<uintptr_t>(component.c_component()); })
            .def("_cxx_component_ptr",
                 [](T& component) -> uintptr_t { return reinterpret_cast<uintptr_t>(&component); })
            .def_static("_from_c_component_ptr",
                        [](uintptr_t ptr) -> nb::object {
                            if (ptr == 0)
                                return nb::none();
                            tc_component* tc = reinterpret_cast<tc_component*>(ptr);
                            if (tc->native_language == TC_LANGUAGE_PYTHON && tc->body) {
                                return nb::borrow<nb::object>(reinterpret_cast<PyObject*>(tc->body));
                            }
                            CxxComponent* cxx = CxxComponent::from_tc(tc);
                            if (!cxx)
                                return nb::none();
                            return nb::cast(static_cast<T*>(cxx), nb::rv_policy::reference);
                        })
            .def_static("_from_cxx_component_ptr", [](uintptr_t ptr) -> nb::object {
                if (ptr == 0)
                    return nb::none();
                return nb::cast(reinterpret_cast<T*>(ptr), nb::rv_policy::reference);
            });
    }

    static void set_material_from_python(MaterialPass& pass, nb::object material_obj) {
        if (material_obj.is_none()) {
            pass.material = TcMaterial();
            return;
        }

        if (nb::isinstance<nb::dict>(material_obj)) {
            nb::dict material_ref = nb::cast<nb::dict>(material_obj);
            std::string uuid;
            std::string name;

            if (material_ref.contains("uuid")) {
                nb::object uuid_obj = nb::borrow<nb::object>(material_ref["uuid"]);
                if (nb::isinstance<nb::str>(uuid_obj)) {
                    uuid = nb::cast<std::string>(uuid_obj);
                    TcMaterial material = TcMaterial::from_uuid(uuid);
                    if (material.is_valid()) {
                        pass.material = material;
                        return;
                    }
                }
            }

            if (material_ref.contains("name")) {
                nb::object name_obj = nb::borrow<nb::object>(material_ref["name"]);
                if (nb::isinstance<nb::str>(name_obj)) {
                    name = nb::cast<std::string>(name_obj);
                    TcMaterial material = TcMaterial::from_name(name);
                    if (material.is_valid()) {
                        pass.material = material;
                        return;
                    }
                }
            }

            tc::Log::error(
                "[render_components] Material reference not found: uuid=%s name=%s", uuid.c_str(), name.c_str());
            pass.material = TcMaterial();
            return;
        }

        if (nb::isinstance<nb::str>(material_obj)) {
            try {
                nb::module_ assets_mod = nb::module_::import_("termin_assets");
                nb::object rm = assets_mod.attr("get_resource_manager")();
                if (rm.is_none()) {
                    tc::Log::error("[render_components] Resource manager is not configured");
                    pass.material = TcMaterial();
                    return;
                }
                nb::object material = rm.attr("get_material")(material_obj);
                if (material.is_none()) {
                    tc::Log::error("[render_components] Material '%s' not found",
                                   nb::cast<std::string>(material_obj).c_str());
                    pass.material = TcMaterial();
                    return;
                }
                pass.material = nb::cast<TcMaterial>(material);
                return;
            } catch (const std::exception& e) {
                tc::Log::error("[render_components] Failed to resolve material: %s", e.what());
                pass.material = TcMaterial();
                return;
            }
        }

        try {
            pass.material = nb::cast<TcMaterial>(material_obj);
        } catch (const std::exception& e) {
            tc::Log::error("[render_components] Failed to assign material: %s", e.what());
            pass.material = TcMaterial();
        }
    }

    static tc_vec3 tc_vec3_from_vec3(const Vec3& value) {
        return tc_vec3{
            value.x,
            value.y,
            value.z,
        };
    }

    static std::vector<tc_vec3> tc_vec3_list_from_vec3_list(const std::vector<Vec3>& points) {
        std::vector<tc_vec3> result;
        result.reserve(points.size());
        for (const Vec3& point : points) {
            result.push_back(tc_vec3_from_vec3(point));
        }
        return result;
    }

    static nb::list tc_vec3_list_to_python(const std::vector<tc_vec3>& points) {
        nb::list result;
        for (const tc_vec3& point : points) {
            result.append(Vec3{point.x, point.y, point.z});
        }
        return result;
    }

} // namespace termin

using namespace termin;

NB_MODULE(_components_render_native, m) {
    m.doc() = "Native render components bindings";

    nb::module_::import_("termin.base._geom_native");
    nb::module_::import_("termin.graphics._graphics_native");
    nb::module_::import_("termin.mesh._mesh_native");
    nb::module_::import_("termin.scene._scene_native");
    nb::module_::import_("termin.lighting._lighting_native");
    nb::module_::import_("termin.materials._materials_native");
    nb::module_::import_("termin.render._render_native");
    nb::module_::import_("termin.render_framework._render_framework_native");
    nb::module_::import_("termin.skeleton_components._components_skeleton_native");
    nb::module_::import_("termin.display._display_native");
    nb::module_::import_("termin.viewport._viewport_native");
    nb::module_::import_("termin.base._base_native");

    tc::init_cpp_inspect_vtable();

    nb::class_<SpriteAnimationFrame>(m, "SpriteAnimationFrame")
        .def(nb::init<std::string, double, std::string>(), nb::arg("sprite_uuid"), nb::arg("duration"), nb::arg("event") = "")
        .def_ro("sprite_uuid", &SpriteAnimationFrame::sprite_uuid)
        .def_ro("duration", &SpriteAnimationFrame::duration)
        .def_ro("event", &SpriteAnimationFrame::event);
    m.def("parse_sprite_animation_clip", [](const std::string& text) {
        return parse_sprite_animation_clip(nos::json::parse(text));
    }, nb::arg("text"));

    nb::class_<TcSpriteAnimationClip>(m, "TcSpriteAnimationClip")
        .def_static("declare", &TcSpriteAnimationClip::declare, nb::arg("uuid"), nb::arg("name"), nb::arg("source_path") = "")
        .def_static("from_uuid", &TcSpriteAnimationClip::from_uuid, nb::arg("uuid"))
        .def("load_json", &TcSpriteAnimationClip::load_json, nb::arg("text"))
        .def("update", &TcSpriteAnimationClip::update, nb::arg("frames"))
        .def("unload", &TcSpriteAnimationClip::unload)
        .def_prop_ro("is_valid", &TcSpriteAnimationClip::is_valid)
        .def_prop_ro("is_loaded", &TcSpriteAnimationClip::is_loaded)
        .def_prop_ro("version", &TcSpriteAnimationClip::version)
        .def_prop_ro("uuid", [](const TcSpriteAnimationClip& self) -> std::string {
            return self.is_valid() ? self.get()->uuid : "";
        })
        .def_prop_ro("frames", [](const TcSpriteAnimationClip& self) {
            return self.is_loaded() ? self.get()->frames : std::vector<SpriteAnimationFrame>{};
        });

    nb::enum_<SpriteSampling>(m, "SpriteSampling")
        .value("Linear", SpriteSampling::Linear)
        .value("Nearest", SpriteSampling::Nearest);

    nb::class_<SpriteRegion>(m, "SpriteRegion")
        .def(nb::init<>())
        .def(nb::init<int32_t, int32_t, int32_t, int32_t>())
        .def_rw("x", &SpriteRegion::x)
        .def_rw("y", &SpriteRegion::y)
        .def_rw("width", &SpriteRegion::width)
        .def_rw("height", &SpriteRegion::height);

    nb::class_<TcSpriteAsset>(m, "TcSpriteAsset")
        .def(nb::init<>())
        .def_static("declare", &TcSpriteAsset::declare, nb::arg("uuid"), nb::arg("name"), nb::arg("source_path") = "")
        .def_static("from_uuid", &TcSpriteAsset::from_uuid)
        .def("update",
             &TcSpriteAsset::update,
             nb::arg("texture_uuid"),
             nb::arg("region"),
             nb::arg("source_width"),
             nb::arg("source_height"),
             nb::arg("pivot_x") = 0.5f,
             nb::arg("pivot_y") = 0.5f,
             nb::arg("pixels_per_unit") = 100.0f,
             nb::arg("sampling") = SpriteSampling::Linear)
        .def("unload", &TcSpriteAsset::unload)
        .def_static("clear_registry_for_tests", &TcSpriteAsset::clear_registry_for_tests)
        .def_prop_ro("is_valid", &TcSpriteAsset::is_valid)
        .def_prop_ro("is_loaded", &TcSpriteAsset::is_loaded)
        .def_prop_ro("uuid", [](const TcSpriteAsset& self) { return std::string(self.uuid()); })
        .def_prop_ro("name", [](const TcSpriteAsset& self) { return std::string(self.name()); })
        .def_prop_ro("version", &TcSpriteAsset::version);

    m.attr("CameraProjection") = nb::module_::import_("termin.base._geom_native").attr("CameraProjection");

    nb::class_<Camera>(m, "Camera")
        .def(nb::init<>())
        .def_rw("projection_type", &Camera::projection_type)
        .def_rw("near", &Camera::near)
        .def_rw("far", &Camera::far)
        .def_rw("fov_y", &Camera::fov_y)
        .def_rw("aspect", &Camera::aspect)
        .def_rw("ortho_left", &Camera::ortho_left)
        .def_rw("ortho_right", &Camera::ortho_right)
        .def_rw("ortho_bottom", &Camera::ortho_bottom)
        .def_rw("ortho_top", &Camera::ortho_top)
        .def_static("perspective",
                    &Camera::perspective,
                    nb::arg("fov_y_rad"),
                    nb::arg("aspect"),
                    nb::arg("near") = 0.1,
                    nb::arg("far") = 100.0)
        .def_static("perspective_deg",
                    &Camera::perspective_deg,
                    nb::arg("fov_y_deg"),
                    nb::arg("aspect"),
                    nb::arg("near") = 0.1,
                    nb::arg("far") = 100.0)
        .def_static("orthographic",
                    &Camera::orthographic,
                    nb::arg("left"),
                    nb::arg("right"),
                    nb::arg("bottom"),
                    nb::arg("top"),
                    nb::arg("near") = 0.1,
                    nb::arg("far") = 100.0)
        .def("projection_matrix", &Camera::projection_matrix)
        .def_static("view_matrix", &Camera::view_matrix, nb::arg("position"), nb::arg("rotation"))
        .def_static(
            "view_matrix_look_at",
            [](const Vec3& eye, const Vec3& target, std::optional<Vec3> up) {
                return Camera::view_matrix_look_at(eye, target, up.value_or(Vec3::unit_z()));
            },
            nb::arg("eye"),
            nb::arg("target"),
            nb::arg("up").none() = nb::none())
        .def("set_aspect", &Camera::set_aspect, nb::arg("aspect"))
        .def("set_fov", &Camera::set_fov, nb::arg("fov_rad"))
        .def("set_fov_deg", &Camera::set_fov_deg, nb::arg("fov_deg"))
        .def("get_fov_deg", &Camera::get_fov_deg)
        .def("__repr__", [](const Camera& cam) -> std::string {
            if (cam.projection_type == CameraProjection::Perspective) {
                return "<Camera perspective fov=" + std::to_string(cam.get_fov_deg()) + "deg>";
            }
            return "<Camera orthographic>";
        });

    nb::class_<CameraComponent, CxxComponent>(m, "CameraComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<CameraComponent>(self); })
        .def_prop_rw(
            "projection_type", &CameraComponent::get_projection_type_str, &CameraComponent::set_projection_type_str)
        .def_rw("near", &CameraComponent::near_clip)
        .def_rw("far", &CameraComponent::far_clip)
        .def_prop_rw(
            "near_clip",
            [](CameraComponent& c) { return c.near_clip; },
            [](CameraComponent& c, double v) { c.near_clip = v; })
        .def_prop_rw(
            "far_clip",
            [](CameraComponent& c) { return c.far_clip; },
            [](CameraComponent& c, double v) { c.far_clip = v; })
        .def_prop_rw("fov_mode", &CameraComponent::get_fov_mode_str, &CameraComponent::set_fov_mode_str)
        .def_rw("fov_x", &CameraComponent::fov_x)
        .def_rw("fov_y", &CameraComponent::fov_y)
        .def_prop_rw("fov_x_degrees", &CameraComponent::get_fov_x_degrees, &CameraComponent::set_fov_x_degrees)
        .def_prop_rw("fov_y_degrees", &CameraComponent::get_fov_y_degrees, &CameraComponent::set_fov_y_degrees)
        .def_rw("aspect", &CameraComponent::aspect)
        .def("set_aspect", &CameraComponent::set_aspect, nb::arg("aspect"))
        .def_rw("ortho_size", &CameraComponent::ortho_size)
        .def_rw("pixel_perfect", &CameraComponent::pixel_perfect)
        .def_rw("logical_width", &CameraComponent::logical_width)
        .def_rw("logical_height", &CameraComponent::logical_height)
        .def_rw("pixels_per_unit", &CameraComponent::pixels_per_unit)
        .def_rw("layer_mask", &CameraComponent::layer_mask)
        .def_rw("render_category_mask", &CameraComponent::render_category_mask)
        .def("get_view_matrix", &CameraComponent::get_view_matrix)
        .def("get_projection_matrix", &CameraComponent::get_projection_matrix)
        .def("view_matrix", &CameraComponent::get_view_matrix)
        .def("projection_matrix", &CameraComponent::get_projection_matrix)
        .def("get_position", &CameraComponent::get_position)
        .def(
            "add_viewport",
            [](CameraComponent& c, nb::object viewport) {
                auto h = nb::cast<std::tuple<uint32_t, uint32_t>>(viewport.attr("_viewport_handle")());
                tc_viewport_handle handle;
                handle.index = std::get<0>(h);
                handle.generation = std::get<1>(h);
                c.add_viewport(TcViewport(handle));
            },
            nb::arg("viewport"))
        .def(
            "remove_viewport",
            [](CameraComponent& c, nb::object viewport) {
                auto h = nb::cast<std::tuple<uint32_t, uint32_t>>(viewport.attr("_viewport_handle")());
                tc_viewport_handle handle;
                handle.index = std::get<0>(h);
                handle.generation = std::get<1>(h);
                c.remove_viewport(TcViewport(handle));
            },
            nb::arg("viewport"))
        .def(
            "has_viewport",
            [](CameraComponent& c, nb::object viewport) {
                auto h = nb::cast<std::tuple<uint32_t, uint32_t>>(viewport.attr("_viewport_handle")());
                tc_viewport_handle handle;
                handle.index = std::get<0>(h);
                handle.generation = std::get<1>(h);
                return c.has_viewport(TcViewport(handle));
            },
            nb::arg("viewport"))
        .def_prop_ro("viewport_count", &CameraComponent::viewport_count)
        .def("clear_viewports", &CameraComponent::clear_viewports)
        .def_prop_ro("viewport",
                     [](CameraComponent& c) -> nb::object {
                         if (c.viewport_count() == 0) {
                             return nb::none();
                         }
                         TcViewport vp = c.viewport_at(0);
                         if (!vp.is_valid()) {
                             return nb::none();
                         }
                         nb::module_ vp_native = nb::module_::import_("termin.viewport._viewport_native");
                         nb::object vp_class = vp_native.attr("Viewport");
                         auto h = std::make_tuple(vp.handle_.index, vp.handle_.generation);
                         return vp_class.attr("_from_handle")(h);
                     })
        .def(
            "try_screen_point_to_ray",
            [](CameraComponent& c, const Vec2& screen_point, const Rect2& viewport) -> std::optional<Ray3> {
                return c.try_screen_point_to_ray(screen_point, viewport);
            },
            nb::arg("screen_point"),
            nb::arg("viewport"))
        .def(
            "screen_point_to_ray",
            [](CameraComponent& c, const Vec2& screen_point, const Rect2& viewport) -> Ray3 {
                ScreenRayError error = ScreenRayError::None;
                const std::optional<Ray3> ray = c.try_screen_point_to_ray(screen_point, viewport, &error);
                if (!ray) {
                    const std::string message =
                        std::string("screen_point_to_ray failed: ") + screen_ray_error_message(error);
                    throw nb::value_error(message.c_str());
                }
                return *ray;
            },
            nb::arg("screen_point"),
            nb::arg("viewport"))
        .def(
            "try_project_world_point",
            [](CameraComponent& c, const Vec3& world_point, const Rect2& viewport)
                -> std::optional<ProjectedScreenPoint> { return c.try_project_world_point(world_point, viewport); },
            nb::arg("world_point"),
            nb::arg("viewport"))
        .def("c_component_ptr",
             [](CameraComponent& c) -> uintptr_t { return reinterpret_cast<uintptr_t>(c.c_component()); })
        .def("_cxx_component_ptr", [](CameraComponent& c) -> uintptr_t { return reinterpret_cast<uintptr_t>(&c); })
        .def_static("_from_c_component_ptr",
                    [](uintptr_t ptr) -> nb::object {
                        if (ptr == 0) {
                            return nb::none();
                        }

                        tc_component* tc = reinterpret_cast<tc_component*>(ptr);
                        if (tc->native_language == TC_LANGUAGE_PYTHON && tc->body) {
                            return nb::borrow<nb::object>(reinterpret_cast<PyObject*>(tc->body));
                        }
                        if (tc->kind != TC_CXX_COMPONENT) {
                            return nb::none();
                        }

                        CxxComponent* cxx = CxxComponent::from_tc(tc);
                        if (!cxx) {
                            return nb::none();
                        }

                        return nb::cast(static_cast<CameraComponent*>(cxx), nb::rv_policy::reference);
                    })
        .def_static("_from_cxx_component_ptr", [](uintptr_t ptr) -> nb::object {
            if (ptr == 0) {
                return nb::none();
            }
            auto* cxx = reinterpret_cast<CameraComponent*>(ptr);
            return nb::cast(cxx, nb::rv_policy::reference);
        });

    m.def(
        "PerspectiveCameraComponent",
        [](double fov_degrees, double aspect, double near, double far) {
            // Use the Python constructor so entity retention and the wrapper
            // share the same lifetime through cxx_component_init.
            nb::object camera = nb::type<CameraComponent>()();
            auto* cam = nb::inst_ptr<CameraComponent>(camera);
            cam->set_fov_x_degrees(fov_degrees);
            cam->fov_mode = FovMode::FixHorizontal;
            cam->aspect = aspect;
            cam->near_clip = near;
            cam->far_clip = far;
            cam->projection_type = CameraProjection::Perspective;
            return camera;
        },
        nb::arg("fov_degrees") = 60.0,
        nb::arg("aspect") = 1.0,
        nb::arg("near") = 0.1,
        nb::arg("far") = 100.0);

    m.def(
        "OrthographicCameraComponent",
        [](double ortho_size, double aspect, double near, double far) {
            nb::object camera = nb::type<CameraComponent>()();
            auto* cam = nb::inst_ptr<CameraComponent>(camera);
            cam->ortho_size = ortho_size;
            cam->aspect = aspect;
            cam->near_clip = near;
            cam->far_clip = far;
            cam->projection_type = CameraProjection::Orthographic;
            return camera;
        },
        nb::arg("ortho_size") = 5.0,
        nb::arg("aspect") = 1.0,
        nb::arg("near") = 0.1,
        nb::arg("far") = 100.0);

    bind_orbit_camera_controller(m);
    bind_tile_map(m);

    nb::class_<XrOriginComponent, CxxComponent>(m, "XrOriginComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<XrOriginComponent>(self); })
        .def_prop_rw(
            "reference_space", &XrOriginComponent::get_reference_space_str, &XrOriginComponent::set_reference_space_str)
        .def_prop_rw("reference_alignment",
                     &XrOriginComponent::get_reference_alignment_str,
                     &XrOriginComponent::set_reference_alignment_str)
        .def_rw("near", &XrOriginComponent::near_clip)
        .def_rw("far", &XrOriginComponent::far_clip)
        .def_prop_rw(
            "near_clip",
            [](XrOriginComponent& c) { return c.near_clip; },
            [](XrOriginComponent& c, double v) { c.near_clip = v; })
        .def_prop_rw(
            "far_clip",
            [](XrOriginComponent& c) { return c.far_clip; },
            [](XrOriginComponent& c, double v) { c.far_clip = v; })
        .def_rw("layer_mask", &XrOriginComponent::layer_mask)
        .def("c_component_ptr",
             [](XrOriginComponent& c) -> uintptr_t { return reinterpret_cast<uintptr_t>(c.c_component()); })
        .def("_cxx_component_ptr", [](XrOriginComponent& c) -> uintptr_t { return reinterpret_cast<uintptr_t>(&c); })
        .def_static("_from_c_component_ptr",
                    [](uintptr_t ptr) -> nb::object {
                        if (ptr == 0) {
                            return nb::none();
                        }

                        tc_component* tc = reinterpret_cast<tc_component*>(ptr);
                        if (tc->native_language == TC_LANGUAGE_PYTHON && tc->body) {
                            return nb::borrow<nb::object>(reinterpret_cast<PyObject*>(tc->body));
                        }
                        if (tc->kind != TC_CXX_COMPONENT) {
                            return nb::none();
                        }

                        CxxComponent* cxx = CxxComponent::from_tc(tc);
                        if (!cxx) {
                            return nb::none();
                        }

                        return nb::cast(static_cast<XrOriginComponent*>(cxx), nb::rv_policy::reference);
                    })
        .def_static("_from_cxx_component_ptr", [](uintptr_t ptr) -> nb::object {
            if (ptr == 0) {
                return nb::none();
            }
            auto* cxx = reinterpret_cast<XrOriginComponent*>(ptr);
            return nb::cast(cxx, nb::rv_policy::reference);
        });

    nb::class_<XrThumbstickLocomotionComponent, CxxComponent>(m, "XrThumbstickLocomotionComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<XrThumbstickLocomotionComponent>(self); })
        .def_rw("input_device_id", &XrThumbstickLocomotionComponent::input_device_id)
        .def_prop_rw("move_hand",
                     &XrThumbstickLocomotionComponent::get_move_hand_str,
                     &XrThumbstickLocomotionComponent::set_move_hand_str)
        .def_prop_rw("move_frame",
                     &XrThumbstickLocomotionComponent::get_move_frame_str,
                     &XrThumbstickLocomotionComponent::set_move_frame_str)
        .def_rw("move_speed", &XrThumbstickLocomotionComponent::move_speed)
        .def_rw("speed_multiplier", &XrThumbstickLocomotionComponent::speed_multiplier)
        .def_rw("deadzone", &XrThumbstickLocomotionComponent::deadzone)
        .def_rw("normalize_diagonal", &XrThumbstickLocomotionComponent::normalize_diagonal)
        .def_rw("scale_after_deadzone", &XrThumbstickLocomotionComponent::scale_after_deadzone)
        .def_rw("invert_x", &XrThumbstickLocomotionComponent::invert_x)
        .def_rw("invert_y", &XrThumbstickLocomotionComponent::invert_y)
        .def_rw("continuous_turn_enabled", &XrThumbstickLocomotionComponent::continuous_turn_enabled)
        .def_prop_rw("turn_hand",
                     &XrThumbstickLocomotionComponent::get_turn_hand_str,
                     &XrThumbstickLocomotionComponent::set_turn_hand_str)
        .def_rw("turn_speed_degrees", &XrThumbstickLocomotionComponent::turn_speed_degrees)
        .def_rw("turn_deadzone", &XrThumbstickLocomotionComponent::turn_deadzone)
        .def("c_component_ptr",
             [](XrThumbstickLocomotionComponent& c) -> uintptr_t {
                 return reinterpret_cast<uintptr_t>(c.c_component());
             })
        .def("_cxx_component_ptr",
             [](XrThumbstickLocomotionComponent& c) -> uintptr_t { return reinterpret_cast<uintptr_t>(&c); })
        .def_static("_from_c_component_ptr",
                    [](uintptr_t ptr) -> nb::object {
                        if (ptr == 0) {
                            return nb::none();
                        }

                        tc_component* tc = reinterpret_cast<tc_component*>(ptr);
                        if (tc->native_language == TC_LANGUAGE_PYTHON && tc->body) {
                            return nb::borrow<nb::object>(reinterpret_cast<PyObject*>(tc->body));
                        }
                        if (tc->kind != TC_CXX_COMPONENT) {
                            return nb::none();
                        }

                        CxxComponent* cxx = CxxComponent::from_tc(tc);
                        if (!cxx) {
                            return nb::none();
                        }

                        return nb::cast(static_cast<XrThumbstickLocomotionComponent*>(cxx), nb::rv_policy::reference);
                    })
        .def_static("_from_cxx_component_ptr", [](uintptr_t ptr) -> nb::object {
            if (ptr == 0) {
                return nb::none();
            }
            auto* cxx = reinterpret_cast<XrThumbstickLocomotionComponent*>(ptr);
            return nb::cast(cxx, nb::rv_policy::reference);
        });

    nb::class_<XrTrackedPoseComponent, CxxComponent> tracked_pose_binding(m, "XrTrackedPoseComponent");
    bind_cxx_component_common(tracked_pose_binding);
    tracked_pose_binding.def_rw("input_device_id", &XrTrackedPoseComponent::input_device_id)
        .def_prop_rw("hand", &XrTrackedPoseComponent::get_hand_str, &XrTrackedPoseComponent::set_hand_str)
        .def_prop_rw(
            "pose_kind", &XrTrackedPoseComponent::get_pose_kind_str, &XrTrackedPoseComponent::set_pose_kind_str)
        .def_prop_ro("tracking_active", &XrTrackedPoseComponent::tracking_active);

    nb::class_<XrGrabInteractableComponent, CxxComponent> interactable_binding(m, "XrGrabInteractableComponent");
    bind_cxx_component_common(interactable_binding);
    interactable_binding.def_rw("grab_radius", &XrGrabInteractableComponent::grab_radius)
        .def_rw("grabbable", &XrGrabInteractableComponent::grabbable)
        .def_prop_ro("grabbed", &XrGrabInteractableComponent::grabbed);

    nb::class_<XrDirectGrabInteractorComponent, CxxComponent> interactor_binding(m, "XrDirectGrabInteractorComponent");
    bind_cxx_component_common(interactor_binding);
    interactor_binding.def_rw("reach", &XrDirectGrabInteractorComponent::reach)
        .def_rw("select_threshold", &XrDirectGrabInteractorComponent::select_threshold)
        .def_prop_ro("holding_object", &XrDirectGrabInteractorComponent::holding_object);

    nb::class_<XrRayInteractorComponent, CxxComponent> ray_interactor_binding(m, "XrRayInteractorComponent");
    bind_cxx_component_common(ray_interactor_binding);
    ray_interactor_binding.def_rw("max_distance", &XrRayInteractorComponent::max_distance)
        .def_rw("select_threshold", &XrRayInteractorComponent::select_threshold)
        .def_prop_ro("pointing", &XrRayInteractorComponent::pointing)
        .def_prop_ro("captured", &XrRayInteractorComponent::captured)
        .def_prop_ro("visible_ray_length", &XrRayInteractorComponent::visible_ray_length);

    nb::class_<MeshRenderer, Component>(m, "MeshRenderer")
        .def("__init__", [](nb::handle self) { cxx_component_init<MeshRenderer>(self); })
        .def(
            "__init__",
            [](nb::handle self, nb::object material_arg, bool cast_shadow, bool visible_in_camera, bool bake_static,
               float lightmap_scale) {
                cxx_component_init<MeshRenderer>(self);
                auto* cpp = nb::inst_ptr<MeshRenderer>(self);
                cpp->cast_shadow = cast_shadow;
                cpp->visible_in_camera = visible_in_camera;
                cpp->bake_static = bake_static;
                cpp->lightmap_scale = lightmap_scale;

                if (!material_arg.is_none()) {
                    if (nb::isinstance<TcMaterial>(material_arg)) {
                        cpp->material = nb::cast<TcMaterial>(material_arg);
                    } else if (nb::isinstance<nb::str>(material_arg)) {
                        cpp->set_material_by_name(nb::cast<std::string>(material_arg));
                    }
                }
            },
            nb::arg("material") = nb::none(),
            nb::arg("cast_shadow") = true,
            nb::kw_only(),
            nb::arg("visible_in_camera") = true,
            nb::arg("bake_static") = false,
            nb::arg("lightmap_scale") = 1.0f)
        .def_prop_rw(
            "material",
            [](MeshRenderer& self) -> TcMaterial& { return self.material; },
            [](MeshRenderer& self, const TcMaterial& v) { self.set_material(v); },
            nb::rv_policy::reference_internal)
        .def_rw("cast_shadow", &MeshRenderer::cast_shadow)
        .def_rw("contact_shadows", &MeshRenderer::contact_shadows)
        .def_rw("contact_shadow_radius", &MeshRenderer::contact_shadow_radius)
        .def_rw("visible_in_camera", &MeshRenderer::visible_in_camera)
        .def_rw("bake_static", &MeshRenderer::bake_static)
        .def_rw("lightmap_scale", &MeshRenderer::lightmap_scale)
        .def_rw("static_batching", &MeshRenderer::static_batching)
        .def_prop_rw(
            "_override_material",
            &MeshRenderer::override_material,
            &MeshRenderer::set_override_material)
        .def("get_material", &MeshRenderer::get_material)
        .def("get_base_material", &MeshRenderer::get_base_material)
        .def_prop_ro("material_slot_count", &MeshRenderer::material_slot_count)
        .def_prop_ro("materials", &MeshRenderer::get_material_slots)
        .def("get_material_for_slot", &MeshRenderer::get_material_for_slot, nb::arg("slot"))
        .def("get_material_for_submesh", &MeshRenderer::get_material_for_submesh, nb::arg("submesh_index"))
        .def("set_material_slot", &MeshRenderer::set_material_slot, nb::arg("slot"), nb::arg("material"))
        .def("create_material_slot_instance", &MeshRenderer::create_material_slot_instance,
             nb::arg("slot"), nb::arg("source"), nb::arg("name"))
        .def("set_material", &MeshRenderer::set_material)
        .def("set_material_by_name", &MeshRenderer::set_material_by_name)
        .def_prop_rw("override_material", &MeshRenderer::override_material, &MeshRenderer::set_override_material)
        .def("set_override_material", &MeshRenderer::set_override_material)
        .def("get_overridden_material", &MeshRenderer::get_overridden_material)
        .def_prop_ro("phase_mask", &MeshRenderer::get_phase_mask);

    nb::class_<SkinnedMeshRenderer, MeshRenderer>(m, "SkinnedMeshRenderer")
        .def("__init__", [](nb::handle self) { cxx_component_init<SkinnedMeshRenderer>(self); })
        .def(
            "__init__",
            [](nb::handle self, nb::object material_arg, SkeletonController* skeleton_controller, bool cast_shadow,
               bool visible_in_camera) {
                cxx_component_init<SkinnedMeshRenderer>(self);
                auto* cpp = nb::inst_ptr<SkinnedMeshRenderer>(self);
                cpp->cast_shadow = cast_shadow;
                cpp->visible_in_camera = visible_in_camera;

                if (!material_arg.is_none()) {
                    if (nb::isinstance<TcMaterial>(material_arg)) {
                        cpp->material = nb::cast<TcMaterial>(material_arg);
                    } else if (nb::isinstance<nb::str>(material_arg)) {
                        cpp->set_material_by_name(nb::cast<std::string>(material_arg));
                    }
                }

                if (skeleton_controller != nullptr) {
                    cpp->set_skeleton_controller(skeleton_controller);
                }
            },
            nb::arg("material") = nb::none(),
            nb::arg("skeleton_controller") = nullptr,
            nb::arg("cast_shadow") = true,
            nb::kw_only(),
            nb::arg("visible_in_camera") = true)
        .def_rw("_skeleton_controller", &SkinnedMeshRenderer::_skeleton_controller)
        .def_prop_rw("skeleton_controller",
                     &SkinnedMeshRenderer::skeleton_controller,
                     &SkinnedMeshRenderer::set_skeleton_controller,
                     nb::rv_policy::reference)
        .def("update_bone_matrices", &SkinnedMeshRenderer::update_bone_matrices)
        .def_ro("_bone_count", &SkinnedMeshRenderer::_bone_count)
        .def("get_bone_matrices_flat", [](SkinnedMeshRenderer& self) {
            if (self._bone_count == 0) {
                size_t shape[3] = {0, 4, 4};
                return nb::ndarray<nb::numpy, float>(nullptr, 3, shape);
            }

            size_t data_size = self._bone_count * 16;
            float* buf = new float[data_size];
            std::copy(self._bone_matrices_flat.data(), self._bone_matrices_flat.data() + data_size, buf);
            nb::capsule owner(buf, [](void* p) noexcept { delete[] static_cast<float*>(p); });
            size_t shape[3] = {static_cast<size_t>(self._bone_count), 4, 4};
            return nb::ndarray<nb::numpy, float>(buf, 3, shape, owner);
        });

    nb::class_<LineRenderer, Component>(m, "LineRenderer")
        .def("__init__", [](nb::handle self) { cxx_component_init<LineRenderer>(self); })
        .def(
            "__init__",
            [](nb::handle self,
               const std::vector<Vec3>& points,
               float width,
               nb::object material_arg,
               bool cast_shadow,
               int tube_sides) {
                cxx_component_init<LineRenderer>(self);
                auto* cpp = nb::inst_ptr<LineRenderer>(self);
                cpp->set_points(tc_vec3_list_from_vec3_list(points));
                cpp->set_width(width);
                cpp->set_cast_shadow(cast_shadow);
                cpp->set_tube_sides(tube_sides);
                if (!material_arg.is_none()) {
                    if (nb::isinstance<TcMaterial>(material_arg)) {
                        cpp->set_material(nb::cast<TcMaterial>(material_arg));
                    } else if (nb::isinstance<nb::str>(material_arg)) {
                        cpp->set_material_by_name(nb::cast<std::string>(material_arg));
                    } else {
                        throw nb::type_error("LineRenderer material must be a TcMaterial, string, or None");
                    }
                }
            },
            nb::arg("points") = std::vector<Vec3>{},
            nb::arg("width") = 0.1f,
            nb::arg("material") = nb::none(),
            nb::arg("cast_shadow") = false,
            nb::arg("tube_sides") = 6)
        .def_prop_rw(
            "points",
            [](LineRenderer& self) { return tc_vec3_list_to_python(self.points()); },
            [](LineRenderer& self, const std::vector<Vec3>& value) {
                self.set_points(tc_vec3_list_from_vec3_list(value));
            })
        .def_prop_rw(
            "width", [](LineRenderer& self) { return self.width; }, &LineRenderer::set_width)
        .def_prop_rw(
            "cast_shadow", [](LineRenderer& self) { return self.cast_shadow; }, &LineRenderer::set_cast_shadow)
        .def_prop_rw(
            "material",
            [](LineRenderer& self) -> TcMaterial& { return self.material; },
            [](LineRenderer& self, const TcMaterial& value) { self.set_material(value); },
            nb::rv_policy::reference_internal)
        .def_prop_rw(
            "tube_sides", [](LineRenderer& self) { return self.tube_sides; }, &LineRenderer::set_tube_sides)
        .def_prop_ro("is_drawable", [](LineRenderer&) { return true; })
        .def("set_points",
             [](LineRenderer& self, const std::vector<Vec3>& value) {
                 self.set_points(tc_vec3_list_from_vec3_list(value));
             })
        .def("clear_points", &LineRenderer::clear_points)
        .def("add_point", [](LineRenderer& self, const Vec3& value) { self.add_point(tc_vec3_from_vec3(value)); })
        .def("set_width", &LineRenderer::set_width)
        .def("set_cast_shadow", &LineRenderer::set_cast_shadow)
        .def("set_tube_sides", &LineRenderer::set_tube_sides)
        .def("set_material", &LineRenderer::set_material)
        .def("set_material_by_name", &LineRenderer::set_material_by_name)
        .def("get_material", [](LineRenderer& self) { return self.material; })
        .def_prop_ro("phase_mask", &LineRenderer::get_phase_mask);

    nb::enum_<WorldTextAnchor>(m, "WorldTextAnchor")
        .value("Left", WorldTextAnchor::Left)
        .value("Center", WorldTextAnchor::Center)
        .value("Right", WorldTextAnchor::Right)
        .export_values();

    nb::enum_<WorldTextOrientation>(m, "WorldTextOrientation")
        .value("Billboard", WorldTextOrientation::Billboard)
        .value("Fixed", WorldTextOrientation::Fixed)
        .export_values();

    nb::class_<WorldTextComponent, Component>(m, "WorldTextComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<WorldTextComponent>(self); })
        .def(
            "__init__",
            [](nb::handle self,
               const std::string& text,
               float size,
               std::optional<SrgbColor> color,
               WorldTextAnchor anchor,
               WorldTextOrientation orientation,
               const std::string& phase_mark,
               const std::string& font_path) {
                validate_world_text_phase(phase_mark);
                cxx_component_init<WorldTextComponent>(self);
                auto* cpp = nb::inst_ptr<WorldTextComponent>(self);
                cpp->set_text(text);
                cpp->set_size(size);
                cpp->set_anchor(anchor);
                cpp->set_orientation(orientation);
                cpp->set_phase_mark(phase_mark);
                cpp->set_font_path(font_path);
                if (color.has_value()) {
                    cpp->set_color(*color);
                }
            },
            nb::arg("text") = "",
            nb::arg("size") = 0.35f,
            nb::arg("color") = nb::none(),
            nb::arg("anchor") = WorldTextAnchor::Center,
            nb::arg("orientation") = WorldTextOrientation::Billboard,
            nb::arg("phase_mark") = "transparent",
            nb::arg("font_path") = "")
        .def_prop_rw(
            "text", [](WorldTextComponent& self) { return self.text; }, &WorldTextComponent::set_text)
        .def_prop_rw(
            "font_path", [](WorldTextComponent& self) { return self.font_path; }, &WorldTextComponent::set_font_path)
        .def_prop_rw(
            "phase_mark", [](WorldTextComponent& self) { return self.phase_mark; },
            [](WorldTextComponent& self, const std::string& mark) {
                validate_world_text_phase(mark);
                self.set_phase_mark(mark);
            })
        .def_prop_rw(
            "local_offset",
            [](WorldTextComponent& self) { return self.local_offset; },
            [](WorldTextComponent& self, const Vec3& value) { self.set_local_offset(value); })
        .def_prop_rw(
            "plane_normal",
            [](WorldTextComponent& self) { return self.plane_normal; },
            [](WorldTextComponent& self, const Vec3& value) { self.set_plane_normal(value); })
        .def_prop_rw(
            "text_up",
            [](WorldTextComponent& self) { return self.text_up; },
            [](WorldTextComponent& self, const Vec3& value) { self.set_text_up(value); })
        .def_prop_rw(
            "color",
            [](WorldTextComponent& self) { return self.color; },
            [](WorldTextComponent& self, SrgbColor value) { self.set_color(value); })
        .def_prop_rw(
            "size", [](WorldTextComponent& self) { return self.size; }, &WorldTextComponent::set_size)
        .def_prop_rw(
            "anchor", [](WorldTextComponent& self) { return self.anchor; }, &WorldTextComponent::set_anchor)
        .def_prop_rw("anchor_name", &WorldTextComponent::anchor_name, &WorldTextComponent::set_anchor_name)
        .def_prop_rw(
            "orientation",
            [](WorldTextComponent& self) { return self.orientation; },
            &WorldTextComponent::set_orientation)
        .def_prop_rw(
            "orientation_name", &WorldTextComponent::orientation_name, &WorldTextComponent::set_orientation_name)
        .def_prop_rw(
            "priority", [](WorldTextComponent& self) { return self.priority; }, &WorldTextComponent::set_priority)
        .def_prop_rw(
            "depth_test", [](WorldTextComponent& self) { return self.depth_test; }, &WorldTextComponent::set_depth_test)
        .def_prop_rw(
            "depth_write",
            [](WorldTextComponent& self) { return self.depth_write; },
            &WorldTextComponent::set_depth_write)
        .def_prop_rw(
            "blend", [](WorldTextComponent& self) { return self.blend; }, &WorldTextComponent::set_blend)
        .def_prop_rw(
            "cull", [](WorldTextComponent& self) { return self.cull; }, &WorldTextComponent::set_cull)
        .def_prop_ro("is_drawable", [](WorldTextComponent&) { return true; })
        .def_prop_ro("phase_mask", &WorldTextComponent::get_phase_mask);

    nb::class_<SpriteAnimator2D, Component>(m, "SpriteAnimator2D")
        .def("__init__", [](nb::handle self) { cxx_component_init<SpriteAnimator2D>(self); })
        .def_prop_rw("clip_uuid", &SpriteAnimator2D::clip_uuid, &SpriteAnimator2D::set_clip_uuid)
        .def_rw("autoplay", &SpriteAnimator2D::autoplay)
        .def_rw("loop", &SpriteAnimator2D::loop)
        .def_prop_rw("speed", &SpriteAnimator2D::speed, &SpriteAnimator2D::set_speed)
        .def_prop_ro("playing", &SpriteAnimator2D::playing)
        .def_prop_ro("current_frame", &SpriteAnimator2D::current_frame)
        .def_prop_ro("current_time", &SpriteAnimator2D::current_time)
        .def("play", &SpriteAnimator2D::play)
        .def("pause", &SpriteAnimator2D::pause)
        .def("stop", &SpriteAnimator2D::stop)
        .def("set_frame_event_callback", &SpriteAnimator2D::set_frame_event_callback, nb::arg("callback").none());

    nb::class_<SpriteRenderer2D, Component>(m, "SpriteRenderer2D")
        .def("__init__", [](nb::handle self) { cxx_component_init<SpriteRenderer2D>(self); })
        .def_prop_rw(
            "sprite_uuid",
            [](const SpriteRenderer2D& self) { return self.sprite_uuid; },
            &SpriteRenderer2D::set_sprite_uuid)
        .def_prop_rw(
            "tint", [](const SpriteRenderer2D& self) { return self.tint; }, &SpriteRenderer2D::set_tint)
        .def_prop_rw(
            "flip_x", [](const SpriteRenderer2D& self) { return self.flip_x; }, &SpriteRenderer2D::set_flip_x)
        .def_prop_rw(
            "flip_y", [](const SpriteRenderer2D& self) { return self.flip_y; }, &SpriteRenderer2D::set_flip_y)
        .def_prop_rw(
            "sorting_layer",
            [](const SpriteRenderer2D& self) { return self.sorting_layer; },
            &SpriteRenderer2D::set_sorting_layer)
        .def_prop_rw(
            "order_in_layer",
            [](const SpriteRenderer2D& self) { return self.order_in_layer; },
            &SpriteRenderer2D::set_order_in_layer)
        .def_prop_rw(
            "visible", [](const SpriteRenderer2D& self) { return self.visible; }, &SpriteRenderer2D::set_visible)
        .def_prop_ro("effective_sprite_uuid", &SpriteRenderer2D::effective_sprite_uuid)
        .def_prop_ro("world_bounds", &SpriteRenderer2D::world_bounds)
        .def_prop_ro("is_drawable", [](SpriteRenderer2D&) { return true; })
        .def_prop_ro("phase_mask", &SpriteRenderer2D::get_phase_mask);

    nb::class_<LightProbeVolume, CxxComponent> probe_volume(m, "LightProbeVolume");
    bind_cxx_component_common(probe_volume);
    probe_volume.def_rw("spacing", &LightProbeVolume::spacing)
        .def_rw("blend_distance", &LightProbeVolume::blend_distance)
        .def("world_bounds", &LightProbeVolume::world_bounds);

    nb::class_<LightComponent, CxxComponent>(m, "LightComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<LightComponent>(self); })
        .def_prop_rw("light_type", &LightComponent::get_light_type_str, &LightComponent::set_light_type_str)
        .def_prop_rw("bake_mode",
                     &LightComponent::get_bake_mode_str,
                     [](LightComponent& c, const std::string& mode) {
                         if (!c.set_bake_mode_str(mode))
                             throw nb::value_error("bake_mode must be 'dynamic', 'mixed' or 'baked'");
                     })
        .def_prop_rw(
            "range",
            [](const LightComponent& c) -> std::optional<double> {
                return c.range() > 0 ? std::optional<double>{c.range()} : std::nullopt;
            },
            [](LightComponent& c, std::optional<double> range) {
                if (!c.set_range(range.value_or(0)))
                    throw nb::value_error("range must be finite and non-negative, or None");
            })
        .def_prop_rw(
            "attenuation",
            [](const LightComponent& c) {
                const auto& a = c.attenuation();
                return nb::make_tuple(a.constant, a.linear, a.quadratic);
            },
            [](LightComponent& c, std::tuple<double, double, double> coefficients) {
                const auto [constant, linear, quadratic] = coefficients;
                if (!c.set_attenuation({constant, linear, quadratic}))
                    throw nb::value_error("attenuation requires finite non-negative coefficients and a nonzero term");
            })
        .def_prop_rw("inner_angle",
                     &LightComponent::inner_angle,
                     [](LightComponent& c, double angle) {
                         if (!c.set_inner_angle(angle))
                             throw nb::value_error("inner_angle must be in [0, pi] radians");
                     })
        .def_prop_rw("outer_angle",
                     &LightComponent::outer_angle,
                     [](LightComponent& c, double angle) {
                         if (!c.set_outer_angle(angle))
                             throw nb::value_error("outer_angle must be in [0, pi] radians");
                     })
        .def_prop_rw(
            "color",
            [](const LightComponent& c) { return c.color; },
            [](LightComponent& c, const Vec3& v) { c.color = v; })
        .def_rw("intensity", &LightComponent::intensity)
        .def_prop_rw("shadows_enabled", &LightComponent::get_shadows_enabled, &LightComponent::set_shadows_enabled)
        .def_prop_rw("shadows_bias", &LightComponent::get_shadows_bias, &LightComponent::set_shadows_bias)
        .def_prop_rw(
            "shadows_normal_bias", &LightComponent::get_shadows_normal_bias, &LightComponent::set_shadows_normal_bias)
        .def_prop_rw("shadows_map_resolution",
                     &LightComponent::get_shadows_map_resolution,
                     &LightComponent::set_shadows_map_resolution)
        .def_prop_rw("cascade_count", &LightComponent::get_cascade_count, &LightComponent::set_cascade_count)
        .def_prop_rw("max_distance", &LightComponent::get_max_distance, &LightComponent::set_max_distance)
        .def_prop_rw("split_lambda", &LightComponent::get_split_lambda, &LightComponent::set_split_lambda)
        .def_prop_rw("cascade_blend", &LightComponent::get_cascade_blend, &LightComponent::set_cascade_blend)
        .def_rw("shadows", &LightComponent::shadows)
        .def("to_light", &LightComponent::to_light)
        .def("c_component_ptr",
             [](LightComponent& c) -> uintptr_t { return reinterpret_cast<uintptr_t>(c.c_component()); });

    nb::class_<DepthPass, CxxFramePass>(m, "DepthPass")
        .def(
            "__init__",
            [](DepthPass* self,
               const std::string& input_res,
               const std::string& output_res,
               const std::string& pass_name) {
                new (self) DepthPass(input_res, output_res, pass_name);
                init_pass_from_python(self, "DepthPass");
            },
            nb::arg("input_res") = "empty_depth",
            nb::arg("output_res") = "depth",
            nb::arg("pass_name") = "Depth")
        .def_rw("input_res", &DepthPass::input_res)
        .def_rw("output_res", &DepthPass::output_res)
        .def_rw("camera_name", &DepthPass::camera_name)
        .def_prop_rw(
            "phase_mark",
            [](DepthPass& self) { return self.pass_phase_mark; },
            [](DepthPass& self, const std::string& value) { self.pass_phase_mark = value; })
        .def_rw("depth_encoding", &DepthPass::depth_encoding)
        .def_rw("clear", &DepthPass::clear)
        .def("get_internal_symbols", &DepthPass::get_internal_symbols)
        .def_static(
            "_deserialize_instance",
            [](nb::dict data, nb::object resource_manager) {
                (void)resource_manager;
                std::string pass_name = "Depth";
                std::string camera_name;
                std::string input_res = "empty_depth";
                std::string output_res = "depth";
                std::string phase_mark = "depth";
                std::string depth_encoding = "linear";
                bool clear = true;
                if (data.contains("pass_name"))
                    pass_name = nb::cast<std::string>(data["pass_name"]);
                if (data.contains("data")) {
                    nb::dict d = nb::cast<nb::dict>(data["data"]);
                    if (d.contains("camera_name"))
                        camera_name = nb::cast<std::string>(d["camera_name"]);
                    if (d.contains("input_res"))
                        input_res = nb::cast<std::string>(d["input_res"]);
                    if (d.contains("output_res"))
                        output_res = nb::cast<std::string>(d["output_res"]);
                    if (d.contains("phase_mark"))
                        phase_mark = nb::cast<std::string>(d["phase_mark"]);
                    else if (d.contains("material_phase_mark"))
                        phase_mark = nb::cast<std::string>(d["material_phase_mark"]);
                    if (d.contains("depth_encoding"))
                        depth_encoding = nb::cast<std::string>(d["depth_encoding"]);
                    if (d.contains("clear"))
                        clear = nb::cast<bool>(d["clear"]);
                }
                auto* p = new DepthPass(input_res, output_res, pass_name);
                p->camera_name = camera_name;
                p->pass_phase_mark = phase_mark;
                p->depth_encoding = depth_encoding;
                p->clear = clear;
                return init_pass_from_deserialize(p, "DepthPass");
            },
            nb::arg("data"),
            nb::arg("resource_manager") = nb::none())
        .def_prop_ro("reads", &DepthPass::compute_reads)
        .def_prop_ro("writes", &DepthPass::compute_writes)
        .def("destroy", &DepthPass::destroy);

    {
        nb::dict visibility;
        nb::dict camera_cond;
        camera_cond["_outside_viewport"] = true;
        visibility["camera_name"] = camera_cond;
        m.attr("DepthPass").attr("node_param_visibility") = visibility;
        m.attr("DepthPass").attr("category") = "Render";
        m.attr("DepthPass").attr("node_inputs") = nb::make_tuple(nb::make_tuple("input_res", "fbo"));
        m.attr("DepthPass").attr("node_outputs") = nb::make_tuple(nb::make_tuple("output_res", "fbo"));
        m.attr("DepthPass").attr("node_inplace_pairs") = nb::make_tuple(nb::make_tuple("input_res", "output_res"));
    }

    nb::class_<DepthOnlyPass, CxxFramePass>(m, "DepthOnlyPass")
        .def(
            "__init__",
            [](DepthOnlyPass* self, const std::string& output_res, const std::string& pass_name) {
                new (self) DepthOnlyPass(output_res, pass_name);
                init_pass_from_python(self, "DepthOnlyPass");
            },
            nb::arg("output_res") = "depth_texture",
            nb::arg("pass_name") = "DepthOnly")
        .def_rw("output_res", &DepthOnlyPass::output_res)
        .def_rw("output_res_target", &DepthOnlyPass::output_res_target)
        .def_rw("camera_name", &DepthOnlyPass::camera_name)
        .def_prop_rw(
            "phase_mark",
            [](DepthOnlyPass& self) { return self.pass_phase_mark; },
            [](DepthOnlyPass& self, const std::string& value) { self.pass_phase_mark = value; })
        .def("get_internal_symbols", &DepthOnlyPass::get_internal_symbols)
        .def_static(
            "_deserialize_instance",
            [](nb::dict data, nb::object resource_manager) {
                (void)resource_manager;
                std::string pass_name = "DepthOnly";
                std::string camera_name;
                std::string output_res = "depth_texture";
                std::string output_res_target;
                std::string phase_mark = "depth";
                if (data.contains("pass_name"))
                    pass_name = nb::cast<std::string>(data["pass_name"]);
                if (data.contains("data")) {
                    nb::dict d = nb::cast<nb::dict>(data["data"]);
                    if (d.contains("camera_name"))
                        camera_name = nb::cast<std::string>(d["camera_name"]);
                    if (d.contains("output_res"))
                        output_res = nb::cast<std::string>(d["output_res"]);
                    if (d.contains("output_res_target"))
                        output_res_target = nb::cast<std::string>(d["output_res_target"]);
                    if (d.contains("phase_mark"))
                        phase_mark = nb::cast<std::string>(d["phase_mark"]);
                    else if (d.contains("material_phase_mark"))
                        phase_mark = nb::cast<std::string>(d["material_phase_mark"]);
                }
                auto* p = new DepthOnlyPass(output_res, pass_name);
                p->camera_name = camera_name;
                p->output_res_target = output_res_target;
                p->pass_phase_mark = phase_mark;
                return init_pass_from_deserialize(p, "DepthOnlyPass");
            },
            nb::arg("data"),
            nb::arg("resource_manager") = nb::none())
        .def_prop_ro("reads", &DepthOnlyPass::compute_reads)
        .def_prop_ro("writes", &DepthOnlyPass::compute_writes)
        .def("destroy", &DepthOnlyPass::destroy);

    {
        nb::dict visibility;
        nb::dict camera_cond;
        camera_cond["_outside_viewport"] = true;
        visibility["camera_name"] = camera_cond;
        m.attr("DepthOnlyPass").attr("node_param_visibility") = visibility;
        m.attr("DepthOnlyPass").attr("category") = "Render";
        m.attr("DepthOnlyPass").attr("node_inputs") =
            nb::make_tuple(nb::make_tuple("output_res_target", "depth_texture"));
        m.attr("DepthOnlyPass").attr("node_outputs") = nb::make_tuple(nb::make_tuple("output_res", "depth_texture"));
        m.attr("DepthOnlyPass").attr("node_inplace_pairs") =
            nb::make_tuple(nb::make_tuple("output_res_target", "output_res"));
    }

    nb::class_<DepthToColorPass, CxxFramePass>(m, "DepthToColorPass")
        .def(
            "__init__",
            [](DepthToColorPass* self,
               const std::string& input_res,
               const std::string& output_res,
               const std::string& pass_name) {
                new (self) DepthToColorPass(input_res, output_res, pass_name);
                init_pass_from_python(self, "DepthToColorPass");
            },
            nb::arg("input_res") = "depth_texture",
            nb::arg("output_res") = "depth_color",
            nb::arg("pass_name") = "DepthToColor")
        .def_rw("input_res", &DepthToColorPass::input_res)
        .def_rw("output_res", &DepthToColorPass::output_res)
        .def_rw("output_res_target", &DepthToColorPass::output_res_target)
        .def_static(
            "_deserialize_instance",
            [](nb::dict data, nb::object resource_manager) {
                (void)resource_manager;
                std::string pass_name = "DepthToColor";
                std::string input_res = "depth_texture";
                std::string output_res = "depth_color";
                std::string output_res_target;
                if (data.contains("pass_name"))
                    pass_name = nb::cast<std::string>(data["pass_name"]);
                if (data.contains("data")) {
                    nb::dict d = nb::cast<nb::dict>(data["data"]);
                    if (d.contains("input_res"))
                        input_res = nb::cast<std::string>(d["input_res"]);
                    if (d.contains("output_res"))
                        output_res = nb::cast<std::string>(d["output_res"]);
                    if (d.contains("output_res_target"))
                        output_res_target = nb::cast<std::string>(d["output_res_target"]);
                }
                auto* p = new DepthToColorPass(input_res, output_res, pass_name);
                p->output_res_target = output_res_target;
                return init_pass_from_deserialize(p, "DepthToColorPass");
            },
            nb::arg("data"),
            nb::arg("resource_manager") = nb::none())
        .def_prop_ro("reads", &DepthToColorPass::compute_reads)
        .def_prop_ro("writes", &DepthToColorPass::compute_writes)
        .def("destroy", &DepthToColorPass::destroy);

    {
        m.attr("DepthToColorPass").attr("category") = "Render";
        m.attr("DepthToColorPass").attr("node_inputs") = nb::make_tuple(
            nb::make_tuple("input_res", "depth_texture"), nb::make_tuple("output_res_target", "color_texture"));
        m.attr("DepthToColorPass").attr("node_outputs") = nb::make_tuple(nb::make_tuple("output_res", "color_texture"));
        m.attr("DepthToColorPass").attr("node_inplace_pairs") =
            nb::make_tuple(nb::make_tuple("output_res_target", "output_res"));
    }

    nb::class_<ColorToDepthPass, CxxFramePass>(m, "ColorToDepthPass")
        .def(
            "__init__",
            [](ColorToDepthPass* self,
               const std::string& input_res,
               const std::string& output_res,
               const std::string& pass_name) {
                new (self) ColorToDepthPass(input_res, output_res, pass_name);
                init_pass_from_python(self, "ColorToDepthPass");
            },
            nb::arg("input_res") = "color_texture",
            nb::arg("output_res") = "depth_texture",
            nb::arg("pass_name") = "ColorToDepth")
        .def_rw("input_res", &ColorToDepthPass::input_res)
        .def_rw("output_res", &ColorToDepthPass::output_res)
        .def_rw("output_res_target", &ColorToDepthPass::output_res_target)
        .def_static(
            "_deserialize_instance",
            [](nb::dict data, nb::object resource_manager) {
                (void)resource_manager;
                std::string pass_name = "ColorToDepth";
                std::string input_res = "color_texture";
                std::string output_res = "depth_texture";
                std::string output_res_target;
                if (data.contains("pass_name"))
                    pass_name = nb::cast<std::string>(data["pass_name"]);
                if (data.contains("data")) {
                    nb::dict d = nb::cast<nb::dict>(data["data"]);
                    if (d.contains("input_res"))
                        input_res = nb::cast<std::string>(d["input_res"]);
                    if (d.contains("output_res"))
                        output_res = nb::cast<std::string>(d["output_res"]);
                    if (d.contains("output_res_target"))
                        output_res_target = nb::cast<std::string>(d["output_res_target"]);
                }
                auto* p = new ColorToDepthPass(input_res, output_res, pass_name);
                p->output_res_target = output_res_target;
                return init_pass_from_deserialize(p, "ColorToDepthPass");
            },
            nb::arg("data"),
            nb::arg("resource_manager") = nb::none())
        .def_prop_ro("reads", &ColorToDepthPass::compute_reads)
        .def_prop_ro("writes", &ColorToDepthPass::compute_writes)
        .def("destroy", &ColorToDepthPass::destroy);

    {
        m.attr("ColorToDepthPass").attr("category") = "Render";
        m.attr("ColorToDepthPass").attr("node_inputs") = nb::make_tuple(
            nb::make_tuple("input_res", "color_texture"), nb::make_tuple("output_res_target", "depth_texture"));
        m.attr("ColorToDepthPass").attr("node_outputs") = nb::make_tuple(nb::make_tuple("output_res", "depth_texture"));
        m.attr("ColorToDepthPass").attr("node_inplace_pairs") =
            nb::make_tuple(nb::make_tuple("output_res_target", "output_res"));
    }

    nb::class_<NormalPass, CxxFramePass>(m, "NormalPass")
        .def(
            "__init__",
            [](NormalPass* self,
               const std::string& input_res,
               const std::string& output_res,
               const std::string& pass_name) {
                new (self) NormalPass(input_res, output_res, pass_name);
                init_pass_from_python(self, "NormalPass");
            },
            nb::arg("input_res") = "empty_normal",
            nb::arg("output_res") = "normal",
            nb::arg("pass_name") = "Normal")
        .def_rw("input_res", &NormalPass::input_res)
        .def_rw("output_res", &NormalPass::output_res)
        .def_rw("camera_name", &NormalPass::camera_name)
        .def_prop_rw(
            "phase_mark",
            [](NormalPass& self) { return self.pass_phase_mark; },
            [](NormalPass& self, const std::string& value) { self.pass_phase_mark = value; })
        .def("get_resource_specs", &NormalPass::get_resource_specs)
        .def("get_internal_symbols", &NormalPass::get_internal_symbols)
        .def_static(
            "_deserialize_instance",
            [](nb::dict data, nb::object resource_manager) {
                (void)resource_manager;
                std::string pass_name = "Normal";
                std::string camera_name;
                std::string input_res = "empty_normal";
                std::string output_res = "normal";
                std::string phase_mark = "normal";
                if (data.contains("pass_name"))
                    pass_name = nb::cast<std::string>(data["pass_name"]);
                if (data.contains("data")) {
                    nb::dict d = nb::cast<nb::dict>(data["data"]);
                    if (d.contains("camera_name"))
                        camera_name = nb::cast<std::string>(d["camera_name"]);
                    if (d.contains("input_res"))
                        input_res = nb::cast<std::string>(d["input_res"]);
                    if (d.contains("output_res"))
                        output_res = nb::cast<std::string>(d["output_res"]);
                    if (d.contains("phase_mark"))
                        phase_mark = nb::cast<std::string>(d["phase_mark"]);
                    else if (d.contains("material_phase_mark"))
                        phase_mark = nb::cast<std::string>(d["material_phase_mark"]);
                }
                auto* p = new NormalPass(input_res, output_res, pass_name);
                p->camera_name = camera_name;
                p->pass_phase_mark = phase_mark;
                return init_pass_from_deserialize(p, "NormalPass");
            },
            nb::arg("data"),
            nb::arg("resource_manager") = nb::none())
        .def_prop_ro("reads", &NormalPass::compute_reads)
        .def_prop_ro("writes", &NormalPass::compute_writes)
        .def("destroy", &NormalPass::destroy);

    {
        nb::dict visibility;
        nb::dict camera_cond;
        camera_cond["_outside_viewport"] = true;
        visibility["camera_name"] = camera_cond;
        m.attr("NormalPass").attr("node_param_visibility") = visibility;
        m.attr("NormalPass").attr("category") = "Render";
        m.attr("NormalPass").attr("node_inputs") = nb::make_tuple(nb::make_tuple("input_res", "fbo"));
        m.attr("NormalPass").attr("node_outputs") = nb::make_tuple(nb::make_tuple("output_res", "fbo"));
        m.attr("NormalPass").attr("node_inplace_pairs") = nb::make_tuple(nb::make_tuple("input_res", "output_res"));
    }

    nb::class_<MaterialPass, CxxFramePass>(m, "MaterialPass")
        .def(
            "__init__",
            [](MaterialPass* self, const std::string& output_res, nb::object material, const std::string& pass_name) {
                new (self) MaterialPass();
                self->output_res = output_res;
                self->set_pass_name(pass_name);
                set_material_from_python(*self, material);
                init_pass_from_python(self, "MaterialPass");
            },
            nb::arg("output_res") = "output",
            nb::arg("material") = nb::none(),
            nb::arg("pass_name") = "MaterialPass")
        .def_rw("output_res", &MaterialPass::output_res)
        .def_rw("output_res_target", &MaterialPass::output_res_target)
        .def_prop_rw(
            "material",
            [](MaterialPass& self) -> TcMaterial { return self.material; },
            [](MaterialPass& self, nb::object material) { set_material_from_python(self, material); })
        .def_rw("texture_resources", &MaterialPass::texture_resources)
        .def_rw("extra_resources", &MaterialPass::extra_resources)
        .def("set_texture_resource",
             &MaterialPass::set_texture_resource,
             nb::arg("uniform_name"),
             nb::arg("resource_name"))
        .def("add_resource", &MaterialPass::add_resource, nb::arg("resource_name"), nb::arg("uniform_name") = "")
        .def("remove_resource", &MaterialPass::remove_resource, nb::arg("resource_name"))
        .def("get_internal_symbols", &MaterialPass::get_internal_symbols)
        .def(
            "execute_with_data",
            [](MaterialPass& self, nb::tuple rect_py) {
                ExecuteContext ctx;
                ctx.render_rect = tuple_to_rect(rect_py);
                self.execute(ctx);
            },
            nb::arg("rect"))
        .def_static(
            "_deserialize_instance",
            [](nb::dict data, nb::object resource_manager) {
                (void)resource_manager;
                std::string pass_name = "MaterialPass";
                std::string output_res = "output";
                std::string output_res_target;
                nb::object material = nb::none();
                if (data.contains("pass_name"))
                    pass_name = nb::cast<std::string>(data["pass_name"]);
                if (data.contains("data")) {
                    nb::dict d = nb::cast<nb::dict>(data["data"]);
                    if (d.contains("output_res"))
                        output_res = nb::cast<std::string>(d["output_res"]);
                    if (d.contains("output_res_target"))
                        output_res_target = nb::cast<std::string>(d["output_res_target"]);
                    if (d.contains("material"))
                        material = nb::borrow<nb::object>(d["material"]);
                }
                auto* p = new MaterialPass();
                p->output_res = output_res;
                p->output_res_target = output_res_target;
                p->set_pass_name(pass_name);
                set_material_from_python(*p, material);
                return init_pass_from_deserialize(p, "MaterialPass");
            },
            nb::arg("data"),
            nb::arg("resource_manager") = nb::none())
        .def_prop_ro("reads", &MaterialPass::compute_reads)
        .def_prop_ro("writes", &MaterialPass::compute_writes)
        .def("get_inplace_aliases", &MaterialPass::get_inplace_aliases)
        .def("destroy", &MaterialPass::destroy);

    {
        m.attr("MaterialPass").attr("category") = "Render";
        m.attr("MaterialPass").attr("node_inputs") = nb::make_tuple(nb::make_tuple("output_res_target", "fbo"));
        m.attr("MaterialPass").attr("node_outputs") = nb::make_tuple(nb::make_tuple("output_res", "fbo"));
        m.attr("MaterialPass").attr("node_inplace_pairs") =
            nb::make_tuple(nb::make_tuple("output_res_target", "output_res"));
        m.attr("MaterialPass").attr("has_dynamic_inputs") = true;
    }
}
