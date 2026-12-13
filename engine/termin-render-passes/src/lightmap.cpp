#include <termin/lighting/lightmap.hpp>

#include <algorithm>
#include <span>
#include <vector>

#include <core/tc_scene_render_state.h>
#include <tcbase/tc_log.hpp>
#include <termin/render/material_pipeline.hpp>
#include <tgfx2/float16.hpp>
#include <tgfx2/i_render_device.hpp>

namespace termin {

    MaterialPipelinePassContract lightmapped_surface_contract(MaterialPipelinePassContract base) {
        base.debug_name += "_lightmapped";
        base.allows_authored_vertex_stage = false;
        base.fragment_composition = MaterialFragmentComposition::SurfaceConsumer;
        base.skinned_vertex_transform.reset();
        base.foliage_vertex_transform.reset();
        material_pipeline_add_lightmap_uv(base.static_vertex_transform.value(), base.vertex_output_adapter.value());
        auto& consumer = base.surface_consumer.value();
        consumer.required_fragment_input.semantics.push_back({"lightmap_uv", MaterialPipelineValueType::Float2});
        consumer.consumer_source.insert(0, "#define TERMIN_LIGHTMAPPED 1\n");
        consumer.source_identity += ":lightmap-v1";
        std::erase_if(consumer.resources, [](const auto& decl) {
            return decl.requirement.name == "sky_visibility" || decl.requirement.name == "ibl_diffuse_irradiance";
        });
        consumer.resources.push_back(material_pipeline_abi_resource_decl(
            ShaderAbiResourceId::Lightmap, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass));
        consumer.resources.push_back(material_pipeline_abi_resource_decl(
            ShaderAbiResourceId::LightmapParams, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass,
            sizeof(LightmapParams)));
        return base;
    }

    LightmapTexture::~LightmapTexture() {
        destroy();
    }

    void LightmapTexture::destroy() {
        if (texture_)
            device_->destroy(texture_);
        device_ = nullptr;
        texture_ = {};
        sampler_ = {}; // Borrowed from the device.
        params_ = {};
        revision_ = 0;
    }

    bool LightmapTexture::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field) {
        if (!field || !field->lightmap) {
            destroy();
            return true;
        }
        if (device_ == &device && texture_ && revision_ == field->revision)
            return true;

        const auto limit = std::min(device.capabilities().max_texture_dimension_2d, 4096u);
        const auto width = field->lightmap_width;
        const auto height = field->lightmap_height;
        if (!width || !height || width > limit || height > limit) {
            tc::Log::error("[Lightmap] invalid atlas size %u x %u for device limit %u", width, height, limit);
            return false;
        }
        const size_t count = static_cast<size_t>(width) * height;
        // GBA stores irradiance / pi. Preserve HDR even above binary16 range.
        LightmapParams params{};
        for (size_t i = 0; i < count; ++i) {
            for (size_t c = 0; c < 3; ++c)
                params.unpack_scale[c] = std::max(params.unpack_scale[c], field->lightmap[4 * i + c + 1]);
        }
        for (size_t c = 0; c < 3; ++c)
            params.unpack_scale[c] = std::max(1.0f, params.unpack_scale[c] / 32768.0f);
        std::vector<uint16_t> pixels(4 * count);
        for (size_t i = 0; i < count; ++i) {
            pixels[4 * i] = tgfx::float_to_half(field->lightmap[4 * i]);
            for (size_t c = 0; c < 3; ++c) {
                const auto channel = 4 * i + c + 1;
                pixels[channel] = tgfx::float_to_half(field->lightmap[channel] / params.unpack_scale[c]);
            }
        }

        tgfx::SamplerDesc linear;
        linear.address_u = linear.address_v = tgfx::AddressMode::ClampToEdge;
        const auto sampler = device.ensure_sampler(linear);
        if (!sampler) {
            tc::Log::error("[Lightmap] cannot obtain a linear sampler");
            return false;
        }
        tgfx::TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = tgfx::PixelFormat::RGBA16F;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        const auto replacement = device.create_texture(desc);
        if (!replacement) {
            tc::Log::error("[Lightmap] cannot create %u x %u atlas", width, height);
            return false;
        }
        try {
            device.upload_texture(replacement, std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(pixels.data()), pixels.size() * sizeof(uint16_t)));
        } catch (...) {
            tc::Log::error("[Lightmap] failed to upload the atlas");
            device.destroy(replacement);
            throw;
        }
        destroy();
        device_ = &device;
        texture_ = replacement;
        sampler_ = sampler;
        params_ = params;
        revision_ = field->revision;
        return true;
    }

} // namespace termin
