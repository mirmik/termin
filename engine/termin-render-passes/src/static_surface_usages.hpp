#pragma once

#include <optional>
#include <termin/entity/component.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/scene_shader_usage_provider.hpp>
#include <tgfx/tgfx_material_handle.hpp>

namespace termin::detail {

    // Providers can replace another drawable's material after simulation starts.
    // They need not emit items or advertise the receiver's phase themselves.
    template <class Emit>
    void collect_static_surface_variants(tc_component* component,
                                         const char* phase_mark,
                                         MaterialShaderVariantBatch& variants,
                                         std::optional<MaterialShaderVariantBatch>& lightmapped_variants,
                                         const char* debug_context,
                                         Emit&& emit) {
        auto* surfaces = dynamic_cast<StaticSurfaceUsageProvider*>(CxxComponent::from_tc(component));
        if (!surfaces)
            return;
        surfaces->collect_static_surfaces([&](tc_material_handle handle, bool lightmapped) {
            if (lightmapped && !lightmapped_variants)
                return;
            const auto material = TcMaterialRead::read(handle);
            const auto* phase = material ? material.find_phase(phase_mark) : nullptr;
            if (!phase)
                return;
            auto& batch = lightmapped ? *lightmapped_variants : variants;
            const TcShader source(phase->shader);
            if (!source.has_surface_producer() || !material_pipeline_pass_accepts_shader(batch.contract(), source))
                return;
            const auto shader = batch.resolve(source, VertexTransformKind::StaticMesh, debug_context);
            if (shader.is_valid())
                emit(shader, *phase, lightmapped);
        });
    }

} // namespace termin::detail
