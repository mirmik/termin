#pragma once

// TcAnimationClip - RAII wrapper with handle-based access to tc_animation
// Uses tc_animation_handle with generation checking for safety

extern "C" {
#include "inspect/tc_inspect.h"
#include "resources/tc_animation.h"
#include "resources/tc_animation_registry.h"
}

#include <cmath>
#include <cstring>
#include <string>
#include <tcbase/tc_log.hpp>
#include <tcbase/tc_string.h>
#include <vector>

namespace termin {
    namespace animation {

        // TcAnimationClip - animation clip wrapper with registry integration
        // Stores handle (index + generation) instead of raw pointer
        class TcAnimationClip {
        public:
            tc_animation_handle handle = tc_animation_handle_invalid();

            TcAnimationClip() = default;

            explicit TcAnimationClip(tc_animation_handle h)
                : handle(h) {
                if (tc_animation* a = tc_animation_get(handle)) {
                    tc_animation_add_ref(a);
                }
            }

            TcAnimationClip(const TcAnimationClip& other)
                : handle(other.handle) {
                if (tc_animation* a = tc_animation_get(handle)) {
                    tc_animation_add_ref(a);
                }
            }

            TcAnimationClip(TcAnimationClip&& other) noexcept
                : handle(other.handle) {
                other.handle = tc_animation_handle_invalid();
            }

            TcAnimationClip& operator=(const TcAnimationClip& other) {
                if (this != &other) {
                    if (tc_animation* a = tc_animation_get(handle)) {
                        tc_animation_release(a);
                    }
                    handle = other.handle;
                    if (tc_animation* a = tc_animation_get(handle)) {
                        tc_animation_add_ref(a);
                    }
                }
                return *this;
            }

            TcAnimationClip& operator=(TcAnimationClip&& other) noexcept {
                if (this != &other) {
                    if (tc_animation* a = tc_animation_get(handle)) {
                        tc_animation_release(a);
                    }
                    handle = other.handle;
                    other.handle = tc_animation_handle_invalid();
                }
                return *this;
            }

            ~TcAnimationClip() {
                if (tc_animation* a = tc_animation_get(handle)) {
                    tc_animation_release(a);
                }
                handle = tc_animation_handle_invalid();
            }

            // Get raw C struct pointer
            tc_animation* get() const {
                return tc_animation_get(handle);
            }

            tc_animation* get_loaded() const {
                const tc_animation_handle h = handle;
                return tc_animation_ensure_loaded(h) ? tc_animation_get(h) : nullptr;
            }

            // Query
            bool is_valid() const {
                return tc_animation_is_valid(handle);
            }

            const char* uuid() const {
                tc_animation* a = get();
                return a ? a->header.uuid : "";
            }

            const char* name() const {
                tc_animation* a = get();
                return (a && a->header.name) ? a->header.name : "";
            }

            uint32_t version() const {
                tc_animation* a = get();
                return a ? a->header.version : 0;
            }

            double duration() const {
                tc_animation* a = get_loaded();
                return a ? a->duration : 0.0;
            }

            double tps() const {
                tc_animation* a = get_loaded();
                return a ? a->tps : 30.0;
            }

            size_t channel_count() const {
                tc_animation* a = get_loaded();
                return a ? a->channel_count : 0;
            }

            size_t track_count() const {
                tc_animation* a = get_loaded();
                return a ? a->track_count : 0;
            }

            bool loop() const {
                tc_animation* a = get_loaded();
                return a && a->loop;
            }

            // Read-only channel access. Payload publication goes through the
            // transactional replace APIs.
            const tc_animation_channel* get_channel(size_t index) const {
                tc_animation* a = get_loaded();
                return a ? tc_animation_get_channel(a, index) : nullptr;
            }

            const tc_animation_track* get_track(size_t index) const {
                tc_animation* a = get_loaded();
                return a ? tc_animation_get_track(a, index) : nullptr;
            }

            bool replace_tracks(const tc_animation_track_desc* tracks, size_t count) {
                tc_animation* a = get();
                return a ? tc_animation_replace_tracks(a, tracks, count) : false;
            }

            int find_channel(const char* target_name) const {
                tc_animation* a = get_loaded();
                return a ? tc_animation_find_channel(a, target_name) : -1;
            }

            // Trigger lazy load
            bool ensure_loaded() {
                return tc_animation_ensure_loaded(handle);
            }

            static bool valid_tps(double value) {
                return std::isfinite(value) && value > 0.0;
            }

            // Edit the loaded payload. Loaders publish properties and tracks together.
            bool set_tps(double value) {
                if (!valid_tps(value)) {
                    tc::Log::error("TcAnimationClip::set_tps: ticks per second must be finite and positive");
                    return false;
                }
                tc_animation* a = get_loaded();
                if (!a) {
                    tc::Log::error("TcAnimationClip::set_tps: cannot load animation clip");
                    return false;
                }
                a->tps = value;
                tc_animation_recompute_duration(a);
                return true;
            }

            bool set_loop(bool value) {
                tc_animation* a = get_loaded();
                if (!a) {
                    tc::Log::error("TcAnimationClip::set_loop: cannot load animation clip");
                    return false;
                }
                a->loop = value ? 1 : 0;
                return true;
            }

            // Recompute duration from channels
            void recompute_duration() {
                if (tc_animation* a = get()) {
                    tc_animation_recompute_duration(a);
                }
            }

            // Sample animation at time t_seconds
            // Returns vector of samples, one per channel
            std::vector<tc_channel_sample> sample(double t_seconds) const {
                tc_animation* a = get_loaded();
                if (!a || a->channel_count == 0) {
                    return {};
                }

                std::vector<tc_channel_sample> samples(a->channel_count);
                samples.resize(tc_animation_sample(a, t_seconds, samples.data()));
                return samples;
            }

            // Sample animation into preallocated buffer
            // Returns number of channels sampled
            size_t sample_into(double t_seconds, tc_channel_sample* out_samples, size_t max_count) const {
                tc_animation* a = get_loaded();
                if (!a || !out_samples || a->channel_count == 0) {
                    return 0;
                }
                if (max_count < a->channel_count) {
                    tc::Log::error("TcAnimationClip::sample_into: output capacity=%zu is smaller than channel_count=%zu",
                                   max_count,
                                   a->channel_count);
                    return 0;
                }
                return tc_animation_sample(a, t_seconds, out_samples);
            }

            // Serialize for kind registry (returns tc_value)
            tc_value serialize_to_value() const {
                tc_value d = tc_value_dict_new();
                if (!is_valid()) {
                    tc_value_dict_set(&d, "type", tc_value_string("none"));
                    return d;
                }
                tc_value_dict_set(&d, "uuid", tc_value_string(uuid()));
                tc_value_dict_set(&d, "name", tc_value_string(name()));
                tc_value_dict_set(&d, "type", tc_value_string("uuid"));
                return d;
            }

            static TcAnimationClip from_reference(const char* uuid, const char* name = nullptr) {
                if (uuid && *uuid) {
                    if (std::strlen(uuid) >= TC_UUID_SIZE) {
                        tc::Log::error("tc_animation_clip deserialize: UUID exceeds %u bytes", (unsigned)TC_UUID_SIZE - 1);
                        return {};
                    }
                    auto h = tc_animation_find(uuid);
                    if (tc_animation_handle_is_invalid(h))
                        h = tc_animation_declare(uuid, name);
                    return TcAnimationClip(h);
                }
                if (name && *name) {
                    auto h = tc_animation_find_by_name(name);
                    if (tc_animation_handle_is_invalid(h))
                        tc::Log::warn("tc_animation_clip deserialize: animation not found by name=%s", name);
                    return TcAnimationClip(h);
                }
                return {};
            }

            void deserialize_from(const tc_value* data, void* = nullptr) {
                if (data && data->type == TC_VALUE_DICT) {
                    const tc_value* uuid = tc_value_dict_get(const_cast<tc_value*>(data), "uuid");
                    const tc_value* name = tc_value_dict_get(const_cast<tc_value*>(data), "name");
                    *this = from_reference(uuid && uuid->type == TC_VALUE_STRING ? uuid->data.s : nullptr,
                                           name && name->type == TC_VALUE_STRING ? name->data.s : nullptr);
                } else {
                    *this = TcAnimationClip{};
                }
            }

            // Get by UUID from registry
            static TcAnimationClip from_uuid(const std::string& uuid) {
                tc_animation_handle h = tc_animation_find(uuid.c_str());
                if (tc_animation_handle_is_invalid(h)) {
                    return TcAnimationClip();
                }
                return TcAnimationClip(h);
            }

            // Get or create by UUID
            static TcAnimationClip get_or_create(const std::string& uuid) {
                tc_animation_handle h = tc_animation_get_or_create(uuid.c_str());
                if (tc_animation_handle_is_invalid(h)) {
                    return TcAnimationClip();
                }
                return TcAnimationClip(h);
            }

            // Create new animation
            static TcAnimationClip create(const std::string& name = "", const std::string& uuid_hint = "") {
                tc_animation_handle h =
                    uuid_hint.empty() ? tc_animation_create(nullptr) : tc_animation_get_or_create(uuid_hint.c_str());
                if (tc_animation_handle_is_invalid(h)) {
                    return TcAnimationClip();
                }

                tc_animation* a = tc_animation_get(h);
                if (a && !name.empty()) {
                    a->header.name = tc_intern_string(name.c_str());
                }

                return TcAnimationClip(h);
            }
        };

    } // namespace animation
} // namespace termin
