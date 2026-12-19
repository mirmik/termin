#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>

#include <tcbase/tc_log.hpp>
#include <tgfx2/i_render_device.hpp>

namespace termin {
    struct LightmapParams;
    struct SkyVisibilityParams;
}

namespace termin::detail {

    // Passes own the images. A device only helps passes find one another's
    // live uploads. All operations, including last release, are serialized
    // with use and teardown of that device.
    template <class Params> struct LightingTexture {
        static_assert(std::is_same_v<Params, SkyVisibilityParams> || std::is_same_v<Params, LightmapParams>);
        struct Cache {
            static constexpr auto cache_key = std::is_same_v<Params, SkyVisibilityParams>
                                                ? "termin.render_passes.sky_visibility.v2"
                                                : "termin.render_passes.lightmap.v1";
            std::map<uint64_t, std::weak_ptr<LightingTexture>> versions;

            std::shared_ptr<LightingTexture> find(uint64_t revision) const {
                const auto it = versions.find(revision);
                return it == versions.end() ? nullptr : it->second.lock();
            }
        };

        tgfx::IRenderDevice& device;
        std::weak_ptr<const void> lifetime;
        uint64_t revision;
        std::shared_ptr<Cache> cache;
        tgfx::TextureHandle texture{};
        tgfx::SamplerHandle sampler{};
        Params params{};

        LightingTexture(tgfx::IRenderDevice& owner, uint64_t version)
            : device(owner), lifetime(owner.lifetime_token()), revision(version) {}
        LightingTexture(const LightingTexture&) = delete;
        LightingTexture& operator=(const LightingTexture&) = delete;

        ~LightingTexture() {
            if (cache)
                cache->versions.erase(revision);
            if (texture && !lifetime.expired())
                device.destroy(texture);
        }

        bool belongs_to(const tgfx::IRenderDevice& owner) const {
            return !lifetime.expired() && &device == &owner;
        }

        static std::shared_ptr<LightingTexture> upload(tgfx::IRenderDevice& device, uint64_t revision,
                                                       std::shared_ptr<Cache> cache, const Params& params,
                                                       const tgfx::TextureDesc& desc, std::span<const uint8_t> pixels) {
            auto image = std::make_shared<LightingTexture>(device, revision);
            image->params = params;
            tgfx::SamplerDesc linear;
            linear.address_u = linear.address_v = tgfx::AddressMode::ClampToEdge;
            image->sampler = device.ensure_sampler(linear); // borrowed from device
            if (!image->sampler) {
                tc::Log::error("[%s] failed to obtain a linear sampler", Cache::cache_key);
                return {};
            }
            image->texture = device.create_texture(desc);
            if (!image->texture) {
                tc::Log::error("[%s] failed to create %u x %u atlas", Cache::cache_key, desc.width, desc.height);
                return {};
            }
            try {
                device.upload_texture(image->texture, pixels);
            } catch (...) {
                tc::Log::error("[%s] failed to upload the atlas", Cache::cache_key);
                throw;
            }
            if (cache) {
                cache->versions[revision] = image;
                image->cache = std::move(cache);
            }
            return image;
        }
    };

} // namespace termin::detail
