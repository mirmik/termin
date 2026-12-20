#include "../static_visibility.hpp"

#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/vector.h>
#include <tcbase/tc_log.hpp>

namespace nb = nanobind;
using termin::bake::StaticVisibility;

namespace {
    using Input = nb::ndarray<nb::numpy, const float, nb::c_contig, nb::device::cpu>;
    using Output = nb::ndarray<nb::numpy, float, nb::ndim<1>, nb::c_contig>;
    using Probes = nb::ndarray<nb::numpy, float, nb::c_contig>;
    using ProbeFormat = StaticVisibility::ProbeFormat;

    const float* aligned_data(const Input& array) {
        if (reinterpret_cast<uintptr_t>(array.data()) % alignof(float) != 0)
            throw std::invalid_argument("visibility arrays must be aligned for float32");
        return array.data();
    }

    size_t point_count(const Input& points) {
        if (points.ndim() != 2 || points.shape(1) != 3)
            throw std::invalid_argument("points must have shape (N, 3)");
        return points.shape(0);
    }

    const float* normal_data(const Input& normals, size_t count, const char* name) {
        if (normals.ndim() != 2 || normals.shape(1) != 3 || normals.shape(0) != count)
            throw std::invalid_argument(std::string(name) + " must have the same (N, 3) shape as points");
        return aligned_data(normals);
    }

    template <class Query> Output sample(const Input& points, const Input& normals, Query query) {
        try {
            const size_t count = point_count(points);
            const float* n = normal_data(normals, count, "normals");
            auto values = std::make_unique_for_overwrite<float[]>(count);
            {
                nb::gil_scoped_release release;
                query(aligned_data(points), n, std::span<float>(values.get(), count));
            }
            nb::capsule owner(values.get(), [](void* data) noexcept { delete[] static_cast<float*>(data); });
            return Output(values.release(), {count}, owner);
        } catch (const std::exception& error) {
            tc::Log::error(error, "[StaticVisibility] Cannot sample visibility");
            throw;
        }
    }

    StaticVisibility::TransportSettings transport_settings(const StaticVisibility& self,
                                                           const Input& surfaces,
                                                           const std::array<double, 3>& sky,
                                                           int samples,
                                                           int bounces,
                                                           double radius,
                                                           double bias,
                                                           std::span<const termin::Light> mixed,
                                                           std::span<const termin::Light> baked) {
        if (surfaces.ndim() != 4 || surfaces.shape(0) != self.triangle_count() ||
            surfaces.shape(1) != surfaces.shape(2) || surfaces.shape(1) < 1 || surfaces.shape(1) > 32 ||
            surfaces.shape(3) != StaticVisibility::surface_channels)
            throw std::invalid_argument("surfaces must have shape (triangle_count, R, R, 12) with R in [1, 32]");
        return {aligned_data(surfaces),
                surfaces.shape(1),
                {sky[0], sky[1], sky[2]},
                samples,
                bounces,
                radius,
                bias,
                mixed,
                baked};
    }

    Probes sample_indirect(const StaticVisibility& self,
                           const Input& points,
                           const Input& surfaces,
                           const std::array<double, 3>& sky,
                           int samples,
                           int bounces,
                           double radius,
                           double bias,
                           ProbeFormat format,
                           std::span<const termin::Light> mixed,
                           std::span<const termin::Light> baked) {
        try {
            const size_t count = point_count(points);
            const auto settings = transport_settings(self, surfaces, sky, samples, bounces, radius, bias, mixed, baked);
            const size_t size = count * (format == ProbeFormat::SH1 ? 12 : 3);
            auto values = std::make_unique_for_overwrite<float[]>(size);
            {
                nb::gil_scoped_release release;
                self.indirect(aligned_data(points), {values.get(), size}, settings, format);
            }
            nb::capsule owner(values.get(), [](void* data) noexcept { delete[] static_cast<float*>(data); });
            if (format == ProbeFormat::SH1)
                return Probes(values.release(), {count, 4, 3}, owner);
            return Probes(values.release(), {count, 3}, owner);
        } catch (const std::exception& error) {
            tc::Log::error(error, "[StaticVisibility] Cannot sample indirect light");
            throw;
        }
    }

    Probes indirect(const StaticVisibility& self,
                    const Input& points,
                    const Input& surfaces,
                    const std::array<double, 3>& sky,
                    int samples,
                    int bounces,
                    double radius,
                    double bias) {
        return sample_indirect(self, points, surfaces, sky, samples, bounces, radius, bias, ProbeFormat::Rgb, {}, {});
    }

    Probes indirect_sh(const StaticVisibility& self,
                       const Input& points,
                       const Input& surfaces,
                       const std::array<double, 3>& sky,
                       std::vector<termin::Light> mixed,
                       std::vector<termin::Light> baked,
                       int samples,
                       int bounces,
                       double radius,
                       double bias) {
        // The vector casters copy each Light before sample_indirect releases
        // the GIL. The spans therefore never refer to a live Python object.
        return sample_indirect(
            self, points, surfaces, sky, samples, bounces, radius, bias, ProbeFormat::SH1, mixed, baked);
    }

    Probes surface_light(const StaticVisibility& self,
                         const Input& points,
                         const Input& normals,
                         const Input& surfaces,
                         const std::array<double, 3>& sky,
                         std::vector<termin::Light> mixed,
                         std::vector<termin::Light> baked,
                         int samples,
                         int bounces,
                         double radius,
                         double bias,
                         const std::optional<Input>& geometric_normals) {
        try {
            const size_t count = point_count(points);
            const float* n = normal_data(normals, count, "normals");
            const float* faces =
                geometric_normals ? normal_data(*geometric_normals, count, "geometric_normals") : nullptr;
            const auto settings = transport_settings(self, surfaces, sky, samples, bounces, radius, bias, mixed, baked);
            auto values = std::make_unique_for_overwrite<float[]>(4 * count);
            {
                nb::gil_scoped_release release;
                self.surface_light(aligned_data(points), n, faces, {values.get(), 4 * count}, settings);
            }
            nb::capsule owner(values.get(), [](void* data) noexcept { delete[] static_cast<float*>(data); });
            return Probes(values.release(), {count, 4}, owner);
        } catch (const std::exception& error) {
            tc::Log::error(error, "[StaticVisibility] Cannot sample surface light");
            throw;
        }
    }

    Probes filter_indirect(const StaticVisibility& self,
                           const Input& rgb,
                           const std::array<double, 3>& origin,
                           float spacing,
                           float bias) {
        try {
            const bool sh = rgb.ndim() == 5 && rgb.shape(3) == 4 && rgb.shape(4) == 3;
            if (!sh && !(rgb.ndim() == 4 && rgb.shape(3) == 3))
                throw std::invalid_argument("rgb must have shape (nz, ny, nx, 3) or (nz, ny, nx, 4, 3)");
            termin::Vec3i shape;
            for (int k = 0; k < 3; ++k) {
                const size_t size = rgb.shape(2 - k);
                if (!size || size > std::numeric_limits<int>::max())
                    throw std::invalid_argument("rgb must have nonempty axes of representable size");
                shape[k] = static_cast<int>(size);
            }
            auto values = std::make_unique_for_overwrite<float[]>(rgb.size());
            {
                nb::gil_scoped_release release;
                self.filter_indirect(aligned_data(rgb),
                                     values.get(),
                                     sh ? ProbeFormat::SH1 : ProbeFormat::Rgb,
                                     shape,
                                     {origin[0], origin[1], origin[2]},
                                     spacing,
                                     bias);
            }
            nb::capsule owner(values.get(), [](void* data) noexcept { delete[] static_cast<float*>(data); });
            if (sh)
                return Probes(values.release(), {rgb.shape(0), rgb.shape(1), rgb.shape(2), 4, 3}, owner);
            return Probes(values.release(), {rgb.shape(0), rgb.shape(1), rgb.shape(2), 3}, owner);
        } catch (const std::exception& error) {
            tc::Log::error(error, "[StaticVisibility] Cannot filter indirect light");
            throw;
        }
    }
} // namespace

void bind_static_visibility(nb::module_& module) {
    nb::class_<StaticVisibility>(module, "StaticVisibility", "Offline visibility of two-sided world-space triangles.")
        .def(
            "__init__",
            [](StaticVisibility* self, const Input& triangles) {
                try {
                    if (triangles.ndim() != 3 || triangles.shape(1) != 3 || triangles.shape(2) != 3)
                        throw std::invalid_argument("triangles must have shape (N, 3, 3)");
                    nb::gil_scoped_release release;
                    new (self) StaticVisibility(aligned_data(triangles), triangles.shape(0));
                } catch (const std::exception& error) {
                    tc::Log::error(error, "[StaticVisibility] Cannot prepare triangles");
                    throw;
                }
            },
            nb::arg("triangles").noconvert(),
            "Copy a C-contiguous float32 (N, 3, 3) array and build a reusable BVH.")
        .def(
            "hemisphere",
            [](const StaticVisibility& self,
               const Input& points,
               const Input& normals,
               int samples,
               double radius,
               double bias) {
                return sample(points, normals, [&](const float* p, const float* n, std::span<float> out) {
                    self.hemisphere(p, n, out, samples, radius, bias);
                });
            },
            nb::arg("points").noconvert(),
            nb::arg("normals").noconvert(),
            nb::arg("samples") = 64,
            nb::arg("radius") = 100.0,
            nb::arg("bias") = 0.001,
            "Cosine-weighted open fraction above each normal. Positions, radius and normal bias use scene units.")
        .def(
            "directional",
            [](const StaticVisibility& self,
               const Input& points,
               const Input& normals,
               const std::array<double, 3>& direction,
               double radius,
               double bias) {
                return sample(points, normals, [&](const float* p, const float* n, std::span<float> out) {
                    self.directional(p, n, out, {direction[0], direction[1], direction[2]}, radius, bias);
                });
            },
            nb::arg("points").noconvert(),
            nb::arg("normals").noconvert(),
            nb::arg("direction"),
            nb::arg("radius") = 100.0,
            nb::arg("bias") = 0.001,
            "One if the ray towards direction is clear, zero if blocked. No cosine term or light intensity.")
        .def("indirect",
             &indirect,
             nb::arg("points").noconvert(),
             nb::arg("surfaces").noconvert(),
             nb::arg("sky"),
             nb::kw_only(),
             nb::arg("samples") = 32,
             nb::arg("bounces") = 1,
             nb::arg("radius") = 100.0,
             nb::arg("bias") = 0.001,
             "Mean linear RGB from emission and diffuse paths at isotropic probes, excluding the direct sky.")
        .def("indirect_sh",
             &indirect_sh,
             nb::arg("points").noconvert(),
             nb::arg("surfaces").noconvert(),
             nb::arg("sky"),
             nb::kw_only(),
             nb::arg("mixed") = nb::tuple(),
             nb::arg("baked") = nb::tuple(),
             nb::arg("samples") = 32,
             nb::arg("bounces") = 1,
             nb::arg("radius") = 100.0,
             nb::arg("bias") = 0.001,
             "Diffuse DC, X, Y, Z coefficients per RGB probe. Mixed lights contribute only via reflections.")
        .def("surface_light",
             &surface_light,
             nb::arg("points").noconvert(),
             nb::arg("normals").noconvert(),
             nb::arg("surfaces").noconvert(),
             nb::arg("sky"),
             nb::kw_only(),
             nb::arg("mixed") = nb::tuple(),
             nb::arg("baked") = nb::tuple(),
             nb::arg("samples") = 32,
             nb::arg("bounces") = 1,
             nb::arg("radius") = 100.0,
             nb::arg("bias") = 0.001,
             nb::arg("geometric_normals").noconvert() = nb::none(),
             "Per texel [sky visibility, RGB irradiance / pi] including sky, reflections and direct baked lights. "
             "Supply world-space geometric normals for bias and hemisphere clipping with normal maps.")
        .def(
            "probe_bsp",
            [](const StaticVisibility& self,
               std::array<int, 3> shape,
               std::array<double, 3> origin,
               float spacing,
               float bias) {
                try {
                    std::vector<uint8_t> data;
                    {
                        nb::gil_scoped_release release;
                        data = self.probe_bsp(
                            {shape[0], shape[1], shape[2]}, {origin[0], origin[1], origin[2]}, spacing, bias);
                    }
                    return nb::bytes(data.data(), data.size());
                } catch (const std::exception& error) {
                    tc::Log::error(error, "[StaticVisibility] Cannot build probe visibility");
                    throw;
                }
            },
            nb::arg("size"),
            nb::arg("origin"),
            nb::arg("spacing"),
            nb::arg("bias") = 0.001,
            "Build per-cell visibility trees for a probe grid. Size and origin are XYZ.")
        .def("filter_indirect",
             &filter_indirect,
             nb::arg("rgb").noconvert(),
             nb::arg("origin"),
             nb::arg("spacing"),
             nb::arg("bias") = 0.001,
             "Normalize a 3x3x3 RGB or SH kernel over visible neighbors. Grid is ZYX, origin is XYZ before Z bias.");
}
