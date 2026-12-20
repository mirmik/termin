#include <termin/lighting/light_probe_volume.hpp>

#include <cmath>
#include <tc_inspect_cpp.hpp>
#include <termin/entity/component_registry.hpp>

namespace termin {

    namespace {
        DebugGeometryTypeRegistration& probe_volume_geometry() {
            static DebugGeometryTypeRegistration type(
                "lighting.probe_volumes", "Light probe volumes", "Lighting", false);
            return type;
        }
    } // namespace

    LightProbeVolume::LightProbeVolume()
        : CxxComponent("LightProbeVolume") {
        install_render_lifecycle(&_c);
    }

    void LightProbeVolume::register_type() {
        (void)probe_volume_geometry();
        auto descriptor = ComponentTypeDescriptorBuilder::native<LightProbeVolume>(
            "LightProbeVolume", "termin-components-render", "CxxComponent");
        descriptor.category("Rendering");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(
            inspect, &LightProbeVolume::spacing, "LightProbeVolume", "spacing", "Probe Spacing (m)", "double");
        tc::stage_inspect_field(inspect,
                                &LightProbeVolume::blend_distance,
                                "LightProbeVolume",
                                "blend_distance",
                                "Outer Blend (m)",
                                "double");
        (void)descriptor.commit();
    }

    AABB LightProbeVolume::world_bounds() const {
        const Entity owner = entity();
        if (!owner.valid())
            return {};
        double m[16];
        owner.get_world_matrix(m);
        const Vec3 center{m[12], m[13], m[14]};
        // Project all three half axes, including any rotation and parent scale.
        const auto half = [&](int row) {
            return 0.5 * (std::abs(m[row]) + std::abs(m[row + 4]) + std::abs(m[row + 8]));
        };
        const Vec3 extent{half(0), half(1), half(2)};
        return {center - extent, center + extent};
    }

    void LightProbeVolume::prepare_render(const RenderPrepareContext& context) {
        const auto drawer = context.debug_geometry(probe_volume_geometry().type_id());
        if (!drawer)
            return;
        const AABB inner = world_bounds();
        if (!inner.is_valid() || !inner.is_finite())
            return;
        const auto draw = [&](const AABB& box, const SrgbColor& color) {
            const auto half = box.half_size();
            drawer.wire_box(box.center(), {half.x, 0, 0}, {0, half.y, 0}, {0, 0, half.z}, color);
        };
        draw(inner, {0.12f, 0.9f, 0.94f, 1.0f});
        if (std::isfinite(blend_distance) && blend_distance > 0)
            draw(inner.expanded(blend_distance), {1.0f, 0.68f, 0.18f, 1.0f});
    }

} // namespace termin
