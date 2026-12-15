#include "guard_main.h"

GUARD_TEST_MAIN();

#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>

#include "render_execution_recording_device.hpp"
#include <tgfx2/graphics_host.hpp>

#include <termin/lighting/shadow.hpp>
#include <termin/lighting/environment_lighting.hpp>
#include <termin/lighting/lightmap.hpp>
#include <termin/lighting/sky_visibility.hpp>
#include <termin/render/baked_lighting.hpp>
#include <termin/render/builtin_passes.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/frame_graph_resource_registry.hpp>
#include <termin/render/render_engine.hpp>
#include <termin/render/render_item_source.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/shadow_pass.hpp>
#include <termin/tc_scene.hpp>

extern "C" {
#include <core/tc_scene_render_state.h>
#include <render/tc_pass.h>
}

namespace {
    struct LightingDevice final : termin::test::ExecutionRecordingDevice {
        unsigned uploads = 0;
        std::vector<std::vector<uint8_t>> bytes;
        std::vector<tgfx::TextureHandle> retired;
        bool fail_upload = false;

        void upload_texture(tgfx::TextureHandle, std::span<const uint8_t> data, uint32_t) override {
            ++uploads;
            bytes.emplace_back(data.begin(), data.end());
            if (fail_upload)
                throw std::runtime_error("upload failed");
        }
        using ExecutionRecordingDevice::destroy;
        void destroy(tgfx::TextureHandle texture) override {
            retired.push_back(texture);
            ExecutionRecordingDevice::destroy(texture);
        }
    };

    tc_sky_visibility lighting_field(uint64_t revision) {
        static constexpr uint8_t visibility[] = {192};
        static constexpr float lightmap[] = {0.5f, 65536.f, 1.f, 0.f};
        tc_sky_visibility field{};
        field.revision = revision;
        field.spacing = 2.f;
        field.size_x = field.size_y = field.size_z = 1;
        field.values = visibility;
        field.lightmap = lightmap;
        field.lightmap_width = field.lightmap_height = 1;
        return field;
    }

    struct LightingPass {
        termin::SkyVisibilityAtlas sky;
        termin::LightmapTexture lightmap;

        bool prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field) {
            return sky.prepare(device, field, false) && lightmap.prepare(device, field);
        }
        void destroy() {
            sky.destroy();
            lightmap.destroy();
        }
    };
} // namespace

TEST_CASE("prepacked lighting matches lazy uploads and stays with the immutable revision") {
    using namespace termin;
    constexpr float samples[] = {131072, 2, 0, -262144, 1, 0, 0, -2, 3, 5, 6, 7};
    constexpr float uv[] = {0, 0, 1, 0, 0, 1};
    const tc_lightmap_binding binding{"receiver", uv, 3};
    BakedLightingRead previous;
    for (int mode = 0; mode < 3; ++mode) {
        auto source = lighting_field(0);
        if (mode == 2) {
            source.sh = samples;
        } else {
            source.lightmap = nullptr;
            source.lightmap_width = source.lightmap_height = 0;
            if (mode == 1) source.indirect = samples;
        }
        auto read = BakedLighting::adopt(tc_baked_lighting_create(&source, &binding, mode == 2 ? 1 : 0)).read();
        REQUIRE(read);
        if (previous) CHECK(read.field()->revision != previous.field()->revision);
        std::stop_source cancelled;
        cancelled.request_stop();
        CHECK_FALSE(prepare_lighting_pixels(read.get(), 4096, cancelled.get_token()));
        CHECK_FALSE(prepared_lighting_pixels(read.get(), 4096));
        REQUIRE(prepare_lighting_pixels(read.get(), 4096, {}));
        const auto ready = prepared_lighting_pixels(read.get(), 4096);
        REQUIRE(ready);
        CHECK_FALSE(prepared_lighting_pixels(read.get(), 2048));
        CHECK(ready->sky.size() == (mode == 0 ? 1u : mode == 1 ? 8u : 32u));
        CHECK(ready->sky_params.indirect_scale[0] == (mode == 0 ? 0.f : mode == 1 ? 4.f : 8.f));
        REQUIRE(prepare_lighting_pixels(read.get(), 4096, {}));
        CHECK(ready == prepared_lighting_pixels(read.get(), 4096));

        LightingDevice lazy, device;
        LightingPass reference, pass;
        REQUIRE(reference.prepare(lazy, read.field()));
        REQUIRE(pass.sky.prepare(device, read.field(), false, read.get()));
        REQUIRE(pass.lightmap.prepare(device, read.field(), read.get()));
        CHECK(device.bytes == lazy.bytes);
        CHECK(std::memcmp(&pass.sky.params(), &reference.sky.params(), sizeof(SkyVisibilityStd140)) == 0);
        CHECK(std::memcmp(&pass.lightmap.params(), &reference.lightmap.params(), sizeof(LightmapParams)) == 0);
        if (previous) {
            pass.destroy();
            device.bytes.clear();
            REQUIRE(pass.sky.prepare(device, read.field(), false, previous.get()));
            CHECK(device.bytes.front() == lazy.bytes.front());
        }
        previous = read;
    }
}

TEST_CASE("lighting passes share uploads by device and revision until the last pass releases each texture") {
    LightingDevice device;
    LightingPass first, second;
    auto old = lighting_field(101);
    auto next = lighting_field(102);
    next.spacing = 4.f;
    REQUIRE(first.prepare(device, &old));
    const auto sky = first.sky.texture();
    const auto lightmap = first.lightmap.texture();
    REQUIRE(sky && lightmap && sky != lightmap);
    auto same = old;
    REQUIRE(second.prepare(device, &same));
    REQUIRE(second.prepare(device, &same));
    CHECK(device.uploads == 2);
    CHECK(second.sky.texture() == sky);
    CHECK(second.lightmap.texture() == lightmap);
    CHECK(second.sky.sampler() == first.sky.sampler());
    CHECK(second.lightmap.params().unpack_scale[0] == 2.f);

    REQUIRE(first.prepare(device, &next));
    CHECK(first.sky.texture() != sky);
    CHECK(first.lightmap.texture() != lightmap);
    CHECK(first.sky.params().spacing == 4.f);
    CHECK(second.sky.params().spacing == 2.f);
    CHECK(device.retired.empty());
    {
        LightingPass late;
        REQUIRE(late.prepare(device, &old));
        CHECK(late.sky.texture() == sky);
        CHECK(late.lightmap.texture() == lightmap);
    }
    CHECK(device.uploads == 4);
    second.sky.destroy();
    REQUIRE(device.retired.size() == 1);
    CHECK(device.retired[0] == sky);
    REQUIRE(second.prepare(device, &next));
    REQUIRE(device.retired.size() == 2);
    CHECK(device.retired[1] == lightmap);
    CHECK(device.uploads == 4);
    first.destroy();
    CHECK(device.retired.size() == 2);
    second.destroy();
    second.destroy();
    CHECK(device.retired.size() == 4);
    REQUIRE(first.prepare(device, &next));
    CHECK(device.uploads == 6);
}

TEST_CASE("lighting images never survive a device switch or reuse handles from an expired device") {
    LightingDevice first;
    std::optional<LightingDevice> second(std::in_place);
    LightingPass pass;
    auto field = lighting_field(103);
    REQUIRE(pass.prepare(first, &field));
    REQUIRE(pass.prepare(*second, &field));
    CHECK(first.retired.size() == 2);
    CHECK(second->uploads == 2);
    second.reset();
    CHECK(!pass.sky.texture() && !pass.lightmap.texture());
    CHECK(!pass.sky.sampler() && !pass.lightmap.sampler());
    second.emplace();
    REQUIRE(pass.prepare(*second, &field));
    CHECK(second->uploads == 2);
    CHECK(second->retired.empty());
    second.reset();
    pass.destroy();
}

TEST_CASE("anonymous lighting is never confused with the neutral sky or an earlier manual upload") {
    LightingDevice device;
    LightingPass first, second;
    REQUIRE(first.prepare(device, nullptr));
    REQUIRE(second.prepare(device, nullptr));
    CHECK(device.uploads == 1);
    auto field = lighting_field(0);
    REQUIRE(first.prepare(device, &field));
    CHECK(first.sky.texture() != second.sky.texture());
    CHECK(first.sky.params().spacing == 2.f);
    REQUIRE(second.prepare(device, &field));
    CHECK(first.sky.texture() != second.sky.texture());
    CHECK(first.lightmap.texture() != second.lightmap.texture());
    field.spacing = 3.f;
    REQUIRE(first.prepare(device, &field));
    CHECK(first.sky.params().spacing == 3.f);
    CHECK(device.uploads == 7);
    REQUIRE(first.prepare(device, nullptr));
    CHECK(first.sky.params().spacing == 0.f);
    CHECK_FALSE(first.lightmap.texture());
}

TEST_CASE("an upload failure retires only the incomplete image and allows retry") {
    LightingDevice device;
    LightingPass pass;
    auto old = lighting_field(104);
    auto next = lighting_field(105);
    REQUIRE(pass.prepare(device, &old));
    const auto sky = pass.sky.texture();
    const auto lightmap = pass.lightmap.texture();
    device.fail_upload = true;
    CHECK_THROWS(pass.sky.prepare(device, &next, false));
    CHECK_THROWS(pass.lightmap.prepare(device, &next));
    CHECK(device.retired.size() == 2);
    CHECK(pass.sky.texture() == sky);
    CHECK(pass.lightmap.texture() == lightmap);
    device.fail_upload = false;
    REQUIRE(pass.prepare(device, &next));
    CHECK(device.uploads == 6);
    CHECK(device.retired.size() == 4);
}

TEST_CASE("shadow resource is a registered generic non-texture resource") {
    if (termin::has_frame_graph_resource_type("shadow_map_array")) {
        REQUIRE(termin::unregister_frame_graph_resource_type("shadow_map_array"));
    }
    REQUIRE(termin::register_shadow_map_array_resource_type());
    CHECK(termin::register_shadow_map_array_resource_type());

    termin::ResourceSpec spec{
        "shadow_maps",
        "shadow_map_array",
        std::pair<int, int>{2048, 2048},
    };
    std::unique_ptr<termin::FrameGraphResource> resource(termin::create_frame_graph_resource(spec));
    REQUIRE(resource != nullptr);

    auto* shadow = dynamic_cast<termin::ShadowMapArrayResource*>(resource.get());
    REQUIRE(shadow != nullptr);
    CHECK(shadow->resolution == 2048);

    termin::ShadowMapArrayEntry entry;
    entry.depth_tex2 = tgfx::TextureHandle{42};
    shadow->add_entry(entry);
    const termin::FrameGraphResourceSampledTexture sampled = termin::frame_graph_resource_sampled_texture(*resource);
    CHECK(sampled.texture == entry.depth_tex2);
    CHECK(sampled.kind == termin::FrameGraphResourceSampledTextureKind::Depth);

    termin::ExecuteContext context;
    context.frame_graph_resources.emplace("shadow_maps", resource.get());
    context.frame_graph_resources.emplace("shadow_maps_alias", resource.get());
    CHECK(context.get_frame_graph_resource_as<termin::ShadowMapArrayResource>("shadow_maps") == shadow);
    CHECK(context.get_frame_graph_resource_as<termin::ShadowMapArrayResource>("shadow_maps_alias") == shadow);

    resource.reset();
    CHECK(termin::unregister_frame_graph_resource_type("shadow_map_array"));
}

TEST_CASE("environment lighting is a registered typed framegraph resource") {
    if (termin::has_frame_graph_resource_type("environment_lighting")) {
        REQUIRE(termin::unregister_frame_graph_resource_type("environment_lighting"));
    }
    REQUIRE(termin::register_environment_lighting_resource_type());
    CHECK(termin::register_environment_lighting_resource_type());

    termin::ResourceSpec spec{"environment", "environment_lighting"};
    std::unique_ptr<termin::FrameGraphResource> resource(termin::create_frame_graph_resource(spec));
    REQUIRE(resource != nullptr);
    auto* environment = dynamic_cast<termin::EnvironmentLightingResource*>(resource.get());
    REQUIRE(environment != nullptr);
    CHECK_FALSE(environment->ready());

    environment->diffuse_irradiance = tgfx::TextureHandle{41};
    environment->prefiltered_specular = tgfx::TextureHandle{42};
    environment->brdf_lut = tgfx::TextureHandle{43};
    environment->sampler = tgfx::SamplerHandle{44};
    environment->specular_mip_count = 7;
    CHECK(environment->ready());

    const termin::FrameGraphResourceSampledTexture sampled =
        termin::frame_graph_resource_sampled_texture(*resource);
    CHECK(sampled.texture == environment->prefiltered_specular);
    CHECK(sampled.kind == termin::FrameGraphResourceSampledTextureKind::Color);

    resource.reset();
    CHECK(termin::unregister_frame_graph_resource_type("environment_lighting"));
}

TEST_CASE("ShadowPass receives and reuses its registered generic resource") {
    REQUIRE(termin::register_shadow_map_array_resource_type());
    if (!tc_pass_registry_has("CxxFramePass")) {
        termin::register_builtin_render_pass_types();
    }
    termin::ShadowPass::register_type();
    REQUIRE(tc_pass_registry_has("ShadowPass"));

    termin::TcSceneRef scene = termin::TcSceneRef::create("shadow-resource-contract");
    REQUIRE(scene.valid());
    termin::TcSceneRenderItemSource source(scene.handle(), nullptr, TC_SCENE_FILTER_NONE);
    termin::RenderItemSnapshot snapshot;
    REQUIRE(source.publish(snapshot, {}));

    termin::SceneRenderServices scene_services(scene);
    termin::RenderExecutionCapabilities capabilities;
    capabilities.add(scene_services);

    termin::RenderPipeline pipeline("shadow-resource-contract");
    REQUIRE(pipeline.is_valid());
    auto* shadow_pass = new termin::ShadowPass();
    pipeline.add_pass(shadow_pass->tc_pass_ptr());

    termin::RenderTargetContext target;
    target.name = "ShadowResourceTarget";
    target.render_rect = {0, 0, 1, 1};
    termin::RenderExecution execution;
    execution.required_resources = {"shadow_maps"};
    execution.pipeline = &pipeline;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                                  .capabilities = &capabilities,
                              });

    auto device = std::make_unique<termin::test::ExecutionRecordingDevice>();
    auto* recording_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);
    auto resource_it = pipeline.cache().frame_graph_resources.find("shadow_maps");
    REQUIRE(resource_it != pipeline.cache().frame_graph_resources.end());
    auto* shadow = dynamic_cast<termin::ShadowMapArrayResource*>(resource_it->second.get());
    REQUIRE(shadow != nullptr);

    termin::ShadowMapArrayEntry stale_entry;
    stale_entry.depth_tex2 = tgfx::TextureHandle{42};
    shadow->add_entry(stale_entry);
    engine.execute_pipeline(execution);
    CHECK(shadow->empty());
    CHECK(recording_device->state.created_textures.empty());
    CHECK(recording_device->state.scopes.empty());

    pipeline.destroy();
    scene.destroy();
    tc_pass_registry_unregister("ShadowPass");
    CHECK(termin::unregister_frame_graph_resource_type("shadow_map_array"));
}
