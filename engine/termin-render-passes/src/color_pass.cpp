#include <termin/render/cloud_shadow_pass.hpp>
#include <termin/render/homogeneous_fog_pass.hpp>
#include "termin/render/color_pass.hpp"
#include "termin/render/camera_capability.hpp"
#include "termin/render/frame_uniforms.hpp"
#include "termin/render/material_pipeline.hpp"
#include "termin/render/material_ubo_apply.hpp"
#include "termin/render/render_item_submission.hpp"
#include "termin/render/render_task.hpp"
#include "termin/render/scene_render_services.hpp"
#include "termin/render/shader_abi.hpp"
#include "termin/render/tgfx2_bridge.hpp"

#include "shadow_bindings.hpp"
#include "surface_atmosphere.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/render_context.hpp"
#include "tgfx2/tc_mesh_bridge.hpp"
#include <termin/render/render_item_collection.hpp>
#include <unordered_map>
#include "tgfx2/tc_shader_bridge.hpp"
#include <tcbase/tc_log.hpp>
#include <termin/render/frame_graph_capture.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
extern "C" {
#include "core/tc_component.h"
#include "core/tc_drawable_protocol.h"
#include "core/tc_scene_drawable.h"
#include "core/tc_scene_render_state.h"
#include "tc_profiler.h"
#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_shader.h>
#include <tgfx/resources/tc_shader_registry.h>
}

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numeric>
#include <optional>
#include <span>
#include <string>

namespace termin {

    namespace {

        tc_value string_map_to_tc_value(const std::unordered_map<std::string, std::string>& values) {
            tc_value result = tc_value_dict_new();
            for (const auto& [key, value] : values) {
                tc_value_dict_set(&result, key.c_str(), tc_value_string(value.c_str()));
            }
            return result;
        }

        void tc_value_to_string_map(const tc_value* value, std::unordered_map<std::string, std::string>& out) {
            out.clear();
            if (!value || value->type != TC_VALUE_DICT) {
                return;
            }
            for (size_t index = 0; index < tc_value_dict_size(value); ++index) {
                const char* key = nullptr;
                tc_value* item = tc_value_dict_get_at(const_cast<tc_value*>(value), index, &key);
                if (!key || !item || item->type != TC_VALUE_STRING || !item->data.s) {
                    continue;
                }
                out[key] = item->data.s;
            }
        }

        constexpr const char* STANDARD_PBR_FORWARD_CONSUMER = R"slang(
import termin_lighting;
import termin_standard_pbr;
#ifdef TERMIN_SURFACE_FOG
import termin_surface_fog;
#elif defined(TERMIN_SURFACE_ATMOSPHERE)
import termin_surface_atmosphere;
#endif
#ifdef TERMIN_CLOUD_SHADOW
import termin_cloud_shadow;
#endif
#ifdef TERMIN_LIGHTMAPPED
import termin_ibl_specular;
import termin_lightmap;
#else
import termin_ibl;
#endif

static const float TERMIN_STANDARD_PBR_IBL_MAX_LOD = 6.0;

struct FragmentOutput {
    float4 color : SV_Target0;
};

// Keep surface attributes inside the covered triangle at partial MSAA edges,
// just as in the standard G-buffer.
[shader("fragment")]
FragmentOutput termin_standard_pbr_forward(centroid FragmentInput input
#ifdef TERMIN_SURFACE_ATMOSPHERE
    , uint sample_index : SV_SampleIndex
#endif
#ifdef TERMIN_LIGHTMAPPED
    , [[vk::location(6)]] centroid float2 lightmap_uv : TEXCOORD6
#endif
#ifdef TERMIN_VERTEX_COLOR
#ifdef TERMIN_LIGHTMAPPED
    , [[vk::location(7)]] centroid float4 vertex_color : TEXCOORD7
#else
    , [[vk::location(6)]] centroid float4 vertex_color : TEXCOORD6
#endif
#endif
) {
    TerminStandardSurfaceV1 material_surface = evaluate_standard_surface(input);
#ifdef TERMIN_VERTEX_COLOR
    material_surface.base_color *= vertex_color.rgb;
    material_surface.opacity *= vertex_color.a;
#endif
    StandardPbrLighting surface = prepare_standard_pbr_lighting(
        material_surface.base_color, material_surface.normal_world, material_surface.metallic,
        material_surface.perceptual_roughness, material_surface.occlusion, input.world_pos);
#ifdef TERMIN_LIGHTMAPPED
    float3 indirect = lightmap_diffuse(lightmap_uv, surface.base_color, surface.metallic, surface.occlusion);
#else
    float4 baked = sample_forward_baked_lighting(input.world_pos, surface.normal);
    float3 indirect = standard_pbr_baked_diffuse(surface, baked.gba);
#endif
    float3 ambient = float3(0.0);
    if (has_environment_lighting()) {
        float3 reflection_direction = reflect(-surface.view_direction, surface.normal);
        float3 prefiltered_radiance = sample_ibl_prefiltered_specular(
            reflection_direction,
            surface.roughness * TERMIN_STANDARD_PBR_IBL_MAX_LOD);
        float2 environment_brdf = sample_ibl_brdf(surface.normal_dot_view, surface.roughness);
        float3 specular_ibl = prefiltered_radiance *
            (surface.reflectance_zero * environment_brdf.x + environment_brdf.y);
#ifdef TERMIN_LIGHTMAPPED
        ambient = specular_ibl * surface.occlusion;
#else
        float3 ibl_fresnel = standard_pbr_fresnel_roughness(surface);
        float3 ibl_diffuse_weight = (1.0 - ibl_fresnel) * (1.0 - surface.metallic);
        float3 irradiance = sample_ibl_diffuse_irradiance(surface.normal);
        float3 diffuse_ibl = irradiance * surface.base_color / TERMIN_STANDARD_PBR_PI;
        ambient = (ibl_diffuse_weight * diffuse_ibl * baked.r + specular_ibl) * surface.occlusion;
    } else {
        ambient = standard_pbr_scene_ambient(surface) * baked.r;
#endif
    }

#ifdef TERMIN_CLOUD_SHADOW
    float3 direct = standard_pbr_direct_lighting(surface, input.world_pos, cloud_projection.sun,
                                                  cloud_transmittance(input.world_pos));
#else
    float3 direct = standard_pbr_direct_lighting(surface, input.world_pos);
#endif
    FragmentOutput output;
    float contact = contact_visibility(input.world_pos, surface.normal);
    output.color = float4((ambient + indirect + direct) * contact + material_surface.emission,
                          saturate(material_surface.opacity));
#ifdef TERMIN_SURFACE_FOG
    output.color = fog_transparent_surface(output.color, input.world_pos);
#elif defined(TERMIN_SURFACE_ATMOSPHERE)
    output.color = sunlit_transparent_surface(output.color, EvaluateAttributeAtSample(input.world_pos, int(sample_index)));
#endif
    return output;
}
)slang";

        // Convert tc_render_state to C++ RenderState
        inline RenderState convert_render_state(const tc_render_state& s) {
            RenderState rs;
            rs.polygon_mode = (s.polygon_mode == TC_POLYGON_LINE) ? PolygonMode::Line : PolygonMode::Fill;
            rs.cull = s.cull != 0;
            rs.depth_test = s.depth_test != 0;
            rs.depth_write = s.depth_write != 0;
            rs.blend = s.blend != 0;

            // Convert blend factors
            switch (s.blend_src) {
            case TC_BLEND_ZERO:
                rs.blend_src = BlendFactor::Zero;
                break;
            case TC_BLEND_ONE:
                rs.blend_src = BlendFactor::One;
                break;
            case TC_BLEND_ONE_MINUS_SRC_ALPHA:
                rs.blend_src = BlendFactor::OneMinusSrcAlpha;
                break;
            default:
                rs.blend_src = BlendFactor::SrcAlpha;
                break;
            }
            switch (s.blend_dst) {
            case TC_BLEND_ZERO:
                rs.blend_dst = BlendFactor::Zero;
                break;
            case TC_BLEND_ONE:
                rs.blend_dst = BlendFactor::One;
                break;
            case TC_BLEND_SRC_ALPHA:
                rs.blend_dst = BlendFactor::SrcAlpha;
                break;
            default:
                rs.blend_dst = BlendFactor::OneMinusSrcAlpha;
                break;
            }
            return rs;
        }

        inline tgfx::BlendFactor convert_blend_factor_tgfx2(BlendFactor factor) {
            switch (factor) {
            case BlendFactor::Zero:
                return tgfx::BlendFactor::Zero;
            case BlendFactor::One:
                return tgfx::BlendFactor::One;
            case BlendFactor::OneMinusSrcAlpha:
                return tgfx::BlendFactor::OneMinusSrcAlpha;
            case BlendFactor::SrcAlpha:
            default:
                return tgfx::BlendFactor::SrcAlpha;
            }
        }

        // Get global position from Entity.
        inline Vec3 get_global_position(const Entity& entity) {
            return entity.transform().global_position();
        }

        MaterialPipelinePassContract build_color_material_pass_contract(bool final_color_only, bool multiview,
                                                                        bool cloud_shadows = false,
                                                                        bool surface_fog = false,
                                                                        bool surface_atmosphere = false) {
            MaterialPipelinePassContract contract;
            contract.debug_name = multiview ? "multiview_color" : "color";
            contract.allows_authored_vertex_stage = !multiview;
            contract.fragment_composition = final_color_only
                ? MaterialFragmentComposition::FinalColor
                : MaterialFragmentComposition::SurfaceConsumerOrFinalColor;
            contract.required_material_fragment_input = material_pipeline_standard_material_fragment_interface();
            contract.vertex_output_adapter = multiview
                ? material_pipeline_multiview_material_vertex_output_adapter()
                : material_pipeline_standard_material_vertex_output_adapter();
            contract.static_vertex_transform = material_pipeline_make_static_mesh_vertex_transform_provider(
                "static", MeshVertexTransformProfile::Material, "draw_data.u_model");
            contract.skinned_vertex_transform = material_pipeline_make_skinned_mesh_vertex_transform_provider(
                "skinned", MeshVertexTransformProfile::Material, "draw_data.u_model");
            contract.static_vertex_transform->resources.push_back(
                material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
            contract.skinned_vertex_transform->resources.push_back(
                material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
            contract.foliage_vertex_transform =
                material_pipeline_make_foliage_material_vertex_transform_provider("foliage");

            if (final_color_only) {
                return contract;
            }

            MaterialSurfaceConsumerContract consumer;
            consumer.accepted_surface = {
                TC_STANDARD_PBR_SURFACE_CONTRACT_ID,
                TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION,
            };
            consumer.consumer_source = STANDARD_PBR_FORWARD_CONSUMER;
            consumer.fragment_entry = "termin_standard_pbr_forward";
            consumer.supports_vertex_color = true;
            consumer.source_identity = "termin.surface.standard-pbr@1:forward-consumer:v11";
            consumer.required_fragment_input.semantics.push_back({"world_pos", MaterialPipelineValueType::Float3});
            consumer.resources = {
                material_pipeline_abi_resource_decl(ShaderAbiResourceId::Lighting,
                                                    TC_SHADER_STAGE_FRAGMENT,
                                                    MaterialPipelineResourceOwner::Pass,
                                                    static_cast<uint32_t>(sizeof(LightingUBOData))),
                material_pipeline_abi_resource_decl(ShaderAbiResourceId::ShadowBlock,
                                                    TC_SHADER_STAGE_FRAGMENT,
                                                    MaterialPipelineResourceOwner::Pass,
                                                    SHADOW_BLOCK_STD140_SIZE),
                material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::ShadowMaps, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass),
                material_pipeline_abi_resource_decl(ShaderAbiResourceId::IblDiffuseIrradiance,
                                                    TC_SHADER_STAGE_FRAGMENT,
                                                    MaterialPipelineResourceOwner::Pass),
                material_pipeline_abi_resource_decl(ShaderAbiResourceId::IblPrefilteredSpecular,
                                                    TC_SHADER_STAGE_FRAGMENT,
                                                    MaterialPipelineResourceOwner::Pass),
                material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::IblBrdfLut, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass),
                material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::SkyVisibility, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass),
            };
            if (cloud_shadows) {
                consumer.source_identity += ":cloud-shadow";
                consumer.consumer_source.insert(0, "#define TERMIN_CLOUD_SHADOW 1\n");
                consumer.resources.push_back(material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::CloudShadow, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass));
                consumer.resources.push_back(material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::CloudProjection, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass,
                    sizeof(CloudProjection)));
            }
            if (surface_fog) {
                consumer.source_identity += ":surface-fog";
                consumer.consumer_source.insert(0, "#define TERMIN_SURFACE_FOG 1\n");
                consumer.resources.push_back(material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::SurfaceFog, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass,
                    sizeof(SurfaceFog)));
            } else if (surface_atmosphere) {
                consumer.source_identity += ":surface-atmosphere";
                consumer.consumer_source.insert(0, "#define TERMIN_SURFACE_ATMOSPHERE 1\n");
                consumer.resources.push_back(material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::SurfaceAtmosphere, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass,
                    sizeof(atmosphere_detail::SurfaceAtmosphere)));
                consumer.resources.push_back(material_pipeline_abi_resource_decl(
                    ShaderAbiResourceId::CoverageTile, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass));
            }
            contract.surface_consumer = std::move(consumer);
            return contract;
        }

        bool color_routes_shader(const MaterialPipelinePassContract& contract, const tc_shader* shader) {
            return contract.fragment_composition != MaterialFragmentComposition::FinalColor ||
                   material_pipeline_pass_accepts_shader(contract, TcShader::snapshot(shader));
        }

        // Convert float distance to uint32 for radix-friendly sorting.
        // Preserves order: smaller distance -> smaller uint value.
        inline uint32_t float_to_sortable_uint(float f) {
            uint32_t bits;
            std::memcpy(&bits, &f, sizeof(bits));
            // If negative, flip all bits; if positive, flip sign bit only
            uint32_t mask = -int32_t(bits >> 31) | 0x80000000;
            return bits ^ mask;
        }

        struct ColorDrawData {
            float u_model[16];
        };

        struct ColorTaskExtension final : RenderTaskExtension {
            ColorDrawData draw_data{};
            bool lightmapped = false;
        };

        bool uses_lightmap(const tc_render_item& item) {
            return (item.flags & TC_RENDER_ITEM_FLAG_LIGHTMAPPED) != 0 &&
                   tc_shader_has_surface_producer(item.material_shader);
        }

        RenderItemTaskPlanningContract color_task_planning_contract(tc_phase_mask phase,
                                                                    const MaterialPipelinePassContract& shader_contract,
                                                                    const char* debug_pass_name) {
            RenderItemTaskPlanningContract contract{};
            contract.phase = phase;
            contract.material_phase_policy = RenderItemMaterialPhasePolicy::Required;
            contract.provided_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.required_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.accepted_vertex_transform_kind_mask =
                render_item_vertex_transform_kind_bit(VertexTransformKind::StaticMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::SkinnedMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::Foliage);
            contract.shader_contract = &shader_contract;
            contract.debug_pass_name = debug_pass_name;
            return contract;
        }

        bool plan_color_item_shader(const tc_render_item& item,
                                    const tc_material_phase* phase,
                                    MaterialShaderVariantBatch& variants,
                                    const char* debug_pass_name,
                                    RenderTaskList& tasks) {
            RenderItemTaskPlanningContract contract =
                color_task_planning_contract(phase ? phase->phase : TC_PHASE_NONE, variants.contract(), debug_pass_name);
            contract.shader_variants = &variants;
            RenderItemTaskPlanningRequest request{};
            request.item = &item;
            request.material_phase = phase;
            request.candidate_shader = phase ? phase->shader : tc_shader_handle_invalid();
            request.candidate_shader_version = item.material_shader;
            request.contract = &contract;
            return plan_render_item_task(request, tasks).accepted();
        }

    } // anonymous namespace

    MaterialPipelinePassContract color_material_pass_contract() {
        return build_color_material_pass_contract(false, false);
    }

    MaterialPipelinePassContract multiview_color_material_pass_contract() {
        return build_color_material_pass_contract(false, true);
    }

    ColorPass::ColorPass(const ColorPassConfig& config)
        : input_res(config.input_res),
          output_res(config.output_res),
          shadow_res(config.shadow_res),
          cloud_shadow_res(config.cloud_shadow_res),
          fog_res(config.fog_res),
          atmosphere_res(config.atmosphere_res),
          environment_res(config.environment_res),
          phase_mark(config.phase_mark),
          sort_mode(config.sort_mode),
          camera_name(config.camera_name),
          clear_depth(config.clear_depth),
          attachment_barrier_between_draws(config.attachment_barrier_between_draws),
          final_color_only(config.final_color_only) {
        set_pass_name(config.pass_name);
    }

    MaterialPipelinePassContract ColorPass::material_pass_contract() const {
        return build_color_material_pass_contract(final_color_only, multiview_mode_, !cloud_shadow_res.empty(),
                                                  !fog_res.empty(), !atmosphere_res.empty());
    }

    bool ColorPass::accepts_scene_surface_shader(tc_phase_mask phase, const TcShader& shader) const {
        return !final_color_only && phase == tc_phase_find(phase_mark.c_str()) && shader.has_surface_producer() &&
               material_pipeline_pass_accepts_shader(material_pass_contract(), shader);
    }

    tc_value ColorPass::serialize_extra_textures() const {
        return string_map_to_tc_value(extra_textures);
    }

    void ColorPass::deserialize_extra_textures(const tc_value* value) {
        tc_value_to_string_map(value, extra_textures);
    }

    std::set<const char*> ColorPass::compute_reads() const {
        std::set<const char*> result;
        result.insert(input_res.c_str());
        if (!cloud_shadow_res.empty())
            result.insert(cloud_shadow_res.c_str());
        if (!fog_res.empty())
            result.insert(fog_res.c_str());
        if (!atmosphere_res.empty())
            result.insert(atmosphere_res.c_str());
        if (!shadow_res.empty()) {
            result.insert(shadow_res.c_str());
        }
        if (!environment_res.empty()) {
            result.insert(environment_res.c_str());
        }
        // Add extra texture resources
        for (const auto& [uniform_name, resource_name] : extra_textures) {
            result.insert(resource_name.c_str());
        }
        return result;
    }

    std::set<const char*> ColorPass::compute_writes() const {
        return {output_res.c_str()};
    }

    bool ColorPass::set_graph_resource_input(const std::string& socket_name, const std::string& resource_name) {
        if (socket_name.empty() || resource_name.empty()) {
            return false;
        }
        if (socket_name == "input_res" || socket_name == "output_res" || socket_name == "shadow_res" ||
            socket_name == "environment_res" || socket_name == "cloud_shadow_res" || socket_name == "fog_res" ||
            socket_name == "atmosphere_res") {
            return false;
        }
        add_extra_texture(socket_name, resource_name);
        return true;
    }

    std::vector<std::pair<std::string, std::string>> ColorPass::get_inplace_aliases() const {
        return {{input_res, output_res}};
    }

    void ColorPass::add_extra_texture(const std::string& uniform_name, const std::string& resource_name) {
        if (resource_name.empty() || resource_name.find("empty_") == 0) {
            return;
        }
        // Ensure u_ prefix for uniform name
        std::string name = uniform_name;
        if (name.find("u_") != 0) {
            name = "u_" + name;
        }
        extra_textures[name] = resource_name;
    }

    namespace {

        struct ColorState {
            tgfx::DepthStencilState depth;
            tgfx::BlendState blend;
            tgfx::RasterState raster;

            ColorState(const tc_render_state& phase, bool wireframe) {
                const auto state = convert_render_state(phase);
                depth.depth_test = state.depth_test;
                depth.depth_write = state.depth_write;
                blend.enabled = state.blend;
                blend.src_color = blend.src_alpha = convert_blend_factor_tgfx2(state.blend_src);
                blend.dst_color = blend.dst_alpha = convert_blend_factor_tgfx2(state.blend_dst);
                raster.cull = state.cull ? tgfx::CullMode::Back : tgfx::CullMode::None;
                raster.polygon_mode = wireframe || state.polygon_mode == PolygonMode::Line
                    ? tgfx::PolygonMode::Line : tgfx::PolygonMode::Fill;
            }

            void apply(tgfx::RenderContext2& ctx) const {
                ctx.set_depth_test(depth.depth_test);
                ctx.set_depth_write(depth.depth_write);
                ctx.set_blend(blend.enabled);
                ctx.set_blend_func(blend.src_color, blend.dst_color);
                ctx.set_cull(raster.cull);
                ctx.set_polygon_mode(raster.polygon_mode);
            }
        };

        struct MeshInput {
            tgfx::VertexLayoutDesc layout;
            tgfx::PrimitiveTopology topology;
            bool lightmapped;
        };

        struct StaticSurface {
            tc_entity_handle owner;
            TcShader shader;
            ColorState state;
            bool lightmapped;
        };

        struct CollectShaderUsagesData {
            MaterialShaderVariantBatch variants;
            std::optional<MaterialShaderVariantBatch> lightmapped;
            const char* phase_mark = nullptr;
            tc_phase_mask phase = TC_PHASE_NONE;
            const std::function<void(TcShader)>* emit = nullptr;
            ScenePipelineSelection* selection = nullptr;
            bool wireframe = false;
            std::vector<StaticSurface> surfaces{};
            // All items in this traversal belong to one inactive scene.
            std::unordered_multimap<uint32_t, MeshInput> static_inputs{};

            void add_pipeline(const TcShader& shader, const ColorState& state, const MeshInput& mesh) {
                tgfx::PipelineCacheLookupKey key;
                static_cast<tgfx::PipelineCacheKeyState&>(key) = selection->target;
                key.depth_stencil.depth_test = state.depth.depth_test;
                key.depth_stencil.depth_write = state.depth.depth_write;
                key.raster = state.raster;
                key.blend = state.blend;
                key.topology = mesh.topology;
                // Keep the full input until device reflection selects the same
                // compact semantic view used by encode_render_item_mesh_draw.
                key.vertex_layouts = std::span(&mesh.layout, 1);
                key.vertex_layouts_hash = tgfx::hash_vertex_layout_descs(&mesh.layout, 1);
                selection->add(shader, key, ScenePipelineUsage::Input::MaterialMesh);
            }
        };

        const char* safe_component_type(const tc_component* component) {
            const char* type_name = component ? tc_component_type_name(component) : nullptr;
            return type_name ? type_name : "<unknown>";
        }

        bool collect_color_drawable_shader_usages(tc_component* tc, void* user_data) {
            auto* data = static_cast<CollectShaderUsagesData*>(user_data);
            if (!tc || !data || !data->phase_mark || !data->emit) {
                tc::Log::error("[ColorPass] collect_color_drawable_shader_usages: invalid callback data");
                return true;
            }

            if (auto* surfaces = dynamic_cast<StaticSurfaceUsageProvider*>(CxxComponent::from_tc(tc))) {
                surfaces->collect_static_surfaces([&](tc_material_handle handle, bool lightmapped) {
                    const auto material = TcMaterialRead::read(handle);
                    const auto* phase = material ? material.find_phase(data->phase_mark) : nullptr;
                    if (!phase || (lightmapped && !data->lightmapped))
                        return;
                    const TcShader source(phase->shader);
                    if (!source.has_surface_producer() ||
                        !material_pipeline_pass_accepts_shader(data->variants.contract(), source))
                        return;
                    auto& batch = lightmapped ? *data->lightmapped : data->variants;
                    const auto shader = batch.resolve(source, VertexTransformKind::StaticMesh, "ColorPass/ShaderUsage");
                    if (shader.is_valid()) {
                        (*data->emit)(shader);
                        if (data->selection)
                            data->surfaces.push_back({tc->owner, shader, ColorState(phase->state, data->wireframe),
                                                      lightmapped});
                    }
                });
            }
            if (!tc_phase_mask_contains(tc_component_phase_mask(tc), data->phase)) {
                return true;
            }

            tc_render_item_collect_context item_context{};
            item_context.phase = data->phase;
            item_context.layer_mask = UINT64_MAX;
            item_context.render_category_mask = UINT64_MAX;
            item_context.debug_pass_name = "ColorPass/ShaderUsage";
            item_context.pass_contract = &data->variants.contract();

            RenderItemCollection items;
            if (!collect_drawable_render_items(tc, item_context, items)) {
                return true;
            }

            for (const tc_render_item& item : items.items) {
                const tc_material_phase* phase = item.material_phase;
                if (!phase || !color_routes_shader(data->variants.contract(), item.material_shader)) {
                    continue;
                }

                RenderTaskList tasks;
                auto& variants = data->lightmapped && uses_lightmap(item) ? *data->lightmapped : data->variants;
                if (!plan_color_item_shader(item, phase, variants, "ColorPass/ShaderUsage", tasks)) {
                    continue;
                }
                if (data->selection && item.kind == TC_RENDER_ITEM_KIND_MESH) {
                    const auto mesh = read_render_item_mesh(item.payload.mesh);
                    MeshInput input{};
                    input.lightmapped = data->lightmapped && uses_lightmap(item);
                    if (mesh && tgfx::describe_tc_submesh(mesh.get(), item.payload.mesh.submesh_index,
                                                         input.layout, input.topology)) {
                        if (!item.payload.mesh.skinning_matrix_count)
                            data->static_inputs.emplace(tc->owner.id.index, input);
                        for (const auto& task : tasks)
                            data->add_pipeline(task.final_shader_owner(), ColorState(phase->state, data->wireframe),
                                               input);
                    }
                }
                // Runtime packages need every executable shader which the pass can
                // bind. A task's broader usage list may contain both several draw
                // variants (for example, line body and cap) and evaluator-only planner
                // inputs. Exporting the latter as pipeline requirements would
                // incorrectly treat authoring dependencies as GPU entry points.
                for (const RenderTask& task : tasks) {
                    for (uint32_t i = 0; i < task.shader_usage_count; ++i) {
                        const auto& shader = task.owned_shader_usages[i];
                        if (shader.is_executable()) {
                            (*data->emit)(shader);
                        }
                    }
                }
            }

            return true;
        }

    } // anonymous namespace

    void ColorPass::collect_draw_calls(tc_scene_handle scene,
                                       const std::string& phase_mark,
                                       const RenderContext& render_context,
                                       uint64_t layer_mask,
                                       const RenderItemSnapshot& snapshot,
                                       const RenderItemCullingView& culling,
                                       RenderItemCullingCounters& counters) {
        (void)layer_mask;
        // Clear but keep capacity
        cached_draw_calls_.clear();

        if (!tc_scene_handle_valid(scene)) {
            tc::Log::warn("[ColorPass] collect_draw_calls: scene is invalid!");
            return;
        }

        const auto& items = snapshot.items();
        const std::span<const size_t> routed_items = snapshot.phase_item_indices(tc_phase_find(phase_mark.c_str()));
        cached_draw_calls_.reserve(routed_items.size());
        for (size_t item_index : routed_items) {
            const tc_render_item& item = items[item_index];
            const tc_material_phase* phase = item.material_phase;
            if (!phase || !color_routes_shader(render_context.pass_contract, item.material_shader)) {
                continue;
            }
            const bool supported_bounds = !material_shader_preserves_authored_vertex_stage(
                TcShader::snapshot(item.material_shader), render_context.pass_contract);
            if (!culling.visible(item, counters, supported_bounds)) {
                continue;
            }
            tc_component* tc = render_scene_item_component(item);
            if (!tc) {
                tc::Log::error("[ColorPass] collect_draw_calls: collected item %zu has null component", item_index);
                continue;
            }

            Entity ent(tc->owner);
            if (!ent.valid()) {
                tc::Log::error("[ColorPass] collect_draw_calls: drawable component '%s' has invalid owner",
                               safe_component_type(tc));
                continue;
            }

            PhaseDrawCall dc;
            dc.entity = ent;
            dc.component = tc;
            dc.priority = phase->priority;
            dc.geometry_id = item.geometry_id;
            dc.item_index = item_index;
            cached_draw_calls_.push_back(dc);
        }
    }

    void ColorPass::collect_scene_shader_usages(tc_scene_handle scene,
                                                const std::function<void(TcShader)>& emit) const {
        collect_scene_render_usages(scene, emit, nullptr);
    }

    void ColorPass::collect_scene_render_usages(tc_scene_handle scene, const std::function<void(TcShader)>& emit,
                                                ScenePipelineSelection* selection) const {
        if (!emit) {
            return;
        }
        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("[ColorPass] cannot collect shader usages for invalid scene");
            return;
        }
        if (phase_mark.empty()) {
            tc::Log::error(
                "[ColorPass] pass '%s' has empty phase mark; shader usage collection requires an explicit phase",
                get_pass_name().c_str());
            return;
        }

        CollectShaderUsagesData data{MaterialShaderVariantBatch(material_pass_contract()), std::nullopt};
        data.phase_mark = phase_mark.c_str();
        data.phase = tc_phase_find(phase_mark.c_str());
        if (data.phase == TC_PHASE_NONE) {
            tc::Log::error(
                "[ColorPass] pass '%s' requests unregistered phase '%s'", get_pass_name().c_str(), phase_mark.c_str());
            return;
        }
        const auto* sky = tc_scene_get_sky_visibility(scene);
        if (sky && sky->lightmap && data.variants.contract().surface_consumer)
            data.lightmapped.emplace(lightmapped_surface_contract(data.variants.contract()));
        data.emit = &emit;
        data.selection = selection;
        data.wireframe = wireframe;

        tc_scene_foreach_drawable(scene, collect_color_drawable_shader_usages, &data, TC_SCENE_FILTER_NONE, 0);
        // A provider can precede its receiver. Match only static meshes on
        // that entity, never the Cartesian product of scene layouts and shaders.
        for (const auto& surface : data.surfaces) {
            auto [it, end] = data.static_inputs.equal_range(surface.owner.id.index);
            for (; it != end; ++it)
                if (it->second.lightmapped == surface.lightmapped)
                    data.add_pipeline(surface.shader, surface.state, it->second);
        }
    }

    void ColorPass::compute_sort_keys(const Vec3& camera_position) {
        const size_t n = cached_draw_calls_.size();
        sort_keys_.resize(n);

        const bool far_to_near = sort_mode == "far_to_near";

        for (size_t i = 0; i < n; ++i) {
            const PhaseDrawCall& dc = cached_draw_calls_[i];
            Vec3 pos = get_global_position(dc.entity);
            double dx = pos.x - camera_position.x;
            double dy = pos.y - camera_position.y;
            double dz = pos.z - camera_position.z;
            float dist2 = static_cast<float>(dx * dx + dy * dy + dz * dz);
            const uint32_t distance_bits = float_to_sortable_uint(dist2);
            const uint64_t priority = static_cast<uint32_t>(dc.priority);

            if (far_to_near) {
                // Sort all shaders back-to-front within each signed phase priority.
                const uint64_t priority_bits = priority ^ 0x80000000u;
                sort_keys_[i] = (priority_bits << 32) | ~distance_bits;
                continue;
            }

            // Group by final shader within each priority to reduce state changes.
            const uint64_t priority_bits = (priority + 0x8000u) & 0xFFFFu;
            const uint64_t shader_bits = dc.final_shader.is_valid() ? dc.final_shader.handle.index & 0xFFFFu : 0;
            sort_keys_[i] = (priority_bits << 48) | (shader_bits << 32) | distance_bits;
        }
    }

    void ColorPass::sort_draw_calls() {
        const size_t n = cached_draw_calls_.size();
        if (n <= 1)
            return;

        // Resize index array (reuses capacity)
        sort_indices_.resize(n);
        std::iota(sort_indices_.begin(), sort_indices_.end(), size_t(0));

        // Sort indices by sort_keys
        std::sort(sort_indices_.begin(), sort_indices_.end(), [this](size_t a, size_t b) {
            if (sort_keys_[a] != sort_keys_[b]) return sort_keys_[a] < sort_keys_[b];
            return cached_draw_calls_[a].item_index < cached_draw_calls_[b].item_index;
        });

        // Reorder using temp buffer (reuses capacity)
        sorted_draw_calls_.clear();
        sorted_draw_calls_.reserve(n);
        for (size_t i : sort_indices_) {
            sorted_draw_calls_.push_back(std::move(cached_draw_calls_[i]));
        }
        std::swap(cached_draw_calls_, sorted_draw_calls_);
    }

    // ----------------------------------------------------------------------------
    // ColorPass draw loop — tgfx2 native.
    // ----------------------------------------------------------------------------
    //
    // Uses ctx2 end-to-end for pass boundary, shader binding, resource set
    // (material UBO + textures), mesh draws, and state. Engine uniforms from
    // legacy-looking shader source are rewritten by shader_parser into PerFrame
    // UBOs, push constants, and explicit sampler bindings before tgfx2 sees them.
    //
    // Non-mesh drawables participate through typed RenderItems and registered
    // encoders. This pass owns material state, lighting UBO, shadow samplers,
    // and phase ordering.
    //
    // Intentionally skipped for now:
    //   - shader variants where material pipeline preparation fails
    //   - maybe_blit_to_debugger for the selected debug symbol
    // These each get a log line when they are skipped.

    void ColorPass::execute_with_data(ExecuteContext& ctx, const ColorPassExecuteData& data) {
        execute_with_data_impl(ctx, data, false);
    }

    void ColorPass::execute_with_data_impl(ExecuteContext& ctx,
                                           const ColorPassExecuteData& data,
                                           bool raster_scope_already_open) {
        auto* ctx2 = ctx.ctx2;
        if (!ctx2) {
            tc::Log::error("[ColorPass/tgfx2] ctx2 is null");
            return;
        }

        auto& device = ctx2->device();

        const CloudShadowResource* clouds = nullptr;
        if (!cloud_shadow_res.empty()) {
            clouds = CloudShadowResource::require(ctx, cloud_shadow_res);
            if (!clouds)
                return;
        }
        const HomogeneousFogResource* fog = nullptr;
        if (!fog_res.empty()) {
            if (phase_mark != "transparent" || final_color_only || multiview_mode_) {
                tc::Log::error("[ColorPass] fog_res requires a single-view transparent surface pass");
                return;
            }
            fog = ctx.get_frame_graph_resource_as<HomogeneousFogResource>(fog_res);
            if (!fog || !fog->valid) {
                tc::Log::error("[ColorPass] missing or invalid homogeneous fog parameters '%s'", fog_res.c_str());
                return;
            }
        }

        const atmosphere_detail::SurfaceAtmosphereResource* atmosphere = nullptr;
        if (!atmosphere_res.empty()) {
            if (phase_mark != "transparent" || final_color_only || multiview_mode_ || fog || !clouds ||
                device.backend_type() != tgfx::BackendType::Vulkan || !device.capabilities().supports_sample_shading) {
                tc::Log::error("[ColorPass] atmosphere_res requires the Vulkan transparent surface pass with "
                               "sample shading, a cloud map and no homogeneous fog");
                return;
            }
            atmosphere = ctx.get_frame_graph_resource_as<atmosphere_detail::SurfaceAtmosphereResource>(atmosphere_res);
            if (!atmosphere || atmosphere->clouds != clouds) {
                tc::Log::error("[ColorPass] missing atmosphere '%s' or inconsistent cloud map", atmosphere_res.c_str());
                return;
            }
        }

        // Resolve output textures from ctx.tex2_* — persistent FBOPool
        // wrappers, no per-frame wrap/destroy churn.
        auto color_it = ctx.tex2_writes.find(output_res);
        if (color_it == ctx.tex2_writes.end() || !color_it->second) {
            tc::Log::warn("[ColorPass/tgfx2] tgfx2 color texture for '%s' not available", output_res.c_str());
            return;
        }
        tgfx::TextureHandle color_tex2 = color_it->second;

        auto depth_it = ctx.tex2_depth_writes.find(output_res);
        tgfx::TextureHandle depth_tex2 =
            (depth_it != ctx.tex2_depth_writes.end()) ? depth_it->second : tgfx::TextureHandle{};

        const RenderItemSnapshot* scene_items = require_render_item_snapshot(ctx, "ColorPass");
        if (!scene_items) {
            return;
        }

        EnginePerFrameStd140 pf =
            make_engine_per_frame_uniforms(data.view,
                                           data.projection,
                                           data.camera_position,
                                           static_cast<float>(data.rect.width),
                                           static_cast<float>(data.rect.height),
                                           ctx.view.primary ? static_cast<float>(ctx.view.primary->near_clip) : 0.1f,
                                           ctx.view.primary ? static_cast<float>(ctx.view.primary->far_clip) : 100.0f);
        StereoPerFrameStd140 stereo_pf{};
        if (multiview_mode_) {
            if (!ctx.view.stereo) {
                tc::Log::error("[MultiviewColorPass] StereoRenderViews are missing");
                return;
            }
            stereo_pf = make_stereo_per_frame_uniforms(
                *ctx.view.stereo, static_cast<float>(data.rect.width), static_cast<float>(data.rect.height));
        }

        const size_t active_shadow_budget = std::min<size_t>(MAX_SHADOW_TEXTURES, device.capabilities().max_shadow_maps);
        const auto bindings = pack_shadow_block(data.shadow_maps, data.lights, data.view, active_shadow_budget);
        const auto& sb = bindings.block;

        auto begin_output_pass = [&](bool clear_depth_now) -> bool {
            if (!multiview_mode_) {
                ctx2->begin_pass(color_tex2, depth_tex2, nullptr, 1.0f, clear_depth_now);
                return true;
            }
            tgfx::MultiviewRenderPassDesc pass;
            tgfx::ColorAttachmentDesc color;
            color.texture = color_tex2;
            color.load = tgfx::LoadOp::Load;
            pass.colors.push_back(color);
            if (depth_tex2) {
                pass.has_depth = true;
                pass.depth.texture = depth_tex2;
                pass.depth.load = clear_depth_now ? tgfx::LoadOp::Clear : tgfx::LoadOp::Load;
            }
            pass.view_count = 2;
            return ctx2->begin_multiview_pass(pass);
        };
        if (!raster_scope_already_open) {
            if (!begin_output_pass(clear_depth)) {
                return;
            }
        }
        ctx2->set_viewport(0, 0, data.rect.width, data.rect.height);
        ctx2->set_depth_bias(false);

        // Collect + sort draw calls. Gathering logic is backend-agnostic.
        RenderContext collect_context;
        collect_context.view = data.view;
        collect_context.projection = data.projection;
        collect_context.phase = tc_phase_find(phase_mark.c_str());
        collect_context.pass_contract = material_pass_contract();
        collect_context.layer_mask = data.layer_mask;
        collect_context.render_category_mask = data.render_category_mask;
        collect_context.camera_position = data.camera_position;
        collect_context.viewport_width = data.rect.width;
        collect_context.viewport_height = data.rect.height;

        const RenderItemCullingView culling = multiview_mode_
            ? RenderItemCullingView(*ctx.view.stereo)
            : RenderItemCullingView(data.view, data.projection);
        RenderItemCullingCounters culling_counters{};
        collect_draw_calls(data.scene, phase_mark, collect_context, data.layer_mask, *scene_items,
                           culling, culling_counters);

        const std::string debug_pass_name = get_pass_name();
        const char* debug_pass_name_c = debug_pass_name.c_str();
        const auto& task_shader_contract = collect_context.pass_contract;
        MaterialShaderVariantBatch shader_variants(task_shader_contract);
        RenderItemTaskPlanningContract task_planning_contract =
            color_task_planning_contract(tc_phase_find(phase_mark.c_str()), shader_variants.contract(), debug_pass_name_c);
        task_planning_contract.shader_variants = &shader_variants;
        RenderTaskList render_tasks;
        render_tasks.reserve(cached_draw_calls_.size());
        std::vector<RenderTask*> tasks_by_item_index(scene_items->item_count(), nullptr);

        // Retain only accepted draw calls in the pass scratch buffer. Each
        // accepted call points back to one owned task by its stable collected item
        // index, so sorting draw calls never moves task RAII state.
        sorted_draw_calls_.clear();
        sorted_draw_calls_.reserve(cached_draw_calls_.size());
        size_t source_draw_index = 0;
        const auto* bake = render_scene_baked_lighting(data.scene, scene_items);
        const auto* sky = tc_baked_lighting_field(bake);
        std::optional<MaterialShaderVariantBatch> lightmapped_variants;
        auto lightmapped_planning = task_planning_contract;
        const bool has_lightmap = sky && sky->lightmap && task_shader_contract.surface_consumer;
        if (!has_lightmap)
            lightmap_.destroy();
        bool forward_surface = false;
        for (PhaseDrawCall& dc : cached_draw_calls_) {
            const tc_render_item* item = scene_items->item(dc.item_index);
            if (!item) {
                tc::Log::error("[ColorPass/tgfx2] skip planning: pass='%s' phase='%s' has invalid item index %zu",
                               debug_pass_name_c, phase_mark.c_str(), dc.item_index);
                ++source_draw_index;
                continue;
            }
            const tc_material_phase* phase = item->material_phase;
            if (!phase) {
                ++source_draw_index;
                continue;
            }

            RenderItemTaskPlanningRequest planning_request{};
            planning_request.item = item;
            planning_request.item_index = dc.item_index;
            planning_request.source_draw_index = source_draw_index;
            planning_request.material_phase = phase;
            planning_request.candidate_shader = phase->shader;
            planning_request.candidate_shader_version = item->material_shader;
            const bool lightmapped = has_lightmap && uses_lightmap(*item);
            if (lightmapped && !lightmapped_variants) {
                lightmapped_variants.emplace(lightmapped_surface_contract(task_shader_contract));
                lightmapped_planning.shader_contract = &lightmapped_variants->contract();
                lightmapped_planning.shader_variants = &*lightmapped_variants;
            }
            planning_request.contract = lightmapped ? &lightmapped_planning : &task_planning_contract;
            RenderItemTaskPlanningResult planning_result = plan_render_item_task(planning_request, render_tasks);
            ++source_draw_index;
            if (!planning_result.accepted()) {
                continue;
            }
            if (sky && !lightmapped && !forward_surface) {
                forward_surface = tc_shader_has_surface_producer(item->material_shader);
            }

            ColorTaskExtension& extension = render_tasks.emplace_extension<ColorTaskExtension>();
            extension.lightmapped = lightmapped;
            RenderTask& task = render_tasks.at(planning_result.task_index);
            task.extension = &extension;
            const char* entity_name = dc.entity.name();
            task.debug_name = entity_name ? entity_name : "";
            if (item->flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) {
                std::memcpy(extension.draw_data.u_model, item->model_matrix, sizeof(extension.draw_data.u_model));
            } else {
                Mat44f identity = Mat44f::identity();
                std::memcpy(extension.draw_data.u_model, identity.data, sizeof(extension.draw_data.u_model));
            }

            std::memcpy(task.draw_context.model.data, extension.draw_data.u_model, sizeof(extension.draw_data.u_model));
            task.draw_context.view = data.view;
            task.draw_context.projection = data.projection;
            task.draw_context.phase = tc_phase_find(phase_mark.c_str());
            task.draw_context.pass_contract = *planning_request.contract->shader_contract;
            task.draw_context.current_tc_shader = task.final_shader_owner();
            task.draw_context.layer_mask = data.layer_mask;
            task.draw_context.render_category_mask = data.render_category_mask;
            task.draw_context.camera_position = data.camera_position;
            task.draw_context.viewport_width = data.rect.width;
            task.draw_context.viewport_height = data.rect.height;

            dc.final_shader = task.final_shader_owner();
            tasks_by_item_index[dc.item_index] = &task;
            sorted_draw_calls_.push_back(std::move(dc));
        }
        std::swap(cached_draw_calls_, sorted_draw_calls_);

        if (sort_mode != "none" && !cached_draw_calls_.empty()) {
            compute_sort_keys(data.camera_position);
            sort_draw_calls();
        } else if (!cached_draw_calls_.empty()) {
            std::sort(cached_draw_calls_.begin(),
                      cached_draw_calls_.end(),
                      [](const PhaseDrawCall& a, const PhaseDrawCall& b) {
                          if (a.priority != b.priority) return a.priority < b.priority;
                          return a.item_index < b.item_index;
                      });
        }

        std::vector<RenderTask*> sorted_render_tasks;
        sorted_render_tasks.reserve(cached_draw_calls_.size());
        for (const PhaseDrawCall& dc : cached_draw_calls_) {
            RenderTask* task = tasks_by_item_index[dc.item_index];
            if (!task) {
                tc::Log::error("[ColorPass/tgfx2] accepted draw has no planned task: pass='%s' item=%zu",
                               debug_pass_name_c,
                               dc.item_index);
                continue;
            }
            sorted_render_tasks.push_back(task);
        }

        // Allocate lighting UBO directly on the tgfx2 device and upload this
        // frame's data for the color batch. Whether a shader consumes it is now
        // decided by reflected resources during binding, not by legacy feature
        // flags that material-pipeline variants may not own at collection time.
        tgfx::BufferHandle lighting_ubo_tgfx2{};
        const bool environment_lighting_ready = data.environment_lighting && data.environment_lighting->ready();
        if (!cached_draw_calls_.empty()) {
            if (!sky_visibility_.prepare(device, sky, forward_surface, bake) ||
                (lightmapped_variants && !lightmap_.prepare(device, sky, bake))) {
                if (!raster_scope_already_open) {
                    ctx2->end_pass();
                }
                return;
            }
            lighting_ubo_.create(device);
            lighting_ubo_.update_from_lights(data.lights,
                                             data.ambient_color,
                                             data.ambient_intensity,
                                             data.camera_position,
                                             data.shadow_settings,
                                             environment_lighting_ready,
                                             sky_visibility_.params(), data.view_lighting,
                                             shadowed_light_mask(sb, data.lights));
            lighting_ubo_.upload();
            lighting_ubo_tgfx2 = lighting_ubo_.buffer;
        }

        entity_names.clear();
        entity_names.reserve(cached_draw_calls_.size());
        const std::string* requested_debug_symbol = ctx.requested_internal_symbol();
        const std::string debug_symbol = requested_debug_symbol ? *requested_debug_symbol : std::string{};
        if (debug_symbol.empty()) {
            selected_symbol_timing = {};
        }
        auto capture_debug_symbol = [&](const char* entity_name) {
            if (!ctx.should_capture_internal(entity_name)) {
                return;
            }

            if (raster_scope_already_open) {
                tc::Log::error("[ColorPass] internal capture requires standalone raster execution");
                return;
            }

            ctx2->end_pass();
            ctx.capture_internal(entity_name, color_tex2, data.rect.width, data.rect.height);
            selected_symbol_timing = {};
            selected_symbol_timing.name = debug_symbol;

            if (!begin_output_pass(false)) {
                tc::Log::error("[ColorPass] failed to resume render pass after capture");
                return;
            }
            ctx2->set_viewport(0, 0, data.rect.width, data.rect.height);
            ctx2->set_depth_bias(false);
        };

        MaterialPipelineResourceView material_resources{};
        material_resources.per_frame =
            multiview_mode_ ? static_cast<const void*>(&stereo_pf) : static_cast<const void*>(&pf);
        material_resources.per_frame_size =
            multiview_mode_ ? static_cast<uint32_t>(sizeof(stereo_pf)) : static_cast<uint32_t>(sizeof(pf));
        material_resources.shadow_block = &sb;
        material_resources.shadow_block_size = static_cast<uint32_t>(sizeof(sb));
        material_resources.lighting_ubo = lighting_ubo_tgfx2;
        material_resources.shadow_maps = bindings.textures.data();
        material_resources.shadow_map_count = static_cast<uint32_t>(bindings.count);
        material_resources.material_texture_sources = ctx.material_texture_sources;

        std::vector<RenderItemNamedTextureBinding> extra_texture_bindings;
        extra_texture_bindings.reserve(extra_textures.size() + 5u + (clouds ? 1u : 0u) + (atmosphere ? 1u : 0u));
        if (clouds)
            extra_texture_bindings.push_back({"cloud_shadow", clouds->texture, clouds->sampler, true});
        if (atmosphere)
            extra_texture_bindings.push_back({"coverage_tile", clouds->tile->texture, clouds->tile->sampler, true});
        if (sky_visibility_.texture()) {
            extra_texture_bindings.push_back(RenderItemNamedTextureBinding{
                "sky_visibility", sky_visibility_.texture(), sky_visibility_.sampler(), true});
        }
        if (environment_lighting_ready) {
            extra_texture_bindings.push_back(
                RenderItemNamedTextureBinding{"ibl_diffuse_irradiance",
                                              data.environment_lighting->diffuse_irradiance,
                                              data.environment_lighting->sampler,
                                              true});
            extra_texture_bindings.push_back(
                RenderItemNamedTextureBinding{"ibl_prefiltered_specular",
                                              data.environment_lighting->prefiltered_specular,
                                              data.environment_lighting->sampler,
                                              true});
            extra_texture_bindings.push_back(RenderItemNamedTextureBinding{
                "ibl_brdf_lut", data.environment_lighting->brdf_lut, data.environment_lighting->sampler, true});
        }
        for (const auto& [uniform_name, resource_name] : extra_textures) {
            auto it = ctx.tex2_reads.find(resource_name);
            if (it == ctx.tex2_reads.end() || !it->second) {
                tc::Log::warn("[ColorPass:%s] tgfx2 texture not found for resource: %s",
                              get_pass_name().c_str(),
                              resource_name.c_str());
                continue;
            }
            extra_texture_bindings.push_back(
                RenderItemNamedTextureBinding{uniform_name.c_str(), it->second, tgfx::SamplerHandle{}, true});
        }

        for (const RenderTask* task : sorted_render_tasks) {
            entity_names.push_back(task->debug_name);
        }

        if (!render_tasks.empty()) {
            material_resources.shadow_sampler = device.ensure_sampler(shadow_comparison_sampler_desc());
        }

        for (RenderTask& task : render_tasks) {
            auto& extension = *static_cast<ColorTaskExtension*>(task.extension);
            std::array<RenderItemNamedUniformBinding, 4> uniforms{{
                {"draw_data",
                 &extension.draw_data,
                 static_cast<uint32_t>(sizeof(extension.draw_data)),
                 "draw_data",
                 nullptr},
                {"lightmap_params", &lightmap_.params(), sizeof(LightmapParams), "lightmap_params", nullptr},
            }};
            size_t count = extension.lightmapped ? 2 : 1;
            if (clouds)
                uniforms[count++] = {"cloud_projection", &clouds->projection, sizeof(CloudProjection),
                                     "cloud_projection", nullptr};
            if (fog)
                uniforms[count++] = {"surface_fog", &fog->params, sizeof(SurfaceFog), "surface_fog", nullptr};
            if (atmosphere)
                uniforms[count++] = {"surface_atmosphere", &atmosphere->params, sizeof(atmosphere->params),
                                     "surface_atmosphere", nullptr};
            if (extension.lightmapped)
                extra_texture_bindings.push_back({"lightmap", lightmap_.texture(), lightmap_.sampler(), true});
            task.set_resources(&material_resources, std::span(uniforms).first(count), extra_texture_bindings);
            if (extension.lightmapped)
                extra_texture_bindings.pop_back();
        }

        for (size_t sorted_task_index = 0; sorted_task_index < sorted_render_tasks.size(); ++sorted_task_index) {
            const RenderTask* task_ptr = sorted_render_tasks[sorted_task_index];
            const RenderTask& task = *task_ptr;
            // Every material draw owns its descriptor set. Material textures are
            // optional at runtime; if one is missing, the Vulkan backend fills
            // that slot with its default texture. Without this reset, a missing
            // slot kept the previous draw/pass texture bound and produced
            // striped materials after resize/post-processing passes.
            ctx2->clear_resource_bindings();

            // Render state from the material phase.
            ColorState(task.material_phase->state, wireframe).apply(*ctx2);

            RenderItemDrawSubmitRequest encode_request{};
            const auto final_shader = task.final_shader_read();
            encode_request.shader = final_shader.get();
            encode_request.shader_handle = task.final_shader;
            encode_request.device = &device;
            encode_request.mesh_vertex_input = MaterialMeshVertexInput::FullMaterial;
            encode_request.draw_context = &task.draw_context;
            encode_request.material_phase = task.material_phase;
            encode_request.phase = tc_phase_find(phase_mark.c_str());
            encode_request.debug_pass_name = debug_pass_name_c;
            encode_request.debug_entity_name = task.debug_name.c_str();
            encode_request.resources = &task.resources;
            if (!submit_render_item_draw(*ctx2, *task.item, encode_request)) {
                continue;
            }
            if (task.item->kind == TC_RENDER_ITEM_KIND_MESH) ++culling_counters.mesh_draws;
            capture_debug_symbol(task.debug_name.c_str());
            if (attachment_barrier_between_draws && sorted_task_index + 1 < sorted_render_tasks.size()) {
                ctx2->framebuffer_local_barrier();
            }
        }

        publish_render_item_culling_counters(ctx.render_target_name.c_str(), get_pass_name().c_str(),
                                            -1, culling_counters);
        if (!raster_scope_already_open) {
            ctx2->end_pass();
        }
    }

    void ColorPass::execute(ExecuteContext& ctx) {
        execute_impl(ctx, false);
    }

    void ColorPass::destroy() {
        lightmap_.destroy();
        sky_visibility_.destroy();
        lighting_ubo_.destroy();
    }

    bool ColorPass::get_raster_contract(ExecuteContext& ctx, tc_raster_pass_contract& out_contract) const {
        out_contract = {};
        out_contract.struct_size = sizeof(out_contract);
        out_contract.target_resource = output_res.c_str();
        out_contract.view_count = raster_scope_plan().views;
        out_contract.color_load = TC_RASTER_LOAD;
        out_contract.depth_load = clear_depth ? TC_RASTER_CLEAR : TC_RASTER_LOAD;
        const auto color = ctx.tex2_writes.find(output_res);
        out_contract.has_color = color != ctx.tex2_writes.end() && static_cast<bool>(color->second);
        const auto depth = ctx.tex2_depth_writes.find(output_res);
        out_contract.has_depth = depth != ctx.tex2_depth_writes.end() && static_cast<bool>(depth->second);
        out_contract.attachment_barrier_after = attachment_barrier_between_draws;
        out_contract.fusion_eligible = ctx.debug_internal_capture_requests.empty();
        return !output_res.empty() && out_contract.has_color;
    }

    bool ColorPass::record_raster(ExecuteContext& ctx) {
        if (!ctx.debug_internal_capture_requests.empty()) {
            tc::Log::error("[ColorPass] record_raster called while an internal capture requires standalone execution");
            return false;
        }
        if (!ctx.ctx2) {
            tc::Log::error("[ColorPass] record_raster called without a render context");
            return false;
        }
        const auto color = ctx.tex2_writes.find(output_res);
        if (color == ctx.tex2_writes.end() || !color->second) {
            tc::Log::error("[ColorPass] record_raster has no color output '%s'", output_res.c_str());
            return false;
        }
        execute_impl(ctx, true);
        return true;
    }

    void ColorPass::execute_impl(ExecuteContext& ctx, bool raster_scope_already_open) {
        bool profile = tc_profiler_enabled();
        if (profile)
            tc_profiler_begin_section(("ColorPass:" + get_pass_name()).c_str());

        const SceneRenderServices* services = require_scene_render_services(ctx, "ColorPass");
        if (!services) {
            if (profile)
                tc_profiler_end_section();
            return;
        }

        // Use the scene-neutral primary view, or find a scene camera by name.
        const RenderCamera* camera = ctx.view.primary_view();
        RenderCamera stereo_sort_camera;
        if (multiview_mode_) {
            if (!ctx.view.stereo) {
                tc::Log::error("[MultiviewColorPass] StereoRenderViews are missing");
                if (profile)
                    tc_profiler_end_section();
                return;
            }
            if (!camera_name.empty()) {
                tc::Log::error(
                    "[MultiviewColorPass] camera_name override is incompatible with frame-local StereoRenderViews");
                if (profile)
                    tc_profiler_end_section();
                return;
            }
            stereo_sort_camera = ctx.view.stereo->left;
            stereo_sort_camera.position = (ctx.view.stereo->left.position + ctx.view.stereo->right.position) * 0.5;
            camera = &stereo_sort_camera;
        }
        tc_scene_handle scene = services->scene.handle();
        RenderCameraSnapshot named_camera_snapshot;
        uint64_t camera_layer_mask = services->layer_mask;
        uint64_t camera_render_category_mask = services->render_category_mask;
        if (!camera_name.empty()) {
            if (!resolve_named_render_camera_for_pass(
                    scene, camera_name.c_str(), 0.0, "ColorPass", named_camera_snapshot)) {
                if (profile)
                    tc_profiler_end_section();
                return;
            }
            camera = &named_camera_snapshot.camera;
            camera_layer_mask = named_camera_snapshot.layer_mask;
            camera_render_category_mask = named_camera_snapshot.render_category_mask;
        }

        if (!camera) {
            if (profile)
                tc_profiler_end_section();
            return;
        }

        // extra_textures are resolved inside execute_with_data after a ctx2
        // shader is bound so the active pass owns the texture bindings.

        // Get output size from the tgfx2 color texture and update rect.
        Rect2i rect = ctx.render_rect;
        if (ctx.ctx2) {
            auto it = ctx.tex2_writes.find(output_res);
            if (it != ctx.tex2_writes.end() && it->second) {
                auto desc = ctx.ctx2->device().texture_desc(it->second);
                int w = static_cast<int>(desc.width);
                int h = static_cast<int>(desc.height);
                if (w > 0 && h > 0) {
                    rect = Rect2i{0, 0, w, h};
                    if (!camera_name.empty()) {
                        if (!resolve_named_render_camera_for_pass(scene,
                                                                  camera_name.c_str(),
                                                                  static_cast<double>(w) / std::max(1, h),
                                                                  "ColorPass",
                                                                  named_camera_snapshot)) {
                            if (profile)
                                tc_profiler_end_section();
                            return;
                        }
                        camera = &named_camera_snapshot.camera;
                        camera_layer_mask = named_camera_snapshot.layer_mask;
                        camera_render_category_mask = named_camera_snapshot.render_category_mask;
                    }
                }
            }
        }

        // Get camera matrices
        Mat44 view64 = camera->get_view_matrix();
        Mat44 proj64 = camera->get_projection_matrix();
        Mat44f view = view64.to_float();
        Mat44f projection = proj64.to_float();

        // Get camera position
        Vec3 camera_position = camera->get_position();

        // Get scene lighting properties
        Vec3 ambient_color{1.0, 1.0, 1.0};
        float ambient_intensity = 0.1f;
        ShadowSettings shadow_settings;

        if (tc_scene_handle_valid(scene)) {
            tc_scene_render_state* render_state = tc_scene_render_state_get(scene);
            tc_scene_lighting* lighting = render_state ? &render_state->lighting : nullptr;
            if (lighting) {
                ambient_color = Vec3{lighting->ambient_color.r, lighting->ambient_color.g, lighting->ambient_color.b};
                ambient_intensity = lighting->ambient_intensity;
                shadow_settings.method = lighting->shadow_method;
                shadow_settings.softness = lighting->shadow_softness;
                shadow_settings.bias = lighting->shadow_bias;
            }
        }

        std::vector<ShadowMapArrayEntry> shadow_maps;
        if (!shadow_res.empty()) {
            ShadowMapArrayResource* shadow_array = ctx.get_frame_graph_resource_as<ShadowMapArrayResource>(shadow_res);
            if (shadow_array) {
                shadow_maps = shadow_array->entries;
            }
        }

        const EnvironmentLightingResource* environment_lighting = nullptr;
        if (!environment_res.empty()) {
            FrameGraphResource* environment_resource = ctx.get_frame_graph_resource(environment_res);
            environment_lighting = dynamic_cast<EnvironmentLightingResource*>(environment_resource);
            if (environment_resource && !environment_lighting) {
                tc::Log::error("[ColorPass:%s] resource '%s' is not an environment_lighting resource",
                               get_pass_name().c_str(),
                               environment_res.c_str());
            }
        }

        if (!ctx.ctx2) {
            tc::Log::error("[ColorPass] ctx.ctx2 is null — ColorPass is tgfx2-only");
            return;
        }

        ColorPassExecuteData data;
        data.rect = rect;
        data.scene = scene;
        data.view = view;
        data.projection = projection;
        data.camera_position = camera_position;
        data.lights = services->lights;
        data.view_lighting = services->view_lighting;
        data.ambient_color = ambient_color;
        data.ambient_intensity = ambient_intensity;
        data.shadow_maps = shadow_maps;
        data.environment_lighting = environment_lighting;
        data.shadow_settings = shadow_settings;
        data.layer_mask = camera_layer_mask;
        data.render_category_mask = camera_render_category_mask;
        execute_with_data_impl(ctx, data, raster_scope_already_open);

        if (profile)
            tc_profiler_end_section();
    }

    // Register ColorPass in tc_pass_registry for C#/standalone C++ usage
    void ColorPass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<ColorPass>("ColorPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_input_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_shadow_res(inspect);
        _register_inspect_cloud_shadow_res(inspect);
        _register_inspect_fog_res(inspect);
        _register_inspect_atmosphere_res(inspect);
        _register_inspect_environment_res(inspect);
        _register_inspect_phase_mark(inspect);
        _register_inspect_sort_mode(inspect);
        _register_inspect_clear_depth(inspect);
        _register_inspect_attachment_barrier_between_draws(inspect);
        _register_inspect_final_color_only(inspect);
        _register_inspect_camera_name(inspect);
        _register_inspect_metadata_graph(inspect);
        register_serialize_ColorPass_extra_textures(inspect);
        (void)descriptor.commit();
    }

    MultiviewColorPass::MultiviewColorPass(const ColorPassConfig& config)
        : ColorPass(config) {
        multiview_mode_ = true;
        shadow_res.clear();
        if (get_pass_name() == "Color") {
            pass_name_set("MultiviewColor");
        }
        link_to_type_registry("MultiviewColorPass");
    }

    void MultiviewColorPass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<MultiviewColorPass>(
            "MultiviewColorPass", "termin-render-passes", "ColorPass");
        auto& inspect = descriptor.inspect();
        MultiviewColorPass::_register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

} // namespace termin
