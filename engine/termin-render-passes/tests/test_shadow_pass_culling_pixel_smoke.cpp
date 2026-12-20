#include <components/mesh_component.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/render_item_culling.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/shadow_pass.hpp>
#include <termin/render/view_lighting.hpp>
#include <tc_profiler.h>
#include <cstdlib>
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
                    const Vec3& position, double scale, bool stationary = false) {
        Entity entity = scene.create_entity(name);
        require(entity.valid(), "Failed to create quad entity");
        entity.transform().set_local_position(position);
        entity.transform().set_local_scale({scale, 1, scale});
        auto* component = new MeshComponent();
        component->set_mesh(mesh);
        entity.add_component(component);
        auto* renderer = new MeshRenderer();
        renderer->set_material(material);
        renderer->bake_static = stationary;
        renderer->visible_in_camera = !stationary;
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
        auto wall = add_quad(scene, "LeftWall", mesh, material, {-2.5, 3, 0}, 1, true);
        add_quad(scene, "RightWall", mesh, material, {2.5, 3, 0}, 1, true);
        auto moving = add_quad(scene, "MovingCaster", mesh, material, {4, 2, 0}, 0.2);
        const auto blocked = [&](const ShadowMapResult& map, const Vec3f& receiver) {
            const int extent = map.atlas_width ? map.atlas_width : map.width;
            const int resolution = map.width;
            std::vector<float> depth(extent * (map.atlas_height ? map.atlas_height : map.height));
            require(render_context.device().read_texture_depth_float(map.depth_tex2, depth.data()),
                    "Failed to read door test depth");
            const auto clip = map.light_space_matrix.transform_point(receiver);
            const int x = int((clip.x * 0.5f + 0.5f) * resolution);
            const int y = int((clip.y * 0.5f + 0.5f) * resolution);
            require(x >= 0 && x < resolution && y >= 0 && y < resolution, "Door test outside shadow map");
            return depth[(map.atlas_y + y) * extent + map.atlas_x + x] < clip.z - 1e-4f;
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
        // The three cubes and the spot share one texture. The directional
        // cascades keep their own bindings. Draw multiple layouts back to back.
        std::array room{light, spot, point, point, point};
        for (size_t i = 0; i < room.size(); ++i) room[i].stable_id = i + 1;
        ViewLightHistory history;
        for (double offset : {0.0, 4.0, -4.0}) {
            moving.transform().set_local_position({offset, 2, 0});
            require(source.publish(snapshot, {}), "Failed to update atlas casters");
            auto plan = plan_view_lighting(room, {}, true, 16, history, {1920, 1080, 4096});
            request.atlas = &plan.atlas;
            request.lights = plan.lights;
            maps = render_local();
            require(maps.size() == 22 && plan.textures == 4 && plan.atlas.tiles.size() == 19,
                    "Atlas truncated logical projections at sampler limit");
            const auto texture = maps[3].depth_tex2.id;
            for (size_t i = 0; i < maps.size(); ++i) {
                const auto& m = maps[i];
                if (i < 3) {
                    require(!m.atlas_width && m.depth_tex2.id != texture && m.light_index == 0,
                            "Directional cascade aliased the atlas");
                    continue;
                }
                require(m.depth_tex2.id == texture && m.atlas_width == plan.atlas.width && m.atlas_height == plan.atlas.height, "Atlas binding mismatch");
                if (i == 3 || m.cascade_index == 2) {
                    require(blocked(m, {2, 6, 0}) && blocked(m, {-2, 6, 0}), "Atlas leaked through wall");
                    require(blocked(m, {0, 6, 0}) == (offset == 0), "Atlas retained stale caster");
                    if (i != 3)
                        require(blocked(m, {6, 6, 0}) && blocked(maps[i - 2], {6, 6, 0}), "Atlas point seam");
                }
            }
            std::reverse(room.begin(), room.end());
            for (auto& l : room)
                if (l.type != LightType::Directional) l.shadows.map_resolution = offset == 0 ? 256 : 128;
        }

        // Compare all six faces pixel for pixel at the same usable resolution.
        point.stable_id = 42;
        point.shadows.map_resolution = 256;
        auto cube = plan_view_lighting(std::span(&point, 1), {}, true, 16, history, {1920, 1080, 4096});
        request.lights = cube.lights;
        request.atlas = &cube.atlas;
        const auto tiled = render_local();
        require(tiled.size() == 6, "Missing atlas comparison cube");
        const auto& layout = cube.atlas;
        std::vector<float> atlas_depth(layout.width * layout.height);
        require(device->read_texture_depth_float(tiled[0].depth_tex2, atlas_depth.data()), "Atlas depth readback");
        point.shadows.map_resolution = tiled[0].width;
        request.atlas = nullptr;
        request.lights = std::span(&point, 1);
        const auto separate = render_local();
        require(separate.size() == 6, "Missing reference cube");
        size_t differences = 0;
        for (size_t face = 0; face < tiled.size(); ++face) {
            const auto& tile = tiled[face];
            std::vector<float> reference(tile.width * tile.height);
            require(device->read_texture_depth_float(separate[face].depth_tex2, reference.data()), "Cube readback");
            for (int y = 0; y < tile.height; ++y)
                for (int x = 0; x < tile.width; ++x) {
                    const auto value = atlas_depth[(tile.atlas_y + y) * layout.width + tile.atlas_x + x];
                    if (std::abs(reference[y * tile.width + x] - value) > 1e-5f) ++differences;
                }
        }
        std::printf("Atlas vs standalone depth at %d px, %zu differences above 1e-5\n", tiled[0].width, differences);
        require(differences == 0, "Point shadow depth changed when packed into atlas");
        // A camera-hidden wall still contributes static depth. Replay movement
        // in both directions and close the door behind the nearer caster.
        auto door = add_quad(scene, "SlidingDoor", mesh, material, {5, 3, 0}, 0.26);
        ShadowPass reference;
        spot.stable_id = 43;
        std::array pair{spot, point};
        auto plan = plan_view_lighting(pair, {}, true, 16, history, {1920, 1080, 4096});
        request.atlas = &plan.atlas;
        request.lights = plan.lights;
        const size_t pixels = size_t(plan.atlas.width) * plan.atlas.height;
        std::vector<float> actual(pixels), expected(pixels);
        auto compare_depth = [&](bool hit) {
            require(source.publish(snapshot, {}), "Failed to snapshot doorway");
            maps = render_local();
            const auto stats = pass.cache_stats();
            require(maps.size() == 7 && stats.extra_bytes == pixels * sizeof(float), "Missing mixed atlas");
            require(hit ? stats.reused_tiles == 7 && !stats.static_draws && stats.saved_draws >= 4
                        : stats.rebuilt_tiles == 7 && stats.static_draws >= 4 && !stats.reused_tiles,
                    "Unexpected shadow reuse or rebuild");
            require(device->read_texture_depth_float(maps.front().depth_tex2, actual.data()), "Cache readback");
            auto full = request;
            full.cache_static_shadows = false;
            render_context.begin_frame();
            const auto rebuilt = reference.execute_shadow_pass_tgfx2(context, full);
            render_context.end_frame();
            device->wait_idle();
            require(rebuilt.size() == maps.size() &&
                    device->read_texture_depth_float(rebuilt.front().depth_tex2, expected.data()), "Reference depth");
            require(actual == expected, "Static + dynamic depth differs from a full rebuild");
            require(reference.cache_stats().static_draws == stats.saved_draws + stats.static_draws &&
                    reference.cache_stats().dynamic_draws == stats.dynamic_draws, "Unexpected draw count");
        };
        bool warm = false;
        for (const auto [actor_x, door_x] : std::array<std::array<int, 2>, 7>{
                {{4, 5}, {0, 5}, {0, 0}, {-4, 0}, {0, 0}, {0, 5}, {4, 5}}}) {
            moving.transform().set_local_position({double(actor_x), 2, 0});
            door.transform().set_local_position({double(door_x), 3, 0});
            compare_depth(warm);
            warm = true;
            for (const auto& map : maps) {
                if (plan.lights[map.light_index].type == LightType::Point && map.cascade_index != 2) continue;
                require(blocked(map, {0, 6, 0}) == (!actor_x || !door_x), "Door movement left stale depth");
                require(blocked(map, {-2, 6, 0}), "Camera-hidden wall leaked light");
            }
        }
        wall.transform().set_local_position({-10, 3, 0});
        compare_depth(false);
        require(!blocked(maps.front(), {-2, 6, 0}), "Moved wall remained in the cache");
        wall.transform().set_local_position({-2.5, 3, 0});
        compare_depth(false);
        plan.lights[0].position.x += 0.2;
        compare_depth(false);
        plan.lights[0].shadows.normal_bias += 0.1f;
        compare_depth(false);
        auto& first = plan.atlas.tiles.front();
        --first.resolution;
        compare_depth(false);
        ++first.x;
        compare_depth(false);
        compare_depth(true);
        reference.destroy();

        // When the last mover leaves, the immutable image is itself the result.
        // Destroying and recreating an otherwise identical scene must not hit.
        for (int iteration = 0; iteration < 2; ++iteration) {
            TcSceneRef quiet = TcSceneRef::create("static-only");
            add_quad(quiet, "StaticWall", mesh, material, {0, 3, 0}, 1, true);
            TcSceneRenderItemSource quiet_source(quiet.handle());
            request.scene = quiet.handle();
            require(quiet_source.publish(snapshot, {}), "Failed to snapshot static wall");
            maps = render_local();
            require(maps.size() == 7 && pass.cache_stats().rebuilt_tiles == 7 &&
                    !pass.cache_stats().extra_bytes && blocked(maps.front(), {0, 6, 0}),
                    "A new scene must get fresh static depth without an overlay");
            const auto reused = render_local();
            require(pass.cache_stats().reused_tiles == 7 && !pass.cache_stats().static_draws &&
                    !pass.cache_stats().extra_bytes && reused.front().depth_tex2 == maps.front().depth_tex2,
                    "Static-only scene must reuse the depth image directly");
            require(source.publish(snapshot, {}), "Failed to restore main scene snapshot");
            quiet.destroy();
        }
        request.scene = scene.handle();

        // Submit without waiting for retirement between layouts.
        for (int i = 0; i < 10; ++i) {
            request.lights = i % 2 ? std::span<const Light>(cube.lights) : std::span<const Light>(&point, 1);
            request.atlas = i % 2 ? &cube.atlas : nullptr;
            render_context.begin_frame();
            maps = pass.execute_shadow_pass_tgfx2(context, request);
            render_context.end_frame();
            require(maps.size() == 6, "Lost cube during in-flight layout change");
        }
        device->wait_idle();

        // Opt-in comparison of depth rendering alone on a timestamp-capable GPU.
        if (std::getenv("TERMIN_BENCH_SHADOW_ATLAS")) {
            tc_profiler_set_enabled(true);
            auto benchmark = [&](int count, int edge, bool cached, int panels, int size = 512) {
                std::vector<Light> lamps(count, spot);
                for (int i = 0; i < count; ++i) {
                    lamps[i].stable_id = i + 1;
                    lamps[i].shadows.map_resolution = size;
                    lamps[i].position.x = 0.1 * (i % 5);
                }
                request.cache_static_shadows = cached;
                std::vector<double> cpu;
                auto plan = plan_view_lighting(lamps, {}, true, 16, history, {1920, 1080, edge});
                request.atlas = &plan.atlas;
                request.lights = plan.lights;
                // The profiler keeps the most recent 120 frames, including outstanding timestamps.
                for (int i = 0; i < 144; ++i) {
                    moving.transform().set_local_position({0.02 * (i % 40) - 0.4, 2, 0});
                    require(source.publish(snapshot, {}), "Failed to update benchmark caster");
                    tc_profiler_begin_frame();
                    render_context.begin_frame();
                    const auto start = std::chrono::steady_clock::now();
                    maps = pass.execute_shadow_pass_tgfx2(context, request);
                    const auto elapsed = std::chrono::steady_clock::now() - start;
                    if (i >= 24) cpu.push_back(std::chrono::duration<double, std::milli>(elapsed).count());
                    render_context.end_frame();
                    tc_profiler_end_frame();
                    require(int(maps.size()) == count, "Benchmark failed to render all maps");
                }
                device->wait_idle();
                std::vector<double> timings;
                for (int i = 0; i < tc_profiler_history_count(); ++i) {
                    const auto* frame = tc_profiler_history_at(i);
                    if (frame && frame->has_gpu_duration) timings.push_back(frame->gpu_duration_ms);
                }
                require(timings.size() >= 16, "No GPU timestamp samples");
                std::sort(timings.begin(), timings.end());
                std::sort(cpu.begin(), cpu.end());
                const int pixels = edge ? plan.atlas.width * plan.atlas.height : count * size * size;
                const auto stats = pass.cache_stats();
                std::printf("Shadow depth %d Spot, %d panels, %zu textures, %d px, %.2f + %.2f MiB, "
                            "%zu static + %zu dynamic, %zu saved, %zu samples, median GPU %.4f ms CPU %.4f ms\n",
                            count, panels, plan.textures, maps[0].width, pixels / 262144.,
                            stats.extra_bytes / 1048576., stats.static_draws, stats.dynamic_draws,
                            stats.saved_draws, timings.size(), timings[timings.size() / 2], cpu[cpu.size() / 2]);
            };
            for (const int count : {4, 16, 24}) {
                if (count <= 16) benchmark(count, 0, false, 2);
                benchmark(count, 4096, false, 2);
                benchmark(count, 4096, true, 2);
            }
            for (int i = 0; i < 64; ++i)
                add_quad(scene, "Facade", mesh, material, {0.6 * (i % 8) - 2.1, 5, 0.6 * (i / 8) - 2.1}, 0.15, true);
            benchmark(16, 4096, false, 66);
            benchmark(16, 4096, true, 66);
            benchmark(16, 4096, false, 66, 256);
            benchmark(16, 4096, true, 66, 256);
            tc_profiler_set_enabled(false);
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
