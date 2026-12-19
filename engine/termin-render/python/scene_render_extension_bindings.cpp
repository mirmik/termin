#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>

#include <termin/geom/color.hpp>
#include <termin/render/baked_lighting.hpp>
#include <termin/render/lighting_pixels.hpp>
#include <termin/render/tc_pipeline_template.hpp>
#include <termin/render/tc_scene_render_ext.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

extern "C" {
#include "core/tc_baked_lighting.h"
#include "core/tc_debug_geometry.h"
#include "core/tc_scene_extension.h"
#include "core/tc_scene_extension_ids.h"
#include "core/tc_scene_lighting.h"
#include "core/tc_scene_render_mount.h"
#include "core/tc_scene_render_state.h"
}

namespace nb = nanobind;

namespace termin {

    namespace {

        template <class T, size_t N>
        void bind_atmosphere_vector(nb::class_<T>& cls, const char* name, float (T::*member)[N]) {
            cls.def_prop_rw(
                name,
                [member](const T& self) { return std::to_array(self.*member); },
                [member](T& self, const std::array<float, N>& value) {
                    std::copy(value.begin(), value.end(), self.*member);
                });
        }

        void bind_atmosphere(nb::module_& m) {
            nb::class_<tc_cloud_layer> layer(m, "CloudLayer", "World-space cloud layer in metres. Z is up.");
            layer.def_rw("bottom", &tc_cloud_layer::bottom)
                .def_rw("top", &tc_cloud_layer::top)
                .def_rw("feather", &tc_cloud_layer::feather)
                .def_rw("coverage", &tc_cloud_layer::coverage)
                .def_rw("density", &tc_cloud_layer::density)
                .def_rw("noise_scale", &tc_cloud_layer::noise_scale);
            bind_atmosphere_vector(layer, "offset", &tc_cloud_layer::offset);
            bind_atmosphere_vector(layer, "velocity", &tc_cloud_layer::velocity);

            nb::class_<tc_atmosphere_region> region(m, "AtmosphereRegion", "Axis-aligned region in world space.");
            region.def_rw("feather", &tc_atmosphere_region::feather);
            bind_atmosphere_vector(region, "center", &tc_atmosphere_region::center);
            bind_atmosphere_vector(region, "radii", &tc_atmosphere_region::radii);

            nb::class_<tc_atmosphere_volume> volume(m, "AtmosphereVolume", "A moving local medium.");
            volume.def("__init__", [](tc_atmosphere_volume* self) {
                new (self) tc_atmosphere_volume();
                tc_atmosphere_volume_init(self);
            })
                .def_rw("region", &tc_atmosphere_volume::region)
                .def_rw("shape", &tc_atmosphere_volume::shape)
                .def_rw("density", &tc_atmosphere_volume::density);
            bind_atmosphere_vector(volume, "velocity", &tc_atmosphere_volume::velocity);
            bind_atmosphere_vector(volume, "scattering_color", &tc_atmosphere_volume::scattering_color);
            bind_atmosphere_vector(volume, "emission", &tc_atmosphere_volume::emission);
            volume.attr("ELLIPSOID") = nb::int_(int(TC_ATMOSPHERE_ELLIPSOID));
            volume.attr("BOX") = nb::int_(int(TC_ATMOSPHERE_BOX));

            nb::class_<tc_atmosphere> atmosphere(m, "Atmosphere", "A copyable density field with explicit time.");
            atmosphere.def("__init__", [](tc_atmosphere* self) {
                new (self) tc_atmosphere();
                tc_atmosphere_init(self);
            })
                .def_rw("time_seconds", &tc_atmosphere::time_seconds)
                .def_rw("lower", &tc_atmosphere::lower)
                .def_rw("upper", &tc_atmosphere::upper)
                .def_rw("local_fog", &tc_atmosphere::local_fog)
                .def_rw("local_density", &tc_atmosphere::local_density)
                .def_prop_rw(
                    "volumes",
                    [](const tc_atmosphere& a) {
                        return std::vector<tc_atmosphere_volume>(a.volumes, a.volumes + a.volume_count);
                    },
                    [](tc_atmosphere& a, const std::vector<tc_atmosphere_volume>& values) {
                        if (values.size() > TC_ATMOSPHERE_MAX_VOLUMES)
                            throw nb::value_error("Too many local atmosphere volumes");
                        std::copy(values.begin(), values.end(), a.volumes);
                        a.volume_count = uint32_t(values.size());
                    },
                    "Local volumes, copied on read and assignment. Active local_fog also uses a slot.")
                .def_rw("gap", &tc_atmosphere::gap)
                .def_rw("gap_layers", &tc_atmosphere::gap_layers);
            bind_atmosphere_vector(atmosphere, "scattering_color", &tc_atmosphere::scattering_color);
            bind_atmosphere_vector(atmosphere, "local_emission", &tc_atmosphere::local_emission);
            atmosphere.attr("LOWER") = nb::int_(int(TC_ATMOSPHERE_LOWER));
            atmosphere.attr("UPPER") = nb::int_(int(TC_ATMOSPHERE_UPPER));
            atmosphere.attr("MAX_VOLUMES") = nb::int_(int(TC_ATMOSPHERE_MAX_VOLUMES));
        }

        std::optional<BakedLighting> load_baked_lighting(const std::filesystem::path& path) {
            const auto utf8 = path.u8string();
            bool missing = false;
            tc_baked_lighting_handle handle;
            {
                nb::gil_scoped_release release;
                handle = tc_baked_lighting_load_file(reinterpret_cast<const char*>(utf8.c_str()), &missing);
            }
            if (missing)
                return std::nullopt;
            auto lighting = BakedLighting::adopt(handle);
            if (!lighting.valid())
                throw nb::value_error("Cannot load baked lighting. See the native log for details.");
            return lighting;
        }

        class SceneRenderState {
        private:
            tc_scene_handle h_;

        public:
            explicit SceneRenderState(tc_scene_handle h)
                : h_(h) {}

            tc_scene_handle handle() const {
                return h_;
            }
        };

        class SceneRenderMount {
        private:
            tc_scene_handle h_;

        public:
            explicit SceneRenderMount(tc_scene_handle h)
                : h_(h) {}

            tc_scene_handle handle() const {
                return h_;
            }
        };

        class TcSceneLighting {
        private:
            tc_scene_lighting* ptr_ = nullptr;

        public:
            explicit TcSceneLighting(uintptr_t ptr)
                : ptr_(reinterpret_cast<tc_scene_lighting*>(ptr)) {}

            explicit TcSceneLighting(tc_scene_lighting* ptr)
                : ptr_(ptr) {}

            bool valid() const {
                return ptr_ != nullptr;
            }

            SrgbColor ambient_srgb_color() const {
                if (!ptr_)
                    return SrgbColor::white();
                return {ptr_->ambient_color.r, ptr_->ambient_color.g, ptr_->ambient_color.b, 1.0f};
            }

            void set_ambient_srgb_color(SrgbColor color) {
                if (!ptr_)
                    return;
                ptr_->ambient_color = tc_srgb_color{color.r, color.g, color.b, 1.0f};
            }

            float ambient_intensity() const {
                return ptr_ ? ptr_->ambient_intensity : 0.1f;
            }

            void set_ambient_intensity(float intensity) {
                if (ptr_)
                    ptr_->ambient_intensity = intensity;
            }

            nb::object shadow_settings() const {
                if (!ptr_)
                    return nb::none();
                nb::module_ lighting_module = nb::module_::import_("termin.lighting._lighting_native");
                nb::object cls = lighting_module.attr("ShadowSettings");
                return cls(ptr_->shadow_method, ptr_->shadow_softness, ptr_->shadow_bias);
            }

            void set_shadow_settings(nb::object value) {
                if (!ptr_)
                    return;
                ptr_->shadow_method = nb::cast<int>(value.attr("method"));
                ptr_->shadow_softness = static_cast<float>(nb::cast<double>(value.attr("softness")));
                ptr_->shadow_bias = static_cast<float>(nb::cast<double>(value.attr("bias")));
            }
        };

    } // namespace

    void bind_scene_render_extensions(nb::module_& m) {
        nb::module_::import_("termin.base._geom_native");
        nb::module_::import_("termin.graphics._graphics_native");
        nb::module_::import_("termin.materials._materials_native");
        nb::module_::import_("termin.lighting._lighting_native");
        nb::module_::import_("termin.render_framework._render_framework_native");

        nb::class_<TcSceneLighting>(m, "TcSceneLighting", "View on scene lighting properties (ambient, shadows)")
            .def(nb::init<uintptr_t>(), nb::arg("ptr"))
            .def_prop_rw(
                "ambient_srgb_color",
                [](TcSceneLighting& self) { return self.ambient_srgb_color(); },
                [](TcSceneLighting& self, SrgbColor color) {
                    self.set_ambient_srgb_color(color);
                },
                "Ambient light color (r, g, b)")
            .def_prop_rw("ambient_intensity",
                         &TcSceneLighting::ambient_intensity,
                         &TcSceneLighting::set_ambient_intensity,
                         "Ambient light intensity")
            .def_prop_rw("shadow_settings",
                         &TcSceneLighting::shadow_settings,
                         &TcSceneLighting::set_shadow_settings,
                         "Shadow rendering settings")
            .def("valid", &TcSceneLighting::valid, "Check if this lighting view is valid");

        nb::class_<BakedLighting>(m, "BakedLighting", "Strong owner of a baked lighting resource.")
            .def_static("probe_atlas_size", [](const std::vector<std::array<uint32_t, 4>>& specs) {
                if (specs.size() > TC_MAX_LIGHT_PROBE_VOLUMES + 1)
                    throw nb::value_error("too many LightProbeVolume components (maximum 8 active volumes)");
                std::vector<ProbeAtlasGrid> grids;
                for (auto [width, height, layers, nodes] : specs)
                    grids.push_back({width, height, layers, nodes});
                ProbeAtlasLayout layout{};
                if (!plan_probe_atlas(grids, 4096, layout))
                    throw nb::value_error("combined probe grids exceed the 4096 x 4096 atlas. "
                                          "Increase spacing or shrink local volumes");
                return std::array{layout.width, layout.height};
            }, nb::arg("grids"), "Plan one texture for (width, height, layers, BSP node count) per grid.")
            .def_prop_ro("probe_volume_count", [](const BakedLighting& self) {
                auto read = self.read();
                return read ? read.field()->volume_count : 0u;
            })
            .def_static("load", &load_baked_lighting, nb::arg("path"),
                        "Load a .lighting file. Return None if absent and raise ValueError on invalid data.")
            .def_prop_ro("is_valid", &BakedLighting::valid)
            .def_prop_ro("index", [](const BakedLighting& self) { return self.handle.index; })
            .def_prop_ro("generation", [](const BakedLighting& self) { return self.handle.generation; })
            .def_prop_ro("version", [](const BakedLighting& self) {
                tc_resource_record_info info{};
                return tc_baked_lighting_info(self.handle, &info) ? info.version : 0;
            }, "Current resource version. A scene keeps its selected version until the next attachment.");

        using IndirectGrid = nb::ndarray<const float, nb::ndim<4>, nb::c_contig, nb::device::cpu>;
        using DirectionalGrid = nb::ndarray<const float, nb::ndim<5>, nb::c_contig, nb::device::cpu>;
        using Lightmap = nb::ndarray<const float, nb::ndim<3>, nb::c_contig, nb::device::cpu>;
        using LightmapUVs = nb::ndarray<const float, nb::ndim<2>, nb::c_contig, nb::device::cpu>;
        using LightmapBindings = std::vector<std::tuple<std::string, LightmapUVs>>;
        bind_atmosphere(m);
        nb::class_<SceneRenderState>(m, "SceneRenderState")
            .def_prop_rw(
                "atmosphere",
                [](const SceneRenderState& self) -> std::optional<tc_atmosphere> {
                    const auto* value = tc_scene_get_atmosphere(self.handle());
                    if (!value)
                        return std::nullopt;
                    return *value;
                },
                [](SceneRenderState& self, const tc_atmosphere* value) {
                    if (!tc_scene_set_atmosphere(self.handle(), value))
                        throw nb::value_error("Cannot attach atmosphere. See the native log for details.");
                },
                nb::arg().none(),
                "A snapshot. Assign to publish a validated copy, or assign None to detach.")
            .def_prop_rw(
                "atmosphere_time",
                [](const SceneRenderState& self) -> std::optional<double> {
                    const auto* value = tc_scene_get_atmosphere(self.handle());
                    if (!value)
                        return std::nullopt;
                    return value->time_seconds;
                },
                [](SceneRenderState& self, double seconds) {
                    if (!tc_scene_set_atmosphere_time(self.handle(), seconds))
                        throw nb::value_error("Expected an attached atmosphere and finite time in seconds");
                },
                "Application time in seconds. Does not advance automatically.")
            .def("set_baked_lighting", [](SceneRenderState& self, const BakedLighting& lighting) {
                if (!lighting.valid() || !tc_scene_set_baked_lighting(self.handle(), lighting.handle))
                    throw nb::value_error("Cannot attach baked lighting to this scene");
            }, nb::arg("lighting"), "Attach the current version of a baked lighting resource to this scene.")
            .def_prop_ro("baked_lighting", [](const SceneRenderState& self) -> std::optional<BakedLighting> {
                const auto weak = tc_scene_get_baked_lighting(self.handle());
                if (tc_baked_lighting_handle_is_invalid(weak))
                    return std::nullopt;
                BakedLighting lighting(weak);
                if (!lighting.valid())
                    return std::nullopt;
                return lighting;
            }, "Retain the attached resource. Another scene can select its latest version independently.")
            .def("set_sky_visibility",
                 [](SceneRenderState& self, const std::array<float, 3>& origin, float spacing,
                    nb::ndarray<const uint8_t, nb::ndim<3>, nb::c_contig, nb::device::cpu> values,
                    const std::optional<IndirectGrid>& indirect, const std::optional<DirectionalGrid>& sh,
                    const std::optional<Lightmap>& lightmap, const std::optional<LightmapBindings>& lightmap_bindings) {
                     if (indirect && sh)
                         throw nb::value_error("indirect and sh are mutually exclusive");
                     if (values.shape(2) > UINT32_MAX || values.shape(1) > UINT32_MAX || values.shape(0) > UINT32_MAX)
                         throw nb::value_error("sky visibility grid is too large");
                     if (indirect && (indirect->shape(0) != values.shape(0) || indirect->shape(1) != values.shape(1) ||
                                      indirect->shape(2) != values.shape(2) || indirect->shape(3) != 3))
                         throw nb::value_error("indirect light must match the [z, y, x, 3] sky grid");
                     if (sh && (sh->shape(0) != values.shape(0) || sh->shape(1) != values.shape(1) ||
                                sh->shape(2) != values.shape(2) || sh->shape(3) != 4 || sh->shape(4) != 3))
                         throw nb::value_error("SH light must match the [z, y, x, 4, 3] sky grid");
                     if (lightmap.has_value() != lightmap_bindings.has_value() ||
                         (lightmap && (!sh || lightmap_bindings->empty())))
                         throw nb::value_error("lightmap requires SH probes and nonempty lightmap_bindings");
                     std::vector<tc_lightmap_binding> bindings;
                     if (lightmap) {
                         if (lightmap->shape(2) != 4 || !lightmap->shape(0) || !lightmap->shape(1) ||
                             lightmap->shape(0) > 4096 || lightmap->shape(1) > 4096)
                             throw nb::value_error("lightmap must be [height, width, 4], at most 4096 x 4096");
                         bindings.reserve(lightmap_bindings->size());
                         for (const auto& [uuid, uvs] : *lightmap_bindings) {
                             if (uuid.find('\0') != std::string::npos)
                                 throw nb::value_error("lightmap UUID contains a null character");
                             if (uvs.shape(1) != 2)
                                 throw nb::value_error("lightmap UVs must be [corner_count, 2]");
                             bindings.push_back({uuid.c_str(), uvs.data(), uvs.shape(0)});
                         }
                     }
                     tc_sky_visibility field{values.data(),
                                             static_cast<uint32_t>(values.shape(2)),
                                             static_cast<uint32_t>(values.shape(1)),
                                             static_cast<uint32_t>(values.shape(0)),
                                             {origin[0], origin[1], origin[2]}, spacing, 0,
                                             indirect ? indirect->data() : nullptr, sh ? sh->data() : nullptr,
                                             lightmap ? lightmap->data() : nullptr,
                                             lightmap ? static_cast<uint32_t>(lightmap->shape(1)) : 0,
                                             lightmap ? static_cast<uint32_t>(lightmap->shape(0)) : 0};
                     if (!tc_scene_set_sky_visibility_with_lightmaps(self.handle(), &field,
                                                                      bindings.data(), bindings.size()))
                         throw nb::value_error("Cannot set sky grid. Check atlas dimensions, origin, spacing, "
                                               "finite coefficients, non-negative indirect RGB or SH DC, "
                                               "lightmap values, receiver UUIDs and corner UVs.");
                 },
                 nb::arg("origin"), nb::arg("spacing"), nb::arg("values").noconvert(),
                 nb::arg("indirect").noconvert() = nb::none(),
                 nb::kw_only(), nb::arg("sh").noconvert() = nb::none(),
                 nb::arg("lightmap").noconvert() = nb::none(),
                 nb::arg("lightmap_bindings").noconvert() = nb::none(),
                 "Copy C-contiguous uint8 [z,y,x] sky visibility and optional float32 diffuse light (including 1/pi). "
                 "Supply either indirect [z,y,x,3] RGB or sh [z,y,x,4,3] RGB coefficients in DC,X,Y,Z order. "
                 "With SH, optionally supply lightmap float32 [h,w,4] (visibility and diffuse RGB) and "
                 "lightmap_bindings [(entity_uuid, float32[corner_count,2])], UVs in section draw order.")
            .def("clear_sky_visibility", [](SceneRenderState& self) {
                if (!tc_scene_set_sky_visibility(self.handle(), nullptr))
                    throw std::runtime_error("cannot clear scene sky visibility");
            })
            .def_prop_ro("has_sky_visibility", [](const SceneRenderState& self) {
                return tc_scene_get_sky_visibility(self.handle()) != nullptr;
            })
            .def_prop_ro("has_indirect_lighting", [](const SceneRenderState& self) {
                const auto* field = tc_scene_get_sky_visibility(self.handle());
                return field && (field->indirect || field->sh);
            })
            .def_prop_ro("has_directional_lighting", [](const SceneRenderState& self) {
                const auto* field = tc_scene_get_sky_visibility(self.handle());
                return field && field->sh;
            })
            .def_prop_ro("has_lightmaps", [](const SceneRenderState& self) {
                const auto* field = tc_scene_get_sky_visibility(self.handle());
                return field && field->lightmap;
            })
            .def_prop_rw(
                "background_srgb_color",
                [](const SceneRenderState& self) -> SrgbColor { return scene_background_srgb_color(TcSceneRef(self.handle())); },
                [](SceneRenderState& self, SrgbColor color) {
                    scene_set_background_srgb_color(TcSceneRef(self.handle()), color);
                })
            .def("get_background_srgb_color",
                 [](const SceneRenderState& self) { return scene_background_srgb_color(TcSceneRef(self.handle())); })
            .def("set_background_srgb_color",
                 [](SceneRenderState& self, SrgbColor color) {
                     scene_set_background_srgb_color(TcSceneRef(self.handle()), color);
                 })
            .def_prop_rw(
                "skybox_type",
                [](const SceneRenderState& self) -> std::string {
                    tc_scene_render_state* state = tc_scene_render_state_get(self.handle());
                    int type = state ? state->skybox.type : TC_SKYBOX_GRADIENT;
                    if (type == TC_SKYBOX_NONE)
                        return "none";
                    if (type == TC_SKYBOX_SOLID)
                        return "solid";
                    return "gradient";
                },
                [](SceneRenderState& self, const std::string& value) {
                    int type = TC_SKYBOX_GRADIENT;
                    if (value == "none")
                        type = TC_SKYBOX_NONE;
                    else if (value == "solid")
                        type = TC_SKYBOX_SOLID;
                    if (!tc_scene_render_state_ensure(self.handle()))
                        return;
                    tc_scene_render_state* state = tc_scene_render_state_get(self.handle());
                    if (!state)
                        return;
                    state->skybox.type = type;
                })
            .def("get_skybox_type",
                 [](const SceneRenderState& self) -> int {
                     tc_scene_render_state* state = tc_scene_render_state_get(self.handle());
                     return state ? state->skybox.type : TC_SKYBOX_GRADIENT;
                 })
            .def("set_skybox_type",
                 [](SceneRenderState& self, int type) {
                     if (!tc_scene_render_state_ensure(self.handle()))
                         return;
                     tc_scene_render_state* state = tc_scene_render_state_get(self.handle());
                     if (!state)
                         return;
                     state->skybox.type = type;
                 })
            .def_prop_rw(
                "skybox_srgb_color",
                [](const SceneRenderState& self) -> SrgbColor { return scene_skybox_srgb_color(TcSceneRef(self.handle())); },
                [](SceneRenderState& self, SrgbColor color) {
                    scene_set_skybox_srgb_color(TcSceneRef(self.handle()), color);
                })
            .def_prop_rw(
                "skybox_top_srgb_color",
                [](const SceneRenderState& self) -> SrgbColor { return scene_skybox_top_srgb_color(TcSceneRef(self.handle())); },
                [](SceneRenderState& self, SrgbColor color) {
                    scene_set_skybox_top_srgb_color(TcSceneRef(self.handle()), color);
                })
            .def_prop_rw(
                "skybox_horizon_srgb_color",
                [](const SceneRenderState& self) -> SrgbColor {
                    return scene_skybox_horizon_srgb_color(TcSceneRef(self.handle()));
                },
                [](SceneRenderState& self, SrgbColor color) {
                    scene_set_skybox_horizon_srgb_color(TcSceneRef(self.handle()), color);
                })
            .def_prop_rw(
                "skybox_bottom_srgb_color",
                [](const SceneRenderState& self) -> SrgbColor {
                    return scene_skybox_bottom_srgb_color(TcSceneRef(self.handle()));
                },
                [](SceneRenderState& self, SrgbColor color) {
                    scene_set_skybox_bottom_srgb_color(TcSceneRef(self.handle()), color);
                })
            .def_prop_rw(
                "skybox_top_exponent",
                [](const SceneRenderState& self) { return scene_skybox_top_exponent(TcSceneRef(self.handle())); },
                [](SceneRenderState& self, float exponent) {
                    scene_set_skybox_top_exponent(TcSceneRef(self.handle()), exponent);
                })
            .def_prop_rw(
                "skybox_bottom_exponent",
                [](const SceneRenderState& self) { return scene_skybox_bottom_exponent(TcSceneRef(self.handle())); },
                [](SceneRenderState& self, float exponent) {
                    scene_set_skybox_bottom_exponent(TcSceneRef(self.handle()), exponent);
                })
            .def("skybox_mesh",
                 [](const SceneRenderState& self) -> TcMesh {
                     tc_scene_render_state* state = tc_scene_render_state_get(self.handle());
                     return state ? TcMesh(tc_scene_skybox_ensure_mesh(&state->skybox)) : TcMesh();
                 })
            .def("skybox_material",
                 [](const SceneRenderState& self) -> TcMaterial {
                     return TcMaterial(tc_scene_get_skybox_material(self.handle()));
                 })
            .def_prop_rw(
                "ambient_srgb_color",
                [](const SceneRenderState& self) -> SrgbColor { return scene_ambient_srgb_color(TcSceneRef(self.handle())); },
                [](SceneRenderState& self, SrgbColor color) {
                    scene_set_ambient_srgb_color(TcSceneRef(self.handle()), color);
                })
            .def_prop_rw(
                "ambient_intensity",
                [](const SceneRenderState& self) -> float {
                    return scene_ambient_intensity(TcSceneRef(self.handle()));
                },
                [](SceneRenderState& self, float intensity) {
                    scene_set_ambient_intensity(TcSceneRef(self.handle()), intensity);
                })
            .def("lighting_ptr",
                 [](const SceneRenderState& self) -> uintptr_t {
                     return reinterpret_cast<uintptr_t>(scene_lighting(TcSceneRef(self.handle())));
                 })
            .def("lighting",
                 [](const SceneRenderState& self) -> nb::object {
                     uintptr_t ptr = reinterpret_cast<uintptr_t>(scene_lighting(TcSceneRef(self.handle())));
                     if (ptr == 0)
                         return nb::none();
                     return nb::cast(TcSceneLighting(ptr));
                 })
            .def_prop_rw(
                "shadow_settings",
                [](const SceneRenderState& self) -> nb::object {
                    tc_scene_lighting* lighting = scene_lighting(TcSceneRef(self.handle()));
                    if (!lighting)
                        return nb::none();
                    nb::module_ lighting_module = nb::module_::import_("termin.lighting._lighting_native");
                    nb::object cls = lighting_module.attr("ShadowSettings");
                    return cls(lighting->shadow_method, lighting->shadow_softness, lighting->shadow_bias);
                },
                [](SceneRenderState& self, nb::object value) {
                    tc_scene_set_shadow_settings(self.handle(),
                                                 nb::cast<int>(value.attr("method")),
                                                 nb::cast<float>(value.attr("softness")),
                                                 nb::cast<float>(value.attr("bias")));
                });

        nb::class_<SceneRenderMount>(m, "SceneRenderMount")
            .def(
                "debug_geometry_enabled",
                [](const SceneRenderMount& self, const std::string& stable_id) {
                    if (!tc_scene_render_mount_ensure(self.handle())) {
                        throw std::runtime_error("failed to attach scene render mount");
                    }
                    return tc_scene_debug_geometry_enabled(self.handle(),
                                                           tc_debug_geometry_type_find(stable_id.c_str()));
                },
                nb::arg("stable_id"))
            .def(
                "set_debug_geometry_enabled",
                [](SceneRenderMount& self, const std::string& stable_id, bool enabled) {
                    if (!tc_scene_render_mount_ensure(self.handle())) {
                        throw std::runtime_error("failed to attach scene render mount");
                    }
                    tc_debug_geometry_type_id type_id = tc_debug_geometry_type_find(stable_id.c_str());
                    if (!tc_scene_debug_geometry_set_enabled(self.handle(), type_id, enabled)) {
                        throw nb::value_error("unknown debug geometry type");
                    }
                },
                nb::arg("stable_id"),
                nb::arg("enabled"))
            .def(
                "add_viewport_config",
                [](SceneRenderMount& self, const ViewportConfig& config) {
                    scene_add_viewport_config(TcSceneRef(self.handle()), config);
                },
                nb::arg("config"))
            .def(
                "remove_viewport_config",
                [](SceneRenderMount& self, size_t index) {
                    scene_remove_viewport_config(TcSceneRef(self.handle()), index);
                },
                nb::arg("index"))
            .def("clear_viewport_configs",
                 [](SceneRenderMount& self) { scene_clear_viewport_configs(TcSceneRef(self.handle())); })
            .def("viewport_config_count",
                 [](const SceneRenderMount& self) { return scene_viewport_config_count(TcSceneRef(self.handle())); })
            .def(
                "viewport_config_at",
                [](const SceneRenderMount& self, size_t index) -> nb::object {
                    TcSceneRef scene(self.handle());
                    if (index >= scene_viewport_config_count(scene))
                        return nb::none();
                    return nb::cast(scene_viewport_config_at(scene, index));
                },
                nb::arg("index"))
            .def_prop_ro("viewport_configs",
                         [](const SceneRenderMount& self) { return scene_viewport_configs(TcSceneRef(self.handle())); })
            .def(
                "add_render_target_config",
                [](SceneRenderMount& self, const RenderTargetConfig& config) {
                    scene_add_render_target_config(TcSceneRef(self.handle()), config);
                },
                nb::arg("config"))
            .def(
                "remove_render_target_config",
                [](SceneRenderMount& self, size_t index) {
                    scene_remove_render_target_config(TcSceneRef(self.handle()), index);
                },
                nb::arg("index"))
            .def("clear_render_target_configs",
                 [](SceneRenderMount& self) { scene_clear_render_target_configs(TcSceneRef(self.handle())); })
            .def("render_target_config_count",
                 [](const SceneRenderMount& self) {
                     return scene_render_target_config_count(TcSceneRef(self.handle()));
                 })
            .def(
                "render_target_config_at",
                [](const SceneRenderMount& self, size_t index) -> nb::object {
                    TcSceneRef scene(self.handle());
                    if (index >= scene_render_target_config_count(scene))
                        return nb::none();
                    return nb::cast(scene_render_target_config_at(scene, index));
                },
                nb::arg("index"))
            .def_prop_ro(
                "render_target_configs",
                [](const SceneRenderMount& self) { return scene_render_target_configs(TcSceneRef(self.handle())); })
            .def(
                "add_pipeline_template",
                [](SceneRenderMount& self, const TcPipelineTemplate& pipeline_template) {
                    return scene_add_pipeline_template(TcSceneRef(self.handle()), pipeline_template);
                },
                nb::arg("pipeline_template"))
            .def(
                "remove_pipeline_template",
                [](SceneRenderMount& self, const TcPipelineTemplate& pipeline_template) {
                    return tc_scene_remove_pipeline_template(self.handle(), pipeline_template.handle);
                },
                nb::arg("pipeline_template"))
            .def("clear_pipeline_templates",
                 [](SceneRenderMount& self) { scene_clear_pipeline_templates(TcSceneRef(self.handle())); })
            .def("pipeline_template_count",
                 [](const SceneRenderMount& self) { return scene_pipeline_template_count(TcSceneRef(self.handle())); })
            .def(
                "pipeline_template_at",
                [](const SceneRenderMount& self, size_t index) {
                    return scene_pipeline_template_at(TcSceneRef(self.handle()), index);
                },
                nb::arg("index"))
            .def_prop_ro("pipeline_templates", [](const SceneRenderMount& self) {
                TcSceneRef scene(self.handle());
                std::vector<TcPipelineTemplate> result;
                size_t count = scene_pipeline_template_count(scene);
                result.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    result.push_back(scene_pipeline_template_at(scene, i));
                }
                return result;
            });

        m.def(
            "scene_render_state",
            [](const TcSceneRef& scene) { return SceneRenderState(scene.handle()); },
            nb::arg("scene"),
            "Get SceneRenderState extension from scene");

        m.def(
            "scene_render_mount",
            [](const TcSceneRef& scene) { return SceneRenderMount(scene.handle()); },
            nb::arg("scene"),
            "Get SceneRenderMount extension from scene");

        m.attr("SCENE_EXT_TYPE_RENDER_MOUNT") = nb::int_(TC_SCENE_EXT_TYPE_RENDER_MOUNT);
        m.attr("SCENE_EXT_TYPE_RENDER_STATE") = nb::int_(TC_SCENE_EXT_TYPE_RENDER_STATE);
    }

} // namespace termin
