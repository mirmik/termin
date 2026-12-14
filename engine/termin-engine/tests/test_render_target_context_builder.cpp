#include "guard_main.h"
#include "render_target_context_builder.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <termin/render/render_engine.hpp>
#include <termin/render/frame_graph_schedule.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>

extern "C" {
#include "render/tc_render_target.h"
#include "tgfx/resources/tc_texture.h"
#include "tgfx/resources/tc_texture_registry.h"
}

namespace {

    class ContextBuilderTestDevice final : public tgfx::IRenderDevice {
    public:
        tgfx::BackendType backend_type() const override {
            return tgfx::BackendType::Null;
        }
        tgfx::BackendCapabilities capabilities() const override {
            return {};
        }
        void wait_idle() override {}

        tgfx::BufferHandle create_buffer(const tgfx::BufferDesc&) override {
            return {};
        }
        tgfx::TextureHandle create_texture(const tgfx::TextureDesc&) override {
            return {};
        }
        tgfx::SamplerHandle create_sampler(const tgfx::SamplerDesc&) override {
            return {};
        }
        tgfx::ShaderHandle create_shader(const tgfx::ShaderDesc&) override {
            return {};
        }
        tgfx::PipelineHandle create_pipeline(const tgfx::PipelineDesc&) override {
            return {};
        }
        tgfx::ResourceSetHandle create_bound_resource_set(const tgfx::BoundResourceSetDesc&) override {
            return {};
        }

        void destroy(tgfx::BufferHandle) override {}
        void destroy(tgfx::TextureHandle) override {}
        void destroy(tgfx::SamplerHandle) override {}
        void destroy(tgfx::ShaderHandle) override {}
        void destroy(tgfx::PipelineHandle) override {}
        void destroy(tgfx::ResourceSetHandle) override {}

        void upload_buffer(tgfx::BufferHandle, std::span<const uint8_t>, uint64_t = 0) override {}
        void upload_texture(tgfx::TextureHandle, std::span<const uint8_t>, uint32_t = 0) override {}
        void upload_texture_region(tgfx::TextureHandle,
                                   uint32_t,
                                   uint32_t,
                                   uint32_t,
                                   uint32_t,
                                   std::span<const uint8_t>,
                                   uint32_t = 0) override {}
        void read_buffer(tgfx::BufferHandle, std::span<uint8_t>, uint64_t = 0) override {}
        tgfx::TextureDesc texture_desc(tgfx::TextureHandle) const override {
            return {};
        }
        std::unique_ptr<tgfx::ICommandList> create_command_list(tgfx::QueueType = tgfx::QueueType::Graphics) override {
            return {};
        }
        void submit(tgfx::ICommandList&) override {}
        void present() override {}

        std::function<void(const tc_texture&)> on_texture;

        tgfx::TextureHandle ensure_tc_texture(const tc_texture* texture) override {
            if (!texture)
                return {};
            if (on_texture)
                on_texture(*texture);
            return tgfx::TextureHandle{texture->pool_index + 100u};
        }
    };

} // namespace

TEST_CASE("Special render target providers inherit named pipeline textures") {
    tc_texture_init();

    termin::RenderTopology topology;
    termin::RenderingManager manager(topology);
    termin::RenderEngine engine;
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::make_unique<ContextBuilderTestDevice>());
    REQUIRE(host != nullptr);
    engine.set_graphics_host(*host);
    manager.set_render_engine(&engine);

    tc_render_target_handle panel = tc_render_target_new("PanelTexture");
    tc_render_target_handle unused = tc_render_target_new("UnusedTexture");
    tc_render_target_handle xr = tc_render_target_new("Headset");
    REQUIRE(tc_render_target_handle_valid(panel));
    REQUIRE(tc_render_target_handle_valid(unused));
    REQUIRE(tc_render_target_handle_valid(xr));
    tc_render_target_set_kind(xr, TC_RENDER_TARGET_XR_STEREO);

    auto file = termin::TcTexture::adopt(tc_texture_create("external-texture"));
    const uint8_t bytes[] = {11, 12, 13, 14};
    REQUIRE(file.set_data({bytes, sizeof(bytes), 1, 1, 4}));
    const auto file_handle = file.handle;
    tc_value params = tc_value_dict_new();
    tc_value_dict_set(&params, "EXTERNAL", tc_value_string("file:external-texture"));
    tc_value_dict_set(&params, "PANEL_COLOR", tc_value_string("PanelTexture"));
    tc_value_dict_set(&params, "UNUSED_COLOR", tc_value_string("UnusedTexture"));
    tc_render_target_set_pipeline_params(xr, &params);
    tc_value_free(&params);

    std::vector<tc_render_target_handle> managed_targets{panel, unused, xr};
    std::unordered_map<int, termin::RenderTargetContextProvider> providers;
    size_t provider_calls = 0;
    providers.emplace(TC_RENDER_TARGET_XR_STEREO,
                      [&provider_calls](termin::RenderingManager&,
                         tc_render_target_handle,
                         const std::string&,
                         tc_entity_handle,
                         std::unordered_map<std::string, termin::RenderTargetContext>& contexts,
                         std::string& default_context) {
                          ++provider_calls;
                          termin::RenderTargetContext context;
                          context.name = "Stereo";
                          context.external_textures["XR_MULTIVIEW_TARGET"] = tgfx::TextureHandle{7};
                          contexts.emplace(context.name, std::move(context));
                          default_context = "Stereo";
                          return true;
                      });
    std::unordered_set<uint64_t> warnings;
    std::unordered_map<std::string, termin::RenderTargetContext> contexts;
    std::unordered_map<std::string, tc_entity_handle> internal_entities_by_context;
    std::string default_context;
    const std::string base_context;
    termin::FrameGraphSchedule schedule;
    schedule.resources.insert("PANEL_COLOR");
    schedule.resources.insert("EXTERNAL");

    termin::rendering_manager_detail::RenderTargetContextBuildRequest request{
        manager,
        &engine,
        xr,
        base_context,
        TC_ENTITY_HANDLE_INVALID,
        1440,
        1584,
        managed_targets,
        providers,
        warnings,
        contexts,
        internal_entities_by_context,
        default_context,
        false,
        &schedule,
    };
    REQUIRE(termin::rendering_manager_detail::build_render_target_contexts(request));
    REQUIRE_EQ(contexts.size(), 1u);
    REQUIRE(contexts.contains("Stereo"));
    const termin::RenderTargetContext& context = contexts.at("Stereo");
    CHECK(context.external_textures.at("XR_MULTIVIEW_TARGET") == tgfx::TextureHandle{7});
    CHECK(!context.external_textures.contains("UNUSED_COLOR"));
    CHECK(!tc_texture_is_valid(tc_render_target_get_color_texture(unused)));
    CHECK(!context.external_textures.contains("PANEL_COLOR"));
    CHECK(context.material_texture_sources.empty());
    // View/provider preparation precedes DFS. Dependency textures become
    // available later; binding must retain the prepared provider context.
    tc_render_target_ensure_textures(panel);
    REQUIRE(tc_texture_is_valid(tc_render_target_get_color_texture(panel)));
    REQUIRE(termin::rendering_manager_detail::bind_render_target_context_resources(request));
    CHECK_EQ(provider_calls, 1u);
    CHECK(context.external_textures.at("XR_MULTIVIEW_TARGET") == tgfx::TextureHandle{7});
    CHECK(!context.external_textures.contains("UNUSED_COLOR"));
    CHECK(!tc_texture_is_valid(tc_render_target_get_color_texture(unused)));

    auto panel_texture = termin::TcTextureRead::read(tc_render_target_get_color_texture(panel));
    REQUIRE(panel_texture);
    CHECK(context.external_textures.at("PANEL_COLOR") == tgfx::TextureHandle{panel_texture->pool_index + 100u});
    const auto panel_source = std::find_if(
        context.material_texture_sources.begin(),
        context.material_texture_sources.end(),
        [](const termin::ResolvedMaterialTextureSource& source) {
            return source.kind == "render_target" && source.source_name == "PanelTexture" &&
                   source.channel == "color";
        });
    REQUIRE(panel_source != context.material_texture_sources.end());
    CHECK(panel_source->texture == tgfx::TextureHandle{panel_texture->pool_index + 100u});

    CHECK(context.external_textures.at("EXTERNAL") == tgfx::TextureHandle{file_handle.index + 100u});
    // Color is referenced by both a pipeline slot and a material source.
    REQUIRE_EQ(context.texture_versions.size(), 3u);
    const auto held = std::find_if(context.texture_versions.begin(), context.texture_versions.end(),
        [file_handle](const termin::TcTextureRead& v) { return v->pool_index == file_handle.index; });
    REQUIRE(held != context.texture_versions.end());
    const uint8_t replacement[] = {1, 2, 3, 4};
    REQUIRE(file.set_data({replacement, sizeof(replacement), 1, 1, 4}));
    file = {};
    CHECK_FALSE(tc_texture_is_valid(file_handle));
    CHECK_EQ(static_cast<const uint8_t*>((*held)->data)[0], 11u);

    tc_render_target_free(xr);
    tc_render_target_free(unused);
    tc_render_target_free(panel);
    host->close();
    tc_texture_shutdown();
}

TEST_CASE("Binding snapshots pipeline slots and material source names across callbacks") {
    tc_texture_init();
    termin::RenderTopology topology;
    termin::RenderingManager manager(topology);
    termin::RenderEngine engine;
    auto device = std::make_unique<ContextBuilderTestDevice>();
    auto* test_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    REQUIRE(host != nullptr);
    engine.set_graphics_host(*host);
    manager.set_render_engine(&engine);

    const auto xr = tc_render_target_new("CallbackHeadset");
    const auto panel = tc_render_target_new("OriginalPanel");
    tc_render_target_set_kind(xr, TC_RENDER_TARGET_XR_STEREO);
    tc_render_target_ensure_textures(panel);
    const auto panel_color = tc_render_target_get_color_texture(panel);
    REQUIRE(tc_texture_is_valid(panel_color));
    auto file = termin::TcTexture::adopt(tc_texture_declare("callback-file", nullptr));
    REQUIRE(file.is_valid());
    tc_value params = tc_value_dict_new();
    tc_value_dict_set(&params, "FIRST", tc_value_string("file:callback-file"));
    tc_value_dict_set(&params, "SECOND", tc_value_string("file:callback-file"));
    tc_render_target_set_pipeline_params(xr, &params);
    tc_value_free(&params);

    std::vector<tc_render_target_handle> targets{panel};
    std::unordered_map<int, termin::RenderTargetContextProvider> providers;
    std::unordered_set<uint64_t> warnings;
    std::unordered_map<std::string, termin::RenderTargetContext> contexts;
    std::unordered_map<std::string, tc_entity_handle> entities;
    std::string name = "Stereo";
    auto& context = contexts[name];
    termin::rendering_manager_detail::RenderTargetContextBuildRequest request{
        manager, &engine, xr, name, TC_ENTITY_HANDLE_INVALID, 100, 100, targets,
        providers, warnings, contexts, entities, name};
    // Both file slots share one pending request. Rejecting that job must
    // leave the target usable for a later explicit publication.
    tc_resource_load_job* queued = nullptr;
    tc_resource_load_provider provider{};
    provider.user = &queued;
    provider.prepare = [](const tc_resource_load_context*, void*) -> void* { return nullptr; };
    provider.commit = [](const tc_resource_load_context*, void*, void*) { return false; };
    provider.discard = [](void*, void*) {};
    provider.submit = [](tc_resource_load_job* job, void* user) {
        auto& pending = *static_cast<tc_resource_load_job**>(user);
        if (pending)
            return false;
        pending = job;
        return true;
    };
    const auto token = tc_texture_register_loader(provider);
    REQUIRE(token);
    CHECK(termin::rendering_manager_detail::bind_render_target_context_resources(request));
    CHECK(context.external_textures.empty());
    REQUIRE(queued);
    tc_resource_load_cancel(queued);
    CHECK(tc_resource_load_unregister(token));

    const uint8_t bytes[] = {1, 2, 3, 4};
    REQUIRE(file.set_data({bytes, sizeof(bytes), 1, 1, 4}));
    test_device->on_texture = [&](const tc_texture& texture) {
        if (texture.pool_index == file.handle.index)
            tc_render_target_set_pipeline_params(xr, nullptr);
        if (texture.pool_index == panel_color.index)
            tc_render_target_set_name(panel, "RenamedDuringUpload");
    };
    const bool bound = termin::rendering_manager_detail::bind_render_target_context_resources(request);
    REQUIRE(bound);
    CHECK(tc_render_target_get_pipeline_params(xr) == nullptr);
    CHECK(context.external_textures.at("FIRST") == tgfx::TextureHandle{file.handle.index + 100u});
    CHECK(context.external_textures.at("SECOND") == tgfx::TextureHandle{file.handle.index + 100u});
    CHECK_EQ(std::string(tc_render_target_get_name(panel)), "RenamedDuringUpload");
    REQUIRE_EQ(context.material_texture_sources.size(), 2u);
    for (const auto& source : context.material_texture_sources)
        CHECK_EQ(source.source_name, "OriginalPanel");

    contexts.clear();
    file = {};
    tc_render_target_free(xr);
    tc_render_target_free(panel);
    host->close();
    tc_texture_shutdown();
}

GUARD_TEST_MAIN();
