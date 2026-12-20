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

    bool plan_probe_atlas(std::span<const ProbeAtlasGrid> grids, uint32_t limit, ProbeAtlasLayout& out) {
        out = {};
        if (grids.empty() || grids.size() > TC_MAX_LIGHT_PROBE_VOLUMES + 1 || !limit)
            return false;
        limit = std::min(limit, 4096u);
        uint32_t min_width = 1;
        for (const auto& g : grids) {
            if (!g.width || !g.height || !g.layers || g.layers > (limit / g.width) * (limit / g.height) ||
                g.nodes > 4194304u - 256)
                return false;
            min_width = std::max(min_width, g.width);
        }
        // Width is shared, but every grid has its own pitch in XY tiles.
        // Search at most 4096 widths once per bake/version. Prefer wider
        // layouts on ties to keep Z slices on the same row when possible.
        uint32_t best = limit * limit + 1;
        for (uint32_t width = limit; width >= min_width; --width) {
            ProbeAtlasLayout candidate{};
            candidate.width = width;
            for (size_t i = 0; i < grids.size(); ++i) {
                const auto& g = grids[i];
                auto& slot = candidate.grids[i];
                slot.columns = std::min(g.layers, width / g.width);
                slot.first_row = candidate.height;
                slot.node_row = slot.first_row + (1 + (g.layers - 1) / slot.columns) * g.height;
                candidate.height = slot.node_row + (3 * g.nodes + width - 1) / width;
                if (candidate.height > limit)
                    break;
            }
            if (candidate.height <= limit && width * candidate.height < best) {
                best = width * candidate.height;
                out = candidate;
            }
        }
        return out.width != 0;
    }

    bool plan_probe_atlas(const tc_sky_visibility& field, uint32_t limit, ProbeAtlasLayout& out) {
        if (field.volume_count > TC_MAX_LIGHT_PROBE_VOLUMES || (field.volume_count && !field.volumes))
            return false;
        ProbeAtlasGrid grids[TC_MAX_LIGHT_PROBE_VOLUMES + 1]{};
        for (uint32_t i = 0; i <= field.volume_count; ++i) {
            const auto& g = i ? field.volumes[i - 1].grid : field;
            if (g.size_z > 4096u * 4096u / (g.sh ? 4u : 1u))
                return false;
            grids[i] = {g.size_x, g.size_y, g.size_z * (g.sh ? 4u : 1u), g.bsp_node_count};
        }
        return plan_probe_atlas({grids, field.volume_count + 1}, limit, out);
    }

    namespace {
        bool pack_grid(const tc_sky_visibility& field, const ProbeAtlasLayout::Placement& placement,
                       LightingPixels& out, std::stop_token stop) {
            const uint32_t nx = field.size_x, ny = field.size_y, nz = field.size_z;
            const uint32_t planes = field.sh ? 4u : 1u;
            const uint32_t layers = nz * planes;
            const uint32_t columns = placement.columns;
            const bool bsp = field.bsp_roots != nullptr;
            const float* samples = field.sh ? field.sh : field.indirect;
            const size_t stride = samples ? 4 * sizeof(uint16_t) : 1;
            auto& pixels = out.sky;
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
                const uint32_t tile_offset =
                    (placement.first_row + layer / columns * ny) * out.sky_width + layer % columns * nx;
                for (uint32_t y = 0; y < ny; ++y) {
                    if (stop.stop_requested())
                        return false;
                    const uint32_t first = (z * ny + y) * nx;
                    auto* row = pixels.data() + (tile_offset + y * out.sky_width) * stride;
                    if (!samples) {
                        std::memcpy(row, field.values + first, nx);
                        continue;
                    }
                    for (uint32_t x = 0; x < nx; ++x) {
                        const auto* rgb = samples + 3 * ((first + x) * planes + plane);
                        float metadata = plane == 0 ? field.values[first + x] / 255.0f : 0.0f;
                        if (bsp && plane < 3 && (nx == 1 || x + 1 < nx) && (ny == 1 || y + 1 < ny) &&
                            (nz == 1 || z + 1 < nz)) {
                            // All integers through 2048 are exact in binary16.
                            const auto root = field.bsp_roots[first + x];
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
                            tgfx::float_to_half(rgb[0] / out.sky_params.base.indirect_scale[0]),
                            tgfx::float_to_half(rgb[1] / out.sky_params.base.indirect_scale[1]),
                            tgfx::float_to_half(rgb[2] / out.sky_params.base.indirect_scale[2]),
                        };
                        std::memcpy(row + x * stride, rgba, sizeof(rgba));
                    }
                }
            }
            if (bsp) {
                auto* dst = pixels.data() + size_t(placement.node_row) * out.sky_width * stride;
                for (uint32_t i = 0; i < field.bsp_node_count; ++i) {
                    if ((i & 0x3fff) == 0 && stop.stop_requested())
                        return false;
                    const auto& node = field.bsp_nodes[i];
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
            return !stop.stop_requested();
        }
    } // namespace

    bool
    pack_sky_visibility(const tc_sky_visibility* field, uint32_t limit, LightingPixels& out, std::stop_token stop) {
        out.sky_params = {};
        if (!field) {
            // Backends require a valid descriptor even with sampling disabled.
            out.sky_width = out.sky_height = 1;
            out.sky.assign(1, 255);
            return limit && !stop.stop_requested();
        }
        ProbeAtlasLayout layout{};
        if (!plan_probe_atlas(*field, limit, layout)) {
            tc::Log::error("[SkyVisibility] Grid and %u local volumes exceed the %u x %u atlas",
                           field->volume_count, limit, limit);
            return false;
        }
        auto& params = out.sky_params.base;
        auto& local = out.sky_params.local;
        out.sky_width = layout.width;
        out.sky_height = layout.height;
        local.width = float(layout.width);
        local.height = float(layout.height);
        local.count = float(field->volume_count);
        const size_t stride = field->sh || field->indirect ? 4 * sizeof(uint16_t) : 1;
        out.sky.assign(size_t(layout.width) * layout.height * stride, 0);
        std::copy_n(field->origin, 3, params.origin);
        params.spacing = field->spacing;
        params.size[0] = float(field->size_x);
        params.size[1] = float(field->size_y);
        params.size[2] = float(field->size_z);
        params.columns = float(layout.grids[0].columns);
        params.indirect_scale[3] = field->bsp_roots ? float(layout.height + 1) : (field->sh ? 1.0f : 0.0f);

        // A shared RGB scale keeps both ends of a blend in the same HDR range.
        float peak[3]{};
        for (uint32_t i = 0; i <= field->volume_count; ++i) {
            const auto& grid = i ? field->volumes[i - 1].grid : *field;
            if (!grid.values || (i && (!field->sh || !field->bsp_roots || !grid.sh || !grid.bsp_roots))) {
                tc::Log::error("[SkyVisibility] Incomplete probe data for grid %u", i);
                return false;
            }
            if (i) {
                const auto& volume = field->volumes[i - 1];
                auto& dst = local.volumes[i - 1];
                std::copy_n(grid.origin, 3, dst.origin);
                dst.spacing = grid.spacing;
                dst.size[0] = float(grid.size_x);
                dst.size[1] = float(grid.size_y);
                dst.size[2] = float(grid.size_z);
                dst.columns = float(layout.grids[i].columns);
                std::copy_n(volume.lower, 3, dst.lower);
                dst.first_row = float(layout.grids[i].first_row);
                std::copy_n(volume.upper, 3, dst.upper);
                dst.blend_distance = volume.blend_distance;
            }
            if (const float* samples = grid.sh ? grid.sh : grid.indirect) {
                const size_t count = size_t(grid.size_x) * grid.size_y * grid.size_z * (grid.sh ? 12 : 3);
                for (size_t j = 0; j < count; j += 3) {
                    if ((j & 0x3fff) == 0 && stop.stop_requested())
                        return false;
                    for (uint32_t c = 0; c < 3; ++c)
                        peak[c] = std::max(peak[c], std::abs(samples[j + c]));
                }
            }
        }
        if (field->sh || field->indirect) {
            for (uint32_t c = 0; c < 3; ++c)
                params.indirect_scale[c] = std::max(1.0f, peak[c] / 32768.0f);
        }
        for (uint32_t i = 0; i <= field->volume_count; ++i) {
            const auto& grid = i ? field->volumes[i - 1].grid : *field;
            if (!pack_grid(grid, layout.grids[i], out, stop))
                return false;
        }
        return true;
    }

} // namespace termin
