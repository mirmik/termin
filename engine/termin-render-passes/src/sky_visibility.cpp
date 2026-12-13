#include <termin/lighting/sky_visibility.hpp>

#include <algorithm>
#include <cstring>
#include <vector>

#include <core/tc_scene_render_state.h>
#include <tcbase/tc_log.hpp>
#include <tgfx2/float16.hpp>
#include <tgfx2/i_render_device.hpp>

namespace termin {

    SkyVisibilityAtlas::~SkyVisibilityAtlas() {
        destroy();
    }

    void SkyVisibilityAtlas::destroy() {
        if (texture_) {
            device_->destroy(texture_);
        }
        texture_ = {};
        sampler_ = {}; // Borrowed from IRenderDevice::ensure_sampler.
        params_ = {};
        revision_ = 0;
        warned_revision_ = 0;
        device_ = nullptr;
    }

    bool SkyVisibilityAtlas::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward_surface) {
        if (device_ != &device) {
            destroy();
            device_ = &device;
        }
        const uint64_t revision = field ? field->revision : 0;
        // A surface can become visible after another material has already
        // caused the pass to upload this grid.
        if (field && forward_surface && warned_revision_ != revision) {
            const auto target = device.shader_artifact_target();
            if (target == tgfx::ShaderArtifactTarget::OpenGL330 || target == tgfx::ShaderArtifactTarget::WebGL2) {
                tc::Log::warn("[SkyVisibility] Standard forward surface on %s has no free sampler for the baked grid",
                              tgfx::shader_artifact_target_name(target));
                warned_revision_ = revision;
            }
        }
        if (texture_ && revision == revision_) {
            return true;
        }

        // A neutral descriptor is still required by backends such as WebGPU
        // when the shader skips the texture read because spacing is zero.
        const uint32_t nx = field ? field->size_x : 1;
        const uint32_t ny = field ? field->size_y : 1;
        const uint32_t nz = field ? field->size_z : 1;
        const uint32_t limit = std::min(device.capabilities().max_texture_dimension_2d, 4096u);
        if (!nx || !ny || !nz || nz > (limit / nx) * (limit / ny)) {
            tc::Log::error("[SkyVisibility] %u x %u x %u grid exceeds the device's %u x %u atlas", nx, ny, nz,
                           limit, limit);
            return false;
        }
        const uint32_t rows = (nz + limit / nx - 1) / (limit / nx);
        const uint32_t columns = (nz + rows - 1) / rows;
        const bool has_indirect = field && field->indirect;
        tgfx::TextureDesc desc;
        desc.width = nx * columns;
        desc.height = ny * rows;
        desc.format = has_indirect ? tgfx::PixelFormat::RGBA16F : tgfx::PixelFormat::R8_UNorm;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        const size_t stride = has_indirect ? 4 * sizeof(uint16_t) : 1;
        std::vector<uint8_t> pixels(desc.width * desc.height * stride, has_indirect ? 0 : 255);
        SkyVisibilityStd140 params{};
        if (field) {
            std::copy_n(field->origin, 3, params.origin);
            params.spacing = field->spacing;
            params.size[0] = static_cast<float>(nx);
            params.size[1] = static_cast<float>(ny);
            params.size[2] = static_cast<float>(nz);
            params.columns = static_cast<float>(columns);
            if (has_indirect) {
                // Keep ordinary HDR data unscaled. For a very bright channel,
                // map its peak to an exactly representable finite binary16 value.
                float peak[3]{};
                for (size_t i = 0; i < nx * ny * nz * 3; i += 3) {
                    for (uint32_t c = 0; c < 3; ++c)
                        peak[c] = std::max(peak[c], field->indirect[i + c]);
                }
                for (uint32_t c = 0; c < 3; ++c)
                    params.indirect_scale[c] = std::max(1.0f, peak[c] / 32768.0f);
            }
            for (uint32_t z = 0; z < nz; ++z) {
                const uint32_t tile_offset = z / columns * ny * desc.width + z % columns * nx;
                for (uint32_t y = 0; y < ny; ++y) {
                    const uint32_t first = (z * ny + y) * nx;
                    auto* row = pixels.data() + (tile_offset + y * desc.width) * stride;
                    if (!has_indirect) {
                        std::memcpy(row, field->values + first, nx);
                        continue;
                    }
                    for (uint32_t x = 0; x < nx; ++x) {
                        const auto* rgb = field->indirect + 3 * (first + x);
                        const uint16_t rgba[] = {
                            tgfx::float_to_half(field->values[first + x] / 255.0f),
                            tgfx::float_to_half(rgb[0] / params.indirect_scale[0]),
                            tgfx::float_to_half(rgb[1] / params.indirect_scale[1]),
                            tgfx::float_to_half(rgb[2] / params.indirect_scale[2]),
                        };
                        std::memcpy(row + x * stride, rgba, sizeof(rgba));
                    }
                }
            }
        }

        tgfx::SamplerDesc linear;
        linear.address_u = linear.address_v = tgfx::AddressMode::ClampToEdge;
        sampler_ = device.ensure_sampler(linear);
        if (!sampler_) {
            tc::Log::error("[SkyVisibility] failed to obtain a linear sampler");
            return false;
        }
        const auto replacement = device.create_texture(desc);
        if (!replacement) {
            tc::Log::error("[SkyVisibility] failed to create %u x %u atlas", desc.width, desc.height);
            return false;
        }
        try {
            device.upload_texture(replacement, pixels);
        } catch (...) {
            tc::Log::error("[SkyVisibility] failed to upload the atlas");
            device.destroy(replacement);
            throw;
        }
        if (texture_) {
            device.destroy(texture_);
        }
        texture_ = replacement;
        revision_ = revision;
        params_ = params;
        return true;
    }

} // namespace termin
