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

        tc_material_phase* resolve_phase(const tc_render_item& item) {
            return tc_material_resolve_phase(item.material, item.material_phase_index, item.material_phase);
        }

    } // namespace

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
            tc_material_phase* phase = resolve_phase(item);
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
        tc_material_phase* phase = resolve_phase(item);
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
