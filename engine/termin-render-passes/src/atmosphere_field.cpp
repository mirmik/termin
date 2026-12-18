#include "atmosphere_field.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <core/tc_atmosphere.h>
#include <tcbase/tc_log.hpp>
#include <tgfx2/i_render_device.hpp>

namespace termin::atmosphere_detail {
    namespace {
        constexpr unsigned TILE_SIZE = 256;

        // Periodic value noise. Each octave wraps its lattice before hashing
        // so the bilinear filter sees a continuous field across the tile seam.
        float lattice(unsigned x, unsigned y, unsigned period, uint32_t seed) {
            uint32_t bits = ((x % period) + (y % period) * period) ^ seed;
            bits = (bits ^ (bits >> 16)) * 0x7feb352du;
            bits = (bits ^ (bits >> 15)) * 0x846ca68bu;
            bits ^= bits >> 16;
            return float(bits >> 8) * (1.0f / 16777216.0f);
        }

        float octave(float u, float v, unsigned period, uint32_t seed) {
            float x = u * period, y = v * period;
            const auto ix = unsigned(x), iy = unsigned(y);
            x -= ix;
            y -= iy;
            const float dx = x * x * (3 - 2 * x);
            const float dy = y * y * (3 - 2 * y);
            const auto row = [&](unsigned j) {
                return std::lerp(lattice(ix, j, period, seed), lattice(ix + 1, j, period, seed), dx);
            };
            return std::lerp(row(iy), row(iy + 1), dy);
        }

        std::vector<uint8_t> make_tile() {
            std::vector<uint8_t> bytes(TILE_SIZE * TILE_SIZE * 2);
            for (unsigned y = 0; y < TILE_SIZE; ++y) {
                for (unsigned x = 0; x < TILE_SIZE; ++x) {
                    const float u = (float(x) + 0.5f) / TILE_SIZE;
                    const float v = (float(y) + 0.5f) / TILE_SIZE;
                    for (unsigned channel = 0; channel < 2; ++channel) {
                        float sum = 0;
                        for (unsigned i = 0; i < 5; ++i) {
                            const auto seed = (1 + channel * 5 + i) * 0x9e3779b9u;
                            sum += float(16 >> i) * octave(u, v, 4 << i, seed);
                        }
                        bytes[(y * TILE_SIZE + x) * 2 + channel] = uint8_t(std::lround(sum * (255.0f / 31.0f)));
                    }
                }
            }
            return bytes;
        }

        Layer layer_params(const tc_cloud_layer& layer, double time) {
            const double scale = layer.noise_scale;
            const auto shift = [&](int axis) {
                // Reduce the clock by a complete turn before multiplying. A
                // seek never accumulates per-frame rounding or a float clock.
                const double speed = layer.velocity[axis];
                const double travel = speed == 0 ? 0 : std::fmod(time, scale / std::abs(speed)) * speed;
                return float((std::fmod(layer.offset[axis], scale) + travel) / scale);
            };
            return {layer.bottom,
                    layer.top,
                    layer.feather,
                    layer.density,
                    1.0f / layer.noise_scale,
                    layer.coverage,
                    shift(0),
                    shift(1)};
        }

        Region region_params(const tc_atmosphere_region& region, uint32_t flags) {
            return {{region.center[0], region.center[1], region.center[2]},
                    region.feather,
                    {region.radii[0], region.radii[1], region.radii[2]},
                    flags};
        }
    } // namespace

    Field pack_field(const tc_atmosphere* a, bool extinction_only) {
        Field result{};
        if (!a)
            return result;
        if (!extinction_only)
            std::copy_n(a->scattering_color, 3, result.scattering_color);
        result.lower = layer_params(a->lower, a->time_seconds);
        result.upper = layer_params(a->upper, a->time_seconds);
        result.gap = region_params(a->gap, a->gap_layers);

        auto append = [&](const Region& region, float density, const float* color, const float* emission) {
            if (extinction_only && density == 0)
                return;
            auto& v = result.volumes[result.volume_count++];
            v.region = region;
            v.density = density;
            if (!extinction_only) {
                std::copy_n(color, 3, v.scattering);
                std::copy_n(emission, 3, v.emission);
                // Six samples per shortest radius, at most 512 along the
                // longest possible chord. The pass can request coarser steps.
                const auto& r = region.radii;
                const float extent = region.flags == TC_ATMOSPHERE_BOX ? std::hypot(r[0], r[1], r[2])
                                                                      : std::max({r[0], r[1], r[2]});
                v.min_step = std::max(std::min({r[0], r[1], r[2]}) / 6, extent / 256);
            }
        };
        if (tc_atmosphere_has_local(a))
            append(region_params(a->local_fog, TC_ATMOSPHERE_ELLIPSOID), a->local_density, a->scattering_color,
                   a->local_emission);
        for (uint32_t i = 0; i < a->volume_count; ++i) {
            const auto& v = a->volumes[i];
            Region region = region_params(v.region, v.shape);
            for (int j = 0; j < 3; ++j)
                region.center[j] = float(v.region.center[j] + a->time_seconds * v.velocity[j]);
            append(region, v.density, v.scattering_color, v.emission);
        }
        return result;
    }

    int select_sun(std::span<const Light> lights) {
        const size_t count = std::min<size_t>(lights.size(), UBO_MAX_LIGHTS);
        for (size_t i = 0; i < count; ++i) {
            if (lights[i].type == LightType::Directional && lights[i].intensity > 0)
                return int(i);
        }
        return -1;
    }

    void NoiseTile::destroy() {
        if (texture && !lifetime_.expired())
            device_->destroy(texture);
        texture = {};
        sampler = {}; // Borrowed from the device.
        device_ = nullptr;
        lifetime_.reset();
    }

    bool NoiseTile::prepare(tgfx::IRenderDevice& device) {
        if (device_ == &device && !lifetime_.expired() && texture)
            return true;
        destroy();
        device_ = &device;
        lifetime_ = device.lifetime_token();
        sampler = device.ensure_sampler({}); // Repeat and linear filtering.
        tgfx::TextureDesc desc{};
        desc.width = desc.height = TILE_SIZE;
        desc.format = tgfx::PixelFormat::RG8_UNorm;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        if (!sampler || !(texture = device.create_texture(desc))) {
            tc::Log::error("[AtmosphereField] failed to create the RG8 noise tile or its sampler");
            return false;
        }
        try {
            const auto bytes = make_tile();
            device.upload_texture(texture, bytes);
        } catch (...) {
            destroy();
            tc::Log::error("[AtmosphereField] failed to upload the RG8 noise tile");
            throw;
        }
        return true;
    }

} // namespace termin::atmosphere_detail
