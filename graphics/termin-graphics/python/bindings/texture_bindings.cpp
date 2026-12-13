// texture_bindings.cpp - TcTexture Python bindings
#include <cstring>
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>
#include <stdexcept>

#include "tgfx/tgfx_texture_handle.hpp"

extern "C" {
#include <tcbase/tc_log.h>
}

namespace nb = nanobind;

using namespace termin;

namespace tgfx_bindings {

    static void require_u8_data(const TcTexture& texture) {
        const tc_texture* raw = texture.get();
        if (raw && raw->data &&
            (raw->format > TC_TEXTURE_R8 || tc_texture_data_size(raw) == 0 ||
             raw->channels != tc_texture_format_channels(static_cast<tc_texture_format>(raw->format)))) {
            tc_log_error("TcTexture numpy data requires a valid 8-bit texture");
            throw nb::value_error("TcTexture numpy data requires a valid 8-bit texture");
        }
    }

    void bind_texture(nb::module_& m) {
        nb::enum_<tgfx::TextureEncoding>(m, "TextureEncoding", nb::is_arithmetic())
            .value("LINEAR", tgfx::TextureEncoding::Linear)
            .value("SRGB", tgfx::TextureEncoding::SRGB)
            .export_values();

        nb::enum_<tc_sampler_filter>(m, "TextureFilter")
            .value("NEAREST", TC_SAMPLER_FILTER_NEAREST)
            .value("LINEAR", TC_SAMPLER_FILTER_LINEAR);

        nb::enum_<tc_sampler_address>(m, "TextureAddress")
            .value("REPEAT", TC_SAMPLER_ADDRESS_REPEAT)
            .value("MIRRORED_REPEAT", TC_SAMPLER_ADDRESS_MIRRORED_REPEAT)
            .value("CLAMP_TO_EDGE", TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE)
            .value("CLAMP_TO_BORDER", TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER);

        nb::class_<TcTexture>(m, "TcTexture")
            .def(nb::init<>())

            // Properties (read-only)
            .def_prop_ro("is_valid", &TcTexture::is_valid)
            .def_prop_ro("uuid", &TcTexture::uuid)
            .def_prop_ro("name", &TcTexture::name)
            .def_prop_ro("version", &TcTexture::version)
            .def_prop_ro("width", &TcTexture::width)
            .def_prop_ro("height", &TcTexture::height)
            .def_prop_ro("channels", &TcTexture::channels)
            .def_prop_rw("encoding", &TcTexture::encoding, &TcTexture::set_encoding)
            .def_prop_ro("flip_x", &TcTexture::flip_x)
            .def_prop_ro("flip_y", &TcTexture::flip_y)
            .def_prop_ro("transpose", &TcTexture::transpose)
            .def_prop_ro("source_path", &TcTexture::source_path)
            .def_prop_ro("data_size", &TcTexture::data_size)
            .def("source_pixels", [](const TcTexture& self) -> nb::object {
                const tc_texture* raw = self.get();
                if (!raw || !raw->data)
                    return nb::none();
                const size_t size = tc_texture_data_size(raw);
                if (!size) {
                    tc_log_error("TcTexture source_pixels requires valid CPU pixel data");
                    throw nb::value_error("invalid texture payload");
                }
                return nb::make_tuple(static_cast<int>(raw->format), nb::bytes(raw->data, size));
            }, "Return the storage format ID and a byte copy of the original CPU pixels, including float textures.")
            .def_prop_ro("min_filter", &TcTexture::min_filter)
            .def_prop_ro("mag_filter", &TcTexture::mag_filter)
            .def_prop_ro("mip_filter", &TcTexture::mip_filter)
            .def_prop_ro("address_u", &TcTexture::address_u)
            .def_prop_ro("address_v", &TcTexture::address_v)
            .def_prop_ro("address_w", &TcTexture::address_w)
            .def_prop_ro("mipmap", &TcTexture::mipmap)
            .def_prop_ro("clamp", &TcTexture::clamp)

            // Data as numpy array (read-only, returns copy)
            .def_prop_ro("data",
                         [](const TcTexture& self) -> nb::object {
                             if (!self.is_valid() || !self.data()) {
                                 return nb::none();
                             }
                             require_u8_data(self);
                             size_t size = self.data_size();
                             uint8_t* buf = new uint8_t[size];
                             std::memcpy(buf, self.data(), size);

                             size_t shape[3] = {static_cast<size_t>(self.height()),
                                                static_cast<size_t>(self.width()),
                                                static_cast<size_t>(self.channels())};

                             nb::capsule owner(buf, [](void* p) noexcept { delete[] static_cast<uint8_t*>(p); });

                             auto arr = nb::ndarray<nb::numpy, uint8_t, nb::shape<-1, -1, -1>>(buf, 3, shape, owner);
                             return nb::cast(arr);
                         })

            // Methods
            .def("bump_version", &TcTexture::bump_version)

            // Sync GPU-first texture to CPU
            .def("sync_to_cpu",
                 &TcTexture::sync_to_cpu,
                 "Sync GPU-first texture data to CPU. No-op for CPU-first textures. "
                 "After a successful call, .data returns pixel content.")

            .def("set_mipmap", &TcTexture::set_mipmap, nb::arg("enable"), "Enable/disable mipmap generation on upload")
            .def("set_clamp", &TcTexture::set_clamp, nb::arg("enable"), "Set all axes to clamp-to-edge or repeat")
            .def("set_filters",
                 &TcTexture::set_filters,
                 nb::arg("min_filter"),
                 nb::arg("mag_filter"),
                 nb::arg("mip_filter"),
                 "Set minification, magnification and mip-level filters without changing the image version")
            .def("set_wraps",
                 &TcTexture::set_wraps,
                 nb::arg("u"),
                 nb::arg("v"),
                 nb::arg("w"),
                 "Set independent U/V/W addressing without changing the image version")

            .def("set_transforms",
                 &TcTexture::set_transforms,
                 nb::arg("flip_x"),
                 nb::arg("flip_y"),
                 nb::arg("transpose"))

            .def("get_upload_data",
                 [](const TcTexture& self) {
                     require_u8_data(self);
                     auto [data, w, h] = self.get_upload_data();
                     if (data.empty()) {
                         return nb::make_tuple(nb::none(), nb::make_tuple(0, 0));
                     }

                     size_t size = data.size();
                     uint8_t* buf = new uint8_t[size];
                     std::memcpy(buf, data.data(), size);

                     size_t shape[3] = {
                         static_cast<size_t>(h), static_cast<size_t>(w), static_cast<size_t>(self.channels())};

                     nb::capsule owner(buf, [](void* p) noexcept { delete[] static_cast<uint8_t*>(p); });

                     auto arr = nb::ndarray<nb::numpy, uint8_t, nb::shape<-1, -1, -1>>(buf, 3, shape, owner);

                     return nb::make_tuple(arr, nb::make_tuple(w, h));
                 })

            // Static factory methods
            .def_static(
                "from_data",
                [](nb::ndarray<uint8_t, nb::c_contig, nb::device::cpu> data,
                   uint32_t width,
                   uint32_t height,
                   uint8_t channels,
                   bool flip_x,
                   bool flip_y,
                   bool transpose,
                   const std::string& name,
                   const std::string& source_path,
                   const std::string& uuid_hint,
                   tgfx::TextureEncoding encoding) {
                    const TexturePixelDataView pixels{data.data(), data.nbytes(), width, height, channels};
                    if (!tc_texture_validate_pixel_data(&pixels, nullptr))
                        throw nb::value_error("Texture buffer size must match positive width * height * channels (1..4)");
                    return TcTexture::from_data(
                        TcTextureCreateInfo{pixels,
                                            TextureTransformFlags{flip_x, flip_y, transpose},
                                            name,
                                            source_path,
                                            uuid_hint,
                                            encoding});
                },
                nb::arg("data"),
                nb::arg("width"),
                nb::arg("height"),
                nb::arg("channels") = 4,
                nb::arg("flip_x") = false,
                nb::arg("flip_y") = true,
                nb::arg("transpose") = false,
                nb::arg("name") = "",
                nb::arg("source_path") = "",
                nb::arg("uuid") = "",
                nb::arg("encoding") = tgfx::TextureEncoding::Linear)

            .def_static("white_1x1", &TcTexture::white_1x1)
            .def_static("white_1x1_srgb", &TcTexture::white_1x1_srgb)
            .def_static("normal_1x1", &TcTexture::normal_1x1)

            .def_static("from_uuid", &TcTexture::from_uuid, nb::arg("uuid"))

            .def_static("get_or_create", &TcTexture::get_or_create, nb::arg("uuid"))

            // Wrap a raw `tc_texture_handle` into a `TcTexture` instance. Used
            // by callers that already hold a handle from another binding (e.g.
            // `tc_render_target.color_texture`) and want to feed it into APIs
            // that expect `TcTexture` (material.set_texture, viewports, …).
            // Returns an invalid TcTexture if the handle is stale.
            .def_static(
                "from_handle",
                [](uint32_t index, uint32_t generation) {
                    tc_texture_handle h{index, generation};
                    return TcTexture(h);
                },
                nb::arg("index"),
                nb::arg("generation"));

        // Registry functions
        m.def("tc_texture_count", []() { return tc_texture_count(); });

        m.def("tc_texture_get_all_info", []() {
            size_t count = 0;
            tc_texture_info* infos = tc_texture_get_all_info(&count);
            if (!infos) {
                return nb::list();
            }

            nb::list result;
            for (size_t i = 0; i < count; ++i) {
                nb::dict d;
                d["uuid"] = infos[i].uuid;
                d["name"] = infos[i].name ? infos[i].name : "";
                d["source_path"] = infos[i].source_path ? infos[i].source_path : "";
                d["ref_count"] = infos[i].ref_count;
                d["version"] = infos[i].version;
                d["width"] = infos[i].width;
                d["height"] = infos[i].height;
                d["channels"] = infos[i].channels;
                d["format"] = infos[i].format;
                d["encoding"] = infos[i].encoding;
                d["is_loaded"] = (bool)infos[i].is_loaded;
                d["memory_bytes"] = infos[i].memory_bytes;
                result.append(d);
            }

            free(infos);
            return result;
        });

        // Lazy loading API
        m.def(
            "tc_texture_declare",
            [](const std::string& uuid, const std::string& name) {
                tc_texture_handle h = tc_texture_declare(uuid.c_str(), name.empty() ? nullptr : name.c_str());
                return TcTexture(h);
            },
            nb::arg("uuid"),
            nb::arg("name") = "",
            "Declare a texture that will be loaded lazily");

        m.def(
            "tc_texture_is_loaded",
            [](TcTexture& handle) { return tc_texture_is_loaded(handle.handle); },
            nb::arg("handle"),
            "Check if texture data is loaded");

        m.def(
            "tc_texture_ensure_loaded",
            [](TcTexture& handle) { return tc_texture_ensure_loaded(handle.handle); },
            nb::arg("handle"),
            "Ensure texture is loaded (triggers callback if needed)");
    }

} // namespace tgfx_bindings
