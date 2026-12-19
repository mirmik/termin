#include "runtime_package_geometry.hpp"
#include "runtime_package_manifest.hpp"

#include <cstdio>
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
            const auto mode = string_field(item, "draw_mode", fallback == TC_DRAW_LINES ? "lines" : "triangles");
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

    void prepare_package_mesh(const nos::trent& spec, tc_mesh_data_builder* out) {
        const auto uuid = string_field(spec, "uuid");
        if (uuid.empty() || string_field(spec, "name", uuid).empty()) {
            throw std::runtime_error("mesh resource requires uuid and name");
        }
        const std::string context = "mesh '" + uuid + "'";
        const auto* layout_spec = dict_get(spec, "layout");
        const auto* vertex_spec = dict_get(spec, "vertices");
        const auto* index_spec = dict_get(spec, "indices");
        const auto* submeshes = dict_get(spec, "submeshes");
        if (!layout_spec || !layout_spec->is_list() || !vertex_spec || !vertex_spec->is_list() || !index_spec ||
            !index_spec->is_list()) {
            throw std::runtime_error(context + " requires layout, vertices and indices");
        }
        if (submeshes && !submeshes->is_list()) {
            throw std::runtime_error(context + " submeshes must be a list");
        }
        tc_vertex_layout layout;
        tc_vertex_layout_init(&layout);
        for (const auto& attrib : layout_spec->as_list()) {
            const auto name = string_field(attrib, "name");
            const auto components = mesh_field<uint8_t>(attrib, "components", context);
            const auto location = mesh_field<uint8_t>(attrib, "location", context);
            if (name.empty() || string_field(attrib, "type", "float32") != "float32" || !components ||
                !tc_vertex_layout_add(&layout, name.c_str(), components, TC_ATTRIB_FLOAT32, location)) {
                throw std::runtime_error(context + " has unsupported vertex layout");
            }
        }
        const size_t floats_per_vertex = layout.stride / sizeof(float);
        if (!floats_per_vertex) {
            throw std::runtime_error(context + " has empty vertex layout");
        }
        const auto& vertices = vertex_spec->as_list();
        const auto& indices = index_spec->as_list();
        if (vertices.empty() || vertices.size() % floats_per_vertex) {
            throw std::runtime_error(context + " vertex data does not match layout");
        }
        if (indices.empty()) {
            throw std::runtime_error(context + " has no indices");
        }

        // Decode into the final allocations. Keep them private until validation succeeds.
        TcMeshDraft draft;
        auto& data = draft.data;
        const size_t submesh_count = submeshes ? submeshes->as_list().size() : 0;
        if (!tc_mesh_data_builder_allocate(
                &data, vertices.size() / floats_per_vertex, &layout, indices.size(), submesh_count)) {
            throw std::runtime_error("failed to allocate " + context);
        }
        auto* vertex_data = static_cast<float*>(data.vertices);
        for (const auto& v : vertices) {
            if (!v.is_numer()) {
                throw std::runtime_error(context + " has non-numeric vertex data");
            }
            *vertex_data++ = static_cast<float>(v.as_numer());
        }
        auto* index_data = data.indices;
        for (const auto& idx : indices) {
            *index_data++ = mesh_integer<uint32_t>(idx, "index data", context);
        }
        const auto draw_mode = parse_draw_mode(spec);
        data.draw_mode = static_cast<uint8_t>(draw_mode);
        if (submesh_count) {
            auto* next = data.submeshes;
            for (const auto& item : submeshes->as_list()) {
                *next++ = parse_submesh(item, indices.size(), draw_mode, context);
            }
        } else {
            data.submeshes[0].draw_mode = data.draw_mode;
        }
        *out = std::exchange(draft.data, {});
    }

} // namespace termin::runtime::detail
