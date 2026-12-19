#include "../lightmap.hpp"

#include <array>
#include <limits>
#include <memory>
#include <stdexcept>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/vector.h>
#include <tcbase/tc_log.hpp>

namespace nb = nanobind;

namespace {
    using namespace termin::bake;
    using Input = nb::ndarray<nb::numpy, const float, nb::c_contig, nb::device::cpu>;
    using Output = nb::ndarray<nb::numpy, float, nb::c_contig>;

    const float* aligned(const Input& array) {
        if (reinterpret_cast<uintptr_t>(array.data()) % alignof(float))
            throw std::invalid_argument("lightmap arrays must be aligned for float32");
        return array.data();
    }

    size_t triangle_count(const Input& data) {
        if (data.ndim() != 3 || !data.shape(0) || data.shape(1) != 3 || data.shape(2) != 3 || data.shape(0) > 4194304)
            throw std::invalid_argument("expected (N, 3, 3) triangles, N in [1, 4194304]");
        return data.shape(0);
    }

    nb::tuple layout(const Input& triangles, const std::vector<size_t>& sections, double density,
                     const std::vector<double>& scales) {
        try {
            const size_t count = triangle_count(triangles);
            auto result = std::make_unique<LightmapLayout>();
            {
                nb::gil_scoped_release release;
                *result = lightmap_layout(aligned(triangles), count, sections, density, scales);
            }
            auto* data = result.release();
            nb::capsule owner(data, [](void* p) noexcept { delete static_cast<LightmapLayout*>(p); });
            return nb::make_tuple(
                data->width, data->height, data->charts, Output(data->uv.data(), {count, 3, 2}, owner));
        } catch (const std::exception& error) {
            tc::Log::error(error, "[Lightmap] Cannot prepare atlas");
            throw;
        }
    }

    nb::tuple bake(const StaticVisibility& visibility,
                   const Input& triangles,
                   const Input& uv,
                   const std::array<size_t, 2>& size,
                   const Input& surfaces,
                   const std::array<double, 3>& sky,
                   std::vector<termin::Light> mixed,
                   std::vector<termin::Light> baked,
                   int samples,
                   int bounces,
                   double radius,
                   double bias,
                   bool return_diagnostics,
                   const std::vector<size_t>& sections,
                   size_t occluder_triangles) {
        try {
            const size_t count = triangle_count(triangles);
            const auto [width, height] = size;
            if (count != visibility.triangle_count() || occluder_triangles >= count || uv.ndim() != 3 ||
                uv.shape(0) != count - occluder_triangles || uv.shape(1) != 3 || uv.shape(2) != 2)
                throw std::invalid_argument("expected (N, 3, 2) lightmap UVs for the receivers in BVH input order");
            if (!width || !height || width > lightmap_limit || height > lightmap_limit)
                throw std::invalid_argument("lightmap dimensions must be in [1, 4096]");
            if (surfaces.ndim() != 4 || surfaces.shape(0) != count || surfaces.shape(1) != surfaces.shape(2) ||
                surfaces.shape(1) < 1 || surfaces.shape(1) > 32 ||
                surfaces.shape(3) != StaticVisibility::surface_channels)
                throw std::invalid_argument("expected (N, R, R, 12) surfaces in BVH input order, R in [1, 32]");
            const StaticVisibility::TransportSettings settings{aligned(surfaces),
                                                               surfaces.shape(1),
                                                               {sky[0], sky[1], sky[2]},
                                                               samples,
                                                               bounces,
                                                               radius,
                                                               bias,
                                                               mixed,
                                                               baked};
            std::unique_ptr<float[]> pixels;
            LightmapStats stats;
            {
                nb::gil_scoped_release release;
                pixels = std::make_unique<float[]>(width * height * 4);
                stats = trace_lightmap(visibility, aligned(triangles), aligned(uv), count - occluder_triangles,
                                       width, height, settings, pixels.get(), sections);
            }
            nb::capsule owner(pixels.get(), [](void* p) noexcept { delete[] static_cast<float*>(p); });
            Output result(pixels.release(), {height, width, 4}, owner);
            if (!return_diagnostics)
                return nb::make_tuple(result, stats.texels);
            nb::dict sampling;
            sampling["seam_samples"] = stats.seam_samples;
            sampling["positions_per_texel"] = LightmapStats::positions;
            sampling["guarded_texels"] = stats.guarded;
            sampling["recovered_texels"] = stats.recovered;
            sampling["center_only_texels"] = stats.center_only;
            nb::list examples;
            for (const auto& recovery : stats.examples) {
                nb::dict example;
                example["triangle"] = recovery.face;
                example["texels"] = recovery.texels;
                example["pixel"] = std::array{recovery.x, recovery.y};
                example["position"] = std::array{recovery.point.x, recovery.point.y, recovery.point.z};
                examples.append(example);
            }
            sampling["recoveries"] = examples;
            return nb::make_tuple(result, stats.texels, sampling);
        } catch (const std::exception& error) {
            tc::Log::error(error, "[Lightmap] Cannot trace atlas");
            throw;
        }
    }
} // namespace

void bind_lightmaps(nb::module_& module) {
    module.def("lightmap_layout",
               &layout,
               nb::arg("triangles").noconvert(),
               nb::arg("section_counts"),
               nb::arg("density"),
               nb::kw_only(),
               nb::arg("section_scales") = nb::tuple(),
               "Pack smooth charts per section at density * section_scale. "
               "Return width, height, chart count and float32[N,3,2] corner UVs.");
    module.def("trace_lightmap",
               &bake,
               nb::arg("visibility"),
               nb::arg("triangles").noconvert(),
               nb::arg("uv").noconvert(),
               nb::arg("size"),
               nb::arg("surfaces").noconvert(),
               nb::arg("sky"),
               nb::kw_only(),
               nb::arg("mixed") = nb::tuple(),
               nb::arg("baked") = nb::tuple(),
               nb::arg("samples") = 32,
               nb::arg("bounces") = 1,
               nb::arg("radius") = 100.0,
               nb::arg("bias") = 0.001,
               nb::arg("return_diagnostics") = false,
               nb::arg("section_counts") = nb::tuple(),
               nb::arg("occluder_triangles") = 0,
               "Return padded float32[H,W,4] and traced texel count. With return_diagnostics=True also return "
               "sampling statistics and recovered locations in BVH triangle order. Supply section_counts to "
               "stitch smooth UV seams within each mesh section. The last occluder_triangles faces "
               "affect visibility and transport but have no UVs.");
}
