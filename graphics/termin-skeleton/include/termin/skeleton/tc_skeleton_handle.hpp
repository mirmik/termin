#pragma once

// TcSkeleton - RAII wrapper with handle-based access to tc_skeleton
// Uses tc_skeleton_handle with generation checking for safety

extern "C" {
#include "resources/tc_skeleton.h"
#include "resources/tc_skeleton_registry.h"
}

#include <cstring>
#include <string>
#include <tcbase/tc_log.hpp>
#include <tcbase/tc_string.h>
#include <tcbase/tc_value.h>

namespace termin {

    // TcSkeleton - skeleton data wrapper with registry integration
    // Stores handle (index + generation) instead of raw pointer
    class TcSkeleton {
    private:
        tc_skeleton_handle _handle = tc_skeleton_handle_invalid();

        void retain_or_invalidate() {
            if (!tc_skeleton_handle_is_invalid(_handle) && !tc_skeleton_handle_retain(_handle))
                _handle = tc_skeleton_handle_invalid();
        }

        void release() {
            if (!tc_skeleton_handle_is_invalid(_handle))
                (void)tc_skeleton_handle_release(_handle);
            _handle = tc_skeleton_handle_invalid();
        }

    public:
        TcSkeleton() = default;

        explicit TcSkeleton(tc_skeleton_handle h)
            : _handle(h) {
            retain_or_invalidate();
        }

        TcSkeleton(const TcSkeleton& other)
            : _handle(other._handle) {
            retain_or_invalidate();
        }

        TcSkeleton(TcSkeleton&& other) noexcept
            : _handle(other._handle) {
            other._handle = tc_skeleton_handle_invalid();
        }

        TcSkeleton& operator=(const TcSkeleton& other) {
            if (this == &other ||
                (_handle.index == other._handle.index && _handle.generation == other._handle.generation))
                return *this;
            release();
            _handle = other._handle;
            retain_or_invalidate();
            return *this;
        }

        TcSkeleton& operator=(TcSkeleton&& other) noexcept {
            if (this != &other) {
                release();
                _handle = other._handle;
                other._handle = tc_skeleton_handle_invalid();
            }
            return *this;
        }

        ~TcSkeleton() {
            release();
        }

        // Resolve the current pool location. The returned pointer is borrowed
        // only until the next registry mutation and must never be cached.
        const tc_skeleton* get() const {
            return tc_skeleton_get(_handle);
        }

        const tc_skeleton* get_loaded() const {
            const tc_skeleton_handle h = _handle;
            return tc_skeleton_ensure_loaded(h) ? tc_skeleton_get(h) : nullptr;
        }

        tc_skeleton_handle native_handle() const {
            return _handle;
        }

        // Query
        bool has_handle() const {
            return !tc_skeleton_handle_is_invalid(_handle);
        }

        bool is_valid() const {
            return tc_skeleton_is_valid(_handle);
        }

        bool refers_to(const TcSkeleton& other) const {
            return _handle.index == other._handle.index && _handle.generation == other._handle.generation;
        }

        const char* uuid() const {
            const tc_skeleton* s = get();
            return s ? s->header.uuid : "";
        }

        const char* name() const {
            const tc_skeleton* s = get();
            return (s && s->header.name) ? s->header.name : "";
        }

        uint32_t version() const {
            const tc_skeleton* s = get();
            return s ? s->header.version : 0;
        }

        bool is_loaded() const {
            return tc_skeleton_is_loaded(_handle);
        }

        size_t bone_count() const {
            const tc_skeleton* s = get_loaded();
            return s ? s->bone_count : 0;
        }

        // Bone access
        const tc_bone* bones() const {
            const tc_skeleton* s = get_loaded();
            return s ? s->bones : nullptr;
        }

        const tc_bone* get_bone(size_t index) const {
            const tc_skeleton* s = get_loaded();
            return s ? tc_skeleton_get_bone_const(s, index) : nullptr;
        }

        int find_bone(const char* bone_name) const {
            const tc_skeleton* s = get_loaded();
            return s ? tc_skeleton_find_bone(s, bone_name) : -1;
        }

        // Root bones
        const int32_t* root_indices() const {
            const tc_skeleton* s = get_loaded();
            return s ? s->root_indices : nullptr;
        }

        size_t root_count() const {
            const tc_skeleton* s = get_loaded();
            return s ? s->root_count : 0;
        }

        // Trigger lazy load
        bool ensure_loaded() {
            return tc_skeleton_ensure_loaded(_handle);
        }

        bool replace_bones(const tc_skeleton_bone_desc* bones, size_t count) {
            tc_skeleton* s = tc_skeleton_get(_handle);
            return s ? tc_skeleton_replace_bones(s, bones, count) : false;
        }

        static TcSkeleton from_reference(const char* uuid, const char* name = nullptr) {
            if (!uuid || !*uuid)
                return {};
            if (std::strlen(uuid) >= TC_UUID_SIZE) {
                tc::Log::error("tc_skeleton deserialize: UUID exceeds %u bytes", (unsigned)TC_UUID_SIZE - 1);
                return {};
            }
            auto h = tc_skeleton_find(uuid);
            if (tc_skeleton_handle_is_invalid(h))
                h = tc_skeleton_declare(uuid, name);
            return TcSkeleton(h);
        }

        void deserialize_from(const tc_value* data, void* = nullptr) {
            if (data && data->type == TC_VALUE_DICT) {
                const tc_value* uuid = tc_value_dict_get(const_cast<tc_value*>(data), "uuid");
                const tc_value* name = tc_value_dict_get(const_cast<tc_value*>(data), "name");
                *this = from_reference(uuid && uuid->type == TC_VALUE_STRING ? uuid->data.s : nullptr,
                                       name && name->type == TC_VALUE_STRING ? name->data.s : nullptr);
            } else {
                *this = TcSkeleton{};
            }
        }

        // Get by UUID from registry
        static TcSkeleton from_uuid(const std::string& uuid) {
            tc_skeleton_handle h = tc_skeleton_find(uuid.c_str());
            if (tc_skeleton_handle_is_invalid(h)) {
                return TcSkeleton();
            }
            return TcSkeleton(h);
        }

        // Get or create by UUID
        static TcSkeleton get_or_create(const std::string& uuid) {
            tc_skeleton_handle h = tc_skeleton_get_or_create(uuid.c_str());
            if (tc_skeleton_handle_is_invalid(h)) {
                return TcSkeleton();
            }
            return TcSkeleton(h);
        }

        // Create new skeleton
        static TcSkeleton create(const std::string& name = "", const std::string& uuid_hint = "") {
            // Interning may log and invoke a user callback. Do it before
            // acquiring a pointer into the movable skeleton pool.
            const char* interned_name = name.empty() ? nullptr : tc_intern_string(name.c_str());
            const char* uuid = uuid_hint.empty() ? nullptr : uuid_hint.c_str();
            tc_skeleton_handle h = tc_skeleton_create(uuid);
            if (tc_skeleton_handle_is_invalid(h)) {
                return TcSkeleton();
            }

            tc_skeleton* s = tc_skeleton_get(h);
            if (s)
                s->header.name = interned_name;

            return TcSkeleton(h);
        }
    };

} // namespace termin
