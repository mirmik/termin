#pragma once

#include <core/tc_baked_lighting.h>
#include <utility>

namespace termin {

    class BakedLightingRead {
        const tc_baked_lighting* data_ = nullptr;

    public:
        BakedLightingRead() = default;
        static BakedLightingRead adopt(const tc_baked_lighting* owned) {
            BakedLightingRead read;
            read.data_ = owned;
            return read;
        }
        BakedLightingRead(const BakedLightingRead& other)
            : data_(tc_baked_lighting_read_retain(other.data_)) {}
        BakedLightingRead(BakedLightingRead&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        BakedLightingRead& operator=(BakedLightingRead other) noexcept {
            std::swap(data_, other.data_);
            return *this;
        }
        ~BakedLightingRead() {
            tc_baked_lighting_read_release(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        const tc_baked_lighting* get() const& {
            return data_;
        }
        const tc_baked_lighting* get() const&& = delete;
        const tc_sky_visibility* field() const& {
            return tc_baked_lighting_field(data_);
        }
        const tc_sky_visibility* field() const&& = delete;
    };

    class BakedLighting {
    public:
        tc_baked_lighting_handle handle = tc_baked_lighting_handle_invalid();

        BakedLighting() = default;
        explicit BakedLighting(tc_baked_lighting_handle weak) {
            if (tc_baked_lighting_acquire(weak))
                handle = weak;
        }
        static BakedLighting adopt(tc_baked_lighting_handle owned) {
            BakedLighting lighting;
            lighting.handle = owned;
            return lighting;
        }
        BakedLighting(const BakedLighting& other)
            : BakedLighting(other.handle) {}
        BakedLighting(BakedLighting&& other) noexcept
            : handle(std::exchange(other.handle, tc_baked_lighting_handle_invalid())) {}
        BakedLighting& operator=(BakedLighting other) noexcept {
            std::swap(handle, other.handle);
            return *this;
        }
        ~BakedLighting() {
            tc_baked_lighting_release(handle);
        }
        bool valid() const {
            tc_resource_record_info info{};
            return tc_baked_lighting_info(handle, &info);
        }
        BakedLightingRead read() const {
            return BakedLightingRead::adopt(tc_baked_lighting_read(handle));
        }
    };

} // namespace termin
