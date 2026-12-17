#pragma once

#include <termin/lighting/light.hpp>
#include <termin/render/render_camera.hpp>
#include <termin/render/render_export.hpp>

#include <array>
#include <span>
#include <vector>

namespace termin {

    inline constexpr size_t limited_light_count = 8;
    inline constexpr size_t clustered_light_count = 64;
    inline constexpr size_t view_shadow_limit = 16;

    inline constexpr size_t shadow_projection_limit = 128;
    inline constexpr int shadow_atlas_max_size = 4096;

    struct ShadowAtlasConfig {
        int width = 0, height = 0; // Viewport in pixels
        int max_size = 0; // Zero selects separate maps.
    };

    struct ShadowTile {
        uint64_t id;
        int face, x, y, size, resolution;
        bool operator==(const ShadowTile&) const = default;
    };

    struct ShadowAtlas {
        int width = 0, height = 0;
        int occupied = 0;
        std::vector<ShadowTile> tiles;
        const ShadowTile* find(uint64_t id, int face = 0) const {
            for (const auto& t : tiles)
                if (t.id == id && t.face == face) return &t;
            return nullptr;
        }
    };

    // Shared std140 layout with termin_lighting.slang. Each uint4 contains two
    // adjacent cells, low word first. No descriptors or per-cell heap lists.
    struct alignas(16) LightClusters {
        static constexpr int x = 12, y = 8, z = 12;
        float clip[4][4]{};
        float depth_scale = 0, depth_offset = 0, perspective = 0, enabled = 0;
        std::array<uint32_t, 2 * x * y * z> words{};
    };

    enum class LightDecision {
        Selected,
        Outside,
        LightLimit,
        ShadowLimit,
        AtlasFull,
        BindingLimit
    };

    struct LightDiagnostic {
        uint64_t id;
        LightDecision decision;
        int index = -1;
        int maps = 0;
        bool operator==(const LightDiagnostic&) const = default;
    };

    // One segment per sole, or a zero-length segment at a prop's support.
    // The mask for a one-metre world cell names candidate segments only.
    struct alignas(16) ContactShadows {
        static constexpr size_t capacity = 32;
        struct Segment {
            Vec3f start;
            float radius;
            Vec3f end;
            float height;
        };
        std::array<Segment, capacity> segments{};
        std::array<uint32_t, 64> masks{};
    };
    static_assert(sizeof(ContactShadows) == 1280);

    class RENDER_API ContactShadowCollector {
        const RenderViewState& view_;
        std::array<ContactShadows::Segment, ContactShadows::capacity> segments_{};
        std::array<double, ContactShadows::capacity> distances_{};
        size_t count_ = 0;

    public:
        explicit ContactShadowCollector(const RenderViewState& view) : view_(view) {}
        void add(Vec3 start, Vec3 end, double radius);
        void finish(ContactShadows& output) const;
        size_t size() const { return count_; }
    };

    struct ViewLighting {
        std::vector<Light> lights;
        std::vector<LightDiagnostic> decisions;
        size_t outside = 0, light_limit = 0, shadow_limit = 0;
        size_t map_budget = 0, maps = 0;
        size_t texture_budget = 0, textures = 0, evictions = 0;
        ShadowAtlas atlas;
        bool atlas_changed = false;
        LightClusters clusters;
        ContactShadows contacts;
    };

    struct ViewLightHistory {
        std::vector<uint64_t> direct, shadow;
        std::vector<LightDiagnostic> last_report;
        ShadowAtlas atlas;
    };

    class RENDER_API ViewLightCache {
        struct Entry {
            uint64_t scene, view;
            std::string name;
            ViewLightHistory history;
            uint64_t stamp;
        };
        std::vector<Entry> entries_;
        uint64_t stamp_ = 0;

    public:
        ViewLightHistory& get(uint64_t scene, uint64_t view, const std::string& name);
        void clear_scene(uint64_t scene);
    };

    RENDER_API ViewLighting plan_view_lighting(std::span<const Light> candidates,
                                               const RenderViewState& view,
                                               bool clustered,
                                               size_t map_budget,
                                               ViewLightHistory& history,
                                               ShadowAtlasConfig atlas = {});

} // namespace termin
