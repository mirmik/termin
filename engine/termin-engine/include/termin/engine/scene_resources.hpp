#pragma once

#include <memory>
#include <stdexcept>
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
        tc_resource_set* get() const {
            return set_.get();
        }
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

} // namespace termin
