#include <components/mesh_component.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/render_item_culling.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/shadow_pass.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    using namespace termin;
    constexpr int resolution = 128;

    void require(bool condition, const char* message) {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    struct ArtifactConfiguration {
        std::filesystem::path root = std::filesystem::temp_directory_path() /
            ("termin-shadow-culling-pixels-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ArtifactConfiguration() {
            termin::tgfx2_set_shader_artifact_root(root.string().c_str());
            termin::tgfx2_set_shader_cache_root((root / ".cache").string().c_str());
#ifdef TERMIN_SHADOW_CULLING_PIXEL_SMOKE_SHADERC
            termin::tgfx2_set_shader_compiler_path(TERMIN_SHADOW_CULLING_PIXEL_SMOKE_SHADERC);
#endif
            termin::tgfx2_set_shader_dev_compile_enabled(true);
        }
        ~ArtifactConfiguration() {
            termin::tgfx2_set_shader_dev_compile_enabled(false);
            termin::tgfx2_set_shader_compiler_path("");
            termin::tgfx2_set_shader_artifact_root("");
            termin::tgfx2_set_shader_cache_root("");
            std::filesystem::remove_all(root);
        }
    };

    TcMesh make_double_sided_quad() {
        const float positions[] = {-2, 0, -2, 2, 0, -2, 2, 0, 2, -2, 0, 2};
        // ShadowPass draws back faces. Include both windings so this fixture
        // exercises depth independently of an open plane's facing direction.
        const uint32_t indices[] = {0, 1, 2, 0, 2, 3, 2, 1, 0, 3, 2, 0};
        const tc_vertex_layout layout = tc_vertex_layout_pos();
        TcMeshCreateInfo info;
        info.data = TcMeshInterleavedDataView{positions, 4, indices, 12, &layout};
        info.name = "ShadowCullingQuad";
        info.uuid_hint = "shadow-culling-quad";
        return TcMesh::from_interleaved(info);
    }

    Entity add_quad(TcSceneRef& scene, const char* name, const TcMesh& mesh, const TcMaterial& material,
                    const Vec3& position, double scale) {
        Entity entity = scene.create_entity(name);
        require(entity.valid(), "Failed to create quad entity");
        entity.transform().set_local_position(position);
        entity.transform().set_local_scale({scale, 1, scale});
        auto* component = new MeshComponent();
        component->set_mesh(mesh);
        entity.add_component(component);
        auto* renderer = new MeshRenderer();
        renderer->set_material(material);
        entity.add_component(renderer);
        return entity;
    }

    struct RenderedCascade {
        Mat44f matrix;
        std::vector<float> depth;
    };

    std::vector<RenderedCascade> render(ShadowPass& pass, ExecuteContext& context,
                                       const ShadowPassExecuteRequest& request, bool culling) {
        set_render_item_culling_enabled(culling);
        clear_render_item_culling_diagnostics();
        context.ctx2->begin_frame();
        const auto results = pass.execute_shadow_pass_tgfx2(context, request);
        context.ctx2->end_frame();
        context.ctx2->device().wait_idle();
        require(results.size() == request.lights[0].shadows.cascade_count, "Missing shadow cascade");
        const bool distant_planned = std::find(pass.entity_names.begin(), pass.entity_names.end(), "DistantCaster") !=
                                     pass.entity_names.end();
        const bool upstream_planned = std::find(pass.entity_names.begin(), pass.entity_names.end(), "UpstreamCaster") !=
                                      pass.entity_names.end();
        require(upstream_planned, "Upstream caster was removed by primary-camera visibility");
        require(distant_planned != culling, "Shadow preparation did not skip the wholly distant caster");
        const auto counters = get_render_item_culling_diagnostics();
        require(counters.size() == results.size(), "Missing per-cascade culling counters");
        for (const auto& counter : counters) {
            require(counter.counters.candidates == 3, "Unexpected shadow candidate count");
            if (culling) {
                require(counter.counters.tested == 3 && counter.counters.culled == 1,
                        "Each cascade must reject only the distant caster");
                require(counter.counters.mesh_draws == 2, "Culling must reduce submitted shadow mesh draws to two");
            } else {
                require(counter.counters.tested == 0 && counter.counters.culled == 0,
                        "Diagnostic disable must bypass culling");
                require(counter.counters.mesh_draws == 3, "Unculled cascades must submit all three mesh draws");
            }
        }
        std::vector<RenderedCascade> rendered;
        for (const auto& result : results) {
            RenderedCascade cascade{result.light_space_matrix, std::vector<float>(resolution * resolution)};
            require(context.ctx2->device().read_texture_depth_float(result.depth_tex2, cascade.depth.data()),
                    "Failed to read shadow depth");
            rendered.push_back(std::move(cascade));
        }
        return rendered;
    }

    void run_smoke() {
        ArtifactConfiguration artifacts;
        std::unique_ptr<tgfx::IRenderDevice> device;
        try {
            device = tgfx::create_device(tgfx::BackendType::Vulkan);
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string("Failed to create Vulkan device: ") + error.what());
        }
        tgfx::PipelineCache cache(*device);
        tgfx::RenderContext2 render_context(*device, cache);
        TcMesh mesh = make_double_sided_quad();
        require(mesh.is_valid(), "Failed to create shadow quad");
        TcMaterial material = TcMaterial::create("ShadowCullingMaterial", "shadow-culling-material");
        require(material.is_valid(), "Failed to create shadow material");
        // ShadowPass supplies its own static vertex transform and engine depth
        // shader. The material only declares participation in the shadow phase.
        auto draft = material.edit();
        require(draft.add_phase(tc_shader_handle_invalid(), "shadow", 0) && draft.commit(),
                "Failed to declare shadow phase");
        MeshComponent::register_type();
        MeshRenderer::register_type();
        require(tc_component_registry_has("MeshComponent") && tc_component_registry_has("MeshRenderer"),
                "Failed to register shadow test components");
        TcSceneRef scene = TcSceneRef::create("shadow-culling-pixels");
        require(scene.valid(), "Failed to create shadow scene");
        const Vec3 caster_position{0, -3, 0};
        add_quad(scene, "UpstreamCaster", mesh, material, caster_position, 1);
        // Keep the receiver inside the first split even with four cascades.
        // Beyond its far plane the receiver is legitimately culled.
        const Vec3 receiver_position{0, 6, 0};
        add_quad(scene, "VisibleReceiver", mesh, material, receiver_position, 2);
        add_quad(scene, "DistantCaster", mesh, material, {10000, 12, 0}, 1);
        TcSceneRenderItemSource source(scene.handle());
        RenderItemSnapshot snapshot;
        require(source.publish(snapshot, {}), "Failed to publish shadow snapshot");
        require(snapshot.phase_item_indices(TC_PHASE_SHADOW).size() == 3, "Unexpected shadow phase items");
        for (const auto& item : snapshot.items()) {
            require(item.bounds_state == TC_RENDER_ITEM_BOUNDS_VALID, "Mesh fixture must have valid bounds");
        }
        ExecuteContext context;
        context.ctx2 = &render_context;
        context.render_item_snapshot = &snapshot;
        context.render_target_name = "ShadowCullingPixels";
        ShadowPass pass("shadow_maps", "ShadowCullingPixels", 100);
        Light light;
        light.direction = Vec3::unit_y();
        light.shadows.enabled = true;
        light.shadows.map_resolution = resolution;
        light.shadows.max_distance = 48;
        ShadowPassExecuteRequest request;
        request.scene = scene.handle();
        request.lights = std::span<const Light>(&light, 1);
        request.camera_near = 1;
        request.camera_far = 60;
        request.camera_projection = Mat44::perspective(1.2, 1.3, 1, 60);

        for (int cascade_count : {2, 4}) {
            light.shadows.cascade_count = cascade_count;
            const auto splits = compute_cascade_splits(
                request.camera_near, light.shadows.max_distance, cascade_count, light.shadows.split_lambda);
            for (double camera_y : {0.0, 4.0}) {
                request.camera_view = Mat44::look_at({0.25, camera_y, 0}, {0.25, camera_y + 1, 0});
                const auto unculled = render(pass, context, request, false);
                const auto culled = render(pass, context, request, true);
                for (size_t c = 0; c < culled.size(); ++c) {
                    if (c > 0) {
                        // The next map is sampled before its own split. Even at
                        // the start of the blend it must retain upstream casters.
                        const float start = std::max(splits[c - 1], splits[c] - light.shadows.blend_distance);
                        const Vec3f upstream{0.25f, float(camera_y) + start - pass.caster_offset, 0};
                        const float z = culled[c].matrix.transform_point(upstream).z;
                        require(z >= 0 && z <= 1, "Blend region clipped an upstream caster");
                    }
                    for (int i = 0; i < 16; ++i) {
                        require(culled[c].matrix.data[i] == unculled[c].matrix.data[i],
                                "Culling changed the fitted shadow volume");
                    }
                    for (size_t i = 0; i < culled[c].depth.size(); ++i) {
                        require(std::isfinite(culled[c].depth[i]) &&
                                std::abs(culled[c].depth[i] - unculled[c].depth[i]) <= 1e-7f,
                                "Culling changed shadow depth pixels");
                    }
                    const Vec3f caster = culled[c].matrix.transform_point(caster_position.to_float());
                    const Vec3f receiver = culled[c].matrix.transform_point(receiver_position.to_float());
                    const int x = int((receiver.x * 0.5f + 0.5f) * resolution);
                    const int y = int((receiver.y * 0.5f + 0.5f) * resolution);
                    require(x >= 0 && x < resolution && y >= 0 && y < resolution,
                            "Receiver shadow texel lies outside cascade");
                    const float depth = culled[c].depth[size_t(y) * resolution + x];
                    require(std::abs(depth - caster.z) < 1e-4f && depth < receiver.z - 0.01f,
                            "Behind-camera caster does not shadow the visible receiver");
                }
            }
        }
        const auto render_local = [&] {
            clear_render_item_culling_diagnostics();
            render_context.begin_frame();
            auto maps = pass.execute_shadow_pass_tgfx2(context, request);
            render_context.end_frame();
            render_context.device().wait_idle();
            return maps;
        };
        const auto center_depth = [&](const auto& map) {
            std::vector<float> depth(resolution * resolution);
            require(render_context.device().read_texture_depth_float(map.depth_tex2, depth.data()),
                    "Failed to read local shadow depth");
            return depth[(resolution / 2) * resolution + resolution / 2];
        };
        Light spot = light;
        spot.type = LightType::Spot;
        spot.direction = -Vec3::unit_y();
        spot.position = {0, 0, 0};
        // Initially only the upstream caster is within reach.
        spot.range = (receiver_position.norm() + caster_position.norm()) * 0.5;
        request.lights = std::span<const Light>(&spot, 1);
        auto maps = render_local();
        require(maps.size() == 1, "Spot must allocate one map");
        const auto caster_depth = maps[0].light_space_matrix.transform_point(caster_position.to_float()).z;
        require(caster_depth < 1.0f && std::abs(center_depth(maps[0]) - caster_depth) < 1e-4f,
                "Spot missed the upstream caster");
        spot.direction = Vec3::unit_y();
        require(center_depth(render_local().at(0)) == 1.0f, "Spot included a caster beyond its range");
        spot.range = 20;
        require(center_depth(render_local().at(0)) < 1.0f, "Spot ignored the extended range");
        spot.position.x = 20;
        require(center_depth(render_local().at(0)) == 1.0f, "Moving the spot left stale depth");
        spot.position.x = 0;
        spot.shadows.enabled = false;
        require(render_local().empty(), "Disabled spot still allocated a map");
        spot.shadows.enabled = true;
        Light point = spot;
        point.type = LightType::Point;
        request.lights = std::span<const Light>(&point, 1);
        maps = render_local();
        require(maps.size() == 6, "Point shadow must contain six faces");
        const std::array<Vec3f, 6> axes{{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
        for (int face = 0; face < 6; ++face) {
            const auto projected = maps[face].light_space_matrix.transform_point(axes[face]);
            require(maps[face].cascade_index == face && std::abs(projected.x) < 1e-5f &&
                    std::abs(projected.y) < 1e-5f && projected.z > 0.9f && projected.z < 1.0f,
                    "Point shadow face order or projection is wrong");
            const float distance = face == 2 ? float(receiver_position.norm())
                                             : (face == 3 ? float(caster_position.norm()) : 20.0f);
            const float expected = 20.0f * (distance - 0.05f) / (distance * (20.0f - 0.05f));
            require(std::abs(center_depth(maps[face]) - expected) < 1e-4f, "Wrong point face depth");
        }
        light.shadows.cascade_count = 3;
        std::array mixed{point, spot, light, point, point};
        request.lights = mixed;
        maps = render_local();
        require(maps.size() == 16 && maps[0].light_index == 2 && maps[2].light_index == 2 &&
                    maps[3].light_index == 1 && maps[4].light_index == 0 && maps[9].light_index == 0 &&
                    maps[10].light_index == 3 && maps[15].light_index == 3,
                "Shadow budget lost a cascade, changed light indices or published a partial cube");

        // Two wall panels leave an opening between x = -0.5 and +0.5.
        // A receiver in the second room sees the light through this opening
        // until a moving caster crosses the ray in the first room.
        add_quad(scene, "LeftWall", mesh, material, {-2.5, 3, 0}, 1);
        add_quad(scene, "RightWall", mesh, material, {2.5, 3, 0}, 1);
        auto moving = add_quad(scene, "MovingCaster", mesh, material, {4, 2, 0}, 0.2);
        const auto blocked = [&](const ShadowMapResult& map, const Vec3f& receiver) {
            std::vector<float> depth(resolution * resolution);
            require(render_context.device().read_texture_depth_float(map.depth_tex2, depth.data()),
                    "Failed to read door test depth");
            const auto clip = map.light_space_matrix.transform_point(receiver);
            const int x = int((clip.x * 0.5f + 0.5f) * resolution);
            const int y = int((clip.y * 0.5f + 0.5f) * resolution);
            require(x >= 0 && x < resolution && y >= 0 && y < resolution, "Door test outside shadow map");
            return depth[y * resolution + x] < clip.z - 1e-4f;
        };
        for (auto* lamp : {&spot, &point}) {
            request.lights = std::span<const Light>(lamp, 1);
            for (double offset : {4.0, 0.0, -4.0}) {
                moving.transform().set_local_position({offset, 2, 0});
                require(source.publish(snapshot, {}), "Failed to update moving caster");
                maps = render_local();
                const auto& front = maps.at(lamp == &point ? 2 : 0);
                require(blocked(front, {2, 6, 0}) && blocked(front, {-2, 6, 0}), "Light leaked through a wall");
                require(blocked(front, {0, 6, 0}) == (offset == 0.0), "Door shadow did not follow moving caster");
                if (lamp == &point) {
                    require(blocked(front, {6, 6, 0}) && blocked(maps[0], {6, 6, 0}),
                            "Point shadow has a gap between +X and +Y");
                }
            }
        }
        pass.destroy();
        scene.destroy();
        set_render_item_culling_enabled(true);
    }
}

int main() {
    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::printf("Vulkan backend not compiled, skipping test\n");
        return 0;
    }
    tc_mesh_init();
    tc_shader_init();
    tc_material_init();
    tc_scene_pool_init();
    termin::register_builtin_scene_component_types();
    int result = 0;
    try {
        run_smoke();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Shadow culling pixel smoke failed: %s\n", error.what());
        result = 1;
    }
    tc_scene_pool_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
    tc_mesh_shutdown();
    return result;
}
