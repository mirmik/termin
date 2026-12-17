#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/static_mesh_batch.hpp>

#include <cstring>
#include <tcbase/tc_log.hpp>
#include <tcbase/profiler_scope.hpp>

extern "C" {
#include <core/tc_baked_lighting.h>
#include <core/tc_scene_render_state.h>
}

namespace termin {
    namespace {

        void release_scene_lighting(const void* read) {
            tc_baked_lighting_read_release(static_cast<const tc_baked_lighting*>(read));
        }

        const char* safe_pass_name(const RenderSceneItemCollectRequest& request) {
            return request.debug_pass_name ? request.debug_pass_name : "RenderSceneItemCollector";
        }

        struct CollectCallbackData {
            RenderItemCollection* output = nullptr;
            const RenderSceneItemCollectRequest* request = nullptr;
            tc_material_sink* material_sink = nullptr;
            bool ok = true;
            uint64_t producer_count = 0;
        };

        bool collect_drawable_items_callback(tc_component* component, void* user_data) {
            auto* data = static_cast<CollectCallbackData*>(user_data);
            if (!data || (!data->output && !data->material_sink) || !data->request) {
                tc::Log::error("[RenderSceneItemCollector] invalid scene callback state");
                return true;
            }
            if (!component) {
                tc::Log::error("[%s] scene drawable iteration returned null component", safe_pass_name(*data->request));
                data->ok = false;
                return true;
            }

            if (data->request->phase != TC_PHASE_NONE &&
                !tc_phase_mask_contains(tc_component_phase_mask(component), data->request->phase)) {
                return true;
            }

            tc_render_item_collect_context context{};
            context.phase = data->request->phase;
            context.flags = data->request->flags;
            context.layer_mask = data->request->layer_mask;
            context.render_category_mask = data->request->render_category_mask;
            context.debug_pass_name = data->request->debug_pass_name;
            context.pass_contract = data->request->pass_contract;
            context.scene = data->request->scene_context;
            context.camera = data->request->camera;
            context.user_context = data->request->user_context;

            const auto before = data->output ? data->output->items.size() : 0;
            const bool ok = data->material_sink
                ? tc_component_collect_materials(component, &context, data->material_sink)
                : collect_drawable_render_items(component, context, *data->output);
            if (!ok) {
                tc::Log::error("[%s] drawable '%s' collection failed", safe_pass_name(*data->request),
                               tc_component_type_name(component));
                data->ok = false;
            }
            if (ok && data->request->contacts && data->output && data->output->items.size() != before &&
                tc_component_get_drawable_vtable(component) == &Drawable::cxx_drawable_vtable()) {
                auto* drawable = static_cast<Drawable*>(tc_component_get_drawable_userdata(component));
                drawable->collect_contact_shadows(*data->request->contacts);
            }
            data->producer_count += 1;
            return true;
        }

    } // namespace

    const tc_baked_lighting* render_scene_baked_lighting(tc_scene_handle scene, const RenderItemSnapshot* snapshot) {
        if (snapshot) {
            const auto& captured = snapshot->storage().source_snapshot;
            if (captured.get_deleter() == release_scene_lighting)
                return static_cast<const tc_baked_lighting*>(captured.get());
        }
        const auto* state = tc_scene_render_state_get(scene);
        return state ? state->baked_version : nullptr;
    }

    const tc_sky_visibility* render_scene_sky_visibility(tc_scene_handle scene, const RenderItemSnapshot* snapshot) {
        return tc_baked_lighting_field(render_scene_baked_lighting(scene, snapshot));
    }

    bool collect_scene_materials(const RenderSceneItemCollectRequest& request, tc_material_sink& sink) {
        const tc::ProfilerScope scope("Material dependency enumeration");
        if (!tc_scene_handle_valid(request.scene) || !sink.emit) {
            tc::Log::error("[%s] invalid scene material enumeration request", safe_pass_name(request));
            return false;
        }
        // A zero mask selects no entities. tc_scene_foreach_drawable historically
        // uses zero as 'no layer filtering', so handle the empty set here.
        if (request.layer_mask == 0)
            return true;
        CollectCallbackData data;
        data.request = &request;
        data.material_sink = &sink;
        tc_scene_foreach_drawable(request.scene, collect_drawable_items_callback, &data,
                                 request.scene_filter_flags, request.layer_mask);
        return data.ok;
    }

    void RenderSceneItemCollector::clear_keep_capacity() {
        storage_.clear();
    }

    bool RenderSceneItemCollector::collect(const RenderSceneItemCollectRequest& request) {
        return collect_into(request, storage_);
    }

    bool RenderSceneItemCollector::collect_into(const RenderSceneItemCollectRequest& request,
                                                RenderItemCollection& output) {
        const tc::ProfilerScope scope("Drawable collection");
        output.clear();
        last_scene_traversals_ = 0;
        last_drawable_producers_ = 0;

        if (!tc_scene_handle_valid(request.scene)) {
            tc::Log::error("[%s] cannot collect scene RenderItems: scene is invalid", safe_pass_name(request));
            return false;
        }
        // Freeze the same lighting revision used for per-instance lightmap
        // geometry, even for an empty view or a fullscreen-only pipeline.
        output.source_snapshot = RenderItemCollection::SourceSnapshot{
            tc_scene_baked_lighting_read(request.scene), release_scene_lighting};
        if (request.layer_mask == 0)
            return true;
        CollectCallbackData data;
        data.output = &output;
        data.request = &request;

        tc_scene_foreach_drawable(
            request.scene, collect_drawable_items_callback, &data, request.scene_filter_flags, request.layer_mask);
        last_scene_traversals_ = 1;
        last_drawable_producers_ = data.producer_count;
        return data.ok;
    }

    TcSceneRenderItemSource::TcSceneRenderItemSource(tc_scene_handle scene,
                                                     const void* scene_context,
                                                     int scene_filter_flags,
                                                     StaticMeshBatchCache* batches,
                                                     ContactShadowCollector* contacts)
        : scene_(scene),
          scene_context_(scene_context),
          batches_(batches),
          contacts_(contacts),
          scene_filter_flags_(scene_filter_flags) {}

    const char* TcSceneRenderItemSource::source_name() const noexcept {
        return "TcSceneRenderItemSource";
    }

    bool TcSceneRenderItemSource::collect_items(const RenderItemSourceRequest& request,
                                                RenderItemCollection& output,
                                                RenderItemSnapshotCounters& counters) {
        const tc::ProfilerScope scope("Scene RenderItem collect");
        RenderSceneItemCollectRequest scene_request{};
        scene_request.scene = scene_;
        scene_request.phase = TC_PHASE_NONE;
        scene_request.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
        scene_request.layer_mask = request.layer_mask;
        scene_request.render_category_mask = request.render_category_mask;
        scene_request.debug_pass_name = request.debug_name;
        scene_request.camera = request.view ? request.view->primary_view() : nullptr;
        scene_request.scene_context = scene_context_;
        scene_request.contacts = contacts_;
        scene_request.scene_filter_flags = scene_filter_flags_;

        RenderSceneItemCollector collector;
        if (!collector.collect_into(scene_request, output)) {
            return false;
        }
        counters.source_traversals = collector.last_scene_traversals();
        counters.producers = collector.last_drawable_producers();
        if (batches_ && !batches_->apply(output, scene_, request.layer_mask, request.render_category_mask, scene_filter_flags_)) {
            tc::Log::error("[TcSceneRenderItemSource] static mesh batching failed");
            return false;
        }
        return true;
    }

    tc_component* render_scene_item_component(const tc_render_item& item) {
        if (item.source.domain_id != TC_RENDER_ITEM_SOURCE_DOMAIN_SCENE) {
            return nullptr;
        }
        return reinterpret_cast<tc_component*>(item.source.adapter_data);
    }

} // namespace termin
