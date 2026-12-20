#include "guard_main.h"

GUARD_TEST_MAIN();

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <tcbase/tc_log.h>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>
#include <termin/render/material_ubo_apply.hpp>
#include <termin/render/render_item_collection.hpp>
#include <termin/render/render_item_submission.hpp>
#include <tgfx2/frame_data_cache.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <termin/render/tgfx2_bridge.hpp>
#include "render_execution_recording_device.hpp"

extern "C" {
#include <tcbase/tc_resource_load.h>
#include <tgfx/resources/tc_texture_registry.h>
}

namespace {

    std::string captured_log;

    void capture_log(tc_log_level level, const char* message) {
        if (level == TC_LOG_ERROR && message) {
            captured_log = message;
        }
    }

    int32_t read_int_at(const std::array<uint8_t, 16>& buffer, size_t offset) {
        int32_t value = 0;
        std::memcpy(&value, buffer.data() + offset, sizeof(value));
        return value;
    }

    float read_float_at(const std::array<uint8_t, 16>& buffer, size_t offset) {
        float value = 0.0f;
        std::memcpy(&value, buffer.data() + offset, sizeof(value));
        return value;
    }

    tc_uniform_value uniform_int(const char* name, int32_t value) {
        tc_uniform_value uniform{};
        std::snprintf(uniform.name, sizeof(uniform.name), "%s", name);
        uniform.type = TC_UNIFORM_INT;
        uniform.data.i = value;
        return uniform;
    }

    tc_uniform_value uniform_bool(const char* name, bool value) {
        tc_uniform_value uniform{};
        std::snprintf(uniform.name, sizeof(uniform.name), "%s", name);
        uniform.type = TC_UNIFORM_BOOL;
        uniform.data.i = value ? 1 : 0;
        return uniform;
    }

    tc_uniform_value uniform_float(const char* name, float value) {
        tc_uniform_value uniform{};
        std::snprintf(uniform.name, sizeof(uniform.name), "%s", name);
        uniform.type = TC_UNIFORM_FLOAT;
        uniform.data.f = value;
        return uniform;
    }

    tc_uniform_value uniform_color(const char* name, uint8_t type, float r, float g, float b, float a) {
        tc_uniform_value uniform{};
        std::snprintf(uniform.name, sizeof(uniform.name), "%s", name);
        uniform.type = type;
        if (type == TC_UNIFORM_SRGB_COLOR) {
            uniform.data.srgb_color = {r, g, b, a};
        } else if (type == TC_UNIFORM_LINEAR_COLOR) {
            uniform.data.linear_color = {r, g, b, a};
        } else {
            uniform.data.v4[0] = r;
            uniform.data.v4[1] = g;
            uniform.data.v4[2] = b;
            uniform.data.v4[3] = a;
        }
        return uniform;
    }

} // namespace

namespace {
    struct MaterialTextureRegistry {
        MaterialTextureRegistry() { tc_texture_init(); }
        ~MaterialTextureRegistry() { tc_texture_shutdown(); }
    };

    class MaterialTextureDevice : public termin::test::ExecutionRecordingDevice {
    public:
        std::vector<tgfx::SamplerDesc> samplers;
        std::vector<std::vector<tgfx::BoundResourceBinding>> bound_sets;
        uint32_t image_uploads = 0;
        uint32_t image_version = 0;
        bool release_after_image = false;
        bool fail_image = false;
        bool fail_sampler = false;
        uint8_t first_pixel = 0;
        uint8_t encoding = 0;

        tgfx::SamplerHandle create_sampler(const tgfx::SamplerDesc& desc) override {
            if (fail_sampler)
                return {};
            samplers.push_back(desc);
            return tgfx::SamplerHandle{static_cast<uint32_t>(samplers.size())};
        }
        uintptr_t pipeline_resource_layout_token(tgfx::PipelineHandle) const override { return 1; }
        tgfx::ResourceSetHandle create_bound_resource_set(const tgfx::BoundResourceSetDesc& desc) override {
            std::vector<tgfx::BoundResourceBinding> values;
            tgfx::for_each_bound_resource_binding(desc, [&](const auto& binding) {
                values.push_back(binding);
            });
            bound_sets.push_back(std::move(values));
            return tgfx::ResourceSetHandle{static_cast<uint32_t>(bound_sets.size())};
        }
        tgfx::TextureHandle ensure_tc_texture(const tc_texture* texture) override {
            if (fail_image || !texture || !texture->data)
                return {};
            first_pixel = *static_cast<const uint8_t*>(texture->data);
            encoding = texture->encoding;
            if (image_version != texture->version) {
                image_version = texture->version;
                ++image_uploads;
            }
            if (release_after_image) {
                release_after_image = false;
                tc_texture_release_handle({texture->pool_index, texture->pool_generation});
            }
            return tgfx::TextureHandle{100 + image_uploads};
        }
    };

    struct MaterialTextureLoader {
        tc_texture_handle handle = tc_texture_handle_invalid();
        bool grew_with_stable_record = false;
        tc_resource_load_job* queued = nullptr;
        unsigned submissions = 0;
        unsigned preparations = 0;

        static bool submit(tc_resource_load_job* job, void* user) {
            auto& loader = *static_cast<MaterialTextureLoader*>(user);
            ++loader.submissions;
            if (loader.queued)
                return false;
            loader.queued = job;
            return true;
        }

        static void* prepare(const tc_resource_load_context*, void* user) {
            auto& loader = *static_cast<MaterialTextureLoader*>(user);
            ++loader.preparations;
            const auto before = tc_texture_count();
            std::vector<termin::TcTexture> growth;
            for (int i = 0; i < 64; ++i)
                growth.push_back(termin::TcTexture::adopt(tc_texture_create(nullptr)));
            loader.grew_with_stable_record = tc_texture_is_valid(loader.handle) && tc_texture_count() == before + 64;
            tc_texture_desc desc{};
            desc.sampler = tc_sampler_desc_default();
            desc.sampler.address_u = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
            desc.sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
            static constexpr uint8_t pixel[] = {255, 255, 255, 255};
            desc.pixels = {pixel, sizeof(pixel), 1, 1, 4};
            return new tc_texture_desc(desc);
        }

        static void discard(void* candidate, void*) {
            delete static_cast<tc_texture_desc*>(candidate);
        }

        static bool commit(const tc_resource_load_context* context, void* candidate, void* user) {
            if (!tc_texture_publish(context->handle, static_cast<uint32_t>(context->expected_version),
                                    static_cast<tc_texture_desc*>(candidate)))
                return false;
            discard(candidate, user);
            return true;
        }
    };
}

TEST_CASE("symbolic texture sources are resolved from the held phase even after record destruction") {
    tc_material_init();
    {
        auto owner = termin::TcMaterial::create("source");
        auto edit = owner.edit();
        auto* phase = edit.add_phase(tc_shader_handle_invalid(), "opaque", 0);
        REQUIRE(phase);
        REQUIRE(tc_material_phase_declare_texture_slot(phase, "u_history"));
        REQUIRE(tc_material_set_texture_source(edit.get(), "u_history", "target", "Previous", "color"));
        REQUIRE(edit.commit());
        auto previous = owner.read();
        REQUIRE(previous.default_phase());
        REQUIRE(owner.set_texture_source("u_history", "target", "Next", "color"));
        auto next = owner.read();
        REQUIRE(next.default_phase());
        owner = {};
        REQUIRE(tc_material_count() == 0);

        MaterialTextureDevice device;
        tc_shader_resource_binding resource{};
        std::snprintf(resource.name, sizeof(resource.name), "%s", "u_history");
        resource.kind = TC_SHADER_RESOURCE_TEXTURE;
        resource.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        resource.stage_mask = TC_SHADER_STAGE_FRAGMENT;
        tc_shader shader{};
        shader.has_resource_layout = 1;
        shader.resource_bindings = &resource;
        shader.resource_binding_count = 1;
        const termin::ResolvedMaterialTextureSources sources{
            {"target", "Previous", "color", tgfx::TextureHandle{111}},
            {"target", "Next", "color", tgfx::TextureHandle{222}},
        };
        auto old_bindings = termin::resolve_material_phase_textures(*previous.default_phase(), shader, device, &sources);
        auto new_bindings = termin::resolve_material_phase_textures(*next.default_phase(), shader, device, &sources);
        REQUIRE(old_bindings.size() == 1u);
        REQUIRE(new_bindings.size() == 1u);
        CHECK(old_bindings[0].texture.id == 111u);
        CHECK(new_bindings[0].texture.id == 222u);
    }
    tc_material_shutdown();
}

TEST_CASE("material binding passes the CPU sampler and reuses the image after sampler edits") {
    MaterialTextureRegistry registry;
    auto texture = termin::TcTexture::adopt(tc_texture_create("material-sampler-test"));
    const auto handle = texture.handle;
    REQUIRE(texture.is_valid());
    const uint8_t pixel[] = {255, 255, 255, 255};
    const tc_texture_pixel_data pixels{pixel, sizeof(pixel), 1, 1, 4};
    REQUIRE(texture.set_data(pixels));
    auto sampler = tc_sampler_desc_default();
    sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
    sampler.mag_filter = TC_SAMPLER_FILTER_LINEAR;
    sampler.mip_filter = TC_SAMPLER_FILTER_NEAREST;
    sampler.address_v = TC_SAMPLER_ADDRESS_MIRRORED_REPEAT;
    sampler.address_w = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    REQUIRE(texture.set_sampler(sampler));
    const uint32_t original_version = texture.version();

    tc_shader_resource_binding resource{};
    std::snprintf(resource.name, sizeof(resource.name), "%s", "u_checker");
    resource.kind = TC_SHADER_RESOURCE_TEXTURE;
    resource.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
    resource.stage_mask = TC_SHADER_STAGE_FRAGMENT;
    tc_shader shader{};
    shader.has_resource_layout = 1;
    shader.resource_bindings = &resource;
    shader.resource_binding_count = 1;
    tc_material_texture entry{};
    std::snprintf(entry.name, sizeof(entry.name), "%s", "u_checker");
    entry.texture = handle;
    tc_material_phase phase{};
    phase.owner_material = tc_material_handle_invalid();
    phase.textures[0] = entry;
    phase.texture_count = 1;

    MaterialTextureDevice device;
    tgfx::PipelineCache cache(device);
    tgfx::RenderContext2 context(device, cache);
    context.begin_frame();
    tgfx::RenderPassDesc pass;
    pass.colors.resize(1);
    tgfx::TextureDesc target;
    target.usage = tgfx::TextureUsage::ColorAttachment;
    pass.colors[0].texture = device.create_texture(target);
    REQUIRE(context.begin_pass(pass));
    context.bind_shader(tgfx::ShaderHandle{1}, tgfx::ShaderHandle{2});
    context.use_shader_resource_layout(std::make_shared<const tc_shader>(shader));
    const auto draw = [&]() {
        const termin::MaterialPhaseTextureReads textures(phase);
        REQUIRE(termin::apply_material_phase_ubo(&phase, &shader, device, context, nullptr, textures.captured()));
        context.draw_arrays(tgfx::BufferHandle{12}, 3);
    };
    draw();
    REQUIRE(device.samplers.size() == 1u);
    CHECK(device.samplers[0].min_filter == tgfx::FilterMode::Nearest);
    CHECK(device.samplers[0].mag_filter == tgfx::FilterMode::Linear);
    CHECK(device.samplers[0].mip_filter == tgfx::FilterMode::Nearest);
    CHECK(device.samplers[0].address_u == tgfx::AddressMode::Repeat);
    CHECK(device.samplers[0].address_v == tgfx::AddressMode::MirroredRepeat);
    CHECK(device.samplers[0].address_w == tgfx::AddressMode::ClampToEdge);
    REQUIRE(!device.bound_sets.empty());
    REQUIRE(device.bound_sets.back().size() == 1u);
    const auto first = device.bound_sets.back()[0].value;
    CHECK(first.texture.id == 101u);
    CHECK(first.sampler.id == 1u);

    sampler.min_filter = TC_SAMPLER_FILTER_LINEAR;
    sampler.address_u = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    REQUIRE(texture.set_sampler(sampler));
    draw();
    CHECK(texture.version() == original_version);
    CHECK(device.image_uploads == 1u);
    REQUIRE(device.samplers.size() == 2u);
    REQUIRE(device.bound_sets.back().size() == 1u);
    CHECK(device.bound_sets.back()[0].value.texture == first.texture);
    CHECK(device.bound_sets.back()[0].value.sampler.id == 2u);
    draw();
    CHECK(device.samplers.size() == 2u);
    CHECK(device.image_uploads == 1u);

    REQUIRE(texture.set_mipmap(!texture.mipmap()));
    draw();
    CHECK(device.image_uploads == 2u);
    CHECK(device.samplers.size() == 2u);
    CHECK(device.bound_sets.back()[0].value.texture.id == 102u);
    CHECK(device.bound_sets.back()[0].value.sampler.id == 2u);

    // The final image outlives its record until all draws in this scope are recorded.
    unsigned retired = 0;
    const auto on_destroy = +[](uint32_t, uint32_t, uint32_t, void* data) {
        ++*static_cast<unsigned*>(data);
    };
    REQUIRE(tc_texture_registry_add_destroy_hook(on_destroy, &retired));
    {
        const termin::MaterialPhaseTextureReads textures(phase);
        texture = {};
        CHECK_FALSE(tc_texture_is_valid(handle));
        for (int batch = 0; batch < 2; ++batch) {
            CHECK(termin::apply_material_phase_ubo(&phase, &shader, device, context, nullptr, textures.captured()));
            context.draw_arrays(tgfx::BufferHandle{12}, 3);
            CHECK(retired == 0u);
        }
    }
    tc_texture_registry_remove_destroy_hook(on_destroy, &retired);
    CHECK(retired == 1u);
    context.end_pass();
    context.end_frame();
}

TEST_CASE("a required texture failure stops render item submission but unused slots are optional") {
    MaterialTextureRegistry registry;
    auto texture = termin::TcTexture::adopt(tc_texture_create(nullptr));
    const uint8_t pixel[] = {7, 0, 0, 255};
    REQUIRE(texture.set_data({pixel, sizeof(pixel), 1, 1, 4}));
    tc_material_phase phase{};
    REQUIRE(tc_material_phase_set_texture(&phase, "u_required", texture.handle));
    const termin::MaterialPhaseTextureReads textures(phase);
    tc_shader_resource_binding resource{};
    std::snprintf(resource.name, sizeof(resource.name), "%s", "u_required");
    resource.kind = TC_SHADER_RESOURCE_TEXTURE;
    tc_shader shader{};
    shader.has_resource_layout = 1;
    shader.resource_bindings = &resource;
    shader.resource_binding_count = 1;
    MaterialTextureDevice device;
    tgfx::PipelineCache cache(device);
    tgfx::RenderContext2 context(device, cache);
    termin::MaterialPipelineResourceView material{};
    termin::RenderItemResourceBinding resources{};
    resources.material_resources = &material;
    termin::RenderItemDrawSubmitRequest request{};
    request.device = &device;
    request.resources = &resources;
    request.material_phase = &phase;
    request.material_textures = textures.captured();

    device.fail_image = true;
    CHECK_FALSE(termin::bind_render_item_common_resources(context, &shader, request));
    device.fail_image = false;
    device.fail_sampler = true;
    CHECK_FALSE(termin::bind_render_item_common_resources(context, &shader, request));
    CHECK(termin::resolve_material_phase_textures(phase, shader, device).empty());
    device.fail_sampler = false;
    request.material_textures = nullptr;
    CHECK_FALSE(termin::bind_render_item_common_resources(context, &shader, request));

    std::snprintf(resource.name, sizeof(resource.name), "%s", "u_other_variant");
    CHECK(termin::bind_render_item_common_resources(context, &shader, request));
    phase.texture_count = 0;
    CHECK(termin::bind_render_item_common_resources(context, &shader, request));
}

TEST_CASE("frame texture captures queue once and survive registry growth and reentrant final release") {
    MaterialTextureRegistry registry;
    MaterialTextureLoader loader;
    loader.handle = tc_texture_declare("material-lazy-sampler", "lazy sampler");
    const auto token = tc_texture_register_loader({MaterialTextureLoader::prepare, MaterialTextureLoader::discard,
        nullptr, &loader, MaterialTextureLoader::commit, MaterialTextureLoader::submit});
    REQUIRE(token);
    tc_material_phase phase{};
    REQUIRE(tc_material_phase_set_texture(&phase, "image", loader.handle));
    REQUIRE(tc_material_phase_set_texture(&phase, "duplicate", loader.handle));
    termin::RenderItemCollection collection;
    tc_render_item item{};
    item.material_phase = &phase;
    const termin::MaterialPhaseTextureReads pending(phase);
    CHECK(pending.pending());
    CHECK_FALSE(collection.retain_material(item));
    CHECK(collection.texture_versions().empty());
    CHECK_EQ(loader.submissions, 1u);
    CHECK_EQ(loader.preparations, 0u);
    REQUIRE(loader.queued);
    tc_resource_load_run(loader.queued);
    CHECK(tc_resource_load_unregister(token));
    CHECK_EQ(loader.preparations, 1u);
    REQUIRE(collection.retain_material(item));
    REQUIRE(item.material_textures);
    CHECK(item.material_textures->slots[0] == item.material_textures->slots[1]);
    MaterialTextureDevice device;
    const auto selected = termin::TcTextureRead::read_for_frame(loader.handle);
    REQUIRE(selected);
    CHECK(selected.get() == item.material_textures->slots[0]);
    const auto binding = termin::resolve_tc_texture_binding(device, *selected.get());
    REQUIRE(loader.grew_with_stable_record);
    CHECK(static_cast<bool>(binding.texture));
    CHECK(static_cast<bool>(binding.sampler));
    REQUIRE(device.samplers.size() == 1u);
    CHECK(device.samplers[0].address_u == tgfx::AddressMode::ClampToEdge);
    CHECK(device.samplers[0].min_filter == tgfx::FilterMode::Nearest);

    device.release_after_image = true;
    const auto retained = termin::resolve_tc_texture_binding(device, *selected.get());
    CHECK_FALSE(tc_texture_is_valid(loader.handle));
    CHECK(retained.texture == binding.texture);
    CHECK(retained.sampler == binding.sampler);
    CHECK(device.samplers.size() == 1u);
}

TEST_CASE("direct material preparation selects repeated slots before reentrant upload") {
    MaterialTextureRegistry registry;
    const auto handle = tc_texture_create("direct-preparation");
    const uint8_t pixel[] = {41, 0, 0, 255};
    const tc_texture_pixel_data pixels{pixel, sizeof(pixel), 1, 1, 4};
    REQUIRE(tc_texture_set_data(handle, &pixels, nullptr, nullptr));
    tc_material_phase phase{};
    tc_shader_resource_binding resources[2]{};
    for (int i = 0; i < 2; ++i) {
        auto& resource = resources[i];
        std::snprintf(resource.name, sizeof(resource.name), "u_image_%d", i);
        resource.kind = TC_SHADER_RESOURCE_TEXTURE;
        REQUIRE(tc_material_phase_set_texture(&phase, resource.name, handle));
    }
    tc_shader shader{};
    shader.has_resource_layout = 1;
    shader.resource_bindings = resources;
    shader.resource_binding_count = 2;
    MaterialTextureDevice device;
    device.release_after_image = true;
    const auto bindings = termin::resolve_material_phase_textures(phase, shader, device);
    CHECK_FALSE(tc_texture_is_valid(handle));
    REQUIRE(bindings.size() == 2);
    REQUIRE(bindings[0].source);
    CHECK(bindings[0].source.get() == bindings[1].source.get());
    CHECK(device.first_pixel == 41);
}

TEST_CASE("deferred texture bindings preserve pixels encoding and sampler across reload and record reuse") {
    MaterialTextureRegistry registry;
    const char* uuid = "frame-binding-reloaded";
    auto owner = termin::TcTexture::adopt(tc_texture_declare(uuid, nullptr));
    const uint8_t red[] = {255, 0, 0, 255};
    const uint8_t blue[] = {0, 0, 255, 255};
    tc_texture_desc desc{};
    desc.pixels = {red, sizeof(red), 1, 1, 4};
    desc.sampler = tc_sampler_desc_default();
    desc.sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
    desc.encoding = TC_TEXTURE_ENCODING_SRGB;
    REQUIRE(tc_texture_publish(owner.handle, 0, &desc));

    tc_shader_resource_binding resource{};
    std::snprintf(resource.name, sizeof(resource.name), "%s", "u_frame");
    resource.kind = TC_SHADER_RESOURCE_TEXTURE;
    tc_shader shader{};
    shader.has_resource_layout = 1;
    shader.resource_bindings = &resource;
    shader.resource_binding_count = 1;
    tc_material_phase phase{};
    phase.owner_material = tc_material_handle_invalid();
    REQUIRE(tc_material_phase_set_texture(&phase, resource.name, owner.handle));
    tc_render_item first{}, second{};
    first.material_phase = second.material_phase = &phase;
    termin::RenderItemCollection frame;
    REQUIRE(frame.retain_material(first));
    desc.pixels = {blue, sizeof(blue), 1, 1, 4};
    desc.sampler.min_filter = TC_SAMPLER_FILTER_LINEAR;
    desc.encoding = TC_TEXTURE_ENCODING_LINEAR;
    REQUIRE(tc_texture_publish(owner.handle, owner.revision(), &desc));
    REQUIRE(frame.retain_material(second));
    REQUIRE(first.material_textures != second.material_textures);
    const auto old_handle = owner.handle;
    REQUIRE(tc_texture_unpublish(old_handle));
    owner = {};
    REQUIRE(!tc_texture_is_valid(old_handle));
    auto replacement = termin::TcTexture::adopt(tc_texture_create(uuid));
    REQUIRE(replacement.handle.index == old_handle.index);
    CHECK(replacement.handle.generation != old_handle.generation);

    MaterialTextureDevice device;
    const auto current = termin::resolve_material_phase_textures(phase, shader, device, nullptr, second.material_textures);
    REQUIRE(current.size() == 1);
    CHECK(device.first_pixel == 0);
    CHECK(device.encoding == TC_TEXTURE_ENCODING_LINEAR);
    REQUIRE(device.samplers.size() == 1);
    CHECK(device.samplers[0].min_filter == tgfx::FilterMode::Linear);
    const auto old = termin::resolve_material_phase_textures(phase, shader, device, nullptr, first.material_textures);
    REQUIRE(old.size() == 1);
    frame.clear();
    CHECK(device.first_pixel == 255);
    CHECK(device.encoding == TC_TEXTURE_ENCODING_SRGB);
    REQUIRE(device.samplers.size() == 2);
    CHECK(device.samplers[1].min_filter == tgfx::FilterMode::Nearest);
    REQUIRE(old[0].source);
    CHECK(old[0].source->encoding == TC_TEXTURE_ENCODING_SRGB);
    CHECK(std::memcmp(old[0].source->data, red, sizeof(red)) == 0);
}

TEST_CASE("material UBO Bool field packs Bool uniforms as int32") {
    std::array<uint8_t, 16> buffer{};
    const tc_uniform_value enabled = uniform_bool("u_enabled", true);
    const tc_uniform_value disabled = uniform_bool("u_enabled", false);

    REQUIRE(termin::pack_material_uniform_value_to_std140_field(enabled, "Bool", buffer.data()));
    CHECK_EQ(read_int_at(buffer, 0), 1);
    REQUIRE(termin::pack_material_uniform_value_to_std140_field(disabled, "Bool", buffer.data()));
    CHECK_EQ(read_int_at(buffer, 0), 0);
}

TEST_CASE("material UBO Bool field accepts Int uniforms as 0 or 1") {
    std::array<uint8_t, 16> buffer{};
    tc_uniform_value disabled = uniform_int("u_disabled", 0);
    tc_uniform_value enabled = uniform_int("u_enabled", 42);

    REQUIRE(termin::pack_material_uniform_value_to_std140_field(disabled, "Bool", buffer.data()));
    REQUIRE(termin::pack_material_uniform_value_to_std140_field(enabled, "Bool", buffer.data() + 4));

    CHECK_EQ(read_int_at(buffer, 0), 0);
    CHECK_EQ(read_int_at(buffer, 4), 1);
}

TEST_CASE("material UBO Bool field rejects non-integral uniforms") {
    std::array<uint8_t, 16> buffer{};
    buffer[0] = 0xCD;
    buffer[1] = 0xCD;
    buffer[2] = 0xCD;
    buffer[3] = 0xCD;
    const tc_uniform_value value = uniform_float("u_enabled", 1.0f);

    captured_log.clear();
    tc_log_set_callback(capture_log);
    const bool packed = termin::pack_material_uniform_value_to_std140_field(value, "Bool", buffer.data());
    tc_log_set_callback(nullptr);

    CHECK(!packed);

    CHECK_EQ(buffer[0], 0xCD);
    CHECK_EQ(buffer[1], 0xCD);
    CHECK_EQ(buffer[2], 0xCD);
    CHECK_EQ(buffer[3], 0xCD);
    CHECK(captured_log.find("u_enabled") != std::string::npos);
    CHECK(captured_log.find("Float") != std::string::npos);
    CHECK(captured_log.find("Bool") != std::string::npos);
}

TEST_CASE("material UBO authored #808080 decodes once and preserves alpha") {
    std::array<uint8_t, 16> buffer{};
    constexpr float authored = 128.0f / 255.0f;
    const tc_uniform_value value = uniform_color("u_color", TC_UNIFORM_SRGB_COLOR, authored, authored, authored, 0.5f);

    REQUIRE(termin::pack_material_uniform_value_to_std140_field(value, "SrgbColor", buffer.data()));

    CHECK(std::fabs(read_float_at(buffer, 0) - 0.2158605f) < 1.0e-5f);
    CHECK(std::fabs(read_float_at(buffer, 4) - 0.2158605f) < 1.0e-5f);
    CHECK(std::fabs(read_float_at(buffer, 8) - 0.2158605f) < 1.0e-5f);
    CHECK_EQ(read_float_at(buffer, 12), 0.5f);
}

TEST_CASE("material UBO reflected Vec4 preserves authored color semantics") {
    std::array<uint8_t, 16> buffer{};
    constexpr float authored = 128.0f / 255.0f;
    const tc_uniform_value srgb =
        uniform_color("u_srgb", TC_UNIFORM_SRGB_COLOR, authored, authored, authored, 0.25f);

    REQUIRE(termin::pack_material_uniform_value_to_std140_field(srgb, "Vec4", buffer.data()));
    CHECK(std::fabs(read_float_at(buffer, 0) - 0.2158605f) < 1.0e-5f);
    CHECK(std::fabs(read_float_at(buffer, 4) - 0.2158605f) < 1.0e-5f);
    CHECK(std::fabs(read_float_at(buffer, 8) - 0.2158605f) < 1.0e-5f);
    CHECK_EQ(read_float_at(buffer, 12), 0.25f);

    const tc_uniform_value linear =
        uniform_color("u_linear", TC_UNIFORM_LINEAR_COLOR, 4.0f, 0.5f, -2.0f, 0.75f);
    REQUIRE(termin::pack_material_uniform_value_to_std140_field(linear, "Vec4", buffer.data()));
    CHECK_EQ(read_float_at(buffer, 0), 4.0f);
    CHECK_EQ(read_float_at(buffer, 4), 0.5f);
    CHECK_EQ(read_float_at(buffer, 8), -2.0f);
    CHECK_EQ(read_float_at(buffer, 12), 0.75f);
}

TEST_CASE("material UBO LinearColor and Vec4 preserve literal values including HDR") {
    std::array<uint8_t, 16> buffer{};
    const tc_uniform_value linear = uniform_color("u_linear", TC_UNIFORM_LINEAR_COLOR, 4.0f, 0.5f, -2.0f, 0.5f);
    const tc_uniform_value vec4 = uniform_color("u_vec4", TC_UNIFORM_VEC4, 0.5f, 0.5f, 0.5f, 0.5f);

    REQUIRE(termin::pack_material_uniform_value_to_std140_field(linear, "LinearColor", buffer.data()));
    CHECK_EQ(read_float_at(buffer, 0), 4.0f);
    CHECK_EQ(read_float_at(buffer, 4), 0.5f);
    CHECK_EQ(read_float_at(buffer, 8), -2.0f);
    CHECK_EQ(read_float_at(buffer, 12), 0.5f);

    REQUIRE(termin::pack_material_uniform_value_to_std140_field(vec4, "Vec4", buffer.data()));
    CHECK_EQ(read_float_at(buffer, 0), 0.5f);
}

TEST_CASE("material UBO color fields reject cross-kind and legacy Color values") {
    std::array<uint8_t, 16> buffer{};
    buffer.fill(0xCD);
    const tc_uniform_value srgb = uniform_color("u_color", TC_UNIFORM_SRGB_COLOR, 0.5f, 0.5f, 0.5f, 0.5f);
    const tc_uniform_value linear = uniform_color("u_color", TC_UNIFORM_LINEAR_COLOR, 0.5f, 0.5f, 0.5f, 0.5f);
    const tc_uniform_value vec4 = uniform_color("u_color", TC_UNIFORM_VEC4, 0.5f, 0.5f, 0.5f, 0.5f);

    captured_log.clear();
    tc_log_set_callback(capture_log);
    CHECK(!termin::pack_material_uniform_value_to_std140_field(srgb, "LinearColor", buffer.data()));
    CHECK(!termin::pack_material_uniform_value_to_std140_field(linear, "SrgbColor", buffer.data()));
    CHECK(!termin::pack_material_uniform_value_to_std140_field(vec4, "Color", buffer.data()));
    tc_log_set_callback(nullptr);

    CHECK_EQ(buffer[0], 0xCD);
    CHECK(captured_log.find("u_color") != std::string::npos);
    CHECK(captured_log.find("incompatible") != std::string::npos);
}

namespace {
    struct MaterialPackingFixture {
        tc_material_phase phase{};
        tc_shader shader{};
        tc_material_ubo_entry authored{};
        tc_shader_resource_field reflected{};
        tc_shader_resource_binding binding{};
        tgfx::FrameDataCache cache;

        MaterialPackingFixture() {
            phase.uniform_count = 1;
            phase.uniforms[0] = uniform_float("u_value", 0.25f);
            std::snprintf(authored.name, sizeof(authored.name), "u_value");
            std::snprintf(authored.property_type, sizeof(authored.property_type), "Float");
            authored.size = 4;
            shader.material_ubo_entries = &authored;
            shader.material_ubo_entry_count = 1;
            shader.material_ubo_block_size = 16;
            std::snprintf(reflected.name, sizeof(reflected.name), "u_value");
            std::snprintf(reflected.type, sizeof(reflected.type), "Float");
            reflected.size = 4;
            std::snprintf(binding.name, sizeof(binding.name), TC_SHADER_RESOURCE_MATERIAL);
            binding.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
            binding.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
            binding.fields = &reflected;
            binding.field_count = 1;
            binding.size = 16;
            shader.resource_bindings = &binding;
            shader.resource_binding_count = 1;
        }

        std::span<const uint8_t> pack() {
            return termin::pack_material_phase_uniforms(&phase, &shader, cache);
        }
    };

    float packed_float(std::span<const uint8_t> bytes, size_t offset) {
        float value = 0;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    }
}

TEST_CASE("material packing reuses bytes and observes same-frame public uniform edits") {
    MaterialPackingFixture fixture;
    const auto first = fixture.pack();
    REQUIRE_EQ(first.size(), 16u);
    CHECK_EQ(packed_float(first, 0), 0.25f);
    CHECK_EQ(fixture.pack().data(), first.data());
    fixture.phase.uniforms[0].data.f = 0.75f;
    CHECK_EQ(packed_float(fixture.pack(), 0), 0.75f);
    fixture.phase.uniform_count = 0;
    CHECK_EQ(packed_float(fixture.pack(), 0), 0.0f);
    fixture.phase.uniform_count = 1;
    std::snprintf(fixture.phase.uniforms[0].name, sizeof(fixture.phase.uniforms[0].name), "u_other");
    CHECK_EQ(packed_float(fixture.pack(), 0), 0.0f);
}

TEST_CASE("two views sample a shared material at packing but retain separate inline draw values") {
    tc_material_init();
    {
        MaterialPackingFixture fixture;
        auto owner = termin::TcMaterial::create("two-views");
        auto edit = owner.edit();
        REQUIRE(edit.add_phase(tc_shader_handle_invalid(), "opaque", 0));
        REQUIRE(edit.commit());
        const auto version = owner.version();
        const auto first = owner.read();
        const auto second = owner.read();
        tc_render_item items[2]{};
        items[0].material_phase = first.default_phase();
        items[1].material_phase = second.default_phase();
        REQUIRE(items[0].material_phase);
        REQUIRE(items[0].material_phase == items[1].material_phase);

        auto pack = [&](const tc_render_item& item) {
            return termin::pack_material_phase_uniforms(item.material_phase, &fixture.shader, fixture.cache);
        };
        float value = 0.25f;
        REQUIRE(owner.set_uniform_float("u_value", value));
        REQUIRE(termin::set_render_item_inline_uniform(items[0], "view", &value, sizeof(value)));
        const auto bytes = pack(items[0]);
        REQUIRE_EQ(bytes.size(), 16u);
        // The frame cache can reuse this storage on the next pack. Model the
        // synchronous copy into the first view's constant buffer.
        std::array<uint8_t, 16> submitted{};
        std::memcpy(submitted.data(), bytes.data(), bytes.size());
        value = 0.75f;
        REQUIRE(owner.set_uniform_float("u_value", value));
        REQUIRE(termin::set_render_item_inline_uniform(items[1], "view", &value, sizeof(value)));
        CHECK_EQ(owner.version(), version);
        CHECK_EQ(read_float_at(submitted, 0), 0.25f);
        for (const auto& item : items) {
            const auto current = pack(item);
            REQUIRE_EQ(current.size(), 16u);
            CHECK_EQ(packed_float(current, 0), 0.75f);
        }
        CHECK_EQ(packed_float(items[0].inline_uniform.data, 0), 0.25f);
        CHECK_EQ(packed_float(items[1].inline_uniform.data, 0), 0.75f);
    }
    tc_material_shutdown();
}

TEST_CASE("material packing detects authored layout edits without shader version changes") {
    MaterialPackingFixture fixture;
    REQUIRE_EQ(fixture.pack().size(), 16u);
    fixture.authored.offset = 8;
    const auto moved = fixture.pack();
    REQUIRE_EQ(moved.size(), 16u);
    CHECK_EQ(packed_float(moved, 0), 0.0f);
    CHECK_EQ(packed_float(moved, 8), 0.25f);
    fixture.shader.material_ubo_block_size = 32;
    CHECK_EQ(fixture.pack().size(), 32u);
    fixture.authored.offset = 31;
    CHECK(fixture.pack().empty());
    fixture.authored.offset = 4;
    CHECK_EQ(packed_float(fixture.pack(), 4), 0.25f);
    fixture.shader.material_ubo_entry_count = 0;
    fixture.shader.resource_binding_count = 0;
    CHECK(fixture.pack().empty());
}

TEST_CASE("material packing detects reflected layout and type edits without version changes") {
    MaterialPackingFixture fixture;
    fixture.shader.material_ubo_entry_count = 0;
    fixture.shader.material_ubo_block_size = 0;
    REQUIRE_EQ(fixture.pack().size(), 16u);
    fixture.reflected.offset = 4;
    const auto moved = fixture.pack();
    CHECK_EQ(packed_float(moved, 0), 0.0f);
    CHECK_EQ(packed_float(moved, 4), 0.25f);
    std::snprintf(fixture.reflected.type, sizeof(fixture.reflected.type), "Vec3");
    CHECK(fixture.pack().empty());
    std::snprintf(fixture.reflected.type, sizeof(fixture.reflected.type), "Float");
    fixture.binding.size = 32;
    CHECK_EQ(fixture.pack().size(), 32u);
    fixture.shader.version++;
    CHECK_EQ(packed_float(fixture.pack(), 4), 0.25f);
}

TEST_CASE("material packing retains color conversion and observes type changes") {
    MaterialPackingFixture fixture;
    std::snprintf(fixture.authored.property_type, sizeof(fixture.authored.property_type), "Vec4");
    fixture.authored.size = 16;
    fixture.phase.uniforms[0] = uniform_color("u_value", TC_UNIFORM_SRGB_COLOR, 0.5f, 0.5f, 0.5f, 1.0f);
    const auto srgb = fixture.pack();
    REQUIRE_EQ(srgb.size(), 16u);
    CHECK(std::abs(packed_float(srgb, 0) - 0.21404114f) < 0.000001f);
    fixture.phase.uniforms[0] = uniform_color("u_value", TC_UNIFORM_LINEAR_COLOR, 0.5f, 0.5f, 0.5f, 1.0f);
    CHECK_EQ(packed_float(fixture.pack(), 0), 0.5f);
}

TEST_CASE("frame data cache verifies bytes and segment boundaries despite identical hints") {
    tgfx::FrameDataCache cache;
    const uint8_t domain_a = 0, domain_b = 0;
    uint8_t source[] = {1, 2, 3, 4};
    const tgfx::FrameDataInput inputs[] = {{source, 2}, {source + 2, 2}};
    cache.store(&domain_a, 123, inputs, {7});
    REQUIRE_EQ(cache.find(&domain_a, 123, inputs).size(), 1u);
    CHECK_EQ(cache.find(&domain_a, 123, inputs)[0], 7);
    CHECK(cache.find(&domain_b, 123, inputs).empty());
    const tgfx::FrameDataInput other_boundaries[] = {{source, 1}, {source + 1, 3}};
    CHECK(cache.find(&domain_a, 123, other_boundaries).empty());
    source[0] = 9;
    CHECK(cache.find(&domain_a, 123, inputs).empty());
    cache.store(&domain_a, 123, inputs, {8});
    CHECK_EQ(cache.find(&domain_a, 123, inputs)[0], 8);
    source[0] = 1;
    CHECK(cache.find(&domain_a, 123, inputs).empty());
    cache.clear();
    CHECK(cache.find(&domain_a, 123, inputs).empty());
}
