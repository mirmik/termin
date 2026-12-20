#pragma once

#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <tcbase/tc_log.h>
#include <termin/engine/scene_resources.h>
#include <tgfx/tgfx_resource_ref.hpp>

namespace termin {

    class ResourceSet {
        std::unique_ptr<tc_resource_set, decltype(&tc_resource_set_free)> set_;

    public:
        explicit ResourceSet(tc_resource_set* owned = tc_resource_set_new())
            : set_(owned, tc_resource_set_free) {
            if (!owned)
                throw std::runtime_error("Could not create resource set");
        }
        tc_resource_set* get() {
            return set_.get();
        }
        const tc_resource_set* get() const {
            return set_.get();
        }
        // Borrowed until mutation or destruction of the set.
        TERMIN_ENGINE_API std::span<const tc_graphics_resource> entries() const&;
        std::span<const tc_graphics_resource> entries() const&& = delete;
        size_t size() const {
            return tc_resource_set_size(get());
        }
        tc_graphics_resource at(size_t index) const {
            tc_graphics_resource ref{};
            if (!tc_resource_set_at(get(), index, &ref))
                throw std::out_of_range("Resource index");
            return ref;
        }
        template <class T> bool contains(const T& value) const {
            return tc_resource_set_contains(get(), resource_ref(value));
        }
        template <class T> bool add(const T& value) {
            return tc_resource_set_add(get(), resource_ref(value));
        }
        template <class T> bool remove(const T& value) {
            return tc_resource_set_remove(get(), resource_ref(value));
        }
    };

    inline ResourceSet collect_scene_resources(tc_scene_handle scene) {
        auto* result = tc_scene_collect_resources(scene);
        if (!result)
            throw std::runtime_error("Failed to collect scene resources");
        return ResourceSet(result);
    }

    class ResourcePreload {
        std::unique_ptr<tc_resource_preload, decltype(&tc_resource_preload_free)> op_;

    public:
        explicit ResourcePreload(const ResourceSet& resources)
            : op_(tc_preload_resources(resources.get()), tc_resource_preload_free) {
            if (!op_)
                throw std::runtime_error("Cannot start resource preload");
        }
        tc_resource_preload* get() const {
            return op_.get();
        }
        // Immutable snapshot taken before the first enqueue. Lives with this operation.
        TERMIN_ENGINE_API const ResourceSet& roots() const&;
        const ResourceSet& roots() const&& = delete;
        tc_resource_load_result status() const {
            return tc_resource_preload_status(get());
        }
        tc_resource_load_result wait() const {
            return tc_resource_preload_wait(get());
        }
        const char* error() const {
            return tc_resource_preload_error(get());
        }
        bool cancel() {
            return tc_resource_preload_cancel(get());
        }

        using Completion = std::function<void(tc_resource_load_result)>;
        void on_complete(Completion callback) {
            if (!callback)
                throw std::invalid_argument("Empty preload callback");
            auto* fn = new Completion(std::move(callback));
            if (!tc_resource_preload_on_complete(
                    get(),
                    [](tc_resource_load_result result, void* user) {
                        std::unique_ptr<Completion> owned(static_cast<Completion*>(user));
                        try {
                            (*owned)(result);
                        } catch (...) {
                            tc_log(TC_LOG_ERROR, "[resources] Preload callback threw");
                        }
                    },
                    fn)) {
                delete fn;
                throw std::logic_error("Preload already has a callback");
            }
        }
    };

    inline ResourcePreload preload_resources(const ResourceSet& resources) {
        return ResourcePreload(resources);
    }

} // namespace termin
