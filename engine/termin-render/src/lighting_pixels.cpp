#include <termin/render/lighting_pixels.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <tcbase/tc_log.hpp>
#include <tgfx2/float16.hpp>

namespace termin {

    bool pack_lightmap(const tc_sky_visibility& field, uint32_t limit, LightingPixels& out, std::stop_token stop) {
        const auto width = field.lightmap_width;
        const auto height = field.lightmap_height;
        if (!field.lightmap || !width || !height || width > limit || height > limit) {
            tc::Log::error("[Lightmap] invalid atlas size %u x %u for device limit %u", width, height, limit);
            return false;
        }
        const size_t count = static_cast<size_t>(width) * height;
        // GBA stores irradiance / pi. Preserve HDR even above binary16 range.
        auto& params = out.lightmap_params;
        params = {};
        for (size_t i = 0; i < count; ++i) {
            if ((i & 0x3fff) == 0 && stop.stop_requested())
                return false;
            for (size_t c = 0; c < 3; ++c)
                params.unpack_scale[c] = std::max(params.unpack_scale[c], field.lightmap[4 * i + c + 1]);
        }
        for (size_t c = 0; c < 3; ++c)
            params.unpack_scale[c] = std::max(1.0f, params.unpack_scale[c] / 32768.0f);
        auto& pixels = out.lightmap;
        pixels.resize(4 * count);
        for (size_t i = 0; i < count; ++i) {
            if ((i & 0x3fff) == 0 && stop.stop_requested())
                return false;
            pixels[4 * i] = tgfx::float_to_half(field.lightmap[4 * i]);
            for (size_t c = 0; c < 3; ++c) {
                const auto channel = 4 * i + c + 1;
                pixels[channel] = tgfx::float_to_half(field.lightmap[channel] / params.unpack_scale[c]);
            }
        }
        return !stop.stop_requested();
    }

    bool
    pack_sky_visibility(const tc_sky_visibility* field, uint32_t limit, LightingPixels& out, std::stop_token stop) {
        // A neutral descriptor is still required by backends such as WebGPU
        // when the shader skips the texture read because spacing is zero.
        const uint32_t nx = field ? field->size_x : 1;
        const uint32_t ny = field ? field->size_y : 1;
        const uint32_t nz = field ? field->size_z : 1;
        const uint32_t planes = field && field->sh ? 4u : 1u;
        if (!nx || !ny || !nz || nz > (limit / nx) * (limit / ny) / planes) {
            tc::Log::error("[SkyVisibility] %u x %u x %u grid with %u planes exceeds the device's %u x %u atlas",
                           nx,
                           ny,
                           nz,
                           planes,
                           limit,
                           limit);
            return false;
        }
        const uint32_t layers = nz * planes;
        const uint32_t rows = (layers + limit / nx - 1) / (limit / nx);
        uint32_t columns = (layers + rows - 1) / rows;
        const bool bsp = field && field->bsp_roots;
        const size_t node_texels = bsp ? size_t(field->bsp_node_count) * 3 : 0;
        // Keep the existing XY tiles. Append three RGBA16F texels per node,
        // widening a narrow atlas only if the extra rows would not fit.
        const uint32_t base_height = ny * rows;
        if (node_texels) {
            const size_t capacity = size_t(limit - base_height) * nx;
            if (node_texels > capacity * (limit / nx)) {
                tc::Log::error(
                    "[SkyVisibility] %u BSP nodes exceed the %u x %u atlas", field->bsp_node_count, limit, limit);
                return false;
            }
            columns = std::max(columns, uint32_t((node_texels + capacity - 1) / capacity));
        }
        const float* samples = field ? (field->sh ? field->sh : field->indirect) : nullptr;
        out.sky_width = nx * columns;
        out.sky_height = base_height + uint32_t((node_texels + out.sky_width - 1) / out.sky_width);
        const size_t stride = samples ? 4 * sizeof(uint16_t) : 1;
        auto& pixels = out.sky;
        pixels.assign(out.sky_width * out.sky_height * stride, samples ? 0 : 255);
        auto& params = out.sky_params;
        params = {};
        if (field) {
            std::copy_n(field->origin, 3, params.origin);
            params.spacing = field->spacing;
            params.size[0] = static_cast<float>(nx);
            params.size[1] = static_cast<float>(ny);
            params.size[2] = static_cast<float>(nz);
            params.columns = static_cast<float>(columns);
            params.indirect_scale[3] = bsp ? float(out.sky_height + 1) : (field->sh ? 1.0f : 0.0f);
            if (samples) {
                // Keep ordinary HDR data unscaled. For a very bright channel,
                // map its absolute peak across all planes to a finite binary16 value.
                float peak[3]{};
                for (size_t i = 0; i < nx * ny * layers * 3; i += 3) {
                    if ((i & 0x3fff) == 0 && stop.stop_requested())
                        return false;
                    for (uint32_t c = 0; c < 3; ++c)
                        peak[c] = std::max(peak[c], std::abs(samples[i + c]));
                }
                for (uint32_t c = 0; c < 3; ++c)
                    params.indirect_scale[c] = std::max(1.0f, peak[c] / 32768.0f);
            }
            // A probe shared with any masked cell must have zero normal
            // bias on *both* sides of the boundary. Mark it during DC
            // packing, then gather the eight flags when packing X.
            std::vector<uint8_t> boundary;
            uint32_t offsets[8]{};
            if (bsp) {
                const uint32_t dx = nx > 1 ? 1 : 0, dy = ny > 1 ? nx : 0, dz = nz > 1 ? nx * ny : 0;
                for (uint32_t i = 0; i < 8; ++i)
                    offsets[i] = (i & 1) * dx + ((i >> 1) & 1) * dy + (i >> 2) * dz;
                boundary.resize(size_t(nx) * ny * nz);
            }
            // Host data is probe-major. Each atlas plane contains the full
            // Z range of one coefficient, in DC, X, Y, Z order.
            for (uint32_t layer = 0; layer < layers; ++layer) {
                const uint32_t plane = layer / nz;
                const uint32_t z = layer % nz;
                const uint32_t tile_offset = layer / columns * ny * out.sky_width + layer % columns * nx;
                for (uint32_t y = 0; y < ny; ++y) {
                    if (stop.stop_requested())
                        return false;
                    const uint32_t first = (z * ny + y) * nx;
                    auto* row = pixels.data() + (tile_offset + y * out.sky_width) * stride;
                    if (!samples) {
                        std::memcpy(row, field->values + first, nx);
                        continue;
                    }
                    for (uint32_t x = 0; x < nx; ++x) {
                        const auto* rgb = samples + 3 * ((first + x) * planes + plane);
                        float metadata = plane == 0 ? field->values[first + x] / 255.0f : 0.0f;
                        if (bsp && plane < 3 && (nx == 1 || x + 1 < nx) && (ny == 1 || y + 1 < ny) &&
                            (nz == 1 || z + 1 < nz)) {
                            // All integers through 2048 are exact in binary16.
                            const auto root = field->bsp_roots[first + x];
                            if (plane == 0) {
                                if (root != 255)
                                    for (auto offset : offsets)
                                        boundary[first + x + offset] = 1;
                            } else if (plane == 1 && root == 255) {
                                uint32_t mask = 0;
                                for (uint32_t i = 0; i < 8; ++i)
                                    mask |= uint32_t(boundary[first + x + offsets[i]]) << i;
                                metadata = float(255 + mask);
                            } else if (plane == 1)
                                metadata = root < 256 ? float(root) : -float((root & 2047u) + 1);
                            else
                                metadata = float(root >> 11);
                        }
                        const uint16_t rgba[] = {
                            tgfx::float_to_half(metadata),
                            tgfx::float_to_half(rgb[0] / params.indirect_scale[0]),
                            tgfx::float_to_half(rgb[1] / params.indirect_scale[1]),
                            tgfx::float_to_half(rgb[2] / params.indirect_scale[2]),
                        };
                        std::memcpy(row + x * stride, rgba, sizeof(rgba));
                    }
                }
            }
            if (bsp) {
                auto* dst = pixels.data() + size_t(base_height) * out.sky_width * stride;
                for (uint32_t i = 0; i < field->bsp_node_count; ++i) {
                    if ((i & 0x3fff) == 0 && stop.stop_requested())
                        return false;
                    const auto& node = field->bsp_nodes[i];
                    uint16_t record[12];
                    for (int k = 0; k < 4; ++k) {
                        record[k] = tgfx::float_to_half(node.plane[k]);
                        const float residual = node.plane[k] - tgfx::half_to_float(record[k]);
                        record[4 + k] = tgfx::float_to_half(residual * 2048.0f);
                    }
                    record[8] = tgfx::float_to_half(float(node.negative & 2047u));
                    record[9] = tgfx::float_to_half(float(node.negative >> 11));
                    record[10] = tgfx::float_to_half(float(node.positive & 2047u));
                    record[11] = tgfx::float_to_half(float(node.positive >> 11));
                    std::memcpy(dst, record, sizeof(record));
                    dst += sizeof(record);
                }
            }
        }
        return !stop.stop_requested();
    }

} // namespace termin
