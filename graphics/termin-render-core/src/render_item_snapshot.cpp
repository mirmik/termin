#include <termin/render/render_item_snapshot.hpp>

#include <tcbase/tc_log.hpp>
#include <tcbase/profiler_scope.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/render_item_culling.hpp>

extern "C" {
#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_material_registry.h>
}

namespace termin {

    namespace {

        // At most half full. The full pointer distinguishes publications
        // sharing an index, generation or version number.
        template <class T> size_t version_slot(const std::vector<const T*>& slots, const T* version) {
            const size_t mask = slots.size() - 1;
            size_t hash = reinterpret_cast<uintptr_t>(version) >> 4;
            hash ^= hash >> 13;
            size_t index = hash & mask;
            while (slots[index] && slots[index] != version)
                index = (index + 1) & mask;
            return index;
        }

        template <class T, class Read>
        bool retain_version(std::vector<const T*>& slots, std::vector<Read>& versions, const T* version, Read read) {
            if (!versions.empty() && versions.back().get() == version)
                return true;
            if (slots.empty())
                slots.resize(16);
            size_t slot = version_slot(slots, version);
            if (slots[slot])
                return true;
            if (!read)
                read = Read::retain(version);
            if (!read)
                return false;
            if (versions.size() * 2 >= slots.size()) {
                slots.assign(slots.size() * 2, nullptr);
                for (const auto& retained : versions)
                    slots[version_slot(slots, retained.get())] = retained.get();
                slot = version_slot(slots, version);
            }
            versions.push_back(std::move(read));
            slots[slot] = version;
            return true;
        }

    } // namespace

    bool RenderItemCollection::retain_shader(tc_render_item& item, const tc_material_phase& phase) {
        const auto handle = phase.shader;
        if (!item.material_shader && (!handle.generation || tc_shader_handle_is_invalid(handle)))
            return true; // An external or incomplete phase without a shader.
        TcShaderRead read;
        if (!item.material_shader)
            read = TcShaderRead::read(handle);
        const tc_shader* version = item.material_shader ? item.material_shader : read.get();
        if (!version || version->pool_index != handle.index || version->pool_generation != handle.generation ||
            !retain_version(shader_slots_, shader_versions_, version, std::move(read))) {
            tc::Log::error("[RenderItem] cannot retain shader (%u,%u) for the captured phase", handle.index, handle.generation);
            return false;
        }
        item.material_shader = version;
        return true;
    }

    bool RenderItemCollection::retain_material(tc_render_item& item) {
        const bool has_slot = item.material.generation && !tc_material_handle_is_invalid(item.material) &&
                              item.material_phase_index != SIZE_MAX;
        auto* phase = item.material_phase;
        TcMaterialRead read;
        if (!phase) {
            if (!has_slot) {
                // A material-free emitter cannot lend a shader to the collection.
                item.material_shader = nullptr;
                return true;
            }
            read = TcMaterialRead::read_loaded(item.material);
            phase = read.get_phase(item.material_phase_index);
            if (!phase) {
                tc::Log::error("[RenderItem] unavailable material (%u,%u) phase %zu",
                               item.material.index, item.material.generation, item.material_phase_index);
                return false;
            }
        }

        const tc_material* version = phase->owner_version;
        if (!version) {
            if (!has_slot && (!phase->owner_material.generation || tc_material_handle_is_invalid(phase->owner_material)))
                return retain_shader(item, *phase); // External phase, lifetime guaranteed by the source.
            tc::Log::error("[RenderItem] registered material phase has no published owner");
            return false;
        }
        tc_material_handle handle;
        size_t index;
        if (!tc_material_find_phase_ref(phase, &handle, &index) ||
            (has_slot && (!tc_material_handle_eq(item.material, handle) || item.material_phase_index != index))) {
            tc::Log::error("[RenderItem] material identity or phase index disagrees with captured version");
            return false;
        }

        if (!retain_version(material_slots_, material_versions_, version, std::move(read))) {
            tc::Log::error("[RenderItem] cannot retain a material version");
            return false;
        }
        item.material_phase = phase;
        item.material = handle;
        item.material_phase_index = index;
        return retain_shader(item, *phase);
    }

    RenderItemCollection& RenderItemSnapshot::begin_collection() {
        invalidate_keep_capacity();
        return storage_;
    }

    void RenderItemSnapshot::finish_collection(const RenderItemSnapshotCounters& counters) {
        const tc::ProfilerScope scope("RenderItem bounds and phase index");
        counters_ = counters;
        counters_.emitted_items = storage_.items.size();
        for (RenderItemPhaseBucket& bucket : phase_buckets_) {
            bucket.item_indices.clear();
        }

        for (size_t item_index = 0; item_index < storage_.items.size(); ++item_index) {
            auto& item = storage_.items[item_index];
            // Adapters that emit a borrowed version pin it at emission. A
            // handle-only source selects its version at snapshot publication.
            if (item.kind == TC_RENDER_ITEM_KIND_MESH) {
                auto& mesh = item.payload.mesh;
                if (!mesh.geometry && tc_mesh_is_valid(mesh.mesh_handle) && !storage_.retain_mesh(mesh))
                    mesh.mesh_handle = tc_mesh_handle_invalid();
            } else if (item.kind == TC_RENDER_ITEM_KIND_FOLIAGE_BATCH) {
                auto& foliage = item.payload.foliage_batch;
                if (!foliage.geometry && tc_mesh_is_valid(foliage.prototype_mesh_handle) &&
                    !storage_.retain_mesh(foliage))
                    foliage.prototype_mesh_handle = tc_mesh_handle_invalid();
            }
            update_render_item_world_bounds(item);
            if (!storage_.retain_material(item)) {
                item.material_phase = nullptr;
                item.material_shader = nullptr;
                item.material = tc_material_handle_invalid();
                item.material_phase_index = SIZE_MAX;
                item.flags &= ~TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE;
                continue;
            }
            const tc_material_phase* phase = item.material_phase;
            if (!phase || !tc_phase_is_single(phase->phase)) {
                continue;
            }

            RenderItemPhaseBucket* selected = nullptr;
            for (RenderItemPhaseBucket& bucket : phase_buckets_) {
                if (bucket.phase == phase->phase) {
                    selected = &bucket;
                    break;
                }
            }
            if (!selected) {
                phase_buckets_.emplace_back();
                selected = &phase_buckets_.back();
                selected->phase = phase->phase;
            }
            selected->item_indices.push_back(item_index);
        }
        valid_ = true;
    }

    void RenderItemSnapshot::invalidate_keep_capacity() {
        storage_.clear();
        counters_ = {};
        valid_ = false;
        for (RenderItemPhaseBucket& bucket : phase_buckets_) {
            bucket.item_indices.clear();
        }
    }

    const tc_render_item* RenderItemSnapshot::item(size_t index) const {
        return index < storage_.items.size() ? &storage_.items[index] : nullptr;
    }

    std::span<const size_t> RenderItemSnapshot::phase_item_indices(tc_phase_mask phase) const {
        if (!tc_phase_is_single(phase)) {
            return {};
        }
        for (const RenderItemPhaseBucket& bucket : phase_buckets_) {
            if (bucket.phase == phase) {
                return bucket.item_indices;
            }
        }
        return {};
    }

    bool render_item_matches_phase(const tc_render_item& item, tc_phase_mask requested_phase) {
        if (requested_phase == TC_PHASE_NONE) {
            return true;
        }
        const tc_material_phase* phase = item.material_phase;
        return phase && phase->phase == requested_phase;
    }

    const RenderItemSnapshot* require_render_item_snapshot(const ExecuteContext& context, const char* consumer) {
        const char* name = consumer ? consumer : "RenderItemSnapshot";
        if (!context.render_item_snapshot) {
            tc::Log::error("[%s] render execution has no RenderItemSnapshot", name);
            return nullptr;
        }
        if (!context.render_item_snapshot->valid()) {
            tc::Log::error("[%s] RenderItemSnapshot was not published before execution", name);
            return nullptr;
        }
        return context.render_item_snapshot;
    }

} // namespace termin
