#include "plot_scene3d_render_item_encoder.hpp"
#include "orbit_camera_state.hpp"
#include "cartesian_grid3d.hpp"
#include "scientific_series3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <span>

#include <tcbase/tc_log.hpp>
#include <termin/camera/orbit_camera.hpp>
#include <termin/geom/color.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/render_context.hpp>
#include <termin/render/render_item_submission.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>

#include "tcplot/axes.hpp"
#include "tcplot/styles.hpp"

extern "C" {
#include <tgfx/resources/tc_shader_registry.h>
}

namespace tcplot {
    namespace {

        constexpr const char* kPlot3DShaderUuid = "termin-engine-tcplot-3d";
        using detail::kPlot3DFloatsPerVertex;
        using detail::kMaxVertices;

        struct Plot3DDrawData {
            float mvp[16];
            float params[4];
            float surface_color[4];
            float axis_shading[4];
            float light_strength[4];
        };
        static_assert(sizeof(Plot3DDrawData) == 128);

        tc_shader_handle plot3d_shader_handle() {
            static tc_shader_handle handle = tc_shader_handle_invalid();
            if (!tc_shader_is_valid(handle)) {
                handle = tgfx::register_builtin_shader_from_catalog(kPlot3DShaderUuid);
            }
            return handle;
        }

        void append_surface_vertex(std::vector<float>& vertices,
                                   const PlotScene3DItemRenderData& data,
                                   uint32_t row,
                                   uint32_t column) {
            const size_t index = static_cast<size_t>(row) * data.columns + column;
            const tc_surface_item3d_style& style = data.surface_style;
            const termin::LinearColor color =
                termin::srgb_to_linear({style.color_r, style.color_g, style.color_b, style.color_a});
            const termin::LinearColor grid_color = termin::srgb_to_linear(
                {style.surface_grid_r, style.surface_grid_g, style.surface_grid_b, style.surface_grid_a});
            vertices.push_back(static_cast<float>(data.x[index]));
            vertices.push_back(static_cast<float>(data.y[index]));
            vertices.push_back(static_cast<float>(data.z[index]));
            vertices.push_back(color.r);
            vertices.push_back(color.g);
            vertices.push_back(color.b);
            vertices.push_back(color.a);
            vertices.push_back(static_cast<float>(column));
            vertices.push_back(static_cast<float>(row));
            vertices.push_back(static_cast<float>(std::max<uint32_t>(1, style.surface_grid_col_step)));
            vertices.push_back(static_cast<float>(std::max<uint32_t>(1, style.surface_grid_row_step)));
            vertices.push_back(grid_color.r);
            vertices.push_back(grid_color.g);
            vertices.push_back(grid_color.b);
            vertices.push_back(grid_color.a);
            vertices.push_back(style.wireframe == TC_PLOT_SURFACE3D_FILLED && style.surface_grid_visible ? 1.0f : 0.0f);
            vertices.push_back(std::max(style.surface_grid_width_px, 0.1f));
            vertices.push_back(static_cast<float>(data.columns - 1));
            vertices.push_back(static_cast<float>(data.rows - 1));
        }

        void append_scatter_vertex(
            std::vector<float>& vertices, float x, float y, float z, const tc_scatter_item3d_style& style) {
            const termin::LinearColor color =
                termin::srgb_to_linear({style.color_r, style.color_g, style.color_b, style.color_a});
            vertices.push_back(x);
            vertices.push_back(y);
            vertices.push_back(z);
            vertices.push_back(color.r);
            vertices.push_back(color.g);
            vertices.push_back(color.b);
            vertices.push_back(color.a);
            for (uint32_t index = 0; index < 12; ++index) {
                vertices.push_back(0.0f);
            }
        }

        void append_line_vertex(
            std::vector<float>& vertices, float x, float y, float z, float r, float g, float b, float a) {
            const termin::LinearColor color = termin::srgb_to_linear({r, g, b, a});
            vertices.push_back(x);
            vertices.push_back(y);
            vertices.push_back(z);
            vertices.push_back(color.r);
            vertices.push_back(color.g);
            vertices.push_back(color.b);
            vertices.push_back(color.a);
            for (uint32_t index = 0; index < 12; ++index) {
                vertices.push_back(0.0f);
            }
        }

        termin::RenderItemTaskRejection plan_plot_scene3d_shader(const termin::RenderItemTaskPlanningRequest& request,
                                                                 termin::RenderItemTaskShaderPlan& out_plan,
                                                                 const char*& out_detail,
                                                                 void*) {
            const PlotScene3DRenderItemPayload* payload =
                request.item ? plot_scene3d_render_item_payload(*request.item) : nullptr;
            if (!payload) {
                out_detail = "item has no matching immutable PlotScene3D payload";
                return termin::RenderItemTaskRejection::ShaderPlanningRejected;
            }
            if (request.material_phase) {
                out_detail = "PlotScene3D items do not accept material phases";
                return termin::RenderItemTaskRejection::MaterialPhaseForbidden;
            }
            const tc_shader_handle shader = plot3d_shader_handle();
            if (tc_shader_handle_is_invalid(shader)) {
                out_detail = "failed to register the builtin tcplot3d shader";
                return termin::RenderItemTaskRejection::ShaderPlanningRejected;
            }
            if (!out_plan.set_final_shader(termin::TcShader(shader))) {
                out_detail = "PlotScene3D shader usage packet is full";
                return termin::RenderItemTaskRejection::ShaderPlanningRejected;
            }
            out_detail = nullptr;
            return termin::RenderItemTaskRejection::None;
        }

        bool prepare_plot_scene3d_draw(tgfx::RenderContext2& context,
                                       const termin::RenderItemDrawSubmitRequest& request,
                                       const PlotScene3DRenderItemPayload& payload,
                                       const PlotScene3DItemRenderData& data,
                                       bool surface_mode,
                                       const char* pass_name,
                                       tgfx::VertexLayoutDesc& out_layout) {
            termin::MaterialPipelineShaderBinding shader_binding{};
            if (!termin::ensure_material_pipeline_shader(
                    context, *request.device, request.shader, pass_name, shader_binding)) {
                tc::Log::error("[%s] failed to prepare PlotScene3D shader", pass_name);
                return false;
            }

            const termin::OrbitCamera camera = detail::camera_from_state(payload.frame.camera);
            const float aspect = static_cast<float>(request.draw_context->viewport_width) /
                                 static_cast<float>(request.draw_context->viewport_height);
            const termin::Mat44f mvp = (camera.projection_matrix(aspect) * camera.view_matrix()).to_float();

            Plot3DDrawData draw{};
            std::memcpy(draw.mvp, mvp.data, sizeof(draw.mvp));
            for (int row = 0; row < 4; ++row) {
                draw.mvp[0 * 4 + row] *= payload.frame.axis_scale[0];
                draw.mvp[1 * 4 + row] *= payload.frame.axis_scale[1];
                draw.mvp[2 * 4 + row] *= payload.frame.axis_scale[2];
            }
            const auto color_range = plot_scene3d_surface_color_range(data, payload.frame);
            draw.params[0] = static_cast<float>(color_range[0]);
            draw.params[1] = static_cast<float>(color_range[1]);
            draw.axis_shading[0] = payload.frame.axis_scale[0];
            draw.axis_shading[1] = payload.frame.axis_scale[1];
            draw.axis_shading[2] = payload.frame.axis_scale[2];
            if (surface_mode) {
                const tc_surface_item3d_style& style = data.surface_style;
                const termin::LinearColor surface_color =
                    termin::srgb_to_linear({style.color_r, style.color_g, style.color_b, style.color_a});
                draw.params[2] = style.wireframe == TC_PLOT_SURFACE3D_WIREFRAME ? 0.0f
                                  : (data.spherical_surface ? 2.0f : 1.0f);
                draw.params[3] = static_cast<float>(style.colormap) + (style.colormap_reversed != 0 ? 100.0f : 0.0f);
                draw.surface_color[0] = surface_color.r;
                draw.surface_color[1] = surface_color.g;
                draw.surface_color[2] = surface_color.b;
                draw.surface_color[3] = surface_color.a;
                draw.axis_shading[3] = style.wireframe == 0 && payload.frame.surface_shading ? 1.0f : 0.0f;
                draw.light_strength[0] = payload.frame.surface_light_direction[0];
                draw.light_strength[1] = payload.frame.surface_light_direction[1];
                draw.light_strength[2] = payload.frame.surface_light_direction[2];
                draw.light_strength[3] = std::clamp(payload.frame.surface_shading_strength, 0.0f, 1.0f);
            }
            context.bind_uniform_data("tcplot3d_draw", &draw, static_cast<uint32_t>(sizeof(draw)));

            out_layout = tgfx::VertexLayoutDesc{};
            out_layout.stride = kPlot3DFloatsPerVertex * sizeof(float);
            // WGSL declares the five locations below explicitly. The native
            // pipelines use their reflected shader inputs, including D3D semantics.
            out_layout.use_shader_input_locations = request.device->backend_type() != tgfx::BackendType::WebGPU;
            out_layout.attribute_count = 5;
            out_layout.attributes[0] = {0, tgfx::VertexFormat::Float3, 0, nullptr};
            out_layout.attributes[1] = {1, tgfx::VertexFormat::Float4, 3 * sizeof(float), nullptr};
            out_layout.attributes[2] = {2, tgfx::VertexFormat::Float4, 7 * sizeof(float), nullptr};
            out_layout.attributes[3] = {3, tgfx::VertexFormat::Float4, 11 * sizeof(float), nullptr};
            out_layout.attributes[4] = {4, tgfx::VertexFormat::Float4, 15 * sizeof(float), nullptr};
            return true;
        }

        // Fill curtains or prime the depth buffer with the complete original
        // surface. A slope bias keeps the matching line samples visible even
        // when they land just inside the rasterized triangle.
        bool draw_triangles(tgfx::RenderContext2& context, std::span<const float> vertices,
                            const tgfx::VertexLayoutDesc& layout, tc_phase_mask phase) {
            if (vertices.empty() || vertices.size() % (3 * kPlot3DFloatsPerVertex) != 0 ||
                vertices.size() > kMaxVertices * kPlot3DFloatsPerVertex) {
                tc::Log::error("[PlotScene3D] invalid occluder stream");
                return false;
            }
            const bool depth_only = phase == TC_PHASE_DEPTH;
            context.set_depth_write(phase != TC_PHASE_TRANSPARENT);
            context.set_depth_test(true);
            context.set_depth_func(tgfx::CompareOp::Less);
            context.set_blend(phase == TC_PHASE_TRANSPARENT);
            context.set_depth_bias(true, 1.0f, 1.0f);
            if (depth_only)
                context.set_color_mask(false, false, false, false);
            context.draw_transient_arrays(vertices.data(), static_cast<uint32_t>(vertices.size() * sizeof(float)),
                                          static_cast<uint32_t>(vertices.size() / kPlot3DFloatsPerVertex),
                                          layout, tgfx::PrimitiveTopology::TriangleList);
            if (depth_only)
                context.set_color_mask(true, true, true, true);
            context.set_depth_bias(false);
            return true;
        }

        bool encode_surface(tgfx::RenderContext2& context,
                            const tc_render_item& item,
                            const termin::RenderItemDrawSubmitRequest& request,
                            void*) {
            const char* pass_name = request.debug_pass_name ? request.debug_pass_name : "PlotScene3DSurface";
            if (item.kind != PLOT_RENDER_ITEM_KIND_SURFACE) {
                tc::Log::error("[%s] PlotScene3D surface encoder received item kind %u", pass_name, item.kind);
                return false;
            }
            if ((request.phase != TC_PHASE_OPAQUE && request.phase != TC_PHASE_DEPTH) || request.material_phase) {
                tc::Log::error("[%s] PlotScene3D surface encoder requires "
                               "opaque or depth-only no-material submission",
                               pass_name);
                return false;
            }
            if (!request.device || !request.draw_context || request.draw_context->viewport_width <= 0 ||
                request.draw_context->viewport_height <= 0) {
                tc::Log::error("[%s] PlotScene3D surface encoder requires a "
                               "device and sized draw context",
                               pass_name);
                return false;
            }
            const PlotScene3DRenderItemPayload* payload = plot_scene3d_render_item_payload(item);
            if (!payload || !payload->item || payload->item->kind != TC_PLOT_ITEM3D_SURFACE) {
                tc::Log::error("[%s] PlotScene3D surface encoder received a "
                               "malformed payload",
                               pass_name);
                return false;
            }
            const PlotScene3DItemRenderData& data = *payload->item;
            // A valid radius table may collapse completely to the origin.
            if (data.spherical_surface && data.draw_vertex_count == 0 && data.draw_vertices.empty())
                return true;
            if (data.draw_vertex_count == 0 ||
                data.draw_vertices.size() != static_cast<size_t>(data.draw_vertex_count) * kPlot3DFloatsPerVertex ||
                data.draw_vertices.size() > std::numeric_limits<uint32_t>::max() / sizeof(float)) {
                tc::Log::error("[%s] PlotScene3D surface encoder received an "
                               "invalid draw stream",
                               pass_name);
                return false;
            }

            const tc_surface_item3d_style& style = data.surface_style;
            tgfx::VertexLayoutDesc layout{};
            if (!prepare_plot_scene3d_draw(context, request, *payload, data, true, pass_name, layout)) {
                return false;
            }

            context.set_cull(tgfx::CullMode::None);
            const bool hidden = style.wireframe == TC_PLOT_SURFACE3D_MESH_HIDDEN;
            if (request.phase == TC_PHASE_DEPTH)
                return hidden && draw_triangles(context, data.triangle_vertices, layout, request.phase);
            context.set_depth_write(style.wireframe == 0);
            context.set_depth_test(style.wireframe == 0 || hidden);
            context.set_depth_func(hidden ? tgfx::CompareOp::LessEqual : tgfx::CompareOp::Less);
            // Wireframe lines blend over the already rendered chart geometry.
            context.set_blend(style.wireframe != 0);
            context.draw_transient_arrays(data.draw_vertices.data(),
                                          static_cast<uint32_t>(data.draw_vertices.size() * sizeof(float)),
                                          data.draw_vertex_count,
                                          layout,
                                          style.wireframe != 0 ? tgfx::PrimitiveTopology::LineList
                                                               : tgfx::PrimitiveTopology::TriangleList);
            return true;
        }

        bool encode_scatter(tgfx::RenderContext2& context,
                            const tc_render_item& item,
                            const termin::RenderItemDrawSubmitRequest& request,
                            void*) {
            const char* pass_name = request.debug_pass_name ? request.debug_pass_name : "PlotScene3DScatter";
            if (item.kind != PLOT_RENDER_ITEM_KIND_SCATTER) {
                tc::Log::error("[%s] PlotScene3D scatter encoder received item kind %u", pass_name, item.kind);
                return false;
            }
            if (request.phase != TC_PHASE_OPAQUE || request.material_phase) {
                tc::Log::error("[%s] PlotScene3D scatter encoder requires "
                               "opaque no-material submission",
                               pass_name);
                return false;
            }
            if (!request.device || !request.draw_context || request.draw_context->viewport_width <= 0 ||
                request.draw_context->viewport_height <= 0) {
                tc::Log::error("[%s] PlotScene3D scatter encoder requires a "
                               "device and sized draw context",
                               pass_name);
                return false;
            }
            const PlotScene3DRenderItemPayload* payload = plot_scene3d_render_item_payload(item);
            if (!payload || !payload->item || payload->item->kind != TC_PLOT_ITEM3D_SCATTER) {
                tc::Log::error("[%s] PlotScene3D scatter encoder received a "
                               "malformed payload",
                               pass_name);
                return false;
            }
            const PlotScene3DItemRenderData& data = *payload->item;
            if (data.draw_vertex_count == 0 ||
                data.draw_vertices.size() != static_cast<size_t>(data.draw_vertex_count) * kPlot3DFloatsPerVertex ||
                data.draw_vertices.size() > std::numeric_limits<uint32_t>::max() / sizeof(float)) {
                tc::Log::error("[%s] PlotScene3D scatter encoder received an "
                               "invalid draw stream",
                               pass_name);
                return false;
            }

            tgfx::VertexLayoutDesc layout{};
            if (!prepare_plot_scene3d_draw(context, request, *payload, data, false, pass_name, layout)) {
                return false;
            }

            context.set_cull(tgfx::CullMode::None);
            context.set_depth_write(true);
            context.set_depth_test(true);
            context.set_depth_func(tgfx::CompareOp::Less);
            context.set_blend(true);
            context.draw_transient_arrays(data.draw_vertices.data(),
                                          static_cast<uint32_t>(data.draw_vertices.size() * sizeof(float)),
                                          data.draw_vertex_count,
                                          layout,
                                          tgfx::PrimitiveTopology::LineList);
            return true;
        }

        bool encode_grid(tgfx::RenderContext2& context,
                         const tc_render_item& item,
                         const termin::RenderItemDrawSubmitRequest& request,
                         void*) {
            const char* pass_name = request.debug_pass_name ? request.debug_pass_name : "PlotScene3DGrid";
            if (item.kind != PLOT_RENDER_ITEM_KIND_GRID) {
                tc::Log::error("[%s] PlotScene3D grid encoder received item kind %u", pass_name, item.kind);
                return false;
            }
            if (request.phase != TC_PHASE_OPAQUE || request.material_phase) {
                tc::Log::error("[%s] PlotScene3D grid encoder requires "
                               "opaque no-material submission",
                               pass_name);
                return false;
            }
            if (!request.device || !request.draw_context || request.draw_context->viewport_width <= 0 ||
                request.draw_context->viewport_height <= 0) {
                tc::Log::error("[%s] PlotScene3D grid encoder requires a "
                               "device and sized draw context",
                               pass_name);
                return false;
            }
            const PlotScene3DRenderItemPayload* payload = plot_scene3d_render_item_payload(item);
            if (!payload || !payload->item || payload->item->kind != TC_PLOT_ITEM3D_GRID) {
                tc::Log::error("[%s] PlotScene3D grid encoder received a "
                               "malformed payload",
                               pass_name);
                return false;
            }
            const PlotScene3DItemRenderData& data = *payload->item;
            if (data.draw_vertex_count == 0 ||
                data.draw_vertices.size() != static_cast<size_t>(data.draw_vertex_count) * kPlot3DFloatsPerVertex ||
                data.draw_vertices.size() > std::numeric_limits<uint32_t>::max() / sizeof(float)) {
                tc::Log::error("[%s] PlotScene3D grid encoder received an "
                               "invalid draw stream",
                               pass_name);
                return false;
            }

            tgfx::VertexLayoutDesc layout{};
            if (!prepare_plot_scene3d_draw(context, request, *payload, data, false, pass_name, layout)) {
                return false;
            }

            context.set_cull(tgfx::CullMode::None);
            context.set_depth_write(true);
            context.set_depth_test(true);
            context.set_depth_func(tgfx::CompareOp::Less);
            context.set_blend(true);
            context.draw_transient_arrays(data.draw_vertices.data(),
                                          static_cast<uint32_t>(data.draw_vertices.size() * sizeof(float)),
                                          data.draw_vertex_count,
                                          layout,
                                          tgfx::PrimitiveTopology::LineList);
            return true;
        }

        bool encode_line(tgfx::RenderContext2& context,
                         const tc_render_item& item,
                         const termin::RenderItemDrawSubmitRequest& request,
                         void*) {
            const char* pass_name = request.debug_pass_name ? request.debug_pass_name : "PlotScene3DLine";
            const bool waterfall = item.kind == PLOT_RENDER_ITEM_KIND_WATERFALL;
            if ((!waterfall && item.kind != PLOT_RENDER_ITEM_KIND_LINE) ||
                (request.phase != TC_PHASE_OPAQUE && !(waterfall && request.phase == TC_PHASE_TRANSPARENT)) ||
                request.material_phase ||
                !request.device || !request.draw_context || request.draw_context->viewport_width <= 0 ||
                request.draw_context->viewport_height <= 0) {
                tc::Log::error("[%s] invalid retained line submission", pass_name);
                return false;
            }
            const PlotScene3DRenderItemPayload* payload = plot_scene3d_render_item_payload(item);
            if (!payload) {
                tc::Log::error("[%s] malformed retained line payload", pass_name);
                return false;
            }
            const PlotScene3DItemRenderData& data = *payload->item;
            // An entirely missing set of profiles still represents a valid table.
            if (waterfall && data.draw_vertex_count == 0 && data.draw_vertices.empty() && data.triangle_vertices.empty())
                return true;
            if (data.draw_vertex_count == 0 ||
                data.draw_vertices.size() != static_cast<size_t>(data.draw_vertex_count) * kPlot3DFloatsPerVertex ||
                data.draw_vertices.size() > std::numeric_limits<uint32_t>::max() / sizeof(float)) {
                tc::Log::error("[%s] invalid retained line draw stream", pass_name);
                return false;
            }
            tgfx::VertexLayoutDesc layout{};
            if (!prepare_plot_scene3d_draw(context, request, *payload, data, false, pass_name, layout)) {
                return false;
            }
            context.set_cull(tgfx::CullMode::None);
            if (request.phase == TC_PHASE_TRANSPARENT) {
                const auto index = item.source.subobject_id;
                if (index >= data.translucent_curtains.size()) {
                    tc::Log::error("[%s] invalid translucent curtain index %u", pass_name, index);
                    return false;
                }
                const auto& range = data.translucent_curtains[index];
                const auto triangles = std::span<const float>(data.triangle_vertices).subspan(range.offset, range.count);
                return draw_triangles(context, triangles, layout, request.phase);
            }
            if (waterfall && !data.triangle_vertices.empty() && data.waterfall_style.fill_color.a >= 1.0f &&
                !draw_triangles(context, data.triangle_vertices, layout, request.phase))
                return false;
            context.set_depth_write(true);
            context.set_depth_test(true);
            context.set_depth_func(waterfall ? tgfx::CompareOp::LessEqual : tgfx::CompareOp::Less);
            context.set_blend(true);
            context.draw_transient_arrays(data.draw_vertices.data(),
                                          static_cast<uint32_t>(data.draw_vertices.size() * sizeof(float)),
                                          data.draw_vertex_count,
                                          layout,
                                          tgfx::PrimitiveTopology::LineList);
            return true;
        }

    } // namespace

    void build_plot_scene3d_surface_draw_stream(PlotScene3DItemRenderData& data) {
        data.draw_vertices.clear();
        data.triangle_vertices.clear();
        data.draw_vertex_count = 0;
        if (data.kind != TC_PLOT_ITEM3D_SURFACE || data.rows < 2 || data.columns < 2) {
            return;
        }
        const size_t point_count = static_cast<size_t>(data.rows) * data.columns;
        if (data.x.size() != point_count || data.y.size() != point_count || data.z.size() != point_count) {
            tc::Log::error("[PlotScene3DSurface] cannot build draw stream from "
                           "mismatched data arrays");
            return;
        }

        const auto& style = data.surface_style;
        const bool mesh = detail::is_mesh(style.wireframe);
        const bool wireframe = style.wireframe == TC_PLOT_SURFACE3D_WIREFRAME;
        const size_t vertices_per_cell = wireframe ? 12u : 6u;
        const size_t cell_count = static_cast<size_t>(data.rows - 1) * (data.columns - 1);
        if (style.wireframe != TC_PLOT_SURFACE3D_MESH && cell_count > kMaxVertices / vertices_per_cell) {
            tc::Log::error("[PlotScene3DSurface] draw stream exceeds the "
                           "transient upload ABI");
            return;
        }
        if (mesh) {
            const auto rs = style.surface_grid_row_step;
            const auto cs = style.surface_grid_col_step;
            if (!rs || !cs || data.spherical_surface) {
                tc::Log::error("[PlotScene3DMesh] expected a Cartesian grid and positive strides");
                return;
            }
            // Thinning chooses entire polylines. Keep every sample of each
            // chosen line, plus both boundaries even for non-divisible strides.
            const auto edges = detail::mesh_edges(data.rows, data.columns, style);
            if (edges > kMaxVertices / 2) {
                tc::Log::error("[PlotScene3DMesh] line stream exceeds the transient upload ABI");
                return;
            }
            data.draw_vertices.reserve(2 * edges * kPlot3DFloatsPerVertex);
            for (uint32_t row = 0; row < data.rows; ++row) {
                if (row % rs && row != data.rows - 1)
                    continue;
                for (uint32_t column = 1; column < data.columns; ++column) {
                    append_surface_vertex(data.draw_vertices, data, row, column - 1);
                    append_surface_vertex(data.draw_vertices, data, row, column);
                }
            }
            for (uint32_t column = 0; column < data.columns; ++column) {
                if (column % cs && column != data.columns - 1)
                    continue;
                for (uint32_t row = 1; row < data.rows; ++row) {
                    append_surface_vertex(data.draw_vertices, data, row - 1, column);
                    append_surface_vertex(data.draw_vertices, data, row, column);
                }
            }
            data.draw_vertex_count = static_cast<uint32_t>(2 * edges);
            if (style.wireframe == TC_PLOT_SURFACE3D_MESH)
                return;
        }
        auto& stream = mesh ? data.triangle_vertices : data.draw_vertices;
        stream.reserve(cell_count * vertices_per_cell * kPlot3DFloatsPerVertex);
        const auto same_position = [&](size_t i, size_t j) {
            return data.x[i] == data.x[j] && data.y[i] == data.y[j] && data.z[i] == data.z[j];
        };
        for (uint32_t row = 0; row + 1 < data.rows; ++row) {
            for (uint32_t column = 0; column + 1 < data.columns; ++column) {
                if (data.spherical_surface) {
                    const uint32_t triangles[2][3][2] = {
                        {{row, column}, {row, column + 1}, {row + 1, column}},
                        {{row, column + 1}, {row + 1, column + 1}, {row + 1, column}},
                    };
                    for (const auto& triangle : triangles) {
                        const size_t a = static_cast<size_t>(triangle[0][0]) * data.columns + triangle[0][1];
                        const size_t b = static_cast<size_t>(triangle[1][0]) * data.columns + triangle[1][1];
                        const size_t c = static_cast<size_t>(triangle[2][0]) * data.columns + triangle[2][1];
                        // Shared pole vertices coincide exactly. A contracted
                        // cross product can leave a nonzero residue even for u x u.
                        if (same_position(a, b) || same_position(b, c) || same_position(c, a))
                            continue;
                        const double ux = data.x[b] - data.x[a], uy = data.y[b] - data.y[a], uz = data.z[b] - data.z[a];
                        const double vx = data.x[c] - data.x[a], vy = data.y[c] - data.y[a], vz = data.z[c] - data.z[a];
                        if (std::hypot(uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx) == 0.0)
                            continue;
                        if (wireframe) {
                            for (size_t edge = 0; edge < 3; ++edge) {
                                append_surface_vertex(data.draw_vertices, data, triangle[edge][0], triangle[edge][1]);
                                append_surface_vertex(data.draw_vertices, data, triangle[(edge + 1) % 3][0], triangle[(edge + 1) % 3][1]);
                            }
                        } else {
                            for (const auto& vertex : triangle)
                                append_surface_vertex(data.draw_vertices, data, vertex[0], vertex[1]);
                        }
                    }
                    continue;
                }
                if (wireframe) {
                    const uint32_t edge_vertices[12][2] = {
                        {row, column},
                        {row, column + 1},
                        {row, column + 1},
                        {row + 1, column},
                        {row + 1, column},
                        {row, column},
                        {row, column + 1},
                        {row + 1, column + 1},
                        {row + 1, column + 1},
                        {row + 1, column},
                        {row + 1, column},
                        {row, column + 1},
                    };
                    for (const auto& vertex : edge_vertices) {
                        append_surface_vertex(stream, data, vertex[0], vertex[1]);
                    }
                } else {
                    const uint32_t triangle_vertices[6][2] = {
                        {row, column},
                        {row, column + 1},
                        {row + 1, column},
                        {row, column + 1},
                        {row + 1, column + 1},
                        {row + 1, column},
                    };
                    for (const auto& vertex : triangle_vertices) {
                        append_surface_vertex(stream, data, vertex[0], vertex[1]);
                    }
                }
            }
        }
        data.draw_vertex_count = static_cast<uint32_t>(data.draw_vertices.size() / kPlot3DFloatsPerVertex);
    }

    bool build_plot_scene3d_waterfall_draw_stream(PlotScene3DItemRenderData& data) {
        data.draw_vertices.clear();
        data.triangle_vertices.clear();
        data.translucent_curtains.clear();
        data.draw_vertex_count = 0;
        if (data.kind != TC_PLOT_ITEM3D_WATERFALL || !data.waterfall || data.waterfall->samples.size() < 2 ||
            (!data.profile_colors.empty() && data.profile_colors.size() != data.waterfall->profiles.size())) {
            tc::Log::error("[PlotScene3DWaterfall] invalid profiles or colors");
            return false;
        }
        const auto& geometry = *data.waterfall;
        const auto& style = data.waterfall_style;
        const auto& samples = geometry.samples;
        if (!detail::waterfall_fits(samples.size(), geometry.profiles.size(), style.filled)) {
            tc::Log::error("[PlotScene3DWaterfall] draw stream exceeds the transient upload ABI");
            return false;
        }
        const size_t segments = geometry.profiles.size() * (samples.size() - 1);
        data.draw_vertices.reserve(2 * segments * kPlot3DFloatsPerVertex);
        const bool fill = style.filled && style.fill_color.a > 0.0f;
        if (fill)
            data.triangle_vertices.reserve(6 * segments * kPlot3DFloatsPerVertex);
        const bool along_x = geometry.axis == ProfileAxis::AlongX;
        for (size_t index = 0; index < geometry.profiles.size(); ++index) {
            const auto& profile = geometry.profiles[index];
            if (profile.values.size() != samples.size()) {
                tc::Log::error("[PlotScene3DWaterfall] mismatched profile and sample counts");
                return false;
            }
            auto color = style.color;
            if (!data.profile_colors.empty()) {
                color = data.profile_colors[index];
            } else if (style.cycle_colors) {
                const auto c = styles::cycle_color(static_cast<uint32_t>(index));
                color = {c.r, c.g, c.b, c.a};
            }
            const auto vertex = [&](std::vector<float>& stream, double u, double z, tc_visual_color4f c) {
                append_line_vertex(stream, static_cast<float>(along_x ? u : profile.coordinate),
                                   static_cast<float>(along_x ? profile.coordinate : u), static_cast<float>(z),
                                   c.r, c.g, c.b, c.a);
            };
            const auto curtain = [&](double u, double z) {
                vertex(data.triangle_vertices, u, z, style.fill_color);
            };
            const auto first = data.triangle_vertices.size();
            for (size_t i = 1; i < samples.size(); ++i) {
                const double a = profile.values[i - 1], b = profile.values[i];
                if (std::isnan(a) || std::isnan(b))
                    continue;
                const double u = samples[i - 1], v = samples[i];
                vertex(data.draw_vertices, u, a, color);
                vertex(data.draw_vertices, v, b, color);
                if (!fill)
                    continue;
                // At a baseline crossing the curtain consists of two triangles
                // meeting at a point. A regular quad would fold over itself.
                const double base = style.baseline;
                const bool crosses = (a < base && b > base) || (a > base && b < base);
                const double pivot = crosses ? std::lerp(u, v, (base - a) / (b - a)) : v;
                if (a != base) {
                    curtain(u, a);
                    curtain(u, base);
                    curtain(pivot, base);
                }
                if (b != base) {
                    curtain(crosses ? pivot : u, crosses ? base : a);
                    curtain(v, base);
                    curtain(v, b);
                }
            }
            if (style.fill_color.a < 1.0f && data.triangle_vertices.size() != first)
                data.translucent_curtains.push_back({profile.coordinate, first, data.triangle_vertices.size() - first});
        }
        data.draw_vertex_count = static_cast<uint32_t>(data.draw_vertices.size() / kPlot3DFloatsPerVertex);
        return true;
    }

    void build_plot_scene3d_scatter_draw_stream(PlotScene3DItemRenderData& data) {
        data.draw_vertices.clear();
        data.draw_vertex_count = 0;
        if (data.kind != TC_PLOT_ITEM3D_SCATTER || data.x.empty() || data.x.size() != data.y.size() ||
            data.x.size() != data.z.size()) {
            tc::Log::error("[PlotScene3DScatter] cannot build draw stream from "
                           "mismatched data arrays");
            return;
        }

        constexpr size_t kVerticesPerPoint = 6;
        const size_t max_float_count = std::numeric_limits<uint32_t>::max() / sizeof(float);
        if (data.x.size() > max_float_count / (kVerticesPerPoint * kPlot3DFloatsPerVertex)) {
            tc::Log::error("[PlotScene3DScatter] draw stream exceeds the "
                           "transient upload ABI");
            return;
        }

        double minimum[3] = {data.x[0], data.y[0], data.z[0]};
        double maximum[3] = {data.x[0], data.y[0], data.z[0]};
        for (size_t index = 1; index < data.x.size(); ++index) {
            const double point[3] = {data.x[index], data.y[index], data.z[index]};
            for (size_t axis = 0; axis < 3; ++axis) {
                minimum[axis] = std::min(minimum[axis], point[axis]);
                maximum[axis] = std::max(maximum[axis], point[axis]);
            }
        }
        const double dx = maximum[0] - minimum[0];
        const double dy = maximum[1] - minimum[1];
        const double dz = maximum[2] - minimum[2];
        const float cross_size = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz) * 0.008 *
                                                    (std::max(data.scatter_style.size, 0.1f) / 4.0f));

        data.draw_vertices.reserve(data.x.size() * kVerticesPerPoint * kPlot3DFloatsPerVertex);
        for (size_t index = 0; index < data.x.size(); ++index) {
            const float x = static_cast<float>(data.x[index]);
            const float y = static_cast<float>(data.y[index]);
            const float z = static_cast<float>(data.z[index]);
            append_scatter_vertex(data.draw_vertices, x - cross_size, y, z, data.scatter_style);
            append_scatter_vertex(data.draw_vertices, x + cross_size, y, z, data.scatter_style);
            append_scatter_vertex(data.draw_vertices, x, y - cross_size, z, data.scatter_style);
            append_scatter_vertex(data.draw_vertices, x, y + cross_size, z, data.scatter_style);
            append_scatter_vertex(data.draw_vertices, x, y, z - cross_size, data.scatter_style);
            append_scatter_vertex(data.draw_vertices, x, y, z + cross_size, data.scatter_style);
        }
        data.draw_vertex_count = static_cast<uint32_t>(data.draw_vertices.size() / kPlot3DFloatsPerVertex);
    }

    void build_plot_scene3d_line_draw_stream(PlotScene3DItemRenderData& data) {
        data.draw_vertices.clear();
        data.draw_vertex_count = 0;
        if (data.kind != TC_PLOT_ITEM3D_LINE || data.x.size() < 2 || data.x.size() != data.y.size() ||
            data.x.size() != data.z.size()) {
            tc::Log::error("[PlotScene3DLine] cannot build draw stream from "
                           "mismatched data arrays");
            return;
        }
        constexpr size_t kVerticesPerSegment = 2;
        const size_t segment_count = data.x.size() - 1;
        const size_t max_float_count = std::numeric_limits<uint32_t>::max() / sizeof(float);
        if (segment_count > max_float_count / (kVerticesPerSegment * kPlot3DFloatsPerVertex)) {
            tc::Log::error("[PlotScene3DLine] draw stream exceeds the "
                           "transient upload ABI");
            return;
        }
        const tc_line_item3d_style& style = data.line_style;
        data.draw_vertices.reserve(segment_count * kVerticesPerSegment * kPlot3DFloatsPerVertex);
        for (size_t index = 0; index < segment_count; ++index) {
            for (size_t endpoint = index; endpoint <= index + 1; ++endpoint) {
                append_line_vertex(data.draw_vertices,
                                   static_cast<float>(data.x[endpoint]),
                                   static_cast<float>(data.y[endpoint]),
                                   static_cast<float>(data.z[endpoint]),
                                   style.color_r,
                                   style.color_g,
                                   style.color_b,
                                   style.color_a);
            }
        }
        data.draw_vertex_count = static_cast<uint32_t>(data.draw_vertices.size() / kPlot3DFloatsPerVertex);
    }

    void build_plot_scene3d_grid_draw_stream(PlotScene3DItemRenderData& data,
                                             const PlotScene3DFrameRenderState& frame) {
        data.draw_vertices.clear();
        data.draw_vertex_count = 0;
        if (data.kind != TC_PLOT_ITEM3D_GRID) {
            tc::Log::error("[PlotScene3DGrid] cannot build a grid draw stream "
                           "for a non-grid item");
            return;
        }

        const tc_grid_item3d_style& style = data.grid_style;
        if (frame.spherical_coordinates) {
            constexpr double pi = 3.14159265358979323846;
            constexpr size_t segments = 128;
            const double radius = frame.grid_radius;
            const auto vertex = [&](const std::array<double, 3>& point, float r, float g, float b, float a) {
                const auto world = transform_spherical_direction(frame, point);
                append_line_vertex(data.draw_vertices, static_cast<float>(world[0]), static_cast<float>(world[1]),
                                   static_cast<float>(world[2]), r, g, b, a);
            };
            // Three great circles define orientation without a Cartesian cage.
            for (size_t plane = 0; plane < 3; ++plane) {
                const size_t first = plane == 2 ? 1 : 0;
                const size_t second = plane == 0 ? 1 : 2;
                for (size_t segment = 0; segment < segments; ++segment) {
                    for (size_t endpoint = 0; endpoint < 2; ++endpoint) {
                        const double angle = 2.0 * pi * static_cast<double>((segment + endpoint) % segments) / segments;
                        std::array<double, 3> point{};
                        point[first] = radius * std::cos(angle);
                        point[second] = radius * std::sin(angle);
                        vertex(point, style.grid_r, style.grid_g, style.grid_b, style.grid_a);
                    }
                }
            }
            // Positive radial scales; their ticks are distances from the origin.
            for (size_t axis = 0; axis < 3; ++axis) {
                std::array<double, 3> end{};
                end[axis] = radius;
                vertex({}, style.z_axis_r, style.z_axis_g, style.z_axis_b, 1.0f);
                vertex(end, style.z_axis_r, style.z_axis_g, style.z_axis_b, 1.0f);
                for (double tick : axes::nice_ticks(0.0, radius, 5)) {
                    std::array<double, 3> a{}, b{};
                    a[axis] = b[axis] = tick;
                    a[(axis + 1) % 3] = -radius * 0.015;
                    b[(axis + 1) % 3] = radius * 0.015;
                    vertex(a, style.z_axis_r, style.z_axis_g, style.z_axis_b, 1.0f);
                    vertex(b, style.z_axis_r, style.z_axis_g, style.z_axis_b, 1.0f);
                }
            }
            // Azimuth marks on XY; polar marks on the +X half of XZ.
            for (size_t coordinate = 0; coordinate < 2; ++coordinate) {
                const size_t tick_count = coordinate == 0 ? 12 : 7;
                for (size_t tick = 0; tick < tick_count; ++tick) {
                    const double angle = static_cast<double>(tick) * pi / 6.0;
                    for (double scale : {0.98, 1.02}) {
                        std::array<double, 3> point = coordinate == 0
                            ? std::array<double, 3>{scale * radius * std::cos(angle), scale * radius * std::sin(angle), 0.0}
                            : std::array<double, 3>{scale * radius * std::sin(angle), 0.0, scale * radius * std::cos(angle)};
                        vertex(point, coordinate == 0 ? style.x_axis_r : style.y_axis_r,
                                      coordinate == 0 ? style.x_axis_g : style.y_axis_g,
                                      coordinate == 0 ? style.x_axis_b : style.y_axis_b, 1.0f);
                    }
                }
            }
            data.draw_vertex_count = static_cast<uint32_t>(data.draw_vertices.size() / kPlot3DFloatsPerVertex);
            return;
        }
        data.grid_back_high = detail::cartesian_grid_back_high(frame);
        detail::for_each_cartesian_grid_line(frame, [&](const std::array<double, 3>& start,
                                                       const std::array<double, 3>& end) {
            for (const auto& point : {start, end}) {
                append_line_vertex(data.draw_vertices, static_cast<float>(point[0]),
                                   static_cast<float>(point[1]), static_cast<float>(point[2]),
                                   style.grid_r, style.grid_g, style.grid_b, style.grid_a);
            }
        });
        data.draw_vertex_count = static_cast<uint32_t>(data.draw_vertices.size() / kPlot3DFloatsPerVertex);
    }

    void ensure_plot_scene3d_render_item_encoders_registered() {
        static std::once_flag once;
        std::call_once(once, [] {
            termin::RenderItemEncoderCapabilities capabilities{};
            capabilities.phase_mask = TC_PHASE_OPAQUE;
            capabilities.supported_task_input_mask =
                termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
            capabilities.required_task_input_mask =
                termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
            capabilities.requires_draw_context = true;
            capabilities.consumes_common_resources = false;

            termin::RenderItemDrawEncoderDesc descriptor{};
            descriptor.encode = encode_surface;
            descriptor.plan_task_shader = plan_plot_scene3d_shader;
            descriptor.debug_name = "PlotScene3DSurface";
            descriptor.capabilities = capabilities;
            descriptor.capabilities.phase_mask |= TC_PHASE_DEPTH;
            if (!termin::register_render_item_draw_encoder(PLOT_RENDER_ITEM_KIND_SURFACE, descriptor)) {
                tc::Log::error("[PlotScene3DSurface] failed to "
                               "register RenderItem encoder");
            }

            descriptor.encode = encode_scatter;
            descriptor.capabilities = capabilities;
            descriptor.debug_name = "PlotScene3DScatter";
            if (!termin::register_render_item_draw_encoder(PLOT_RENDER_ITEM_KIND_SCATTER, descriptor)) {
                tc::Log::error("[PlotScene3DScatter] failed to "
                               "register RenderItem encoder");
            }

            descriptor.encode = encode_grid;
            descriptor.debug_name = "PlotScene3DGrid";
            if (!termin::register_render_item_draw_encoder(PLOT_RENDER_ITEM_KIND_GRID, descriptor)) {
                tc::Log::error("[PlotScene3DGrid] failed to "
                               "register RenderItem encoder");
            }

            descriptor.encode = encode_line;
            descriptor.debug_name = "PlotScene3DLine";
            if (!termin::register_render_item_draw_encoder(PLOT_RENDER_ITEM_KIND_LINE, descriptor)) {
                tc::Log::error("[PlotScene3DLine] failed to "
                               "register RenderItem encoder");
            }

            descriptor.debug_name = "PlotScene3DWaterfall";
            descriptor.capabilities.phase_mask |= TC_PHASE_TRANSPARENT;
            if (!termin::register_render_item_draw_encoder(PLOT_RENDER_ITEM_KIND_WATERFALL, descriptor)) {
                tc::Log::error("[PlotScene3DWaterfall] failed to register RenderItem encoder");
            }
        });
    }

} // namespace tcplot
