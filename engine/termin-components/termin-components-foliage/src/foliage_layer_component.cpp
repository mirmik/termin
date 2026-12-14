#include <termin/foliage/foliage_layer_component.hpp>

#include <any>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <inspect/tc_kind_cpp.hpp>
#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/foliage/foliage_data_registry.hpp>
#include <termin/geom/general_transform3.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/render_item_submission.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/tgfx2_bridge.hpp>
#include <termin/render/render_item_collection.hpp>
#include <tgfx/resources/tc_mesh.h>
#include <tgfx/resources/tc_shader.h>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx2/descriptors.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/vertex_layout.hpp>

namespace termin {
    namespace {

        constexpr int FOLIAGE_GEOMETRY_ID = 0;

        struct FoliageGpuInstance {
            // Shader storage-buffer ABI: three packed 16-byte lanes.
            float position[3];
            float yaw;
            float normal[3];
            float seed;
            float scale;
            float padding[3];
        };

        static_assert(sizeof(FoliageGpuInstance) == sizeof(float) * 12);
        static_assert(offsetof(FoliageGpuInstance, scale) == sizeof(float) * 8);
        static_assert(offsetof(FoliageGpuInstance, position) == 0);
        static_assert(offsetof(FoliageGpuInstance, yaw) == sizeof(float) * 3);
        static_assert(offsetof(FoliageGpuInstance, normal) == sizeof(float) * 4);
        static_assert(offsetof(FoliageGpuInstance, seed) == sizeof(float) * 7);

        struct UploadedBuffer {
            tgfx::BufferHandle buffer;
            uint64_t offset = 0;
        };

        struct MeshBindingReleaseGuard {
            tgfx::IRenderDevice& device;
            const termin::Tgfx2MeshBinding& binding;

            ~MeshBindingReleaseGuard() {
                termin::release_mesh_binding(device, binding);
            }
        };

        TcShader get_foliage_instanced_shader(TcShader original_shader,
                                              const MaterialPipelinePassContract& pass_contract) {
            if (!pass_contract.foliage_vertex_transform.has_value()) {
                return TcShader();
            }
            const VertexTransformContract& foliage_transform = *pass_contract.foliage_vertex_transform;
            const bool shadow_variant = foliage_transform.kind == VertexTransformKind::FoliageShadow;
            MaterialShaderOverrideRequest request{};
            request.original_shader = original_shader;
            request.vertex_transform_kind = foliage_transform.kind;
            MaterialPipelinePassContract foliage_pass_contract = pass_contract;
            if (foliage_pass_contract.vertex_output_adapter.has_value()) {
                std::erase_if(foliage_pass_contract.vertex_output_adapter->resources,
                              [](const MaterialPipelineResourceDecl& resource) {
                                  return resource.requirement.scope == TC_SHADER_RESOURCE_SCOPE_DRAW;
                              });
            }
            request.pass_contract = std::move(foliage_pass_contract);
            request.vertex_transform_contract = foliage_transform;
            request.shader_variant_op = shadow_variant ? TC_SHADER_VARIANT_FOLIAGE_SHADOW : TC_SHADER_VARIANT_FOLIAGE;
            request.debug_context = "FoliageLayerComponent";
            return assemble_material_shader_override(request);
        }

        bool build_foliage_vertex_layout(const termin::Tgfx2MeshBinding& binding,
                                         const VertexTransformContract& transform,
                                         tgfx::VertexLayoutDesc& out) {
            bool requires_normal = false;
            bool requires_uv = false;
            for (const MaterialPipelineSemantic& attribute : transform.vertex_inputs.mesh_attributes) {
                if (attribute.name == "normal") {
                    requires_normal = true;
                } else if (attribute.name == "uv") {
                    requires_uv = true;
                }
                if (!tgfx::vertex_layout_has_semantic(binding.layout_desc, attribute.name)) {
                    tc::Log::error("[FoliageLayerComponent] prototype mesh is incompatible with %s: "
                                   "missing '%s' vertex attribute semantic",
                                   transform.debug_name.c_str(),
                                   attribute.name.c_str());
                    return false;
                }
            }
            if (!requires_normal && !requires_uv) {
                const std::initializer_list<std::string_view> required = {"position"};
                out = tgfx::filter_vertex_layout_to_semantics(binding.layout_desc, required, true);
                return true;
            }
            if (requires_normal && !requires_uv) {
                const std::initializer_list<std::string_view> required = {"position", "normal"};
                out = tgfx::filter_vertex_layout_to_semantics(binding.layout_desc, required, true);
                return true;
            }
            const std::initializer_list<std::string_view> required = {"position", "normal", "uv"};
            out = tgfx::filter_vertex_layout_to_semantics(binding.layout_desc, required, true);
            return true;
        }

        UploadedBuffer
        upload_storage_buffer(tgfx::RenderContext2& ctx2, const void* data, uint32_t size, uint32_t structured_stride) {
            if (!data || size == 0) {
                return {};
            }

            tgfx::IRenderDevice& device = ctx2.device();
            tgfx::BufferDesc desc;
            desc.size = size;
            desc.usage = tgfx::BufferUsage::Storage | tgfx::BufferUsage::CopyDst;
            desc.structured_stride = structured_stride;
            tgfx::BufferHandle buffer = device.create_buffer(desc);
            if (!buffer) {
                tc::Log::error("[FoliageLayerComponent] failed to allocate temporary storage buffer (%u bytes)", size);
                return {};
            }

            const auto* bytes = static_cast<const uint8_t*>(data);
            device.upload_buffer(buffer, std::span<const uint8_t>(bytes, size));
            ctx2.defer_destroy(buffer);
            return {buffer, 0};
        }

        FoliageGpuInstance make_gpu_instance(const FoliageInstance& instance) {
            FoliageGpuInstance gpu{};
            gpu.position[0] = instance.px;
            gpu.position[1] = instance.py;
            gpu.position[2] = instance.pz;
            gpu.yaw = instance.yaw;
            gpu.scale = instance.scale;

            float nx = instance.nx;
            float ny = instance.ny;
            float nz = instance.nz;
            float len2 = nx * nx + ny * ny + nz * nz;
            if (!std::isfinite(len2) || len2 < 1.0e-8f) {
                nx = 0.0f;
                ny = 0.0f;
                nz = 1.0f;
                len2 = 1.0f;
            }
            const float inv_len = 1.0f / std::sqrt(len2);
            gpu.normal[0] = nx * inv_len;
            gpu.normal[1] = ny * inv_len;
            gpu.normal[2] = nz * inv_len;
            gpu.seed = static_cast<float>(instance.seed != 0 ? instance.seed : instance.variant + 1u);
            return gpu;
        }

        Mat44f layer_logical_orientation_model(const Entity& entity) {
            const GeneralTransform3 transform = entity.transform();
            return Mat44f::compose(Vec3::zero(), transform.global_rotation(), Vec3(1.0, 1.0, 1.0));
        }

        Mat44f layer_exact_position_model(const Entity& entity) {
            double world[16];
            entity.transform().world_matrix(world);
            Mat44f model;
            for (size_t i = 0; i < 16; ++i) {
                model.data[i] = static_cast<float>(world[i]);
            }
            return model;
        }

        bool foliage_render_item_draw_encoder(tgfx::RenderContext2& ctx,
                                              const tc_render_item& item,
                                              const RenderItemDrawSubmitRequest& request,
                                              void* user_data) {
            (void)user_data;
            if (item.kind != TC_RENDER_ITEM_KIND_FOLIAGE_BATCH) {
                tc::Log::error("[FoliageLayerComponent] foliage encoder received unsupported item kind %u", item.kind);
                return false;
            }
            CxxComponent* component = CxxComponent::from_tc(render_scene_item_component(item));
            auto* foliage = dynamic_cast<FoliageLayerComponent*>(component);
            if (!foliage) {
                const char* type_name = component ? component->type_name() : "<null>";
                tc::Log::error(
                    "[FoliageLayerComponent] foliage RenderItem component is not FoliageLayerComponent: type='%s'",
                    type_name ? type_name : "<unknown>");
                return false;
            }
            return foliage->encode_render_item_tgfx2(ctx, item, request);
        }

        RenderItemTaskRejection foliage_render_item_task_shader_planner(const RenderItemTaskPlanningRequest& request,
                                                                        RenderItemTaskShaderPlan& out_plan,
                                                                        const char*& out_detail,
                                                                        void* user_data) {
            (void)user_data;
            if (!request.item || request.item->kind != TC_RENDER_ITEM_KIND_FOLIAGE_BATCH || !request.contract) {
                out_detail = "foliage planner received an invalid request";
                return RenderItemTaskRejection::ShaderPlanningRejected;
            }
            out_plan.has_vertex_transform_kind = true;
            out_plan.vertex_transform_kind = request.contract->phase == TC_PHASE_SHADOW
                                                 ? VertexTransformKind::FoliageShadow
                                                 : VertexTransformKind::Foliage;
            if (!request.contract->shader_contract) {
                out_detail = "foliage planning requires a pass shader contract";
                return RenderItemTaskRejection::ShaderPlanningRejected;
            }
            const std::optional<VertexTransformContract>& foliage_transform =
                request.contract->shader_contract->foliage_vertex_transform;
            if (!foliage_transform.has_value()) {
                out_detail = "pass shader contract does not define a foliage transform";
                return RenderItemTaskRejection::PassVertexTransformUnsupported;
            }
            const tc_mesh_handle prototype_mesh_handle = request.item->payload.foliage_batch.prototype_mesh_handle;
            if (tc_mesh_handle_is_invalid(prototype_mesh_handle)) {
                out_detail = "foliage item has no stable prototype mesh handle";
                return RenderItemTaskRejection::ShaderPlanningRejected;
            }
            const auto prototype_mesh = read_render_item_mesh(request.item->payload.foliage_batch);
            if (!prototype_mesh) {
                out_detail = "foliage prototype mesh handle is stale or invalid";
                return RenderItemTaskRejection::ShaderPlanningRejected;
            }
            for (const MaterialPipelineSemantic& attribute : foliage_transform->vertex_inputs.mesh_attributes) {
                if (!tc_vertex_layout_find(&prototype_mesh->layout, attribute.name.c_str())) {
                    out_detail = "prototype mesh does not satisfy the foliage vertex input ABI";
                    return RenderItemTaskRejection::ShaderPlanningRejected;
                }
            }
            TcShader planned =
                get_foliage_instanced_shader(TcShader(request.candidate_shader), *request.contract->shader_contract);
            if (!planned.is_valid()) {
                out_detail = "failed to assemble the foliage shader";
                return RenderItemTaskRejection::ShaderPlanningRejected;
            }
            if (!out_plan.set_final_shader(std::move(planned))) {
                out_detail = "shader usage packet is full after planning the foliage shader";
                return RenderItemTaskRejection::ShaderPlanningRejected;
            }
            out_detail = nullptr;
            return RenderItemTaskRejection::None;
        }

        void ensure_foliage_render_item_encoder_registered() {
            static bool registered = false;
            if (registered) {
                return;
            }

            RenderItemDrawEncoderDesc desc{};
            desc.encode = foliage_render_item_draw_encoder;
            desc.plan_task_shader = foliage_render_item_task_shader_planner;
            desc.debug_name = "FoliageLayerComponent";
            desc.capabilities.phase_mask = TC_PHASE_ALL;
            desc.capabilities.vertex_transform_kind_mask =
                render_item_vertex_transform_kind_bit(VertexTransformKind::Foliage) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::FoliageShadow);
            desc.capabilities.supported_task_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext) |
                                                          render_item_task_input_bit(RenderItemTaskInput::ModelMatrix);
            desc.capabilities.required_task_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            desc.capabilities.requires_draw_context = true;
            desc.capabilities.consumes_common_resources = true;
            registered = register_render_item_draw_encoder(TC_RENDER_ITEM_KIND_FOLIAGE_BATCH, desc);
        }

        void register_foliage_data_handle_kind() {
            if (tc::KindRegistryCpp::instance().has("foliage_data_handle")) {
                return;
            }
            tc::KindRegistryCpp::instance().register_kind(
                "foliage_data_handle",
                [](const std::any& value) -> tc_value {
                    const std::string uuid =
                        value.type() == typeid(std::string) ? std::any_cast<std::string>(value) : std::string();
                    tc_value result = tc_value_dict_new();
                    tc_value_dict_set(&result, "uuid", tc_value_string(uuid.c_str()));
                    tc_value_dict_set(&result, "name", tc_value_string(""));
                    return result;
                },
                [](const tc_value* value, void*) -> std::any {
                    if (!value || value->type == TC_VALUE_NIL) {
                        return std::string();
                    }
                    if (value->type == TC_VALUE_STRING && value->data.s) {
                        return std::string(value->data.s);
                    }
                    if (value->type == TC_VALUE_DICT) {
                        tc_value* uuid = tc_value_dict_get(const_cast<tc_value*>(value), "uuid");
                        if (uuid && uuid->type == TC_VALUE_STRING && uuid->data.s) {
                            return std::string(uuid->data.s);
                        }
                    }
                    return std::string();
                });
        }

    } // namespace

    FoliageLayerComponent::FoliageLayerComponent()
        : CxxComponent("FoliageLayerComponent") {
        install_drawable_vtable(&_c);
    }

    void FoliageLayerComponent::register_type() {
        ensure_foliage_render_item_encoder_registered();
        register_foliage_data_handle_kind();

        auto descriptor = ComponentTypeDescriptorBuilder::native<FoliageLayerComponent>(
            "FoliageLayerComponent", "termin-components-foliage", "Component");
        descriptor.category("Rendering");
        auto& inspect = descriptor.inspect();
        if (!inspect.find_field("FoliageLayerComponent", "enabled")) {
            inspect.add<FoliageLayerComponent, bool>(
                "FoliageLayerComponent", &FoliageLayerComponent::enabled, "enabled", "Enabled", "bool");
        }
        if (!inspect.find_field("FoliageLayerComponent", "prototype_mesh")) {
            inspect.add<FoliageLayerComponent, TcMesh>("FoliageLayerComponent",
                                                       &FoliageLayerComponent::prototype_mesh,
                                                       "prototype_mesh",
                                                       "Prototype Mesh",
                                                       "tc_mesh");
        }
        if (!inspect.find_field("FoliageLayerComponent", "material")) {
            inspect.add<FoliageLayerComponent, TcMaterial>(
                "FoliageLayerComponent", &FoliageLayerComponent::material, "material", "Material", "tc_material");
        }
        if (!inspect.find_field("FoliageLayerComponent", "layer_name")) {
            inspect.add<FoliageLayerComponent, std::string>(
                "FoliageLayerComponent", &FoliageLayerComponent::layer_name, "layer_name", "Layer Name", "string");
        }
        if (!inspect.find_field("FoliageLayerComponent", "density")) {
            inspect.add<FoliageLayerComponent, double>(
                "FoliageLayerComponent", &FoliageLayerComponent::density, "density", "Density", "double");
        }
        if (!inspect.find_field("FoliageLayerComponent", "min_spacing")) {
            inspect.add<FoliageLayerComponent, double>(
                "FoliageLayerComponent", &FoliageLayerComponent::min_spacing, "min_spacing", "Min Spacing", "double");
        }
        if (!inspect.find_field("FoliageLayerComponent", "scale_min")) {
            inspect.add<FoliageLayerComponent, double>(
                "FoliageLayerComponent", &FoliageLayerComponent::scale_min, "scale_min", "Scale Min", "double");
        }
        if (!inspect.find_field("FoliageLayerComponent", "scale_max")) {
            inspect.add<FoliageLayerComponent, double>(
                "FoliageLayerComponent", &FoliageLayerComponent::scale_max, "scale_max", "Scale Max", "double");
        }
        if (!inspect.find_field("FoliageLayerComponent", "slope_limit_degrees")) {
            inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
                                                       &FoliageLayerComponent::slope_limit_degrees,
                                                       "slope_limit_degrees",
                                                       "Slope Limit",
                                                       "double");
        }
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::motion_time, "motion_time", "motion time", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::prototype_height, "prototype_height", "prototype height", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::wind_strength, "wind_strength", "wind strength", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::wind_speed, "wind_speed", "wind speed", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::wind_wavelength, "wind_wavelength", "wind wavelength", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::wind_direction_degrees, "wind_direction_degrees", "wind direction degrees", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::interaction_x, "interaction_x", "interaction x", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::interaction_y, "interaction_y", "interaction y", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::interaction_z, "interaction_z", "interaction z", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::interaction_radius, "interaction_radius", "interaction radius", "double");
        inspect.add<FoliageLayerComponent, double>("FoliageLayerComponent",
            &FoliageLayerComponent::interaction_strength, "interaction_strength", "interaction strength", "double");
        inspect.add_with_accessors<FoliageLayerComponent, std::string>(
            "FoliageLayerComponent",
            "foliage",
            "Foliage Data",
            "foliage_data_handle",
            [](FoliageLayerComponent* self) { return self->foliage_uuid; },
            [](FoliageLayerComponent* self, std::string value) { self->foliage_uuid = std::move(value); });
        (void)descriptor.commit();
    }

    std::optional<std::array<float, 6>> FoliageLayerComponent::compute_world_bounds() const {
        TcFoliageData foliage = TcFoliageData::from_uuid(foliage_uuid);
        if (!foliage.ensure_loaded() || foliage.instance_count() == 0) return std::nullopt;
        const auto mesh = prototype_mesh.read_loaded();
        if (!mesh) return std::nullopt;
        float radius = 0.0f;
        for (size_t i = 0; i < mesh->vertex_count; ++i) {
            tc_vec3f p{};
            if (!tc_mesh_get_position3f(mesh.get(), static_cast<uint32_t>(i), &p)) {
                tc::Log::error("[FoliageLayerComponent] cannot compute bounds: invalid prototype position");
                return std::nullopt;
            }
            radius = std::max(radius, std::sqrt(p.x*p.x + p.y*p.y + p.z*p.z));
        }
        const Mat44f model = layer_exact_position_model(entity());
        const float motion_radius = static_cast<float>(std::abs(wind_strength) +
            (interaction_radius > 0.0 ? std::abs(interaction_strength) : 0.0));
        const float inf = std::numeric_limits<float>::infinity();
        std::array<float, 6> result{inf, inf, inf, -inf, -inf, -inf};
        for (const FoliageInstance& instance : foliage.get()->instances) {
            const Vec3f p = model.transform_point(instance.position());
            const float extent = radius * std::abs(instance.scale) + motion_radius;
            const float axes[] = {p.x, p.y, p.z};
            for (size_t axis = 0; axis < 3; ++axis) {
                result[axis] = std::min(result[axis], axes[axis] - extent);
                result[axis + 3] = std::max(result[axis + 3], axes[axis] + extent);
            }
        }
        return result;
    }

    tc_phase_mask FoliageLayerComponent::get_phase_mask() const {
        if (!enabled || foliage_uuid.empty() || !prototype_mesh.is_valid() || !material.is_valid()) {
            return TC_PHASE_NONE;
        }
        const auto mesh = prototype_mesh.read_loaded();
        const auto held = material.read_loaded();
        return phase_mask_for_geometry(mesh.get(), held.get());
    }

    tc_phase_mask FoliageLayerComponent::phase_mask_for_geometry(const tc_mesh* mesh, const tc_material* mat) const {
        tc_phase_mask mask = TC_PHASE_NONE;
        if (mat) {
            for (size_t i = 0; i < mat->phase_count; i++) {
                mask |= mat->phases[i].phase;
            }
        }
        if (mesh && tc_vertex_layout_find(&mesh->layout, "position")) {
            mask |= TC_PHASE_DEPTH | TC_PHASE_ID;
            if (tc_vertex_layout_find(&mesh->layout, "normal")) {
                mask |= TC_PHASE_NORMAL;
            }
        }
        return mask;
    }

    template <typename Visit>
    bool FoliageLayerComponent::visit_material_phases(const tc_render_item_collect_context& context, Visit&& visit) {
        if (!enabled || foliage_uuid.empty() || !prototype_mesh.is_valid() || !material.is_valid()) {
            return true;
        }

        TcFoliageData foliage = TcFoliageData::from_uuid(foliage_uuid);
        if (!foliage.is_valid() || !foliage.ensure_loaded() || foliage.instance_count() == 0) {
            return true;
        }

        const auto mesh = prototype_mesh.read_loaded();
        if (!mesh) {
            tc::Log::error("[FoliageLayerComponent] cannot emit foliage RenderItem: prototype mesh is missing");
            return false;
        }
        if (mesh->index_count == 0) {
            return true;
        }
        const auto mat = material.read_loaded();
        if (!mat) {
            tc::Log::error("[FoliageLayerComponent] cannot emit foliage RenderItem: material is missing");
            return false;
        }

        const tc_material_phase* phases[TC_MATERIAL_MAX_PHASES];
        size_t count = 0;
        if (context.phase == TC_PHASE_NONE) {
            count = std::min(mat->phase_count, static_cast<size_t>(TC_MATERIAL_MAX_PHASES));
            for (size_t i = 0; i < count; ++i) {
                phases[i] = &mat->phases[i];
            }
        } else {
            count = tc_material_get_phases_for_phase(mat.get(), context.phase, phases, TC_MATERIAL_MAX_PHASES);
        }
        const bool emit_without_material_phase =
            count == 0 && ((context.flags & TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE) != 0u);
        const size_t item_count = emit_without_material_phase ? 1u : count;
        for (size_t i = 0; i < item_count; ++i) {
            const tc_material_phase* phase = emit_without_material_phase ? nullptr : phases[i];

            if (!visit(*mesh, *mat, phase)) {
                return false;
            }
        }
        return true;
    }

    bool FoliageLayerComponent::collect_materials(const tc_render_item_collect_context& context, tc_material_sink& sink) {
        if (!sink.emit) {
            tc::Log::error("[FoliageLayerComponent] cannot emit materials: sink callback is null");
            return false;
        }
        return visit_material_phases(context, [&](const tc_mesh&, const tc_material& mat, const tc_material_phase*) {
            return sink.emit(mat.self_handle, sink.user_data);
        });
    }

    bool FoliageLayerComponent::collect_render_items(const tc_render_item_collect_context& context,
                                                     tc_render_item_sink& sink) {
        if (!sink.emit) {
            tc::Log::error("[FoliageLayerComponent] cannot emit render items: sink callback is null");
            return false;
        }
        std::optional<tc_phase_mask> component_phases;
        return visit_material_phases(context, [&](const tc_mesh& mesh, const tc_material& mat, const tc_material_phase* phase) {
            if (!component_phases)
                component_phases = phase_mask_for_geometry(&mesh, &mat);
            tc_render_item item{};
            item.kind = TC_RENDER_ITEM_KIND_FOLIAGE_BATCH;
            item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX | TC_RENDER_ITEM_FLAG_HAS_COMPONENT_PHASES;
            item.geometry_id = FOLIAGE_GEOMETRY_ID;
            item.material_phase = phase;
            item.material = mat.self_handle;
            item.material_phase_index = SIZE_MAX;
            if (phase) {
                item.flags |= TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE;
                item.material_phase_index = phase->owner_phase_index;
            }

            Mat44f model = get_model_matrix(entity());
            std::memcpy(item.model_matrix, model.data, sizeof(float) * 16);

            item.payload.foliage_batch.prototype_mesh_handle = mesh.handle;
            item.payload.foliage_batch.geometry = &mesh;
            item.payload.foliage_batch.component_phases = *component_phases;
            item.payload.foliage_batch.foliage_uuid = foliage_uuid.c_str();

            return sink.emit(&item, sink.user_data);
        });
    }

    bool FoliageLayerComponent::encode_render_item_tgfx2(tgfx::RenderContext2& ctx2,
                                                         const tc_render_item& item,
                                                         const RenderItemDrawSubmitRequest& request) {
        if (item.kind != TC_RENDER_ITEM_KIND_FOLIAGE_BATCH) {
            tc::Log::error("[FoliageLayerComponent] cannot encode item kind %u as foliage batch", item.kind);
            return false;
        }
        if (!request.draw_context) {
            tc::Log::error("[FoliageLayerComponent] cannot encode foliage batch without draw context");
            return false;
        }
        if (!enabled || item.geometry_id != FOLIAGE_GEOMETRY_ID) {
            return false;
        }

        const RenderContext& context = *request.draw_context;
        const char* item_foliage_uuid = item.payload.foliage_batch.foliage_uuid;
        if (!item_foliage_uuid || item_foliage_uuid[0] == '\0') {
            tc::Log::error("[FoliageLayerComponent] cannot draw foliage: RenderItem has empty foliage asset");
            return false;
        }

        const tc_mesh_handle mesh_handle = item.payload.foliage_batch.prototype_mesh_handle;
        if (tc_mesh_handle_is_invalid(mesh_handle)) {
            tc::Log::error("[FoliageLayerComponent] cannot draw foliage: prototype mesh payload has no stable handle");
            return false;
        }
        const tc_material_phase* phase = request.material_phase ? request.material_phase : item.material_phase;
        if (!phase) {
            tc::Log::error("[FoliageLayerComponent] cannot draw foliage: material phase is missing");
            return false;
        }

        TcFoliageData foliage = TcFoliageData::from_uuid(item_foliage_uuid);
        if (!foliage.is_valid()) {
            tc::Log::error("[FoliageLayerComponent] cannot draw foliage: asset '%s' is not declared",
                           item_foliage_uuid);
            return false;
        }
        if (!foliage.ensure_loaded()) {
            tc::Log::error("[FoliageLayerComponent] cannot draw foliage: asset '%s' failed to load", item_foliage_uuid);
            return false;
        }
        FoliageData* data = foliage.get();
        if (!data || data->instances.empty()) {
            return true;
        }
        if (data->instances.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max()) / sizeof(FoliageGpuInstance)) {
            tc::Log::error("[FoliageLayerComponent] cannot draw foliage: instance count %zu exceeds uint32 buffer byte limit",
                           data->instances.size());
            return false;
        }

        const auto mesh = read_render_item_mesh(item.payload.foliage_batch);
        if (!mesh || !mesh->indices || mesh->index_count == 0) {
            tc::Log::error("[FoliageLayerComponent] prototype mesh must be indexed for instanced foliage draw");
            return false;
        }
        if (mesh->index_count > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
            tc::Log::error("[FoliageLayerComponent] prototype mesh index count exceeds uint32 draw limit");
            return false;
        }

        termin::Tgfx2MeshBinding mesh_binding = termin::wrap_mesh_as_tgfx2(ctx2.device(), mesh.get());
        MeshBindingReleaseGuard mesh_binding_guard{ctx2.device(), mesh_binding};
        if (mesh_binding.index_count == 0) {
            tc::Log::error("[FoliageLayerComponent] failed to upload prototype mesh for instanced draw");
            return false;
        }

        const MaterialPipelinePassContract& pass_contract = context.pass_contract;
        if (!pass_contract.foliage_vertex_transform.has_value()) {
            return false;
        }
        tgfx::VertexLayoutDesc vertex_layout;
        if (!build_foliage_vertex_layout(mesh_binding, *pass_contract.foliage_vertex_transform, vertex_layout)) {
            return false;
        }

        std::vector<FoliageGpuInstance> instances;
        instances.reserve(data->instances.size());
        for (const FoliageInstance& instance : data->instances) {
            instances.push_back(make_gpu_instance(instance));
        }

        UploadedBuffer instance_buffer =
            upload_storage_buffer(ctx2,
                                  instances.data(),
                                  static_cast<uint32_t>(instances.size() * sizeof(FoliageGpuInstance)),
                                  static_cast<uint32_t>(sizeof(FoliageGpuInstance)));
        if (!instance_buffer.buffer) {
            return false;
        }

        TcShader shader = context.current_tc_shader;
        if (!shader.is_valid()) {
            shader = get_foliage_instanced_shader(TcShader(phase->shader), pass_contract);
        }
        if (!shader.is_valid()) {
            // Shader assembly reports and caches the actionable failure.  This
            // encoder runs for every submitted foliage batch, so logging the
            // cached invalid result here would repeat the same diagnostic every
            // frame until the shader contract changes.
            return false;
        }
        MaterialPipelineShaderBinding shader_binding{};
        if (!ensure_material_pipeline_shader(
                ctx2, ctx2.device(), shader.handle, "FoliageLayerComponent", shader_binding)) {
            tc::Log::error("[FoliageLayerComponent] failed to prepare instanced shader");
            return false;
        }

        struct ColorPushData {
            float u_position_model[16];
            float u_vector_model[16];
            float wind[4]; // direction XY, amplitude, time phase
            float motion[4]; // spatial frequency, prototype height, interaction strength, reserved
            float interaction[4]; // world center XYZ, radius
        };
        ColorPushData push{};
        Mat44f position_model = layer_exact_position_model(entity());
        Mat44f vector_model = layer_logical_orientation_model(entity());
        std::memcpy(push.u_position_model, position_model.data, sizeof(push.u_position_model));
        std::memcpy(push.u_vector_model, vector_model.data, sizeof(push.u_vector_model));
        const double angle = wind_direction_degrees * 3.14159265358979323846 / 180.0;
        push.wind[0] = static_cast<float>(std::cos(angle));
        push.wind[1] = static_cast<float>(std::sin(angle));
        push.wind[2] = static_cast<float>(wind_strength);
        push.wind[3] = static_cast<float>(std::remainder(motion_time * wind_speed, 6.283185307179586));
        push.motion[0] = static_cast<float>(6.283185307179586 / std::max(wind_wavelength, 0.001));
        push.motion[1] = static_cast<float>(std::max(prototype_height, 0.001));
        push.motion[2] = static_cast<float>(interaction_strength);
        push.interaction[0] = static_cast<float>(interaction_x);
        push.interaction[1] = static_cast<float>(interaction_y);
        push.interaction[2] = static_cast<float>(interaction_z);
        push.interaction[3] = static_cast<float>(std::max(interaction_radius, 0.0));

        ctx2.clear_resource_bindings();
        ctx2.use_shader_resource_layout(shader_binding.shader);

        if (!bind_render_item_common_resources(ctx2, shader_binding.shader, request)) {
            tc::Log::error("[FoliageLayerComponent] failed to bind common RenderItem resources");
            return false;
        }

        ctx2.bind_uniform_data("foliage_draw", &push, sizeof(push));
        ctx2.bind_storage_buffer("foliage_instances",
                                 instance_buffer.buffer,
                                 instance_buffer.offset,
                                 static_cast<uint32_t>(instances.size() * sizeof(FoliageGpuInstance)));
        ctx2.set_topology(mesh_binding.topology);
        ctx2.set_vertex_layout(vertex_layout);
        ctx2.draw_indexed_instanced(
            tgfx::RenderContext2::IndexedInstancedDraw{mesh_binding.vertex_buffer,
                                                       0,
                                                       mesh_binding.index_buffer,
                                                       0,
                                                       {},
                                                       0,
                                                       mesh_binding.index_count,
                                                       static_cast<uint32_t>(instances.size())});
        return true;
    }

} // namespace termin
