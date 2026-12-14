#pragma once

// TcTexture - RAII wrapper with handle-based access to tc_texture
// Uses tc_texture_handle with generation checking for safety

extern "C" {
#include <tgfx/resources/tc_texture.h>
#include <tgfx/resources/tc_texture_registry.h>
}

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <tgfx/tgfx_api.h>
#include <tuple>
#include <utility>
#include <vector>

namespace termin {

    using TexturePixelDataView = tc_texture_pixel_data;

    struct TextureTransformFlags {
        bool flip_x = false;
        bool flip_y = true;
        bool transpose = false;
    };

    struct TcTextureCreateInfo {
        TexturePixelDataView pixels{};
        TextureTransformFlags transform;
        std::string name;
        std::string source_path;
        std::string uuid_hint;
        tgfx::TextureEncoding encoding = tgfx::TextureEncoding::Linear;
        bool mipmap = false;
        tc_sampler_desc sampler = tc_sampler_desc_default();
        // Opt into a full reimport under a pixel-derived UUID instead of a fresh record.
        bool content_uuid = false;
    };

    class TcTextureRead {
        const tc_texture* data_ = nullptr;
        explicit TcTextureRead(const tc_texture* data)
            : data_(data) {}

    public:
        TcTextureRead() = default;
        static TcTextureRead read(tc_texture_handle h) {
            return TcTextureRead(tc_texture_read(h));
        }
        static TcTextureRead read_loaded(tc_texture_handle h) {
            return TcTextureRead(tc_texture_read_loaded(h));
        }
        static TcTextureRead read_for_frame(tc_texture_handle h) {
            return TcTextureRead(tc_texture_read_for_frame(h));
        }
        static TcTextureRead retain(const tc_texture* data) {
            return TcTextureRead(tc_texture_read_retain(data));
        }
        TcTextureRead(const TcTextureRead& other)
            : data_(tc_texture_read_retain(other.data_)) {}
        TcTextureRead(TcTextureRead&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        TcTextureRead& operator=(TcTextureRead other) noexcept {
            std::swap(data_, other.data_);
            return *this;
        }
        ~TcTextureRead() {
            if (data_)
                tc_texture_read_release(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        const tc_texture* get() const& {
            return data_;
        }
        const tc_texture* get() const&& = delete;
        const tc_texture* operator->() const& {
            return data_;
        }
        const tc_texture* operator->() const&& = delete;
    };

    class TGFX_API TcTexture {
        TcTextureRead pinned_;

    public:
        tc_texture_handle handle = tc_texture_handle_invalid();
        TcTexture() = default;
        explicit TcTexture(tc_texture_handle h) {
            if (tc_texture_acquire(h))
                handle = h;
        }
        static TcTexture adopt(tc_texture_handle h) {
            TcTexture result;
            result.handle = h;
            return result;
        }
        TcTexture(const TcTexture& other)
            : pinned_(other.pinned_) {
            if (other.pinned_ ? bool(pinned_)
                              : (!tc_texture_handle_is_invalid(other.handle) && tc_texture_acquire(other.handle)))
                handle = other.handle;
        }
        TcTexture(TcTexture&& other) noexcept
            : pinned_(std::move(other.pinned_)),
              handle(std::exchange(other.handle, tc_texture_handle_invalid())) {}
        TcTexture& operator=(TcTexture other) noexcept {
            std::swap(handle, other.handle);
            std::swap(pinned_, other.pinned_);
            return *this;
        }
        ~TcTexture() {
            if (!pinned_ && !tc_texture_handle_is_invalid(handle))
                tc_texture_release_handle(handle);
        }
        TcTextureRead read() const {
            return pinned_ ? pinned_ : TcTextureRead::read(handle);
        }
        TcTextureRead read_loaded() const {
            return pinned_ ? pinned_ : TcTextureRead::read_loaded(handle);
        }
        TcTextureRead read_for_frame() const {
            return pinned_ ? pinned_ : TcTextureRead::read_for_frame(handle);
        }
        bool is_pinned() const {
            return bool(pinned_);
        }
        TcTexture pinned() const {
            TcTexture result;
            result.pinned_ = read();
            if (result.pinned_)
                result.handle = handle;
            return result;
        }
        bool is_valid() const {
            return pinned_ || tc_texture_is_valid(handle);
        }
        std::string uuid() const;
        std::string name() const;
        std::string source_path() const {
            auto t = read();
            return t && t->source_path ? t->source_path : "";
        }
        uint32_t version() const {
            auto t = read();
            return t ? t->version : 0;
        }
        uint32_t revision() const {
            auto t = read();
            return t ? t->revision : 0;
        }
        uint32_t width() const {
            auto t = read();
            return t ? t->width : 0;
        }
        uint32_t height() const {
            auto t = read();
            return t ? t->height : 0;
        }
        uint8_t channels() const {
            auto t = read();
            return t ? t->channels : 0;
        }
        tgfx::TextureEncoding encoding() const {
            auto t = read();
            return t ? tgfx::from_tc_texture_encoding(static_cast<tc_texture_encoding>(t->encoding))
                     : tgfx::TextureEncoding::Linear;
        }
        size_t data_size() const {
            auto t = read();
            return tc_texture_data_size(t.get());
        }
        bool flip_x() const {
            auto t = read();
            return t && t->flip_x;
        }
        bool flip_y() const {
            auto t = read();
            return t && t->flip_y;
        }
        bool transpose() const {
            auto t = read();
            return t && t->transpose;
        }
        bool bump_version() {
            return !pinned_ && tc_texture_bump_version(handle);
        }
        bool set_encoding(tgfx::TextureEncoding value) {
            return !pinned_ && tc_texture_set_encoding(handle, tgfx::to_tc_texture_encoding(value));
        }
        bool set_data(const TexturePixelDataView& pixels,
                      const std::string& tex_name = "",
                      const std::string& src_path = "") {
            return !pinned_ && tc_texture_set_data(handle,
                                                   &pixels,
                                                   tex_name.empty() ? nullptr : tex_name.c_str(),
                                                   src_path.empty() ? nullptr : src_path.c_str());
        }
        bool set_transforms(bool fx, bool fy, bool trans) {
            return !pinned_ && tc_texture_set_transforms(handle, fx, fy, trans);
        }

        // A new editable CPU texture. An existing UUID, even a cold declaration, is rejected.
        static TcTexture create(const std::string& uuid = "") {
            return adopt(tc_texture_create(uuid.c_str()));
        }

        // A fresh record by default. An explicit or content-based UUID republishes the complete description.
        static TcTexture from_data(const TcTextureCreateInfo& info);

        // Create 1x1 white texture
        static TcTexture white_1x1();

        // Create 1x1 sRGB-encoded white texture.
        static TcTexture white_1x1_srgb();

        // Create 1x1 flat tangent-space normal texture
        static TcTexture normal_1x1();

        // Create 1x1 depth texture for sampler2DShadow placeholders (AMD compatibility)
        // Returns 1.0 (fully lit) when sampled
        static TcTexture dummy_shadow_1x1();

        // Get by UUID from registry
        static TcTexture from_uuid(const std::string& uuid) {
            tc_texture_handle h = tc_texture_find(uuid.c_str());
            if (tc_texture_handle_is_invalid(h)) {
                return TcTexture();
            }
            return TcTexture(h);
        }

        // Get or create by UUID
        static TcTexture get_or_create(const std::string& uuid) {
            return adopt(tc_texture_get_or_create(uuid.c_str()));
        }

        // Get transformed data for GPU upload
        // Returns new buffer with transforms applied, plus final width and height
        std::tuple<std::vector<uint8_t>, uint32_t, uint32_t> get_upload_data() const;

        bool sync_to_cpu() const {
            auto t = read();
            return tc_texture_sync_to_cpu(t.get());
        }
        bool set_mipmap(bool enable) {
            return !pinned_ && tc_texture_set_mipmap(handle, enable);
        }
        tc_sampler_desc sampler() const {
            auto t = read();
            return t ? t->sampler : tc_sampler_desc_default();
        }
        bool set_sampler(const tc_sampler_desc& value) {
            return !pinned_ && tc_texture_set_sampler(handle, &value);
        }

        bool set_filters(tc_sampler_filter min_filter, tc_sampler_filter mag_filter, tc_sampler_filter mip_filter);

        tc_sampler_filter min_filter() const {
            return static_cast<tc_sampler_filter>(sampler().min_filter);
        }

        tc_sampler_filter mag_filter() const {
            return static_cast<tc_sampler_filter>(sampler().mag_filter);
        }

        tc_sampler_filter mip_filter() const {
            return static_cast<tc_sampler_filter>(sampler().mip_filter);
        }

        bool set_wraps(tc_sampler_address u, tc_sampler_address v, tc_sampler_address w);

        tc_sampler_address address_u() const {
            return static_cast<tc_sampler_address>(sampler().address_u);
        }

        tc_sampler_address address_v() const {
            return static_cast<tc_sampler_address>(sampler().address_v);
        }

        tc_sampler_address address_w() const {
            return static_cast<tc_sampler_address>(sampler().address_w);
        }

        // Convenience wrap setting, preserving filters and comparison state.
        bool set_clamp(bool enable) {
            const tc_sampler_address address = enable ? TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE : TC_SAMPLER_ADDRESS_REPEAT;
            return set_wraps(address, address, address);
        }

        bool mipmap() const {
            auto t = read();
            return t && t->mipmap;
        }

        bool clamp() const {
            auto t = read();
            return t && t->sampler.address_u == TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE &&
                   t->sampler.address_v == TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE &&
                   t->sampler.address_w == TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
        }
    };

} // namespace termin
