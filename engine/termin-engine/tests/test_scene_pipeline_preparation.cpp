#include "guard_main.h"
#include "scene_upload_test_device.hpp"

#include <core/tc_scene_render_mount.h>
#include <core/tc_scene_render_state.h>
#include <chrono>
#include <thread>
#include <termin/engine/engine_core.hpp>
#include <termin/engine/scene_resources.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/baked_lighting.hpp>
#include <termin/render/lighting_pixels.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/raster_plan.hpp>
#include <termin/render/render_engine.hpp>
#include <termin/render/scene_shader_usage_provider.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/pipeline_compiler.hpp>

namespace {
    using namespace termin;
    using namespace tgfx;

    struct DelayedCompiler final : TextureTestDevice, IPipelineCompiler {
        std::unique_ptr<DelayedUploadDevice> uploads;
        ITcUploadQueue* upload_queue() override { return uploads.get(); }

        std::weak_ptr<PipelineTicket> ticket;
        std::vector<PipelineDesc> work;
        std::vector<PipelineHandle> destroyed;
        bool release = false, reject = false;
        int starts = 0, waits = 0, draws = 0;
        int prepared_uses = 0;

        BackendType backend_type() const override {
            return BackendType::Vulkan;
        }

        void wait_idle() override {
            ++waits;
        }
        void retire_shaders() {
            notify_shader_handles_replaced();
        }
        PipelineHandle create_pipeline(const PipelineDesc&) override {
            ++draws;
            return {23};
        }
        void destroy(PipelineHandle h) override {
            destroyed.push_back(h);
        }

        bool ensure_tc_shader(const tc_shader* source,
                              ShaderHandle* vs,
                              ShaderHandle* fs,
                              std::shared_ptr<const tc_shader>* resolved,
                              const tgfx::PreparedShader* prepared) override {
            if (prepared) ++prepared_uses;
            *vs = {1};
            *fs = {2};
            *resolved = std::shared_ptr<const tc_shader>(source, [pin = TcShaderRead::retain(source)](auto*) {});
            return true;
        }

        std::shared_ptr<PipelineTicket> start_pipelines(std::span<const PipelineDesc> input) override {
            if (!ticket.expired())
                return {};
            ++starts;
            work.assign(input.begin(), input.end());
            auto claim = std::make_shared<PipelineTicket>();
            ticket = claim;
            return claim;
        }

        bool take_pipelines(const PipelineTicket& claim, std::vector<PipelineHandle>& out) override {
            if (ticket.lock().get() != &claim)
                throw std::logic_error("wrong ticket");
            if (reject)
                throw std::runtime_error("delayed failure");
            if (!release)
                return false;
            for (size_t i = 0; i < work.size(); ++i)
                out.push_back({uint32_t(100 * starts + i)});
            return true;
        }
    };

    struct PlannedPass final : CxxFramePass, RasterScopeProvider, SceneShaderUsageProvider {
        TcShader program;
        uint32_t views = 1;
        RasterScopePlan::Scope scope = RasterScopePlan::Scope::Shared;
        const char* resource = "color";
        explicit PlannedPass(TcShader program)
            : program(std::move(program)) {
            pass_name_set("Test color");
            tc_pass_set_side_effect(tc_pass_ptr(), true);
        }
        RasterScopePlan raster_scope_plan() const override {
            return {resource, views, {}, {}, false, scope};
        }
        std::set<const char*> compute_writes() const override {
            return {resource};
        }
        void collect_scene_shader_usages(tc_scene_handle, const std::function<void(TcShader)>& emit) const override {
            emit(program);
        }
        void collect_scene_render_usages(tc_scene_handle,
                                         const std::function<void(TcShader)>& emit,
                                         ScenePipelineSelection* selection) const override {
            emit(program);
            PipelineCacheKey key;
            static_cast<PipelineCacheKeyState&>(key) = selection->target;
            key.vertex_layouts.emplace_back().stride = 12;
            auto version = program.read();
            selection->usages.push_back({TcShader::snapshot(version.get()), key});
            selection->usages.push_back(selection->usages.front());
        }
    };

    struct Resolve final : CxxFramePass, RasterScopeProvider {
        uint32_t views;
        explicit Resolve(uint32_t count)
            : views(count) {
            pass_name_set("Test resolve");
            tc_pass_set_side_effect(tc_pass_ptr(), true);
        }
        RasterScopePlan raster_scope_plan() const override {
            return {"color", views, "resolved"};
        }
        std::set<const char*> compute_reads() const override {
            return {"color"};
        }
        std::set<const char*> compute_writes() const override {
            return {"resolved"};
        }
    };

    struct PipelineTransition {
        struct Registry {
            Registry() {
                tc_shader_init();
                tc_scene_render_mount_extension_init();
            }
            ~Registry() {
                tc_shader_shutdown();
            }
        } registry;
        TcShader shader;
        std::unique_ptr<GraphicsHost> host = GraphicsHost::adopt_isolated_device(std::make_unique<DelayedCompiler>());
        DelayedCompiler& device = static_cast<DelayedCompiler&>(host->device());
        RenderEngine renderer;
        EngineCore engine;
        WorldContext world;
        tc_scene_handle first = TC_SCENE_HANDLE_INVALID;
        SceneKey menu{"menu", SceneRole::Runtime}, room{"room", SceneRole::Runtime};
        bool slow_factory = false;
        int created = 0;
        tc_pipeline_handle planned = TC_PIPELINE_HANDLE_INVALID;
        tc_scene_handle candidate = TC_SCENE_HANDLE_INVALID;

        void start(EngineCore::SceneResourcePlanner planner = {}) {
            TcShaderCreateInfo info{};
            info.sources.name = info.uuid = "transition-planner";
            info.sources.vertex = "void main() {}";
            info.sources.fragment = "void main() {}";
            info.language = TC_SHADER_LANGUAGE_GLSL;
            shader = TcShader::from_sources(info);
            REQUIRE(shader.is_valid());
            renderer.set_graphics_host(*host);
            engine.rendering_manager.set_render_engine(&renderer);
            engine.rendering_manager.set_pipeline_factory([this](const std::string&) {
                if (slow_factory) std::this_thread::sleep_for(std::chrono::milliseconds(4));
                ++created;
                RenderPipeline pipeline("test");
                ResourceSpec spec("color");
                spec.format = "render_target";
                pipeline.add_spec(spec);
                pipeline.add_pass((new PlannedPass(shader))->tc_pass_ptr());
                planned = pipeline.handle();
                return planned;
            });
            REQUIRE(engine.begin_session());
            first = engine.scene_manager.create_scene(menu);
            REQUIRE(engine.bind_runtime_scene(first));
            world = WorldContext::from_scene(first);
            REQUIRE(engine.set_scene_load_provider(
                [this](const SceneKey&, tc_scene_handle scene, std::stop_token) {
                    candidate = scene;
                    tc_render_target_config config{};
                    tc_render_target_config_init(&config);
                    config.name = "test";
                    config.pipeline_name = "test";
                    config.color_format = "rgba8";
                    config.enabled = true;
                    tc_scene_add_render_target_config(scene, &config);
                    tc_render_target_config_free(&config);
                },
                EngineCore::SceneLoadExecution::Inline, {}, nullptr, std::move(planner)));
            REQUIRE(world.transition_to(menu.identity));
            engine.tick(0);
            REQUIRE(tc_scene_handle_eq(first, world.primary_scene()));
        }

        void submitted() {
            for (int i = 0; i < 5 && !device.starts; ++i)
                engine.tick(0);
            REQUIRE_EQ(device.starts, 1);
            REQUIRE_EQ(device.work.size(), 1u);
            CHECK(device.work[0].color_formats.front() == PixelFormat::RGBA8_UNorm);
            CHECK_FALSE(engine.scene_manager.has_scene(room));
            CHECK(tc_scene_handle_eq(first, world.primary_scene()));
        }
    };
} // namespace

TEST_CASE("Raster plans preserve formats, attachment presence, sample count and multiview resolve") {
    for (auto views : {1u, 2u}) {
        for (auto samples : {1u, 4u}) {
            RenderPipeline pipeline("planning");
            auto* raster = new PlannedPass({});
            raster->views = views;
            pipeline.add_pass(raster->tc_pass_ptr());
            pipeline.add_pass((new Resolve(views))->tc_pass_ptr());
            ResourceSpec source("color", views > 1 ? "multiview_fbo" : "fbo");
            source.format = "render_target";
            source.samples = static_cast<int>(samples);
            source.has_depth = views > 1;
            source.array_layers = static_cast<int>(views);
            pipeline.add_spec(source);
            source.resource = "resolved";
            source.samples = 1;
            pipeline.add_spec(source);
            auto plans = plan_raster_targets(pipeline, PixelFormat::RGBA16F);
            REQUIRE(plans.contains(raster->tc_pass_ptr()));
            const auto& key = plans.at(raster->tc_pass_ptr());
            CHECK(key.color_formats[0] == PixelFormat::RGBA16F);
            CHECK(key.depth_format == (views > 1 ? PixelFormat::D32F : PixelFormat::Undefined));
            CHECK_EQ(key.view_count, views);
            CHECK_EQ(key.sample_count, samples);
            CHECK_EQ(key.color_resolve_mask, samples > 1 ? 1u : 0u);
            CHECK(plan_raster_targets(pipeline, PixelFormat::Undefined).empty());
            pipeline.destroy();
        }
    }
}

TEST_CASE("A standalone raster pass does not inherit a later resolve or the default viewport format") {
    RenderPipeline pipeline("standalone");
    auto* pass = new PlannedPass({});
    pass->scope = RasterScopePlan::Scope::Standalone;
    pipeline.add_pass(pass->tc_pass_ptr());
    pipeline.add_pass((new Resolve(1))->tc_pass_ptr());
    ResourceSpec source("color", "fbo");
    source.format = "rgba16f";
    source.samples = 4;
    pipeline.add_spec(source);
    source.resource = "resolved";
    source.samples = 1;
    pipeline.add_spec(source);
    auto targets = plan_raster_targets(pipeline, PixelFormat::RGBA8_UNorm, CompareOp::LessEqual);
    REQUIRE(targets.contains(pass->tc_pass_ptr()));
    const auto& color = targets.at(pass->tc_pass_ptr());
    CHECK_EQ(color.color_resolve_mask, 0u);
    CHECK_EQ(color.sample_count, 4u);
    CHECK(color.depth_stencil.depth_compare == CompareOp::LessEqual);
    CHECK(color.color_formats[0] == PixelFormat::RGBA16F);
    pipeline.destroy();
}

TEST_CASE("Raster plans distinguish the viewport from a depth-only shadow map") {
    for (bool shadow : {false, true}) {
        RenderPipeline pipeline("output");
        auto* pass = new PlannedPass({});
        pass->scope = shadow ? RasterScopePlan::Scope::DepthOnly : RasterScopePlan::Scope::Standalone;
        pass->resource = shadow ? "shadow" : "RT_COLOR";
        pipeline.add_pass(pass->tc_pass_ptr());
        if (!shadow) {
            ResourceSpec source("RT_COLOR", "fbo");
            source.format = "rgba8";
            source.has_depth = false;
            pipeline.add_spec(source);
        }
        auto targets = plan_raster_targets(pipeline, PixelFormat::RGBA16F);
        REQUIRE(targets.contains(pass->tc_pass_ptr()));
        const auto& key = targets.at(pass->tc_pass_ptr());
        CHECK_EQ(key.color_format_count, shadow ? 0u : 1u);
        CHECK(key.depth_format == (shadow ? PixelFormat::D32F : PixelFormat::Undefined));
        if (!shadow) CHECK(key.color_formats[0] == PixelFormat::RGBA16F);
        pipeline.destroy();
    }
}

TEST_CASE("Material layout planning selects static, lightmapped and skinned semantics") {
    VertexLayoutDesc source{};
    source.stride = 104;
    for (const char* semantic : {"position", "normal", "uv", "tangent", "joints", "weights", "lightmap_uv", "color"}) {
        auto& attribute = source.attributes[source.attribute_count];
        attribute.semantic = semantic;
        attribute.location = source.attribute_count++;
    }
    VertexLayoutDesc view{};
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::Position, view));
    CHECK_EQ(view.attribute_count, 1u);
    CHECK_FALSE(view.use_shader_input_locations);
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::LightmappedMaterial, view));
    CHECK_EQ(view.attribute_count, 5u);
    CHECK(view.use_shader_input_locations);
    CHECK(std::string_view(view.attributes[4].semantic) == "lightmap_uv");
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::PositionNormalColor, view));
    CHECK_EQ(view.attribute_count, 3u);
    CHECK(view.use_shader_input_locations);
    CHECK(std::string_view(view.attributes[2].semantic) == "color");
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::PositionNormalLightmapColor, view));
    CHECK_EQ(view.attribute_count, 4u);
    CHECK(std::string_view(view.attributes[2].semantic) == "lightmap_uv");
    CHECK(std::string_view(view.attributes[3].semantic) == "color");
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::LightmappedColoredMaterial, view));
    CHECK_EQ(view.attribute_count, 6u);
    CHECK_EQ(view.stride, source.stride);
    CHECK(std::string_view(view.attributes[4].semantic) == "lightmap_uv");
    CHECK(std::string_view(view.attributes[5].semantic) == "color");
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::SkinnedFullMaterial, view));
    CHECK_EQ(view.attribute_count, 6u);
    CHECK_EQ(view.stride, source.stride);
    CHECK(std::string_view(view.attributes[5].semantic) == "weights");
    REQUIRE(material_mesh_vertex_layout(source, MaterialMeshVertexInput::SkinnedColoredMaterial, view));
    CHECK_EQ(view.attribute_count, 7u);
    CHECK(view.use_shader_input_locations);
    CHECK_EQ(view.stride, source.stride);
    CHECK(std::string_view(view.attributes[5].semantic) == "weights");
    CHECK(std::string_view(view.attributes[6].semantic) == "color");
}

TEST_CASE("Shader selection resumes once or discards the temporary pipeline on cancellation and target change") {
    for (int mode = 0; mode < 4; ++mode) {
        PipelineTransition run;
        run.start();
        run.slow_factory = true;
        REQUIRE(run.world.transition_to(run.room.identity));
        run.engine.tick(0);
        REQUIRE(run.created == 1);
        REQUIRE(tc_pipeline_pool_alive(run.planned));
        REQUIRE(run.device.starts == 0);
        if (mode == 0) {
            run.submitted();
            CHECK(run.created == 1);
        } else if (mode == 1) {
            REQUIRE(run.engine.end_session());
        } else {
            if (mode == 2) run.engine.rendering_manager.set_render_engine(nullptr);
            if (mode == 3) tc_scene_clear_render_target_configs(run.candidate);
            run.engine.tick(0);
            CHECK(run.world.scene_load_status().state == SceneLoadState::Failed);
            CHECK(run.device.starts == 0);
        }
        CHECK_FALSE(tc_pipeline_pool_alive(run.planned));
    }
}

TEST_CASE("Only automatic preparation packs lighting and scans mesh bounds without a render device") {
    tc_scene_render_state_extension_init();
    tc_mesh_init();
    for (int mode = 0; mode < 3; ++mode) {
        auto source = TcMesh::adopt(tc_mesh_create(nullptr));
        const auto layout = tc_vertex_layout_pos();
        const float vertices[][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
        const uint32_t indices[] = {0, 1, 2};
        REQUIRE(tc_mesh_set_data(source.handle, vertices, 3, &layout, indices, 3, "test triangle"));
        EngineCore engine;
        REQUIRE(engine.begin_session());
        const SceneKey menu{"menu", SceneRole::Runtime};
        auto first = engine.scene_manager.create_scene(menu);
        REQUIRE(engine.bind_runtime_scene(first));
        auto world = WorldContext::from_scene(first);
        REQUIRE(engine.set_scene_load_provider(
            [](const SceneKey&, tc_scene_handle scene, std::stop_token) {
                const uint8_t sample = 117;
                tc_sky_visibility field{};
                field.size_x = field.size_y = field.size_z = 1;
                field.spacing = 1;
                field.values = &sample;
                if (!tc_scene_set_sky_visibility(scene, &field))
                    throw std::runtime_error("could not attach test lighting");
            }, EngineCore::SceneLoadExecution::Inline, {}, nullptr,
            [&](tc_scene_handle, ResourceSet& roots) -> EngineCore::SceneResourceWork {
                roots.add(source);
                return {};
            }));
        auto policy = !mode       ? SceneResourcePolicy{}
                      : mode == 1 ? SceneResourcePolicy::skip()
                                  : SceneResourcePolicy::custom([&](tc_scene_handle) {
                                        ResourceSet roots;
                                        roots.add(source);
                                        return roots;
                                    });
        REQUIRE(world.transition_to("room", policy));
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            engine.tick(0);
            std::this_thread::yield();
        } while (world.scene_load_status().state == SceneLoadState::Loading &&
                 std::chrono::steady_clock::now() < deadline);
        REQUIRE(world.scene_load_status().state == SceneLoadState::Ready);
        auto read = BakedLightingRead::adopt(tc_scene_baked_lighting_read(world.primary_scene()));
        REQUIRE(read);
        auto pixels = prepared_lighting_pixels(read.get(), 4096);
        REQUIRE(bool(pixels) == (mode == 0));
        if (pixels) CHECK(pixels->sky == std::vector<uint8_t>{117});
        auto mesh = source.read();
        REQUIRE(mesh);
        CHECK(tc_mesh_bounds_prepared(mesh.get()) == (mode == 0));
    }
    tc_mesh_shutdown();
}

TEST_CASE("A direct switch finishes just the mesh in flight when the pipeline becomes ready") {
    UploadRegistries registry;
    TcMesh a, b;
    publish_test_mesh(a);
    publish_test_mesh(b);
    PipelineTransition run;
    run.device.uploads = std::make_unique<DelayedUploadDevice>();
    auto& queue = *run.device.uploads;
    run.start([&](tc_scene_handle scene, ResourceSet& roots) -> EngineCore::SceneResourceWork {
        if (!tc_scene_handle_eq(scene, run.first)) {
            roots.add(a);
            roots.add(b);
        }
        return {};
    });
    REQUIRE(run.world.transition_to(run.room.identity));
    run.submitted();
    REQUIRE_EQ(queue.counters.in_flight, 2u);
    REQUIRE_EQ(queue.buffers, 2u);
    run.device.release = true;
    run.engine.tick(0);
    CHECK(tc_scene_handle_eq(run.first, run.world.primary_scene()));
    CHECK_EQ(queue.mesh_publications, 0u);
    queue.signal = true;
    for (int i = 0; i < 4 && run.world.scene_load_status().pending(); ++i)
        run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK_EQ(queue.mesh_publications, 1u);
    CHECK_EQ(queue.buffers, 2u);
    CHECK_EQ(queue.counters.mesh_bytes, test_mesh_bytes);
    CHECK_EQ(run.device.waits, 0);
    CHECK_EQ(run.device.draws, 0);
}

TEST_CASE("Scene compilation supplies prepared stages to every matching usage and respects host callbacks") {
    for (bool callback : {false, true}) {
        PipelineTransition run;
        run.start();
        ShaderArtifactResolver::ReadCallback read;
        if (callback) read = [](std::string_view, std::vector<uint8_t>&) { return false; };
        // Optional GLSL stages need no external compiler or writable artifact directory.
        run.device.configure_shader_artifacts(ShaderArtifactResolver({}, {}, {}, true, false, std::move(read)));
        REQUIRE(run.world.preload_scene(run.room.identity));
        // Even with an inline scene provider, shader preparation runs on the resource worker.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!run.device.starts && run.world.scene_load_status().pending() &&
               std::chrono::steady_clock::now() < deadline) {
            run.engine.tick(0);
            std::this_thread::yield();
        }
        run.submitted();
        CHECK_EQ(run.device.prepared_uses, callback ? 0 : 2);
        run.device.release = true;
        run.engine.tick(0);
        CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
        REQUIRE(run.world.transition_to(run.room.identity));
        run.engine.tick(0);
        CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
        CHECK_EQ(run.device.prepared_uses, callback ? 0 : 2);
        CHECK_EQ(run.device.starts, 1);
    }
}

TEST_CASE("A pending pipeline preload can be joined without blocking the owner") {
    PipelineTransition run;
    run.start();
    REQUIRE(run.world.preload_scene(run.room.identity));
    run.submitted();
    REQUIRE(run.world.transition_to(run.room.identity));
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Loading);
    CHECK_EQ(run.host->cache().size(), 0u);
    run.device.release = true;
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.engine.scene_manager.get_scene(run.room)));
    CHECK_EQ(run.host->cache().size(), 1u);
    CHECK_EQ(run.device.waits, 0);
    CHECK_EQ(run.device.draws, 0);
}

TEST_CASE("Completed pipeline preload is reused, skip and custom avoid the compiler") {
    for (int mode = 0; mode < 3; ++mode) {
        PipelineTransition run;
        run.start();
        if (!mode) {
            REQUIRE(run.world.preload_scene(run.room.identity));
            run.submitted();
            run.device.release = true;
            run.engine.tick(0);
            CHECK(tc_scene_handle_eq(run.first, run.world.primary_scene()));
        }
        auto policy = !mode       ? SceneResourcePolicy{}
                      : mode == 1 ? SceneResourcePolicy::skip()
                                  : SceneResourcePolicy::custom([](tc_scene_handle) { return ResourceSet{}; });
        REQUIRE(run.world.transition_to(run.room.identity, policy));
        run.engine.tick(0);
        CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
        CHECK_EQ(run.device.starts, !mode ? 1 : 0);
    }
}

TEST_CASE("Pipeline failure, stale version, replaced device and cancellation discard the result") {
    for (int mode = 0; mode < 5; ++mode) {
        PipelineTransition run;
        run.start();
        REQUIRE(run.world.transition_to(run.room.identity));
        run.submitted();
        if (mode == 0)
            run.device.reject = true;
        if (mode == 1)
            run.device.retire_shaders();
        if (mode == 2)
            run.engine.rendering_manager.set_render_engine(nullptr);
        if (mode == 3)
            run.shader.bump_version();
        if (mode == 4) {
            REQUIRE(run.engine.end_session());
        } else {
            run.device.release = true;
            run.engine.tick(0);
            CHECK(run.world.scene_load_status().state == SceneLoadState::Failed);
            CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
        }
        CHECK(run.device.ticket.expired());
        CHECK_EQ(run.host->cache().size(), 0u);
        CHECK_FALSE(run.engine.scene_manager.has_scene(run.room));
    }
}

TEST_CASE("A synchronous duplicate wins and outstanding pipeline work stays bounded") {
    DelayedCompiler device;
    PipelineCache cache(device);
    PipelineCacheLookupKey lookup;
    lookup.vertex_shader = {1};
    lookup.fragment_shader = {2};
    PipelineCacheKey key(lookup);
    auto batch = cache.prepare({key, key});
    CHECK(cache.advance(batch) == PipelineProgress::Pending);
    CHECK(cache.advance(batch) == PipelineProgress::Pending);
    REQUIRE_EQ(device.work.size(), 1u);
    auto drawn = cache.get(lookup);
    device.release = true;
    CHECK(cache.advance(batch) == PipelineProgress::Complete);
    CHECK(cache.get(lookup) == drawn);
    REQUIRE_EQ(device.destroyed.size(), 1u);
    CHECK_EQ(device.destroyed.front().id, 100u);
    CHECK_EQ(device.draws, 1);

    std::vector<PipelineCacheKey> variants;
    for (size_t i = 1; i <= IPipelineCompiler::batch_limit + 1; ++i) {
        key.vertex_shader = {static_cast<uint32_t>(i + 1)};
        variants.push_back(key);
    }
    batch = cache.prepare(std::move(variants));
    CHECK(cache.advance(batch) == PipelineProgress::Pending);
    CHECK_EQ(device.work.size(), IPipelineCompiler::batch_limit);
    CHECK(cache.advance(batch) == PipelineProgress::Pending);
    CHECK_EQ(device.work.size(), 1u);
    CHECK(cache.advance(batch) == PipelineProgress::Complete);
    CHECK_EQ(cache.size(), IPipelineCompiler::batch_limit + 2);

    DelayedCompiler other;
    PipelineCache replacement(other);
    CHECK(replacement.advance(batch) == PipelineProgress::Stale);
    CHECK_EQ(other.starts, 0);
}
