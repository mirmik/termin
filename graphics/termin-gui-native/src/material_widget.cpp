#include <termin/gui_native/material_widget.hpp>

#include <algorithm>
#include <cmath>

#include <tcbase/tc_log.h>
#include <termin/gui_native/draw_list2d_bridge.hpp>
#include <termin/render/material_ubo_apply.hpp>
#include <termin/render/shader_abi.hpp>
#include <tgfx2/canvas_material2d.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

namespace termin::gui_native {
    MaterialWidget::MaterialWidget() : NativeWidget("MaterialWidget") {
        set_preferred_size({64.0f, 64.0f});
    }

    void MaterialWidget::set_material(TcMaterial material) {
        material_ = std::move(material);
        release_render_resources();
        mark_dirty(TC_WIDGET_DIRTY_PAINT);
    }

    bool MaterialWidget::set_uv_rect(tc_ui_rect uv) {
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y) ||
            !std::isfinite(uv.width) || !std::isfinite(uv.height) ||
            uv.width <= 0.0f || uv.height <= 0.0f) {
            tc_log_error("[MaterialWidget] UV rectangle must be finite and have positive extent");
            return false;
        }
        uv_rect_ = uv;
        mark_dirty(TC_WIDGET_DIRTY_PAINT);
        return true;
    }

    void MaterialWidget::prepare_render(tgfx::RenderContext2& context, tgfx::FontAtlas*, float) {
        prepared_.reset();
        if (tc_material_handle_is_invalid(material_.handle) || bounds().width <= 0.0f || bounds().height <= 0.0f)
            return;

        auto version = material_.read_for_frame();
        if (!version && material_.is_valid())
            return;
        const tc_material_phase* phase = version.default_phase();
        const auto source = phase ? TcShaderRead::read(phase->shader) : TcShaderRead{};
        if (!source) {
            tc_log_error("[MaterialWidget] material '%s' has no usable first phase", material_.uuid());
            return;
        }

        tgfx::PreparedCanvasMaterial2D ready;
        auto& device = context.device();
        Tgfx2ShaderView view;
        if (!tc_shader_resolve_tgfx2(source.get(), &device, &view) ||
            !view.vertex_shader || !view.fragment_shader || !view.resolved_shader) {
            tc_log_error("[MaterialWidget] failed to prepare shader for material '%s'", material_.uuid());
            return;
        }

        const auto* shader = view.resolved_shader.get();
        const auto* draw = tc_shader_find_resource_binding(shader, "canvas_draw");
        if (!draw || draw->kind != TC_SHADER_RESOURCE_CONSTANT_BUFFER ||
            draw->scope != TC_SHADER_RESOURCE_SCOPE_DRAW ||
            draw->size != sizeof(tgfx::CanvasDrawUniform2D)) {
            tc_log_error("[MaterialWidget] material '%s' requires the canvas_draw uniform layout", material_.uuid());
            return;
        }

        const auto* material_params = find_shader_abi_resource_binding(shader, ShaderAbiResourceId::MaterialParams);
        if (material_params) {
            const auto uniforms = pack_material_phase_uniforms(phase, shader, context.derived_data_cache());
            if (uniforms.empty()) {
                tc_log_error("[MaterialWidget] could not pack parameters for material '%s'", material_.uuid());
                return;
            }
            ready.uniform_name = material_params->name;
            ready.uniforms.assign(uniforms.begin(), uniforms.end());
        }

        const MaterialPhaseTextureReads capture(*phase);
        if (capture.pending())
            return;
        const auto textures = resolve_material_phase_textures(*phase, *shader, device, nullptr, capture.captured());
        const auto* resources = tc_shader_resource_bindings(shader);
        for (uint32_t i = 0; i < tc_shader_resource_binding_count(shader); ++i) {
            const auto* resource = &resources[i];
            if (resource == draw || resource == material_params)
                continue;
            if (resource->kind != TC_SHADER_RESOURCE_TEXTURE) {
                tc_log_error("[MaterialWidget] material '%s' has unsupported shader resource '%s'",
                             material_.uuid(), resource->name);
                return;
            }
            const auto texture = std::find_if(textures.begin(), textures.end(), [resource](const auto& binding) {
                return binding.resource == resource;
            });
            if (texture == textures.end()) {
                tc_log_error("[MaterialWidget] material '%s' has no resolved texture for '%s'",
                             material_.uuid(), resource->name);
                return;
            }
            ready.textures.push_back({resource->name, texture->texture, texture->sampler, texture->source});
        }

        ready.device = &device;
        ready.shader = TcShader::snapshot(source.get());
        ready.shader_version = source->version;
        ready.artifact_revision = view.artifact_revision;
        ready.vertex = view.vertex_shader;
        ready.fragment = view.fragment_shader;
        ready.resolved_shader = std::move(view.resolved_shader);
        ready.material = std::move(version);
        prepared_ = std::make_shared<const tgfx::PreparedCanvasMaterial2D>(std::move(ready));
    }

    void MaterialWidget::release_render_resources() {
        prepared_.reset();
    }

    void MaterialWidget::paint(tc_ui_document_handle, tc_ui_paint_context* context) {
        if (!prepared_)
            return;
        const tc_ui_rect rect = bounds();
        tgfx::DrawList2DBuilder builder;
        if (!builder.material_rect(prepared_,
                                   {rect.x, rect.y, rect.width, rect.height},
                                   {uv_rect_.x, uv_rect_.y, uv_rect_.width, uv_rect_.height}))
            return;
        if (auto draw_list = builder.freeze())
            append_draw_list2d(context, std::move(*draw_list));
    }
} // namespace termin::gui_native
