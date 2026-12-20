#include <algorithm>
#include <cstdint>
#include <set>

#include <tcbase/tc_log.hpp>

#include <termin/render/geometry_pass_base.hpp>

#include <termin/render/material_pipeline_shader_assembler.hpp>
#include <termin/render/render_task.hpp>

namespace termin {

    namespace {

        RenderItemTaskPlanningContract geometry_task_planning_contract(
            tc_phase_mask phase, const MaterialPipelinePassContract& shader_contract, const char* debug_pass_name) {
            RenderItemTaskPlanningContract contract{};
            contract.phase = phase;
            contract.material_phase_policy = RenderItemMaterialPhasePolicy::Optional;
            contract.provided_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            if (phase == TC_PHASE_ID) {
                contract.provided_input_mask |= render_item_task_input_bit(RenderItemTaskInput::OverrideColor);
            }
            contract.required_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.accepted_vertex_transform_kind_mask =
                render_item_vertex_transform_kind_bit(VertexTransformKind::StaticMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::SkinnedMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::Foliage);
            contract.shader_contract = &shader_contract;
            contract.debug_pass_name = debug_pass_name;
            return contract;
        }

        bool plan_geometry_item_shader(const tc_render_item& item,
                                       const tc_material_phase* phase,
                                       tc_shader_handle candidate_shader,
                                       tc_phase_mask requested_phase,
                                       const MaterialPipelinePassContract& shader_contract,
                                       const char* debug_pass_name,
                                       RenderTaskList& tasks,
                                       MaterialShaderVariantBatch* shader_variants = nullptr) {
            RenderItemTaskPlanningContract contract =
                geometry_task_planning_contract(requested_phase, shader_contract, debug_pass_name);
            contract.shader_variants = shader_variants;
            if (shader_variants) contract.shader_contract = &shader_variants->contract();
            RenderItemTaskPlanningRequest request{};
            request.item = &item;
            request.material_phase = phase;
            request.candidate_shader = candidate_shader;
            if (phase && tc_shader_handle_eq(phase->shader, candidate_shader))
                request.candidate_shader_version = item.material_shader;
            request.contract = &contract;
            return plan_render_item_task(request, tasks).accepted();
        }

        // A depth/normal draw uses an explicit phase when present. Otherwise
        // it consumes the first representative, including its published UV layout.
        size_t select_geometry_item(std::span<const tc_render_item> items, size_t& next, tc_phase_mask phase) {
            const size_t first = next++;
            const auto& representative = items[first];
            while (next < items.size() && items[next].source.adapter_data == representative.source.adapter_data &&
                   items[next].kind == representative.kind && items[next].geometry_id == representative.geometry_id)
                ++next;
            for (size_t i = first; i < next; ++i)
                if (render_item_matches_phase(items[i], phase)) return i;
            return first;
        }

    } // anonymous namespace

    GeometryPassBase::GeometryPassBase(const std::string& name, const std::string& input, const std::string& output)
        : input_res(input),
          output_res(output) {
        set_pass_name(name);
    }

    std::vector<std::string> GeometryPassBase::get_internal_symbols() const {
        return entity_names;
    }

    std::set<const char*> GeometryPassBase::compute_reads() const {
        return {input_res.c_str()};
    }

    std::set<const char*> GeometryPassBase::compute_writes() const {
        return {output_res.c_str()};
    }

    std::vector<std::pair<std::string, std::string>> GeometryPassBase::get_inplace_aliases() const {
        return {{input_res, output_res}};
    }

    void GeometryPassBase::destroy() {}

    std::optional<std::string> GeometryPassBase::fbo_format() const {
        return std::nullopt;
    }

    bool GeometryPassBase::uses_material_phase_shader_override() const {
        return false;
    }

    bool GeometryPassBase::entity_filter(const Entity& ent) const {
        (void)ent;
        return true;
    }

    int GeometryPassBase::get_pick_id(const Entity& ent) const {
        (void)ent;
        return 0;
    }

    void GeometryPassBase::collect_scene_shader_usages(tc_scene_handle scene,
                                                       const std::function<void(TcShader)>& emit) const {
        collect_geometry_usages(scene, emit, nullptr, ScenePipelineUsage::Input::Exact);
    }

    void GeometryPassBase::collect_geometry_usages(tc_scene_handle scene, const std::function<void(TcShader)>& emit,
                                                  ScenePipelineSelection* selection, ScenePipelineUsage::Input input) const {
        if (!emit) {
            return;
        }
        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("[GeometryPassBase] pass '%s' cannot collect shader usages for invalid scene",
                           get_pass_name().c_str());
            return;
        }

        const char* collect_phase_mark = phase_mark();
        if (!collect_phase_mark || collect_phase_mark[0] == '\0') {
            tc::Log::error(
                "[GeometryPassBase] pass '%s' has empty phase mark; shader usage collection requires an explicit phase",
                get_pass_name().c_str());
            return;
        }
        const tc_phase_mask collect_phase = tc_phase_find(collect_phase_mark);
        if (collect_phase == TC_PHASE_NONE) {
            tc::Log::error("[GeometryPassBase] pass '%s' requests unregistered phase '%s'",
                           get_pass_name().c_str(),
                           collect_phase_mark);
            return;
        }

        tc_shader_handle base_shader = shader_usage_base_shader();
        if (tc_shader_handle_is_invalid(base_shader)) {
            tc::Log::error("[GeometryPassBase] pass '%s' cannot collect shader usages without a valid base shader",
                           get_pass_name().c_str());
            return;
        }

        // The pass binds its own program before submitting item variants.
        emit(TcShader(base_shader));
        struct UsageContext {
        public:
            const GeometryPassBase* pass = nullptr;
            const std::function<void(TcShader)>* emit = nullptr;
            tc_shader_handle base_shader = tc_shader_handle_invalid();
            MaterialShaderVariantBatch variants;
            tc_phase_mask phase = TC_PHASE_NONE;
            std::string pass_name;
            ScenePipelineSelection* selection;
            ScenePipelineUsage::Input input;
        };

        auto callback = [](tc_component* c, void* user_data) -> bool {
            auto* ctx = static_cast<UsageContext*>(user_data);
            if (!ctx || !ctx->pass || !ctx->emit || !c) {
                return true;
            }

            Entity ent(c->owner);
            if (!ctx->pass->entity_filter(ent)) {
                return true;
            }

            tc_render_item_collect_context item_context{};
            if (!tc_phase_mask_contains(tc_component_phase_mask(c), ctx->phase)) {
                return true;
            }
            item_context.phase = ctx->selection ? TC_PHASE_NONE : ctx->phase;
            item_context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
            item_context.layer_mask = UINT64_MAX;
            item_context.render_category_mask = UINT64_MAX;
            item_context.debug_pass_name = ctx->pass_name.c_str();
            item_context.pass_contract = &ctx->variants.contract();

            RenderItemCollection items;
            if (!collect_drawable_render_items(c, item_context, items)) {
                return true;
            }

            for (size_t next = 0; next < items.items.size();) {
                const auto index = ctx->selection ? select_geometry_item(items.items, next, ctx->phase) : next++;
                const tc_render_item& item = items.items[index];
                if (!render_item_encoder_supports_phase(item.kind, ctx->phase)) {
                    continue;
                }

                tc_shader_handle original_shader = ctx->base_shader;
                const tc_material_phase* phase = nullptr;
                if (ctx->pass->uses_material_phase_shader_override() && render_item_matches_phase(item, ctx->phase)) {
                    phase = item.material_phase;
                    if (phase && !tc_shader_handle_is_invalid(phase->shader)) {
                        original_shader = phase->shader;
                    }
                }

                RenderTaskList tasks;
                if (!plan_geometry_item_shader(item,
                                               phase,
                                               original_shader,
                                               ctx->phase,
                                               ctx->variants.contract(),
                                               ctx->pass_name.c_str(),
                                               tasks, &ctx->variants)) {
                    continue;
                }
                const RenderTask& task = tasks.at(0);
                if (ctx->selection && ent.layer() < 64 &&
                    (ctx->selection->inputs.layer_mask & (uint64_t{1} << ent.layer())))
                    ctx->selection->add_mesh(task.final_shader_owner(), item, ctx->input);
                for (uint32_t i = 0; i < task.shader_usage_count; ++i) {
                    (*ctx->emit)(task.owned_shader_usages[i]);
                }
            }
            return true;
        };

        UsageContext context{this, &emit, base_shader, MaterialShaderVariantBatch(shader_pass_contract()),
                             collect_phase, get_pass_name(), selection, input};

        tc_scene_foreach_drawable(scene, callback, &context, TC_SCENE_FILTER_NONE, 0);
        if (const auto batch_shader = batched_geometry_shader()) {
            MaterialShaderVariantBatch batch(batch_shader->contract);
            const TcShader shader = batch.resolve(TcShader(batch_shader->base_shader), VertexTransformKind::StaticMesh,
                                                  get_pass_name().c_str());
            if (shader.is_valid()) emit(shader);
        }
    }

    void GeometryPassBase::collect_draw_calls(tc_scene_handle scene,
                                              uint64_t layer_mask,
                                              uint64_t render_category_mask,
                                              tc_shader_handle base_shader,
                                              const RenderItemSnapshot& snapshot,
                                              const RenderItemCullingView* culling,
                                              RenderItemCullingCounters* counters) const {
        (void)layer_mask;
        (void)render_category_mask;
        cached_draw_calls_.clear();
        RenderItemCullingCounters local_counters{};
        RenderItemCullingCounters& culling_counters = counters ? *counters : local_counters;

        if (!tc_scene_handle_valid(scene)) {
            return;
        }

        const char* collect_phase_mark = phase_mark();
        if (!collect_phase_mark || collect_phase_mark[0] == '\0') {
            tc::Log::error(
                "[GeometryPassBase] pass '%s' has empty phase mark; geometry collection requires an explicit phase",
                get_pass_name().c_str());
            return;
        }
        const tc_phase_mask collect_phase = tc_phase_find(collect_phase_mark);
        if (collect_phase == TC_PHASE_NONE) {
            tc::Log::error("[GeometryPassBase] pass '%s' requests unregistered phase '%s'",
                           get_pass_name().c_str(),
                           collect_phase_mark);
            return;
        }

        const MaterialPipelinePassContract pass_contract = shader_pass_contract();
        MaterialShaderVariantBatch shader_variants(pass_contract);
        const std::string pass_name = get_pass_name();
        const auto& items = snapshot.items();
        const bool has_batched_items = std::any_of(items.begin(), items.end(), [](const tc_render_item& item) {
            return (item.flags & TC_RENDER_ITEM_FLAG_BATCHED_GEOMETRY) != 0;
        });
        const auto batch_shader = has_batched_items ? batched_geometry_shader() : std::nullopt;
        std::optional<MaterialShaderVariantBatch> batch_shader_variants;
        if (batch_shader) batch_shader_variants.emplace(batch_shader->contract);


        for (size_t group_begin = 0; group_begin < items.size();) {
            const tc_render_item& representative = items[group_begin];
            size_t group_end = group_begin;
            const size_t selected_index = select_geometry_item(items, group_end, collect_phase);
            tc_component* component = render_scene_item_component(representative);
            Entity ent(component ? component->owner : TC_ENTITY_HANDLE_INVALID);
            if (!component || !ent.valid() || !entity_filter(ent) ||
                !tc_phase_mask_contains(tc_render_item_component_phase_mask(&representative, component), collect_phase) ||
                !render_item_encoder_supports_phase(representative.kind, collect_phase)) {
                group_begin = group_end;
                continue;
            }

            const tc_render_item& item = items[selected_index];
            if (culling && !culling->visible(item, culling_counters)) {
                group_begin = group_end;
                continue;
            }
            const tc_material_phase* selected_phase = nullptr;
            const bool use_batch_shader = batch_shader && (item.flags & TC_RENDER_ITEM_FLAG_BATCHED_GEOMETRY);
            tc_shader_handle original_shader = use_batch_shader ? batch_shader->base_shader : base_shader;
            MaterialShaderVariantBatch& selected_variants = use_batch_shader ? *batch_shader_variants : shader_variants;
            if (uses_material_phase_shader_override() && render_item_matches_phase(item, collect_phase)) {
                selected_phase = item.material_phase;
                if (selected_phase && !tc_shader_handle_is_invalid(selected_phase->shader)) {
                    original_shader = selected_phase->shader;
                }
            }

            RenderTaskList planned_shader;
            if (plan_geometry_item_shader(item,
                                          selected_phase,
                                          original_shader,
                                          collect_phase,
                                          selected_variants.contract(),
                                          pass_name.c_str(),
                                          planned_shader, &selected_variants)) {
                DrawCall dc;
                dc.entity = ent;
                dc.component = component;
                dc.final_shader = planned_shader.at(0).final_shader_owner();
                dc.item_index = selected_index;
                dc.geometry_id = item.geometry_id;
                dc.pick_id = get_pick_id(ent);
                dc.use_material_phase = selected_phase != nullptr;
                cached_draw_calls_.push_back(std::move(dc));
            }
            group_begin = group_end;
        }
    }

    void GeometryPassBase::sort_draw_calls_by_shader() const {
        if (cached_draw_calls_.size() <= 1) {
            return;
        }

        std::sort(cached_draw_calls_.begin(), cached_draw_calls_.end(), [](const DrawCall& a, const DrawCall& b) {
            // Filtering invisible geometry must preserve the relative order of
            // equal shaders, including the depth winner of coincident surfaces.
            if (a.final_shader.handle.index != b.final_shader.handle.index)
                return a.final_shader.handle.index < b.final_shader.handle.index;
            return a.item_index < b.item_index;
        });
    }

    std::vector<ResourceSpec> GeometryPassBase::make_resource_specs() const {
        std::vector<ResourceSpec> specs;
        ResourceSpec spec;
        spec.resource = output_res;
        if (auto fmt = fbo_format(); fmt.has_value()) {
            spec.format = *fmt;
        }
        specs.push_back(spec);
        return specs;
    }

    void GeometryPassBase::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::abstract_native(
            "GeometryPassBase", "termin-components-render", "CxxFramePass");
        auto& inspect = descriptor.inspect();
        _register_inspect_input_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_camera_name(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

} // namespace termin
