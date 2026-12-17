#pragma once

#include <vector>

#include <termin/geom/mat44.hpp>
#include <termin/lighting/shadow_settings.hpp>
#include <termin/render_passes/export.h>

#include <tgfx/frame_graph_resource.hpp>
#include <tgfx2/handles.hpp>

namespace termin {

    struct TERMIN_RENDER_PASSES_API ShadowMapArrayEntry {
    public:
        tgfx::TextureHandle depth_tex2;
        int width = 0;
        int height = 0;
        Mat44f light_space_matrix;
        int light_index = 0;
        int cascade_index = 0;
        float cascade_split_near = 0.0f;
        float cascade_split_far = 0.0f;
        // Interior rectangle in a shared depth texture. Zero extent means standalone.
        int atlas_x = 0, atlas_y = 0, atlas_width = 0, atlas_height = 0;
    };

    class TERMIN_RENDER_PASSES_API ShadowMapArrayResource : public FrameGraphResource {
    public:
        std::vector<ShadowMapArrayEntry> entries;
        int resolution = 1024;

        ShadowMapArrayResource() = default;
        explicit ShadowMapArrayResource(int res)
            : resolution(res) {}

        const char* resource_type() const override {
            return "shadow_map_array";
        }

        size_t size() const {
            return entries.size();
        }
        bool empty() const {
            return entries.empty();
        }

        void clear() {
            entries.clear();
        }
        void add_entry(const ShadowMapArrayEntry& entry) {
            entries.push_back(entry);
        }

        const ShadowMapArrayEntry& operator[](size_t index) const {
            return entries[index];
        }

        ShadowMapArrayEntry& operator[](size_t index) {
            return entries[index];
        }

        ShadowMapArrayEntry* get_by_light_index(int light_index) {
            for (auto& entry : entries) {
                if (entry.light_index == light_index) {
                    return &entry;
                }
            }
            return nullptr;
        }

        size_t __len__() const {
            return size();
        }

        auto begin() {
            return entries.begin();
        }
        auto end() {
            return entries.end();
        }
        auto begin() const {
            return entries.begin();
        }
        auto end() const {
            return entries.end();
        }
    };

    // Idempotent built-in bootstrap wrapper. The underlying generic registry still
    // rejects accidental duplicate registrations from independent owners.
    TERMIN_RENDER_PASSES_API bool register_shadow_map_array_resource_type();

} // namespace termin
