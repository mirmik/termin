#include "tgfx2/tc_texture_upload.hpp"

#include "../resources/tc_texture_upload_internal.h"
#include "tgfx2/float16.hpp"
#include "tgfx2/pixel_format_utils.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <limits>

extern "C" {
#include "tcbase/tc_log.h"
}

namespace tgfx {
    namespace {

        const char* texture_name(const tc_texture* texture) {
            if (!texture)
                return "<null>";
            return texture->name ? texture->name : texture->uuid;
        }

        // All sRGB inputs are bytes, including the quantized output from
        // the previous level. Evaluate the exact transfer function once.
        const auto srgb_to_linear = [] {
            std::array<float, 256> table{};
            for (size_t i = 0; i < table.size(); ++i) {
                const float value = static_cast<float>(i) / 255.0f;
                table[i] = value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
            }
            return table;
        }();

        float linear_to_srgb(float value) {
            value = std::clamp(value, 0.0f, 1.0f);
            return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
        }

        uint32_t channel_count(PixelFormat format) {
            switch (format) {
            case PixelFormat::R8_UNorm:
            case PixelFormat::R16F:
            case PixelFormat::R32F:
                return 1;
            case PixelFormat::RG8_UNorm:
            case PixelFormat::RG16F:
            case PixelFormat::RG32F:
                return 2;
            case PixelFormat::RGB8_UNorm:
                return 3;
            case PixelFormat::RGBA8_UNorm:
            case PixelFormat::BGRA8_UNorm:
            case PixelFormat::RGBA8_sRGB:
            case PixelFormat::BGRA8_sRGB:
            case PixelFormat::RGBA16F:
            case PixelFormat::RGBA32F:
                return 4;
            default:
                return 0;
            }
        }

        bool is_u8_format(PixelFormat format) {
            switch (format) {
            case PixelFormat::R8_UNorm:
            case PixelFormat::RG8_UNorm:
            case PixelFormat::RGB8_UNorm:
            case PixelFormat::RGBA8_UNorm:
            case PixelFormat::BGRA8_UNorm:
            case PixelFormat::RGBA8_sRGB:
            case PixelFormat::BGRA8_sRGB:
                return true;
            default:
                return false;
            }
        }

        bool is_f16_format(PixelFormat format) {
            return format == PixelFormat::R16F || format == PixelFormat::RG16F || format == PixelFormat::RGBA16F;
        }

        bool is_f32_format(PixelFormat format) {
            return format == PixelFormat::R32F || format == PixelFormat::RG32F || format == PixelFormat::RGBA32F;
        }

        enum class Channels { Linear8, Srgb8, Float16, Float32 };

        float read_channel(const uint8_t* pixel, Channels kind, uint32_t channel) {
            if (kind == Channels::Srgb8 && channel < 3u)
                return srgb_to_linear[pixel[channel]];
            if (kind == Channels::Linear8 || kind == Channels::Srgb8)
                return static_cast<float>(pixel[channel]) / 255.0f;
            if (kind == Channels::Float16) {
                uint16_t value = 0;
                std::memcpy(&value, pixel + channel * sizeof(value), sizeof(value));
                return half_to_float(value);
            }
            float value = 0.0f;
            std::memcpy(&value, pixel + channel * sizeof(value), sizeof(value));
            return value;
        }

        void write_channel(uint8_t* pixel, Channels kind, uint32_t channel, float value) {
            if (kind == Channels::Linear8 || kind == Channels::Srgb8) {
                if (kind == Channels::Srgb8 && channel < 3u) {
                    value = linear_to_srgb(value);
                }
                pixel[channel] = static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
                return;
            }
            if (kind == Channels::Float16) {
                const uint16_t half = float_to_half(value);
                std::memcpy(pixel + channel * sizeof(half), &half, sizeof(half));
                return;
            }
            std::memcpy(pixel + channel * sizeof(value), &value, sizeof(value));
        }

        bool downsample_level(PixelFormat format,
                              uint32_t source_width,
                              uint32_t source_height,
                              std::span<const uint8_t> source,
                              std::span<uint8_t> destination) {
            const uint32_t channels = channel_count(format);
            const uint32_t bytes_per_pixel = pixel_format_byte_size(format);
            if (channels == 0 || bytes_per_pixel == 0 ||
                (!is_u8_format(format) && !is_f16_format(format) && !is_f32_format(format))) {
                tc_log_error("build_texture_mip_chain: format '%.*s' does not support CPU mip filtering",
                             static_cast<int>(pixel_format_name(format).size()),
                             pixel_format_name(format).data());
                return false;
            }

            const auto kind = is_srgb_format(format) ? Channels::Srgb8 :
                              is_u8_format(format) ? Channels::Linear8 :
                              is_f16_format(format) ? Channels::Float16 : Channels::Float32;
            const uint32_t destination_width = std::max(1u, source_width / 2u);
            const uint32_t destination_height = std::max(1u, source_height / 2u);

            for (uint32_t y = 0; y < destination_height; ++y) {
                for (uint32_t x = 0; x < destination_width; ++x) {
                    float sums[4] = {};
                    uint32_t sample_count = 0;
                    const uint32_t source_y_begin = uint64_t(y) * source_height / destination_height;
                    const uint32_t source_y_end = uint64_t(y + 1u) * source_height / destination_height;
                    const uint32_t source_x_begin = uint64_t(x) * source_width / destination_width;
                    const uint32_t source_x_end = uint64_t(x + 1u) * source_width / destination_width;
                    for (uint32_t sy = source_y_begin; sy < source_y_end; ++sy) {
                        for (uint32_t sx = source_x_begin; sx < source_x_end; ++sx) {
                            const uint8_t* source_pixel =
                                source.data() + (static_cast<size_t>(sy) * source_width + sx) * bytes_per_pixel;
                            for (uint32_t channel = 0; channel < channels; ++channel) {
                                sums[channel] += read_channel(source_pixel, kind, channel);
                            }
                            ++sample_count;
                        }
                    }
                    uint8_t* destination_pixel =
                        destination.data() + (static_cast<size_t>(y) * destination_width + x) * bytes_per_pixel;
                    for (uint32_t channel = 0; channel < channels; ++channel) {
                        write_channel(
                            destination_pixel, kind, channel, sums[channel] / static_cast<float>(sample_count));
                    }
                }
            }
            return true;
        }

        void expand_rgb(const tc_texture& texture, uint8_t* output) {
            const size_t count = static_cast<size_t>(texture.width) * texture.height;
            const auto* source = static_cast<const uint8_t*>(texture.data);
            if (texture.format == TC_TEXTURE_RGB8) {
                for (size_t i = 0; i < count; ++i) {
                    std::memcpy(output + i * 4, source + i * 3, 3);
                    output[i * 4 + 3] = 0xff;
                }
            } else {
                for (size_t i = 0; i < count; ++i) {
                    std::memcpy(output + i * 8, source + i * 6, 6);
                    output[i * 8 + 6] = 0;
                    output[i * 8 + 7] = 0x3c;
                }
            }
        }

    } // namespace

    uint32_t texture_mip_level_count(uint32_t width, uint32_t height) {
        if (width == 0 || height == 0)
            return 0;
        uint32_t levels = 1;
        while (width > 1 || height > 1) {
            width = std::max(1u, width / 2u);
            height = std::max(1u, height / 2u);
            ++levels;
        }
        return levels;
    }

    bool build_texture_mip_chain(PixelFormat format,
                                 uint32_t width,
                                 uint32_t height,
                                 std::span<const uint8_t> base_level,
                                 std::vector<std::vector<uint8_t>>& out_levels) {
        out_levels.clear();
        const uint32_t bytes_per_pixel = pixel_format_byte_size(format);
        if (width == 0 || height == 0 || bytes_per_pixel == 0) {
            tc_log_error("build_texture_mip_chain: invalid texture extent or format");
            return false;
        }
        if (static_cast<size_t>(width) >
            std::numeric_limits<size_t>::max() / static_cast<size_t>(height) / bytes_per_pixel) {
            tc_log_error("build_texture_mip_chain: texture byte size overflows size_t");
            return false;
        }
        const size_t expected_size = static_cast<size_t>(width) * height * bytes_per_pixel;
        if (base_level.size() != expected_size) {
            tc_log_error(
                "build_texture_mip_chain: base level has %zu bytes, expected %zu", base_level.size(), expected_size);
            return false;
        }

        out_levels.emplace_back(base_level.begin(), base_level.end());
        while (width > 1 || height > 1) {
            std::vector<uint8_t> next(static_cast<size_t>(std::max(1u, width / 2)) *
                                      std::max(1u, height / 2) * bytes_per_pixel);
            if (!downsample_level(format,
                                  width,
                                  height,
                                  std::span<const uint8_t>(out_levels.back().data(), out_levels.back().size()),
                                  next)) {
                out_levels.clear();
                return false;
            }
            out_levels.push_back(std::move(next));
            width = std::max(1u, width / 2u);
            height = std::max(1u, height / 2u);
        }
        return true;
    }

    bool prepare_tc_texture_upload(const tc_texture* texture, TcTextureUpload& out_upload) {
        out_upload = {};
        tc_texture_upload prepared{};
        if (!tc_texture_build_levels(texture, &prepared))
            return false;
        // The standalone conversion API owns its result, including level zero.
        std::unique_ptr<tc_texture_level, decltype(&std::free)> guard(
            const_cast<tc_texture_level*>(prepared.levels), &std::free);
        out_upload.format = pixel_format_for_tc_texture(prepared.format,
                                                       static_cast<tc_texture_encoding>(texture->encoding));
        for (uint32_t i = 0; i < prepared.count; ++i) {
            const auto& level = prepared.levels[i];
            out_upload.levels.emplace_back(level.data, level.data + level.size);
        }
        return true;
    }

} // namespace tgfx

extern "C" bool tc_texture_build_levels(const tc_texture* texture, tc_texture_upload* upload) {
    using namespace tgfx;
    const uint32_t count = texture && texture->mipmap ? texture_mip_level_count(texture->width, texture->height) : 1;
    if (!texture || !texture->data || !count || !tc_texture_data_size(texture)) {
        tc_log_error("tc_texture_build_levels: invalid base level for '%s'", texture_name(texture));
        return false;
    }
    const auto source = static_cast<tc_texture_format>(texture->format);
    const auto format = source == TC_TEXTURE_RGB8 ? TC_TEXTURE_RGBA8 :
                        source == TC_TEXTURE_RGB16F ? TC_TEXTURE_RGBA16F : source;
    const auto gpu_format = pixel_format_for_tc_texture(format, static_cast<tc_texture_encoding>(texture->encoding));
    if (gpu_format == PixelFormat::Undefined) {
        tc_log_error("tc_texture_build_levels: unsupported format/encoding %u/%u for '%s'",
                     unsigned(source), unsigned(texture->encoding), texture_name(texture));
        return false;
    }

    // The table and all derived pixels occupy one block. Native base levels
    // borrow the immutable image bytes, also shared by sampler-only revisions.
    const size_t table_size = sizeof(tc_texture_level) * count;
    size_t total = table_size;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t bytes = tc_texture_byte_size(std::max(1u, texture->width >> i),
                                                  std::max(1u, texture->height >> i), format);
        if (!bytes || bytes > PTRDIFF_MAX - total) {
            tc_log_error("tc_texture_build_levels: invalid size for '%s'", texture_name(texture));
            return false;
        }
        if (i || format != source)
            total += bytes;
    }
    auto* levels = static_cast<tc_texture_level*>(std::malloc(total));
    if (!levels) {
        tc_log_error("tc_texture_build_levels: cannot allocate %zu bytes for '%s'", total, texture_name(texture));
        return false;
    }
    auto* next = reinterpret_cast<uint8_t*>(levels) + table_size;
    uint32_t width = texture->width, height = texture->height;
    const size_t base_size = tc_texture_byte_size(width, height, format);
    if (format != source) {
        expand_rgb(*texture, next);
        levels[0] = {next, base_size};
        next += base_size;
    } else {
        levels[0] = {static_cast<const uint8_t*>(texture->data), base_size};
    }
    for (uint32_t i = 1; i < count; ++i) {
        const auto& previous = levels[i - 1];
        const uint32_t w = std::max(1u, width / 2), h = std::max(1u, height / 2);
        const size_t bytes = tc_texture_byte_size(w, h, format);
        if (!downsample_level(gpu_format, width, height, {previous.data, previous.size}, {next, bytes})) {
            std::free(levels);
            return false;
        }
        levels[i] = {next, bytes};
        next += bytes;
        width = w;
        height = h;
    }
    *upload = {levels, count, format, total - table_size};
    return true;
}
