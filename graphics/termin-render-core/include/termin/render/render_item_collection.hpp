#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <termin/render/render_export.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

extern "C" {
#include <core/tc_render_item.h>
}

namespace termin {

    // Collection-backed items must keep using the captured version even if
    // the record has disappeared. Direct single-operation callers may supply
    // just a handle and keep the result until their operation is complete.
    inline TcMeshRead read_render_item_mesh(tc_mesh_handle handle, const tc_mesh* geometry) {
        if (!geometry)
            return TcMeshRead::for_frame(handle);
        if (!tc_mesh_handle_eq(handle, geometry->handle)) {
            tc_log_error("[RenderItem] mesh handle does not match the captured geometry");
            return {};
        }
        return TcMeshRead::retain(geometry);
    }

    inline TcMeshRead read_render_item_mesh(const tc_render_item_mesh_payload& payload) {
        return read_render_item_mesh(payload.mesh_handle, payload.geometry);
    }

    inline TcMeshRead read_render_item_mesh(const tc_render_item_foliage_batch_payload& payload) {
        return read_render_item_mesh(payload.prototype_mesh_handle, payload.geometry);
    }

    // Owns captured resource versions and adapter payloads for active items.
    // An external phase without an owner must outlive the collection. Storage
    // retains capacity between frame snapshots.
    struct RENDER_CORE_API RenderItemCollection {
        std::vector<tc_render_item> items;
        // One adapter-owned read for the whole collection, independent of the
        // item list (which batching can replace). The release function also
        // identifies the adapter when it explicitly captured an empty value.
        using SourceSnapshot = std::unique_ptr<const void, void (*)(const void*)>;
        SourceSnapshot source_snapshot{nullptr, nullptr};

        // Source-adapter payloads whose concrete types remain outside render core.
        // RenderItems may reference these values through source.adapter_data. The
        // collection owns them for the complete immutable snapshot lifetime.
        std::vector<std::shared_ptr<const void>> adapter_payloads;
        std::vector<std::vector<tc_render_item_vec3>> line_batch_points;
        std::vector<std::unique_ptr<std::string>> text_batch_strings;
        std::vector<std::unique_ptr<std::string>> foliage_batch_strings;
        std::vector<TcMeshRead> mesh_versions;

    private:
        std::vector<TcMaterialRead> material_versions_;
        // Flat table of borrowed pointers into material_versions_. Reuse its
        // storage across frames, without allocating a node for every item.
        std::vector<const tc_material*> material_slots_;
        std::vector<TcShaderRead> shader_versions_;
        std::vector<const tc_shader*> shader_slots_;
        std::vector<TcTextureRead> texture_versions_;
        std::vector<const tc_texture*> texture_slots_;
        // Stable tables shared by items using the same ordered set of
        // publications. Reuse their allocations on subsequent frames.
        std::vector<std::unique_ptr<tc_render_item_textures>> texture_sets_;
        std::vector<const tc_render_item_textures*> texture_set_slots_;
        size_t active_texture_sets_ = 0;
        bool retain_texture(tc_texture_handle handle, const tc_texture*& version);
        bool retain_dependencies(tc_render_item& item, const tc_material_phase& phase);
        const tc_render_item_textures* intern_texture_set(const tc_render_item_textures& set);

    public:
        size_t active_line_batch_points = 0;
        size_t active_text_batch_strings = 0;
        size_t active_foliage_batch_strings = 0;

        RenderItemCollection() = default;
        ~RenderItemCollection() = default;
        RenderItemCollection(RenderItemCollection&&) noexcept = default;
        RenderItemCollection& operator=(RenderItemCollection&&) noexcept = default;
        RenderItemCollection(const RenderItemCollection&) = delete;
        RenderItemCollection& operator=(const RenderItemCollection&) = delete;

        // Capture at emission, while the producer still owns the phase.
        // Handle-only items select their version when they enter the collection.
        bool retain_material(tc_render_item& item);
        bool retain_world_quad(tc_render_item_world_quad_payload& quad) {
            return retain_texture(quad.texture_handle, quad.texture);
        }
        const std::vector<TcMaterialRead>& material_versions() const& { return material_versions_; }
        const std::vector<TcMaterialRead>& material_versions() const&& = delete;
        const std::vector<TcShaderRead>& shader_versions() const& { return shader_versions_; }
        const std::vector<TcShaderRead>& shader_versions() const&& = delete;
        const std::vector<TcTextureRead>& texture_versions() const& { return texture_versions_; }
        const std::vector<TcTextureRead>& texture_versions() const&& = delete;

        // Adjacent submeshes and material phases often share one version.
        // Reallocating this vector moves owners only, never geometry.
        bool retain_mesh(tc_mesh_handle handle, const tc_mesh*& geometry) {
            if (geometry && !mesh_versions.empty() && mesh_versions.back().get() == geometry &&
                tc_mesh_handle_eq(handle, geometry->handle))
                return true;
            auto read = read_render_item_mesh(handle, geometry);
            if (!read) {
                if (geometry || !tc_mesh_is_valid(handle))
                    tc_log_error("[RenderItemCollection] cannot retain mesh (%u,%u)", handle.index, handle.generation);
                return false;
            }
            mesh_versions.push_back(std::move(read));
            geometry = mesh_versions.back().get();
            return true;
        }

        bool retain_mesh(tc_render_item_mesh_payload& payload) {
            return retain_mesh(payload.mesh_handle, payload.geometry);
        }

        bool retain_mesh(tc_render_item_foliage_batch_payload& payload) {
            return retain_mesh(payload.prototype_mesh_handle, payload.geometry);
        }

        template <typename Payload> const Payload* retain_adapter_payload(std::shared_ptr<const Payload> payload) {
            if (!payload) {
                return nullptr;
            }
            const Payload* value = payload.get();
            adapter_payloads.emplace_back(std::move(payload));
            return value;
        }

        void clear() {
            items.clear();
            mesh_versions.clear();
            std::fill(material_slots_.begin(), material_slots_.end(), nullptr);
            material_versions_.clear();
            std::fill(shader_slots_.begin(), shader_slots_.end(), nullptr);
            shader_versions_.clear();
            std::fill(texture_set_slots_.begin(), texture_set_slots_.end(), nullptr);
            active_texture_sets_ = 0;
            std::fill(texture_slots_.begin(), texture_slots_.end(), nullptr);
            texture_versions_.clear();
            adapter_payloads.clear();
            source_snapshot = SourceSnapshot{nullptr, nullptr};
            active_line_batch_points = 0;
            active_text_batch_strings = 0;
            active_foliage_batch_strings = 0;
        }
    };

} // namespace termin
