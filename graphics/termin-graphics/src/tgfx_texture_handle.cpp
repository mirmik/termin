#include <algorithm>
#include <cstring>
#include <tcbase/tc_log.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

namespace termin {

    bool
    TcTexture::set_filters(tc_sampler_filter min_filter, tc_sampler_filter mag_filter, tc_sampler_filter mip_filter) {
        const auto valid_filter = [](tc_sampler_filter value) {
            return value == TC_SAMPLER_FILTER_NEAREST || value == TC_SAMPLER_FILTER_LINEAR;
        };
        if (!valid_filter(min_filter) || !valid_filter(mag_filter) || !valid_filter(mip_filter)) {
            tc::Log::error("TcTexture::set_filters: invalid sampler filter");
            return false;
        }
        auto current = read();
        if (is_pinned() || !current)
            return false;
        tc_sampler_desc value = current->sampler;
        value.min_filter = static_cast<uint8_t>(min_filter);
        value.mag_filter = static_cast<uint8_t>(mag_filter);
        value.mip_filter = static_cast<uint8_t>(mip_filter);
        return tc_texture_set_sampler_if_current(handle, current->revision, &value);
    }

    bool TcTexture::set_wraps(tc_sampler_address u, tc_sampler_address v, tc_sampler_address w) {
        const auto valid_address = [](tc_sampler_address value) {
            return value == TC_SAMPLER_ADDRESS_REPEAT || value == TC_SAMPLER_ADDRESS_MIRRORED_REPEAT ||
                   value == TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE || value == TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER;
        };
        if (!valid_address(u) || !valid_address(v) || !valid_address(w)) {
            tc::Log::error("TcTexture::set_wraps: invalid sampler address mode");
            return false;
        }
        auto current = read();
        if (is_pinned() || !current)
            return false;
        tc_sampler_desc value = current->sampler;
        value.address_u = static_cast<uint8_t>(u);
        value.address_v = static_cast<uint8_t>(v);
        value.address_w = static_cast<uint8_t>(w);
        return tc_texture_set_sampler_if_current(handle, current->revision, &value);
    }

    TcTexture TcTexture::from_data(const TcTextureCreateInfo& info) {
        const TexturePixelDataView& pixels = info.pixels;
        if (!tc_texture_validate_pixel_data(&pixels, nullptr))
            return {};

        const tc_texture_desc desc{pixels,
                                   info.name.empty() ? nullptr : info.name.c_str(),
                                   info.source_path.empty() ? nullptr : info.source_path.c_str(),
                                   tgfx::to_tc_texture_encoding(info.encoding),
                                   info.transform.flip_x,
                                   info.transform.flip_y,
                                   info.transform.transpose,
                                   info.mipmap,
                                   info.sampler};
        if (info.uuid_hint.empty() && !info.content_uuid)
            return adopt(tc_texture_create_with_data(nullptr, &desc));

        char uuid_buf[40];
        const char* final_uuid = info.uuid_hint.c_str();
        if (info.content_uuid) {
            if (!info.uuid_hint.empty()) {
                tc::Log::error("TcTexture::from_data: uuid and content_uuid are mutually exclusive");
                return {};
            }
            tc_texture_compute_uuid(pixels.data,
                                    pixels.size_bytes,
                                    pixels.width,
                                    pixels.height,
                                    pixels.channels,
                                    desc.encoding,
                                    uuid_buf);
            final_uuid = uuid_buf;
        }
        TcTexture result = adopt(tc_texture_declare(final_uuid, nullptr));
        if (!result.is_valid())
            return {};
        if (!tc_texture_publish(result.handle, result.revision(), &desc)) {
            tc::Log::error("TcTexture::from_data: cannot publish texture '%s'", final_uuid);
            return {};
        }
        return result;
    }

    std::string TcTexture::uuid() const {
        if (pinned_)
            return pinned_->uuid;
        tc_texture_info info{};
        return tc_texture_get_info(handle, &info) ? info.uuid : "";
    }

    std::string TcTexture::name() const {
        if (pinned_)
            return pinned_->name ? pinned_->name : "";
        tc_texture_info info{};
        return tc_texture_get_info(handle, &info) && info.name ? info.name : "";
    }

    TcTexture TcTexture::white_1x1() {
        return TcTexture(tc_texture_get_white_1x1());
    }

    TcTexture TcTexture::white_1x1_srgb() {
        return TcTexture(tc_texture_get_white_1x1_srgb());
    }

    TcTexture TcTexture::normal_1x1() {
        return TcTexture(tc_texture_get_normal_1x1());
    }

    TcTexture TcTexture::dummy_shadow_1x1() {
        return TcTexture(tc_texture_get_dummy_shadow_1x1());
    }

    std::tuple<std::vector<uint8_t>, uint32_t, uint32_t> TcTexture::get_upload_data() const {
        const auto tex = read();
        if (!tex || !tex->data) {
            return {{}, 0, 0};
        }

        uint32_t w = tex->width;
        uint32_t h = tex->height;
        const size_t ch = tc_texture_format_bpp(static_cast<tc_texture_format>(tex->format));
        const size_t size = tc_texture_data_size(tex.get());
        if (size == 0) {
            tc_log_error("TcTexture::get_upload_data: invalid extent/format");
            return {{}, 0, 0};
        }

        std::vector<uint8_t> result(size);
        std::memcpy(result.data(), tex->data, size);

        // Transpose: swap width and height, rearrange pixels
        if (tex->transpose) {
            std::vector<uint8_t> transposed(size);
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w; ++x) {
                    for (uint8_t c = 0; c < ch; ++c) {
                        size_t src_idx = (static_cast<size_t>(y) * w + x) * ch + c;
                        size_t dst_idx = (static_cast<size_t>(x) * h + y) * ch + c;
                        transposed[dst_idx] = result[src_idx];
                    }
                }
            }
            result = std::move(transposed);
            std::swap(w, h);
        }

        // Flip X: mirror horizontally
        if (tex->flip_x) {
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w / 2; ++x) {
                    uint32_t x2 = w - 1 - x;
                    for (uint8_t c = 0; c < ch; ++c) {
                        size_t idx1 = (static_cast<size_t>(y) * w + x) * ch + c;
                        size_t idx2 = (static_cast<size_t>(y) * w + x2) * ch + c;
                        std::swap(result[idx1], result[idx2]);
                    }
                }
            }
        }

        // Flip Y: mirror vertically
        if (tex->flip_y) {
            for (uint32_t y = 0; y < h / 2; ++y) {
                uint32_t y2 = h - 1 - y;
                for (uint32_t x = 0; x < w; ++x) {
                    for (uint8_t c = 0; c < ch; ++c) {
                        size_t idx1 = (static_cast<size_t>(y) * w + x) * ch + c;
                        size_t idx2 = (static_cast<size_t>(y2) * w + x) * ch + c;
                        std::swap(result[idx1], result[idx2]);
                    }
                }
            }
        }

        return {std::move(result), w, h};
    }

} // namespace termin
