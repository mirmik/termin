#include <termin/lighting/lightmap.hpp>
#include <termin/lighting/lighting_ubo.hpp>

#include "lighting_texture.hpp"

#include <algorithm>
#include <span>

#include <termin/render/material_pipeline.hpp>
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
        consumer.source_identity += ":lightmap-v2";
        // Forward already declares these. Lightmapped G-buffer draws also
        // need the world position and contact data before packing emission.
        if (std::ranges::none_of(consumer.resources, [](const auto& decl) {
                return decl.requirement.name == "lighting";
            })) {
            consumer.required_fragment_input.semantics.push_back({"world_pos", MaterialPipelineValueType::Float3});
            consumer.resources.push_back(material_pipeline_abi_resource_decl(
                ShaderAbiResourceId::Lighting, TC_SHADER_STAGE_FRAGMENT, MaterialPipelineResourceOwner::Pass,
                sizeof(LightingUBOData)));
        }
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

    using LightmapImage = detail::LightingTexture<LightmapParams>;

    LightmapTexture::~LightmapTexture() = default;

    tgfx::TextureHandle LightmapTexture::texture() const {
        return image_ && !image_->lifetime.expired() ? image_->texture : tgfx::TextureHandle{};
    }

    tgfx::SamplerHandle LightmapTexture::sampler() const {
        return image_ && !image_->lifetime.expired() ? image_->sampler : tgfx::SamplerHandle{};
    }

    const LightmapParams& LightmapTexture::params() const {
        static constexpr LightmapParams empty{};
        return image_ ? image_->params : empty;
    }

    void LightmapTexture::destroy() {
        image_.reset();
    }

    bool LightmapTexture::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field,
                                  const tc_baked_lighting* version) {
        if (!field || !field->lightmap) {
            destroy();
            return true;
        }
        if (image_ && !image_->belongs_to(device))
            destroy();
        const uint64_t revision = field->revision;
        if (image_ && image_->cache && image_->revision == revision)
            return true;
        auto cache = revision ? device.get_or_create_cache<LightmapImage::Cache>() : nullptr;
        if (cache) {
            if (auto held = cache->find(revision)) {
                image_ = std::move(held);
                return true;
            }
        }

        const auto limit = std::min(device.capabilities().max_texture_dimension_2d, 4096u);
        auto ready = tc_baked_lighting_field(version) == field ? prepared_lighting_pixels(version, limit) : nullptr;
        LightingPixels local;
        if (!ready && !pack_lightmap(*field, limit, local))
            return false;
        const auto& packed = ready ? *ready : local;
        tgfx::TextureDesc desc;
        desc.width = field->lightmap_width;
        desc.height = field->lightmap_height;
        desc.format = tgfx::PixelFormat::RGBA16F;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        const auto& pixels = packed.lightmap;
        const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(pixels.data()),
                                             pixels.size() * sizeof(uint16_t));
        auto replacement = LightmapImage::upload(device, revision, std::move(cache), packed.lightmap_params, desc, bytes);
        if (!replacement)
            return false;
        image_ = std::move(replacement);
        return true;
    }

} // namespace termin
