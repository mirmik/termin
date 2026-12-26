#include "runtime_package_geometry.hpp"
#include "runtime_package_manifest.hpp"

#include <bit>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

#include <tcbase/trent/json.h>
#include <termin/image/image_decode.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

namespace termin::runtime::detail {
    namespace {

        tc_texture_desc texture_settings(const nos::trent& spec, const std::string& uuid) {
            const std::string context = "texture '" + uuid + "' import_settings";
            const auto* settings = dict_get(spec, "import_settings");
            if (!settings || !settings->is_dict()) {
                throw std::runtime_error(context + " must be an object");
            }
            const auto boolean = [&](const char* key) {
                const auto* value = dict_get(*settings, key);
                if (!value || !value->is_bool()) {
                    throw std::runtime_error(context + " field '" + key + "' must be boolean");
                }
                return value->as_bool();
            };

            tc_texture_desc desc{};
            desc.sampler = tc_sampler_desc_default();
            desc.flip_x = boolean("flip_x");
            desc.flip_y = boolean("flip_y");
            desc.transpose = boolean("transpose");
            const auto* encoding = dict_get(*settings, "encoding");
            if (!encoding || !encoding->is_string()) {
                throw std::runtime_error(context + " field 'encoding' must be a string");
            }
            if (encoding->as_string() == "srgb") {
                desc.encoding = TC_TEXTURE_ENCODING_SRGB;
            } else if (encoding->as_string() == "linear") {
                desc.encoding = TC_TEXTURE_ENCODING_LINEAR;
            } else {
                throw std::runtime_error(context + " field 'encoding' must be 'srgb' or 'linear'");
            }
            if (dict_get(*settings, "mipmaps")) {
                desc.mipmap = boolean("mipmaps");
            }
            if (dict_get(*settings, "filter")) {
                const auto filter = string_field(*settings, "filter");
                if (filter != "linear" && filter != "nearest") {
                    throw std::runtime_error(context + " field 'filter' must be 'linear' or 'nearest'");
                }
                desc.sampler.min_filter = desc.sampler.mag_filter = desc.sampler.mip_filter =
                    filter == "nearest" ? TC_SAMPLER_FILTER_NEAREST : TC_SAMPLER_FILTER_LINEAR;
            }
            if (dict_get(*settings, "wrap")) {
                const auto wrap = string_field(*settings, "wrap");
                if (wrap != "clamp" && wrap != "repeat") {
                    throw std::runtime_error(context + " field 'wrap' must be 'clamp' or 'repeat'");
                }
                desc.sampler.address_u = desc.sampler.address_v = desc.sampler.address_w =
                    wrap == "clamp" ? TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE : TC_SAMPLER_ADDRESS_REPEAT;
            }
            return desc;
        }

        tc_draw_mode parse_draw_mode(const nos::trent& item, tc_draw_mode fallback = TC_DRAW_TRIANGLES) {
            if (!dict_get(item, "draw_mode"))
                return fallback;
            const auto mode = string_field(item, "draw_mode");
            if (mode != "lines" && mode != "triangles")
                throw std::runtime_error("unsupported mesh draw mode '" + mode + "'");
            return mode == "lines" ? TC_DRAW_LINES : TC_DRAW_TRIANGLES;
        }

        template <typename T> T mesh_integer(const nos::trent& value, const char* field, const std::string& context) {
            if (value.is_numer()) {
                const auto n = value.as_numer();
                if (n >= std::numeric_limits<T>::lowest() && n <= std::numeric_limits<T>::max() &&
                    n == static_cast<T>(n)) {
                    return static_cast<T>(n);
                }
            }
            throw std::runtime_error(context + " has invalid " + field);
        }

        template <typename T> T mesh_field(const nos::trent& item, const char* field, const std::string& context) {
            const auto* value = dict_get(item, field);
            return value ? mesh_integer<T>(*value, field, context) : 0;
        }

        tc_submesh
        parse_submesh(const nos::trent& item, size_t index_count, tc_draw_mode draw_mode, const std::string& context) {
            if (!item.is_dict()) {
                throw std::runtime_error(context + " has invalid submesh entry");
            }
            tc_submesh submesh{};
            submesh.first_index = mesh_field<uint32_t>(item, "first_index", context);
            submesh.index_count = mesh_field<uint32_t>(item, "index_count", context);
            submesh.vertex_offset = mesh_field<int32_t>(item, "vertex_offset", context);
            submesh.material_slot = mesh_field<uint32_t>(item, "material_slot", context);
            submesh.draw_mode = static_cast<uint8_t>(parse_draw_mode(item, draw_mode));
            std::snprintf(submesh.name, sizeof(submesh.name), "%s", string_field(item, "name").c_str());
            if (!submesh.index_count || submesh.first_index > index_count ||
                submesh.index_count > index_count - submesh.first_index) {
                throw std::runtime_error(context + " has invalid submesh range");
            }
            return submesh;
        }

        // Blob entries and the end of the JSON header need not be aligned.
        void copy_words(void* target, std::span<const uint8_t> bytes) {
            if constexpr (std::endian::native == std::endian::little) {
                std::memcpy(target, bytes.data(), bytes.size());
            } else {
                for (size_t offset = 0; offset < bytes.size(); offset += 4) {
                    const auto word = read_u32_le(bytes.data() + offset);
                    std::memcpy(static_cast<uint8_t*>(target) + offset, &word, sizeof(word));
                }
            }
        }

        void decode_binary_buffers(const nos::trent& spec,
                                   std::span<const uint8_t> payload,
                                   const tc_vertex_layout& layout,
                                   size_t submesh_count,
                                   tc_mesh_data_builder& data,
                                   const std::string& context) {
            static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
            const auto vertices = mesh_field<uint32_t>(spec, "vertex_count", context);
            const auto indices = mesh_field<uint32_t>(spec, "index_count", context);
            const auto stride = mesh_field<uint16_t>(spec, "stride", context);
            const uint64_t vertex_bytes = uint64_t(vertices) * stride;
            const uint64_t index_bytes = uint64_t(indices) * sizeof(uint32_t);
            const auto targets = mesh_field<uint32_t>(spec, "morph_target_count", context);
            static_assert(sizeof(tc_vec3f) == 3 * sizeof(float));
            const uint64_t target_bytes = sizeof(float) + uint64_t(vertices) * 2 * sizeof(tc_vec3f);
            const uint64_t base_bytes = vertex_bytes + index_bytes;
            if (!vertices || !indices || stride != layout.stride ||
                base_bytes > payload.size() || (payload.size() - base_bytes) % target_bytes ||
                (payload.size() - base_bytes) / target_bytes != targets) {
                throw std::runtime_error(context + " payload size does not match layout and counts");
            }
            if (!tc_mesh_data_builder_allocate(&data, vertices, &layout, indices, submesh_count))
                throw std::runtime_error("failed to allocate " + context);
            auto consume = [&](void* dest, size_t bytes) {
                copy_words(dest, payload.first(bytes));
                payload = payload.subspan(bytes);
            };
            consume(data.vertices, static_cast<size_t>(vertex_bytes));
            consume(data.indices, static_cast<size_t>(index_bytes));
            if (targets) {
                if (!tc_mesh_data_builder_allocate_morphs(&data, targets))
                    throw std::runtime_error("failed to allocate morphs for " + context);
                const size_t delta_bytes = size_t(targets) * vertices * sizeof(tc_vec3f);
                consume(data.morph_weights, size_t(targets) * sizeof(float));
                consume(data.morph_positions, delta_bytes);
                consume(data.morph_normals, delta_bytes);
            }
        }

        void decode_json_buffers(const nos::trent& spec,
                                 const tc_vertex_layout& layout,
                                 size_t submesh_count,
                                 tc_mesh_data_builder& data,
                                 const std::string& context) {
            const auto* vertices = dict_get(spec, "vertices");
            const auto* indices = dict_get(spec, "indices");
            const size_t floats_per_vertex = layout.stride / sizeof(float);
            if (!vertices || !vertices->is_list() || vertices->as_list().empty() ||
                vertices->as_list().size() % floats_per_vertex) {
                throw std::runtime_error(context + " vertex data does not match layout");
            }
            if (!indices || !indices->is_list() || indices->as_list().empty())
                throw std::runtime_error(context + " has no indices");
            if (!tc_mesh_data_builder_allocate(&data,
                                               vertices->as_list().size() / floats_per_vertex,
                                               &layout,
                                               indices->as_list().size(),
                                               submesh_count)) {
                throw std::runtime_error("failed to allocate " + context);
            }
            auto* next = static_cast<float*>(data.vertices);
            for (const auto& value : vertices->as_list()) {
                if (!value.is_numer())
                    throw std::runtime_error(context + " has non-numeric vertex data");
                *next++ = static_cast<float>(value.as_numer());
            }
            auto* index = data.indices;
            for (const auto& value : indices->as_list())
                *index++ = mesh_integer<uint32_t>(value, "index data", context);
        }

    } // namespace

    tc_texture_draft* prepare_package_texture(const RuntimePackageReader& reader,
                                              const std::string& path,
                                              const std::string& uuid,
                                              tc_texture_handle handle,
                                              uint32_t expected) {
        const nos::trent spec = nos::json::parse(read_text_file(reader, path));
        if (!spec.is_dict()) {
            throw std::runtime_error("texture spec must be an object");
        }
        const auto spec_uuid = string_field(spec, "uuid");
        const auto name = string_field(spec, "name");
        const auto source = string_field(spec, "source_path");
        if (spec_uuid.empty() || name.empty() || source.empty()) {
            throw std::runtime_error("texture resource requires uuid, name and source_path");
        }
        if (uuid != spec_uuid) {
            throw std::runtime_error("texture resource manifest uuid does not match spec uuid '" + spec_uuid + "'");
        }
        auto desc = texture_settings(spec, uuid);
        if (!reader.contains(source)) {
            throw std::runtime_error("texture '" + uuid + "' source file not found: " + reader.describe(source));
        }
        const auto encoded = reader.read(source);
        const auto source_path = reader.describe(source);
        const auto decoded = image::decode_rgba8(encoded.view(), source_path);
        if (decoded.width <= 0 || decoded.height <= 0 || decoded.channels != 4) {
            throw std::runtime_error("texture '" + uuid + "' decoder returned an invalid RGBA8 image");
        }
        desc.pixels = {decoded.pixels.data(),
                       decoded.pixels.size(),
                       static_cast<uint32_t>(decoded.width),
                       static_cast<uint32_t>(decoded.height),
                       static_cast<uint8_t>(decoded.channels)};
        desc.name = name.c_str();
        desc.source_path = source_path.c_str();
        auto* draft = tc_texture_prepare(handle, expected, &desc);
        if (!draft) {
            throw std::runtime_error("failed to publish texture '" + uuid + "' from " + reader.describe(path));
        }
        return draft;
    }

    std::string prepare_package_mesh(const RuntimePackageReader& reader,
                                     const std::string& path,
                                     const std::string& uuid,
                                     tc_mesh_data_builder* out) {
        const auto file = reader.read(path);
        auto metadata = file.view();
        std::span<const uint8_t> payload;
        const bool binary = path.ends_with(".tmesh");
        if (binary) {
            if (file.size < 8 || std::memcmp(file.data, "TMS1", 4) != 0)
                throw std::runtime_error("invalid mesh format or version in " + path);
            const size_t length = read_u32_le(file.data + 4);
            if (!length || length > file.size - 8)
                throw std::runtime_error("invalid mesh metadata size in " + path);
            metadata = file.view().subspan(8, length);
            payload = file.view().subspan(8 + length);
        }
        const auto spec =
            nos::json::parse(std::string(reinterpret_cast<const char*>(metadata.data()), metadata.size()));
        const auto mesh_name = string_field(spec, "name", binary ? "" : uuid);
        if (uuid.empty() || uuid.size() >= TC_UUID_SIZE || uuid.find('\0') != std::string::npos || mesh_name.empty() ||
            mesh_name.find('\0') != std::string::npos) {
            throw std::runtime_error("mesh resource requires uuid and name");
        }
        if (string_field(spec, "uuid") != uuid)
            throw std::runtime_error("mesh uuid mismatch in " + path);
        const std::string context = "mesh '" + uuid + "'";
        const auto* layout_spec = dict_get(spec, "layout");
        const auto* submeshes = dict_get(spec, "submeshes");
        if (binary &&
            (dict_get(spec, "vertices") || dict_get(spec, "indices") || !submeshes || !dict_get(spec, "draw_mode"))) {
            throw std::runtime_error(context + " has invalid TMS1 metadata");
        }
        if (!layout_spec || !layout_spec->is_list() || layout_spec->as_list().empty()) {
            throw std::runtime_error(context + " requires a non-empty vertex layout");
        }
        if (submeshes && !submeshes->is_list()) {
            throw std::runtime_error(context + " submeshes must be a list");
        }
        tc_vertex_layout layout;
        tc_vertex_layout_init(&layout);
        if (const auto* flag = dict_get(spec, "use_shader_input_locations")) {
            if (!flag->is_bool())
                throw std::runtime_error(context + " has invalid use_shader_input_locations");
            layout.use_shader_input_locations = flag->as_bool();
        }
        for (const auto& attrib : layout_spec->as_list()) {
            const auto name = string_field(attrib, "name");
            const auto components = mesh_field<uint8_t>(attrib, "components", context);
            const auto location = mesh_field<uint8_t>(attrib, "location", context);
            if (name.empty() || name.size() >= TC_ATTRIB_NAME_MAX || name.find('\0') != std::string::npos ||
                (binary && !dict_get(attrib, "location")) ||
                string_field(attrib, "type", binary ? "" : "float32") != "float32" || !components || components > 4 ||
                !tc_vertex_layout_add(&layout, name.c_str(), components, TC_ATTRIB_FLOAT32, location)) {
                throw std::runtime_error(context + " has unsupported vertex layout");
            }
        }

        // Decode into the final allocations. Keep them private until validation succeeds.
        TcMeshDraft draft;
        auto& data = draft.data;
        const size_t submesh_count = submeshes ? submeshes->as_list().size() : 0;
        if (binary)
            decode_binary_buffers(spec, payload, layout, submesh_count, data, context);
        else
            decode_json_buffers(spec, layout, submesh_count, data, context);
        const auto draw_mode = parse_draw_mode(spec);
        data.draw_mode = static_cast<uint8_t>(draw_mode);
        if (submesh_count) {
            auto* next = data.submeshes;
            for (const auto& item : submeshes->as_list()) {
                if (binary && (!dict_get(item, "first_index") || !dict_get(item, "draw_mode")))
                    throw std::runtime_error(context + " has incomplete submesh metadata");
                *next++ = parse_submesh(item, data.index_count, draw_mode, context);
            }
        } else {
            data.submeshes[0].draw_mode = data.draw_mode;
        }
        for (size_t i = 0; i < data.submesh_count; ++i) {
            const auto& part = data.submeshes[i];
            for (size_t j = 0; j < part.index_count; ++j) {
                const int64_t vertex = int64_t(data.indices[part.first_index + j]) + part.vertex_offset;
                if (vertex < 0 || uint64_t(vertex) >= data.vertex_count)
                    throw std::runtime_error(context + " has out-of-range vertex index");
            }
        }
        *out = std::exchange(draft.data, {});
        return mesh_name;
    }

} // namespace termin::runtime::detail
