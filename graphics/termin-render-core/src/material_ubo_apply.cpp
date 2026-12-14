#include "tcbase/profiler_scope.hpp"
// material_ubo_apply.cpp - Apply material phase resources by reflected names.
#include "termin/render/material_ubo_apply.hpp"
#include "termin/geom/color.hpp"
#include "termin/render/shader_abi.hpp"
#include "termin/render/tgfx2_bridge.hpp"

#include "tcbase/tc_log.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/frame_data_cache.hpp"
#include "tgfx2/render_context.hpp"

#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

extern "C" {
#include "tgfx/resources/tc_material_registry.h"
#include "tgfx/resources/tc_shader_registry.h"
}

namespace termin {

    namespace {

        const char* shader_debug_name(const tc_shader* shader) {
            if (!shader)
                return "<null>";
            if (shader->name && shader->name[0] != '\0')
                return shader->name;
            if (shader->uuid[0] != '\0')
                return shader->uuid;
            return "<unnamed>";
        }

        void
        log_missing_material_resource_once(const tc_shader* shader, const char* resource_name, const char* reason) {
            static std::mutex mutex;
            static std::unordered_set<std::string> emitted;

            std::string key = std::string(shader_debug_name(shader)) + "\n" + (resource_name ? resource_name : "") +
                              "\n" + (reason ? reason : "");
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!emitted.insert(key).second) {
                    return;
                }
            }

            tc::Log::error("[MaterialPipeline] shader '%s' is missing reflected material resource '%s': %s",
                           shader_debug_name(shader),
                           resource_name ? resource_name : "<null>",
                           reason ? reason : "required by material phase");
        }

        void log_unresolved_texture_source_once(const tc_material* material, const tc_material_texture_source& source) {
            static std::mutex mutex;
            static std::unordered_set<std::string> emitted;
            const char* material_name = material && material->header.name ? material->header.name : "<unnamed>";
            const std::string key = std::string(material_name) + "\n" + source.uniform_name + "\n" + source.kind +
                                    "\n" + source.source_name + "\n" + source.channel;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!emitted.insert(key).second)
                    return;
            }
            tc::Log::error("[MaterialPipeline] material '%s' texture '%s' cannot resolve %s source '%s' channel '%s' "
                           "in the current render context",
                           material_name,
                           source.uniform_name,
                           source.kind,
                           source.source_name,
                           source.channel);
        }

        inline bool type_is(const char* type, const char* expected) {
            return type && std::strcmp(type, expected) == 0;
        }

        const char* uniform_type_name(uint8_t type) {
            switch (type) {
            case TC_UNIFORM_BOOL:
                return "Bool";
            case TC_UNIFORM_INT:
                return "Int";
            case TC_UNIFORM_FLOAT:
                return "Float";
            case TC_UNIFORM_VEC2:
                return "Vec2";
            case TC_UNIFORM_VEC3:
                return "Vec3";
            case TC_UNIFORM_VEC4:
                return "Vec4";
            case TC_UNIFORM_SRGB_COLOR:
                return "SrgbColor";
            case TC_UNIFORM_LINEAR_COLOR:
                return "LinearColor";
            case TC_UNIFORM_MAT4:
                return "Mat4";
            default:
                return "<unknown>";
            }
        }

        inline void write_float(uint8_t* dst, float value) {
            std::memcpy(dst, &value, sizeof(value));
        }

        inline void write_int(uint8_t* dst, int32_t value) {
            std::memcpy(dst, &value, sizeof(value));
        }

        inline void write_float_array(uint8_t* dst, const float* values, size_t count) {
            for (size_t i = 0; i < count; ++i) {
                write_float(dst + i * sizeof(float), values[i]);
            }
        }

        uint32_t std140_payload_size_for_type(const char* type) {
            if (type_is(type, "Float") || type_is(type, "Int") || type_is(type, "Bool")) {
                return 4u;
            }
            if (type_is(type, "Vec2")) {
                return 8u;
            }
            if (type_is(type, "Vec3")) {
                return 12u;
            }
            if (type_is(type, "Vec4") || type_is(type, "Color") || type_is(type, "SrgbColor") ||
                type_is(type, "LinearColor")) {
                return 16u;
            }
            if (type_is(type, "Mat4")) {
                return 64u;
            }
            return 0u;
        }

        const tc_uniform_value* find_phase_uniform(const tc_material_phase* phase, const char* name) {
            if (!phase || !name || name[0] == '\0') {
                return nullptr;
            }
            for (size_t i = 0; i < phase->uniform_count; ++i) {
                if (std::strcmp(phase->uniforms[i].name, name) == 0) {
                    return &phase->uniforms[i];
                }
            }
            return nullptr;
        }

        bool field_range_is_valid(const tc_shader* shader,
                                  const char* field_name,
                                  const char* field_type,
                                  uint32_t field_offset,
                                  uint32_t block_size) {
            const uint32_t payload_size = std140_payload_size_for_type(field_type);
            if (payload_size == 0u) {
                return true;
            }
            if (field_offset <= block_size && payload_size <= block_size - field_offset) {
                return true;
            }

            tc::Log::error("Material UBO field '%s' in shader '%s' exceeds block size "
                           "(type=%s offset=%u payload=%u block=%u)",
                           field_name ? field_name : "<unnamed>",
                           shader_debug_name(shader),
                           field_type ? field_type : "<null>",
                           field_offset,
                           payload_size,
                           block_size);
            return false;
        }

    } // namespace

    bool
    pack_material_uniform_value_to_std140_field(const tc_uniform_value& uniform, const char* field_type, uint8_t* dst) {
        if (!field_type || !dst) {
            tc::Log::error("Cannot pack material uniform '%s': field type or destination is null",
                           uniform.name[0] != '\0' ? uniform.name : "<unnamed>");
            return false;
        }
        const auto incompatible_type = [&]() {
            tc::Log::error("Cannot pack material uniform '%s': uniform type %s is incompatible with "
                           "reflected field type %s",
                           uniform.name[0] != '\0' ? uniform.name : "<unnamed>",
                           uniform_type_name(uniform.type),
                           field_type);
            return false;
        };
        if (type_is(field_type, "Float")) {
            if (uniform.type == TC_UNIFORM_FLOAT) {
                write_float(dst, uniform.data.f);
                return true;
            }
            if (uniform.type == TC_UNIFORM_INT) {
                write_float(dst, static_cast<float>(uniform.data.i));
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "Int")) {
            if (uniform.type == TC_UNIFORM_INT) {
                write_int(dst, uniform.data.i);
                return true;
            }
            if (uniform.type == TC_UNIFORM_FLOAT) {
                write_int(dst, static_cast<int32_t>(uniform.data.f));
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "Bool")) {
            if (uniform.type == TC_UNIFORM_BOOL) {
                write_int(dst, uniform.data.i != 0 ? 1 : 0);
                return true;
            }
            if (uniform.type == TC_UNIFORM_INT) {
                write_int(dst, uniform.data.i != 0 ? 1 : 0);
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "Vec2")) {
            if (uniform.type == TC_UNIFORM_VEC2) {
                write_float_array(dst, uniform.data.v2, 2);
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "Vec3")) {
            if (uniform.type == TC_UNIFORM_VEC3) {
                write_float_array(dst, uniform.data.v3, 3);
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "Vec4")) {
            if (uniform.type == TC_UNIFORM_VEC4) {
                write_float_array(dst, uniform.data.v4, 4);
                return true;
            }
            // Backend reflection can only recover the physical float4 shape;
            // SrgbColor and LinearColor are authored material semantics, not
            // distinct Slang/SPIR-V/WGSL types. Preserve that semantic from
            // the typed uniform while writing the reflected vec4 slot.
            if (uniform.type == TC_UNIFORM_SRGB_COLOR) {
                const termin::LinearColor linear = termin::srgb_to_linear(termin::SrgbColor{uniform.data.srgb_color.r,
                                                                                            uniform.data.srgb_color.g,
                                                                                            uniform.data.srgb_color.b,
                                                                                            uniform.data.srgb_color.a});
                const float values[4] = {linear.r, linear.g, linear.b, linear.a};
                write_float_array(dst, values, 4);
                return true;
            }
            if (uniform.type == TC_UNIFORM_LINEAR_COLOR) {
                const float values[4] = {uniform.data.linear_color.r,
                                         uniform.data.linear_color.g,
                                         uniform.data.linear_color.b,
                                         uniform.data.linear_color.a};
                write_float_array(dst, values, 4);
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "SrgbColor")) {
            if (uniform.type == TC_UNIFORM_SRGB_COLOR) {
                const termin::LinearColor linear = termin::srgb_to_linear(termin::SrgbColor{uniform.data.srgb_color.r,
                                                                                            uniform.data.srgb_color.g,
                                                                                            uniform.data.srgb_color.b,
                                                                                            uniform.data.srgb_color.a});
                const float values[4] = {linear.r, linear.g, linear.b, linear.a};
                write_float_array(dst, values, 4);
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "LinearColor")) {
            if (uniform.type == TC_UNIFORM_LINEAR_COLOR) {
                const float values[4] = {uniform.data.linear_color.r,
                                         uniform.data.linear_color.g,
                                         uniform.data.linear_color.b,
                                         uniform.data.linear_color.a};
                write_float_array(dst, values, 4);
                return true;
            }
            return incompatible_type();
        }
        if (type_is(field_type, "Mat4")) {
            if (uniform.type == TC_UNIFORM_MAT4) {
                write_float_array(dst, uniform.data.m4, 16);
                return true;
            }
            return incompatible_type();
        }
        return incompatible_type();
    }

    namespace {

        bool pack_material_ubo_entry(const tc_material_phase* phase,
                                     const tc_shader* shader,
                                     const char* field_name,
                                     const char* field_type,
                                     uint32_t field_offset,
                                     uint32_t block_size,
                                     uint8_t* out_buffer) {
            if (!field_range_is_valid(shader, field_name, field_type, field_offset, block_size)) {
                return false;
            }
            const tc_uniform_value* uniform = find_phase_uniform(phase, field_name);
            if (!uniform) {
                return true;
            }
            return pack_material_uniform_value_to_std140_field(*uniform, field_type, out_buffer + field_offset);
        }

        bool pack_material_ubo_from_legacy_entries(const tc_material_phase* phase,
                                                   const tc_shader* shader,
                                                   uint8_t* out_buffer,
                                                   uint32_t block_size) {
            if (!shader || shader->material_ubo_entry_count == 0) {
                return false;
            }
            for (uint32_t i = 0; i < shader->material_ubo_entry_count; ++i) {
                const tc_material_ubo_entry& entry = shader->material_ubo_entries[i];
                if (!pack_material_ubo_entry(
                        phase, shader, entry.name, entry.property_type, entry.offset, block_size, out_buffer)) {
                    return false;
                }
            }
            return true;
        }

        bool validate_reflected_material_fields(const tc_shader* shader,
                                                const tc_shader_resource_binding* material_rb) {
            if (!shader || !material_rb || material_rb->field_count == 0 || !material_rb->fields) {
                return false;
            }
            for (uint32_t i = 0; i < material_rb->field_count; ++i) {
                const tc_shader_resource_field& field = material_rb->fields[i];
                if (field.type[0] == '\0') {
                    tc::Log::error("Material UBO field '%s' in shader '%s' has no reflected type",
                                   field.name,
                                   shader_debug_name(shader));
                    return false;
                }
            }
            return true;
        }

        bool pack_material_ubo_from_reflected_fields(const tc_material_phase* phase,
                                                     const tc_shader* shader,
                                                     const tc_shader_resource_binding* material_rb,
                                                     uint8_t* out_buffer,
                                                     uint32_t block_size) {
            if (!validate_reflected_material_fields(shader, material_rb)) {
                return false;
            }
            for (uint32_t i = 0; i < material_rb->field_count; ++i) {
                const tc_shader_resource_field& field = material_rb->fields[i];
                if (!pack_material_ubo_entry(
                        phase, shader, field.name, field.type, field.offset, block_size, out_buffer)) {
                    return false;
                }
            }
            return true;
        }

    } // namespace

    std::span<const uint8_t> pack_material_phase_uniforms(
        const tc_material_phase* phase, const tc_shader* shader, tgfx::FrameDataCache& cache) {
        if (!phase || !shader)
            return {};
        const tc_shader_resource_binding* material_rb =
            find_shader_abi_resource_binding(shader, ShaderAbiResourceId::MaterialParams);
        const bool authored = shader->material_ubo_entry_count > 0 && shader->material_ubo_block_size > 0;
        const bool reflected = material_rb && material_rb->kind == TC_SHADER_RESOURCE_CONSTANT_BUFFER &&
                               material_rb->field_count > 0 && material_rb->fields && material_rb->size > 0;
        if (!authored && !reflected)
            return {};
        if (phase->uniform_count > TC_MATERIAL_MAX_UNIFORMS ||
            (authored && !shader->material_ubo_entries)) {
            tc::Log::error("[MaterialPipeline] invalid uniform or layout storage for shader '%s'",
                           shader_debug_name(shader));
            return {};
        }
        const uint32_t block_size = authored ? shader->material_ubo_block_size : material_rb->size;
        const uint32_t metadata[] = {shader->version, block_size, authored ? 1u : 0u};
        const tgfx::FrameDataInput inputs[] = {
            {metadata, sizeof(metadata)},
            {phase->uniforms, phase->uniform_count * sizeof(tc_uniform_value)},
            {authored ? static_cast<const void*>(shader->material_ubo_entries)
                      : static_cast<const void*>(material_rb->fields),
             authored ? shader->material_ubo_entry_count * sizeof(tc_material_ubo_entry)
                      : material_rb->field_count * sizeof(tc_shader_resource_field)},
        };
        static const uint8_t domain = 0;
        const size_t phase_hint = reinterpret_cast<uintptr_t>(phase);
        const size_t shader_hint = reinterpret_cast<uintptr_t>(shader);
        const size_t hint = phase_hint ^ (shader_hint + size_t{0x9e3779b9} + (phase_hint << 6) + (phase_hint >> 2));
        const std::span<const uint8_t> cached = cache.find(&domain, hint, inputs);
        if (!cached.empty())
            return cached;

        const tc::ProfilerScope profile_scope("Material UBO packing miss");
        std::vector<uint8_t> staging(block_size, 0);
        const bool packed = authored
                                ? pack_material_ubo_from_legacy_entries(phase, shader, staging.data(), block_size)
                                : pack_material_ubo_from_reflected_fields(phase, shader, material_rb, staging.data(), block_size);
        if (!packed) {
            tc::Log::error("[MaterialPipeline] failed to pack material UBO for shader '%s'; "
                           "the invalid buffer will not be bound", shader_debug_name(shader));
            return {};
        }
        return cache.store(&domain, hint, inputs, std::move(staging));
    }

    MaterialPhaseTextureReads::MaterialPhaseTextureReads(const tc_material_phase& phase, Access access) {
        // Select all images before a reentrant upload can change another slot.
        // The visitor diagnoses malformed counts and missing required bindings.
        if (phase.texture_count > TC_MATERIAL_MAX_TEXTURES)
            return;
        for (size_t i = 0; i < phase.texture_count; ++i) {
            const auto handle = phase.textures[i].texture;
            if (!handle.generation || tc_texture_handle_is_invalid(handle))
                continue;
            size_t first = 0;
            while (first < i && !tc_texture_handle_eq(phase.textures[first].texture, handle))
                ++first;
            if (first == i) {
                reads_[i] = access == Access::Frame ? TcTextureRead::read_for_frame(handle)
                                                   : TcTextureRead::read_loaded(handle);
                if (!reads_[i] && access == Access::Frame && tc_texture_is_valid(handle))
                    pending_ = true;
            }
            captured_.slots[i] = first == i ? reads_[i].get() : captured_.slots[first];
        }
    }

    template<class Emit>
    static bool visit_material_phase_textures(const tc_material_phase& phase,
                                              const tc_shader& shader,
                                              tgfx::IRenderDevice& device,
                                              const ResolvedMaterialTextureSources* texture_sources,
                                              const tc_render_item_textures* captured,
                                              Emit emit) {
        if (phase.texture_count > TC_MATERIAL_MAX_TEXTURES) {
            tc::Log::error("[MaterialPipeline] malformed texture count %zu", phase.texture_count);
            return false;
        }
        // Resolve each phase texture's device image and sampler. Textures bind by
        // material property name so RenderContext2 can resolve kind/scope/backend
        // placement from tc_shader_resource_binding.
        for (size_t i = 0; i < phase.texture_count; i++) {
            const tc_material_texture& mat_tex = phase.textures[i];
            if (!mat_tex.texture.generation || tc_texture_handle_is_invalid(mat_tex.texture)) {
                continue;
            }
            const tc_shader_resource_binding* rb = tc_shader_find_resource_binding(&shader, mat_tex.name);
            if (!rb || rb->kind != TC_SHADER_RESOURCE_TEXTURE) {
                if (rb || !tc_shader_has_resource_layout(&shader))
                    log_missing_material_resource_once(&shader,
                                                       mat_tex.name,
                                                       rb ? "reflected material resource is not a texture"
                                                          : "material texture has no reflected texture resource");
                continue; // This shader variant does not consume the slot.
            }
            // A frame must never re-resolve by handle: the record may already
            // be gone, or may now contain a different image or sampler.
            const auto* selected = captured ? captured->slots[i] : nullptr;
            if (!selected || selected->pool_index != mat_tex.texture.index ||
                selected->pool_generation != mat_tex.texture.generation) {
                tc::Log::error("[MaterialPipeline] unavailable or mismatched texture for '%s'", mat_tex.name);
                return false;
            }
            const Tgfx2TextureBinding binding = resolve_tc_texture_binding(device, *selected);
            if (!binding.texture || !binding.sampler) {
                tc::Log::error("[MaterialPipeline] shader '%s' cannot bind image and sampler for '%s' "
                               "(index=%u gen=%u revision=%u)",
                               shader_debug_name(&shader), mat_tex.name, selected->pool_index,
                               selected->pool_generation, selected->revision);
                return false;
            }
            if (!emit(MaterialPhaseTextureBinding{rb, binding.texture, binding.sampler, {}}, selected))
                return false;
        }

        const tc_material* material = phase.owner_version;
        if (material) {
            for (size_t i = 0; i < material->texture_source_count; ++i) {
                const tc_material_texture_source& source = material->texture_sources[i];
                tgfx::TextureHandle resolved;
                if (texture_sources) {
                    for (const ResolvedMaterialTextureSource& candidate : *texture_sources) {
                        if (candidate.kind == source.kind && candidate.source_name == source.source_name &&
                            candidate.channel == source.channel) {
                            resolved = candidate.texture;
                            break;
                        }
                    }
                }
                if (!resolved) {
                    log_unresolved_texture_source_once(material, source);
                    continue;
                }
                const tc_shader_resource_binding* rb = tc_shader_find_resource_binding(&shader, source.uniform_name);
                if (!rb || rb->kind != TC_SHADER_RESOURCE_TEXTURE) {
                    log_missing_material_resource_once(&shader,
                                                       source.uniform_name,
                                                       rb ? "symbolic material resource is not a texture"
                                                          : "symbolic material texture has no reflected resource");
                    continue;
                }
                if (!emit(MaterialPhaseTextureBinding{rb, resolved, {}, {}}, nullptr))
                    return false;
            }
        }
        return true;
    }

    std::vector<MaterialPhaseTextureBinding> resolve_material_phase_textures(
        const tc_material_phase& phase,
        const tc_shader& shader,
        tgfx::IRenderDevice& device,
        const ResolvedMaterialTextureSources* texture_sources,
        const tc_render_item_textures* captured) {
        std::vector<MaterialPhaseTextureBinding> result;
        if (phase.texture_count <= TC_MATERIAL_MAX_TEXTURES)
            result.reserve(phase.texture_count);
        std::optional<MaterialPhaseTextureReads> immediate;
        if (!captured && phase.texture_count) {
            captured = immediate.emplace(phase).captured();
            if (immediate->pending())
                return {};
        }
        const auto append = [&](MaterialPhaseTextureBinding binding, const tc_texture* selected) {
            if (selected) {
                binding.source = TcTextureRead::retain(selected);
                if (!binding.source) {
                    tc::Log::error("[MaterialPipeline] cannot retain a deferred texture binding");
                    return false;
                }
            }
            result.push_back(std::move(binding));
            return true;
        };
        if (!visit_material_phase_textures(phase, shader, device, texture_sources, captured, append))
            result.clear();
        return result;
    }

    bool apply_material_phase_ubo(const tc_material_phase* phase,
                                  const tc_shader* shader,
                                  tgfx::IRenderDevice& device,
                                  tgfx::RenderContext2& ctx,
                                  const ResolvedMaterialTextureSources* texture_sources,
                                  const tc_render_item_textures* captured) {
        const tc::ProfilerScope profile_scope("Pack material UBO");
        if (!phase || !shader)
            return false;

        const tc_shader_resource_binding* material_rb =
            find_shader_abi_resource_binding(shader, ShaderAbiResourceId::MaterialParams);

        const bool has_authored_material_ubo_layout =
            shader->material_ubo_entry_count > 0 && shader->material_ubo_block_size > 0;
        const bool has_reflected_material_fields =
            material_rb && material_rb->kind == TC_SHADER_RESOURCE_CONSTANT_BUFFER && material_rb->field_count > 0 &&
            material_rb->fields && material_rb->size > 0;

        if (has_authored_material_ubo_layout || has_reflected_material_fields) {
            const std::span<const uint8_t> staging =
                pack_material_phase_uniforms(phase, shader, ctx.derived_data_cache());
            if (staging.empty()) {
                // Packing errors are logged by pack_material_phase_uniforms.
            } else if (material_rb && material_rb->kind == TC_SHADER_RESOURCE_CONSTANT_BUFFER) {
                ctx.bind_uniform_data(material_rb, staging.data(), static_cast<uint32_t>(staging.size()));
            } else {
                log_missing_material_resource_once(shader,
                                                   TC_SHADER_RESOURCE_MATERIAL,
                                                   "material UBO layout exists but shader has no reflected material "
                                                   "constant-buffer resource");
            }
        } else if (phase->uniform_count > 0 && material_rb) {
            const char* reason = "reflected material constant buffer has no field metadata";
            if (material_rb && material_rb->kind != TC_SHADER_RESOURCE_CONSTANT_BUFFER) {
                reason = "reflected resource named 'material' is not a constant buffer";
            }
            log_missing_material_resource_once(shader, TC_SHADER_RESOURCE_MATERIAL, reason);
        }

        const auto bind = [&](const MaterialPhaseTextureBinding& binding, const tc_texture*) {
            ctx.bind_texture(binding.resource, binding.texture, binding.sampler);
            return true;
        };
        return visit_material_phase_textures(*phase, *shader, device, texture_sources, captured, bind);
    }

} // namespace termin
