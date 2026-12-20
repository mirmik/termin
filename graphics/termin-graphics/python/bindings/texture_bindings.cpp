// texture_bindings.cpp - TcTexture Python bindings
#include <atomic>
#include <cstdlib>
#include <memory>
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

    using PixelArray = nb::ndarray<const uint8_t, nb::c_contig, nb::device::cpu>;
    using Filters = std::tuple<tc_sampler_filter, tc_sampler_filter, tc_sampler_filter>;
    using Wraps = std::tuple<tc_sampler_address, tc_sampler_address, tc_sampler_address>;

    static TexturePixelDataView checked_pixels(const PixelArray& data, uint32_t width, uint32_t height,
                                               uint8_t channels) {
        const TexturePixelDataView pixels{data.data(), data.nbytes(), width, height, channels};
        if (!tc_texture_validate_pixel_data(&pixels, nullptr))
            throw nb::value_error("Texture buffer size must match positive width * height * channels (1..4)");
        return pixels;
    }

    static tc_sampler_desc sampler(Filters filters, Wraps wraps) {
        auto value = tc_sampler_desc_default();
        std::tie(value.min_filter, value.mag_filter, value.mip_filter) = filters;
        std::tie(value.address_u, value.address_v, value.address_w) = wraps;
        return value;
    }

    static void require_u8_data(const tc_texture* raw) {
        if (raw && raw->data &&
            (raw->format > TC_TEXTURE_R8 || tc_texture_data_size(raw) == 0 ||
             raw->channels != tc_texture_format_channels(static_cast<tc_texture_format>(raw->format)))) {
            tc_log_error("TcTexture numpy data requires a valid 8-bit texture");
            throw nb::value_error("TcTexture numpy data requires a valid 8-bit texture");
        }
    }

    // Both Python arrays own detached bytes. The view and its shape are
    // always built from the same retained version, even during reimport.
    static nb::object pixel_array(std::vector<uint8_t> pixels, uint32_t width, uint32_t height, uint8_t channels) {
        auto storage = std::make_unique<std::vector<uint8_t>>(std::move(pixels));
        auto* data = storage->data();
        nb::capsule owner(storage.get(), [](void* p) noexcept { delete static_cast<std::vector<uint8_t>*>(p); });
        storage.release();
        const size_t shape[3] = {height, width, channels};
        return nb::cast(nb::ndarray<nb::numpy, uint8_t, nb::shape<-1, -1, -1>>(data, 3, shape, owner));
    }

    struct TextureDraft {
        std::atomic<tc_texture_draft*> draft;
        explicit TextureDraft(tc_texture_draft* value) : draft(value) {}
        ~TextureDraft() { tc_texture_discard(draft.load()); }
        bool commit() {
            auto* value = draft.exchange(nullptr);
            if (!value)
                throw std::runtime_error("Texture draft was already consumed");
            return tc_texture_commit(value);
        }
    };

    template<bool deferred>
    static auto publish_pixels(TcTexture& self, uint32_t expected_revision, PixelArray data,
                               uint32_t width, uint32_t height, uint8_t channels, bool flip_x,
                               bool flip_y, bool transpose, const std::string& name, const std::string& source_path,
                               tgfx::TextureEncoding encoding, bool mipmap, Filters filters, Wraps wraps) {
        if (self.is_pinned())
            throw nb::value_error("Cannot publish through a pinned texture");
        const tc_texture_desc desc{checked_pixels(data, width, height, channels),
                                   name.empty() ? nullptr : name.c_str(),
                                   source_path.empty() ? nullptr : source_path.c_str(),
                                   tgfx::to_tc_texture_encoding(encoding),
                                   flip_x, flip_y, transpose, mipmap, sampler(filters, wraps)};
        nb::gil_scoped_release release;
        if constexpr (deferred) {
            auto draft = std::make_unique<TextureDraft>(nullptr);
            draft->draft = tc_texture_prepare(self.handle, expected_revision, &desc);
            if (!draft->draft.load())
                throw std::runtime_error("Rejected stale or invalid texture preparation");
            return draft.release();
        } else {
            return tc_texture_publish(self.handle, expected_revision, &desc);
        }
    }

    void bind_texture(nb::module_& m) {
        nb::class_<TextureDraft>(m, "TextureDraft").def("commit", &TextureDraft::commit);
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

        constexpr Filters linear{TC_SAMPLER_FILTER_LINEAR, TC_SAMPLER_FILTER_LINEAR, TC_SAMPLER_FILTER_LINEAR};
        constexpr Wraps repeat{TC_SAMPLER_ADDRESS_REPEAT, TC_SAMPLER_ADDRESS_REPEAT, TC_SAMPLER_ADDRESS_REPEAT};
        nb::class_<TcTexture>(m, "TcTexture")
            .def(nb::init<>())

            // Properties (read-only)
            .def_prop_ro("is_valid", &TcTexture::is_valid)
            .def_prop_ro("uuid", &TcTexture::uuid)
            .def_prop_ro("name", &TcTexture::name)
            .def_prop_ro("version", &TcTexture::version)
            .def_prop_ro("revision", &TcTexture::revision, "Publication number, including sampler-only changes.")
            .def_prop_ro("is_pinned", &TcTexture::is_pinned)
            .def_prop_ro("is_builtin", [](const TcTexture& self) { return tc_texture_is_builtin(self.handle); })
            .def("pinned", &TcTexture::pinned, "Retain the current immutable contents without owning the record.")
            .def("_same_record", [](const TcTexture& self, const TcTexture& other) {
                return self.is_valid() && other.is_valid() && tc_texture_handle_eq(self.handle, other.handle);
            })
            .def("_unpublish", [](const TcTexture& self) {
                return !self.is_pinned() && tc_texture_unpublish(self.handle);
            })
            .def_prop_ro("_image_key", [](const TcTexture& self) {
                return nb::make_tuple(self.handle.index, self.handle.generation, self.version());
            })
            .def_prop_ro("width", &TcTexture::width)
            .def_prop_ro("height", &TcTexture::height)
            .def_prop_ro("channels", &TcTexture::channels)
            .def_prop_rw("encoding", &TcTexture::encoding, [](TcTexture& self, tgfx::TextureEncoding value) {
                if (!self.set_encoding(value))
                    throw std::runtime_error("cannot update texture encoding");
            })
            .def_prop_ro("flip_x", &TcTexture::flip_x)
            .def_prop_ro("flip_y", &TcTexture::flip_y)
            .def_prop_ro("transpose", &TcTexture::transpose)
            .def_prop_ro("source_path", &TcTexture::source_path)
            .def_prop_ro("data_size", &TcTexture::data_size)
            .def("source_pixels", [](const TcTexture& self) -> nb::object {
                const auto held = self.read();
                const tc_texture* raw = held.get();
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
                             const auto held = self.read();
                             if (!held || !held->data) {
                                 return nb::none();
                             }
                             require_u8_data(held.get());
                             const auto* start = static_cast<const uint8_t*>(held->data);
                             return pixel_array({start, start + tc_texture_data_size(held.get())},
                                                held->width, held->height, held->channels);
                         })

            // Methods
            .def("bump_version", &TcTexture::bump_version)

            .def("sync_to_cpu",
                 &TcTexture::sync_to_cpu,
                 "Check CPU pixel availability. GPU-first images require explicit device readback.")

            .def("set_mipmap", &TcTexture::set_mipmap, nb::arg("enable"), "Enable/disable mipmap generation on upload")
            .def("set_data",
                 [](TcTexture& self, PixelArray data, uint32_t width, uint32_t height, uint8_t channels) {
                     if (self.is_pinned()) {
                         tc_log_error("TcTexture::set_data: cannot edit a pinned texture");
                         return false;
                     }
                     return self.set_data(checked_pixels(data, width, height, channels));
                 },
                 nb::arg("data").noconvert(), nb::arg("width"), nb::arg("height"), nb::arg("channels") = 4,
                 "Replace CPU pixels, preserving texture settings. Requires contiguous uint8 data.")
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
                     const auto snapshot = self.pinned();
                     const auto held = snapshot.read();
                     require_u8_data(held.get());
                     auto [data, w, h] = snapshot.get_upload_data();
                     if (data.empty()) {
                         return nb::make_tuple(nb::none(), nb::make_tuple(0, 0));
                     }

                     return nb::make_tuple(pixel_array(std::move(data), w, h, held->channels), nb::make_tuple(w, h));
                 })

            .def("prepare", &publish_pixels<true>, nb::rv_policy::take_ownership,
                 nb::arg("expected_revision"), nb::arg("data"), nb::arg("width"), nb::arg("height"),
                 nb::arg("channels") = 4, nb::arg("flip_x") = false, nb::arg("flip_y") = true,
                 nb::arg("transpose") = false, nb::arg("name") = "", nb::arg("source_path") = "",
                 nb::arg("encoding") = tgfx::TextureEncoding::Linear, nb::arg("mipmap") = false,
                 nb::arg("filters") = linear, nb::arg("wraps") = repeat,
                 "Copy and filter a private CPU image. Call commit() once to publish it.")
            .def("publish", &publish_pixels<false>,
                 nb::arg("expected_revision"), nb::arg("data"), nb::arg("width"), nb::arg("height"),
                 nb::arg("channels") = 4, nb::arg("flip_x") = false, nb::arg("flip_y") = true,
                 nb::arg("transpose") = false, nb::arg("name") = "", nb::arg("source_path") = "",
                 nb::arg("encoding") = tgfx::TextureEncoding::Linear, nb::arg("mipmap") = false,
                 nb::arg("filters") = linear, nb::arg("wraps") = repeat,
                 "Replace pixels and sampling parameters together if the full revision still matches.")

            // Static factory methods
            .def_static("create", &TcTexture::create, nb::arg("uuid") = "",
                        "Create an editable CPU texture. Returns an invalid handle if the UUID is in use.")
            .def_static(
                "from_data",
                [](PixelArray data,
                   uint32_t width,
                   uint32_t height,
                   uint8_t channels,
                   bool flip_x,
                   bool flip_y,
                   bool transpose,
                   const std::string& name,
                   const std::string& source_path,
                   const std::string& uuid_hint,
                   tgfx::TextureEncoding encoding,
                   bool mipmap,
                   Filters filters,
                   Wraps wraps,
                   bool content_uuid) {
                    if (content_uuid && !uuid_hint.empty())
                        throw nb::value_error("uuid and content_uuid are mutually exclusive");
                    auto texture = TcTexture::from_data(TcTextureCreateInfo{
                        checked_pixels(data, width, height, channels), TextureTransformFlags{flip_x, flip_y, transpose},
                        name, source_path, uuid_hint, encoding, mipmap, sampler(filters, wraps), content_uuid});
                    if (!texture.is_valid())
                        throw std::runtime_error("failed to publish texture '" + name + "'");
                    return texture;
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
                nb::arg("encoding") = tgfx::TextureEncoding::Linear,
                nb::arg("mipmap") = false,
                nb::arg("filters") = linear,
                nb::arg("wraps") = repeat,
                nb::kw_only(),
                nb::arg("content_uuid") = false,
                "Create an independent texture, or reimport a shared record with uuid or content_uuid=True.")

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
            std::unique_ptr<tc_texture_info[], decltype(&free)> infos(tc_texture_get_all_info(&count), free);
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
                d["revision"] = infos[i].revision;
                d["width"] = infos[i].width;
                d["height"] = infos[i].height;
                d["channels"] = infos[i].channels;
                d["format"] = infos[i].format;
                d["encoding"] = infos[i].encoding;
                d["is_loaded"] = (bool)infos[i].is_loaded;
                d["memory_bytes"] = infos[i].memory_bytes;
                result.append(d);
            }

            return result;
        });

        // Lazy loading API
        m.def(
            "tc_texture_declare",
            [](const std::string& uuid, const std::string& name) {
                tc_texture_handle h = tc_texture_declare(uuid.c_str(), name.empty() ? nullptr : name.c_str());
                return TcTexture::adopt(h);
            },
            nb::arg("uuid"),
            nb::arg("name") = "",
            "Declare a texture that will be loaded lazily");

        m.def(
            "tc_texture_is_loaded",
            [](TcTexture& handle) { return handle.is_pinned() || tc_texture_is_loaded(handle.handle); },
            nb::arg("handle"),
            "Check if texture data is loaded");

        m.def(
            "tc_texture_ensure_loaded",
            [](TcTexture& handle) { return handle.is_pinned() || tc_texture_ensure_loaded(handle.handle); },
            nb::arg("handle"),
            "Ensure texture is loaded (triggers callback if needed)");
    }

} // namespace tgfx_bindings
