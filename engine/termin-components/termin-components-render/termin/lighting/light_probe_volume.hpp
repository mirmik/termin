#pragma once

#include <termin/entity/component.hpp>
#include <termin/export.hpp>
#include <termin/geom/aabb.hpp>
#include <termin/render/render_lifecycle.hpp>

namespace termin {

    // Bake-time marker. The inner region is the world AABB of the entity's
    // transformed unit cube. Blending takes place outside this region.
    class ENTITY_API LightProbeVolume : public CxxComponent, public RenderLifecycle {
    public:
        double spacing = 0.25;
        double blend_distance = 0.5;

        LightProbeVolume();
        static void register_type();
        AABB world_bounds() const;
        void prepare_render(const RenderPrepareContext& context) override;
    };

} // namespace termin
