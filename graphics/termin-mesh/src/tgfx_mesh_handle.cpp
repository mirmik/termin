#include <tgfx/tgfx_mesh3.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

#include <geom/tc_vec3f.h>

#include <cmath>
#include <cstdio>
#include <limits>

namespace termin {

    namespace {

        bool try_narrow_float_lower_bound(double value, float& out) noexcept {
            constexpr double float_max = static_cast<double>(std::numeric_limits<float>::max());
            if (!std::isfinite(value) || value < -float_max || value > float_max) {
                return false;
            }

            float narrowed = static_cast<float>(value);
            if (!std::isfinite(narrowed)) {
                return false;
            }
            if (static_cast<double>(narrowed) < value) {
                narrowed = std::nextafter(narrowed, std::numeric_limits<float>::infinity());
            }
            out = narrowed;
            return true;
        }

        bool try_narrow_float_upper_bound(double value, float& out) noexcept {
            constexpr double float_max = static_cast<double>(std::numeric_limits<float>::max());
            if (!std::isfinite(value) || value < -float_max || value > float_max) {
                return false;
            }

            float narrowed = static_cast<float>(value);
            if (!std::isfinite(narrowed)) {
                return false;
            }
            if (static_cast<double>(narrowed) > value) {
                narrowed = std::nextafter(narrowed, -std::numeric_limits<float>::infinity());
            }
            out = narrowed;
            return true;
        }

        struct PackedSurfaceEdgeInputs {
            tc_vec3f point{};
            tc_vec3f up{};
            tc_vec3f metric{};
        };

        bool try_pack_surface_edge_direction(const Vec3& value, const char* name, tc_vec3f& out) {
            Vec3 unit;
            if (!value.try_normalized(unit, 0.0) || !unit.try_to_float(out)) {
                tc_log_error("[TcMesh] Surface-edge %s must be finite, non-degenerate, and representable as float",
                             name);
                return false;
            }
            return true;
        }

        bool validate_surface_edge_metric_product(const tc_vec3f& value, const tc_vec3f& metric, const char* name) {
            tc_vec3f product;
            if (!tc_vec3f_try_cwise_product(value, metric, &product)) {
                tc_log_error("[TcMesh] Surface-edge %s and metric overflow or underflow packed-float math", name);
                return false;
            }
            return true;
        }

        bool try_pack_surface_edge_inputs(const Vec3& point,
                                          const std::optional<Vec3>& up,
                                          const std::optional<Vec3>& metric,
                                          PackedSurfaceEdgeInputs& out) {
            if (!point.try_to_float(out.point)) {
                tc_log_error("[TcMesh] Surface-edge point cannot be narrowed to float without overflow or underflow");
                return false;
            }

            const Vec3 resolved_up = up.value_or(Vec3::unit_z());
            if (!try_pack_surface_edge_direction(resolved_up, "up direction", out.up)) {
                return false;
            }

            const Vec3 resolved_metric = metric.value_or(Vec3(1.0, 1.0, 1.0));
            constexpr double metric_floor = 1.0e-8;
            if (!resolved_metric.is_finite() || resolved_metric.min_component() < metric_floor ||
                !resolved_metric.try_to_float(out.metric)) {
                tc_log_error(
                    "[TcMesh] Surface-edge metric components must be finite, float-representable, and at least 1e-8");
                return false;
            }

            if (!validate_surface_edge_metric_product(out.point, out.metric, "point") ||
                !validate_surface_edge_metric_product(out.up, out.metric, "up direction")) {
                return false;
            }
            return true;
        }

        bool try_pack_surface_edge_angle(double value, float& out) {
            if (!std::isfinite(value) || value < 0.0 || value > 90.0) {
                tc_log_error("[TcMesh] Surface-edge maximum angle must be finite and lie in [0, 90] degrees");
                return false;
            }
            return try_narrow_float_upper_bound(value, out);
        }

        std::optional<TcMeshSurfaceEdgeHit> unpack_surface_edge_hit(const tc_mesh_surface_edge_hit& hit) {
            if (!hit.point.is_finite() || !std::isfinite(hit.distance) || hit.distance < 0.0f || hit.side < -1 ||
                hit.side > 1) {
                tc_log_error("[TcMesh] Surface-edge backend returned an invalid hit");
                return std::nullopt;
            }
            return TcMeshSurfaceEdgeHit{
                hit.point.to_double(),
                {hit.indices[0], hit.indices[1]},
                static_cast<double>(hit.distance),
                hit.side,
            };
        }

        // Raw bytes alone do not describe the interpretation of a buffer.
        // Hash fields explicitly, excluding padding and unused attribute slots.
        std::string geometry_uuid(const TcMeshInterleavedDataView& data,
                                  tc_draw_mode mode = TC_DRAW_TRIANGLES,
                                  const tc_submesh* sections = nullptr,
                                  size_t count = 0) {
            char bytes[TC_UUID_SIZE];
            const auto& layout = *data.layout;
            tc_mesh_compute_uuid(data.vertices, data.vertex_count * layout.stride, data.indices, data.index_count, bytes);
            uint64_t hash = 14695981039346656037ull;
            auto append = [&](uint32_t value) {
                hash = (hash ^ value) * 1099511628211ull;
            };
            auto append_name = [&](const auto& name) {
                for (char c : name) {
                    if (!c)
                        break;
                    append(static_cast<unsigned char>(c));
                }
                append(0);
            };
            append(layout.stride);
            append(layout.use_shader_input_locations);
            append(layout.attrib_count);
            for (size_t i = 0; i < layout.attrib_count; ++i) {
                const auto& attr = layout.attribs[i];
                append_name(attr.name);
                append(attr.size);
                append(attr.type);
                append(attr.location);
                append(attr.offset);
            }
            append(mode);
            for (size_t i = 0; i < count; ++i) {
                const auto& section = sections[i];
                append(section.first_index);
                append(section.index_count);
                append(static_cast<uint32_t>(section.vertex_offset));
                append(section.material_slot);
                append(section.draw_mode);
                append_name(section.name);
            }
            if (data.morph_target_count) {
                // Preserve existing IDs for ordinary meshes. Missing inputs
                // have the same identity as explicitly authored zeroes.
                auto append_bytes = [&](const void* input, size_t size) {
                    const auto* bytes = static_cast<const unsigned char*>(input);
                    for (size_t i = 0; i < size; ++i)
                        append(bytes ? bytes[i] : 0);
                };
                const size_t size = data.morph_target_count * data.vertex_count * sizeof(tc_vec3f);
                append_bytes(data.morph_positions, size);
                append_bytes(data.morph_normals, size);
                append_bytes(data.morph_weights, data.morph_target_count * sizeof(float));
            }
            char suffix[18];
            std::snprintf(suffix, sizeof(suffix), "-%016llx", static_cast<unsigned long long>(hash));
            return std::string(bytes) + suffix;
        }

        bool pack_mesh(TcMeshDraft& builder, const Mesh3& mesh, const tc_vertex_layout* custom_layout) {
            if (mesh.vertices.empty()) {
                return false;
            }

            // Keep the default mesh layout compatible with PBR shaders. Missing tangents
            // stay zero-filled in the interleaved buffer below.
            tc_vertex_layout layout;
            if (custom_layout) {
                layout = *custom_layout;
            } else {
                layout = tc_vertex_layout_pos_normal_uv_tangent();
            }

            // Build interleaved vertex buffer
            size_t num_verts = mesh.vertices.size();
            size_t stride = layout.stride;
            if (layout.attrib_count > TC_VERTEX_ATTRIBS_MAX ||
                !tc_mesh_data_builder_allocate(&builder.data, num_verts, &layout, mesh.triangles.size(), 0))
                return false;
            if (!mesh.triangles.empty())
                std::memcpy(builder.data.indices, mesh.triangles.data(), mesh.triangles.size() * sizeof(uint32_t));

            const tc_vertex_attrib* pos_attr = tc_vertex_layout_find(&layout, "position");
            const tc_vertex_attrib* norm_attr = tc_vertex_layout_find(&layout, "normal");
            const tc_vertex_attrib* uv_attr = tc_vertex_layout_find(&layout, "uv");
            const tc_vertex_attrib* tan_attr = tc_vertex_layout_find(&layout, "tangent");

            auto fits = [stride](const tc_vertex_attrib* attr, size_t width) {
                return !attr ||
                       (attr->type == TC_ATTRIB_FLOAT32 && attr->size >= width && attr->offset % alignof(float) == 0 &&
                        stride % alignof(float) == 0 && attr->offset + width * sizeof(float) <= stride);
            };
            if (!fits(pos_attr, 3) || !fits(norm_attr, 3) || !fits(uv_attr, 2) || !fits(tan_attr, 4)) {
                tc_log_error("[TcMesh] invalid Mesh3 vertex layout");
                return false;
            }
            for (size_t i = 0; i < num_verts; i++) {
                uint8_t* dst = static_cast<uint8_t*>(builder.data.vertices) + i * stride;

                if (pos_attr) {
                    float* p = reinterpret_cast<float*>(dst + pos_attr->offset);
                    p[0] = mesh.vertices[i].x;
                    p[1] = mesh.vertices[i].y;
                    p[2] = mesh.vertices[i].z;
                }

                if (norm_attr && i < mesh.normals.size()) {
                    float* n = reinterpret_cast<float*>(dst + norm_attr->offset);
                    n[0] = mesh.normals[i].x;
                    n[1] = mesh.normals[i].y;
                    n[2] = mesh.normals[i].z;
                }

                if (uv_attr && i < mesh.uvs.size()) {
                    float* u = reinterpret_cast<float*>(dst + uv_attr->offset);
                    u[0] = mesh.uvs[i].x;
                    u[1] = mesh.uvs[i].y;
                }

                if (tan_attr && i < mesh.tangents.size()) {
                    float* t = reinterpret_cast<float*>(dst + tan_attr->offset);
                    t[0] = mesh.tangents[i].x;
                    t[1] = mesh.tangents[i].y;
                    t[2] = mesh.tangents[i].z;
                    t[3] = mesh.tangents[i].w;
                }
            }

            return true;
        }
    } // namespace

    bool TcMesh::set_from_mesh3(const Mesh3& mesh, const tc_vertex_layout* custom_layout) {
        const auto expected = version();
        TcMeshDraft builder;
        return is_valid() && pack_mesh(builder, mesh, custom_layout) &&
               tc_mesh_data_builder_commit(
                   handle, expected, &builder.data, mesh.name.empty() ? nullptr : mesh.name.c_str());
    }

    std::optional<TcMeshRayHit> TcMesh::raycast(const Ray3& ray, double min_distance, double max_distance) const {
        if (!is_valid()) {
            tc_log_error("[TcMesh] Cannot raycast an invalid or stale mesh handle");
            return std::nullopt;
        }
        if (!std::isfinite(min_distance) || !std::isfinite(max_distance) || min_distance > max_distance) {
            tc_log_error("[TcMesh] Raycast range must be a finite closed interval (min=%.17g, max=%.17g)",
                         min_distance,
                         max_distance);
            return std::nullopt;
        }
        if (!ray.origin.is_finite()) {
            tc_log_error("[TcMesh] Raycast origin must contain only finite values");
            return std::nullopt;
        }

        Vec3 direction;
        if (!ray.direction.try_normalized(direction)) {
            tc_log_error("[TcMesh] Raycast direction must be finite and non-degenerate");
            return std::nullopt;
        }

        tc_mesh_ray packed_ray{};
        if (!ray.origin.try_to_float(packed_ray.origin) || !direction.try_to_float(packed_ray.direction)) {
            tc_log_error("[TcMesh] Raycast origin or normalized direction cannot be narrowed to float without overflow "
                         "or underflow");
            return std::nullopt;
        }
        if (!try_narrow_float_lower_bound(min_distance, packed_ray.t_min) ||
            !try_narrow_float_upper_bound(max_distance, packed_ray.t_max)) {
            tc_log_error("[TcMesh] Raycast range is outside the finite float magnitude range (min=%.17g, max=%.17g)",
                         min_distance,
                         max_distance);
            return std::nullopt;
        }
        if (packed_ray.t_min > packed_ray.t_max) {
            tc_log_error("[TcMesh] Raycast range contains no representable float distances (min=%.17g, max=%.17g)",
                         min_distance,
                         max_distance);
            return std::nullopt;
        }

        tc_mesh_hit packed_hit{};
        if (!tc_mesh_raycast_handle(handle, &packed_ray, &packed_hit)) {
            return std::nullopt;
        }

        return TcMeshRayHit{
            static_cast<double>(packed_hit.t),
            packed_hit.position.to_double(),
            packed_hit.normal.to_double(),
            packed_hit.barycentric.to_double(),
            packed_hit.triangle_index,
            {packed_hit.indices[0], packed_hit.indices[1], packed_hit.indices[2]},
        };
    }

    std::optional<TcMeshSurfaceEdgeHit> TcMesh::find_surface_edge(uint32_t start_triangle,
                                                                  const Vec3& point,
                                                                  const Vec3& normal,
                                                                  std::optional<Vec3> up,
                                                                  std::optional<Vec3> metric) const {
        if (!is_valid()) {
            tc_log_error("[TcMesh] Cannot find a surface edge on an invalid or stale mesh handle");
            return std::nullopt;
        }

        PackedSurfaceEdgeInputs packed;
        tc_mesh_surface_edge_query query{};
        if (!try_pack_surface_edge_inputs(point, up, metric, packed) ||
            !try_pack_surface_edge_direction(normal, "normal", query.normal)) {
            return std::nullopt;
        }
        query.start_triangle = start_triangle;
        query.point = packed.point;
        query.up = packed.up;
        query.metric = packed.metric;

        tc_mesh_surface_edge_hit hit{};
        if (!tc_mesh_find_surface_edge_query_handle(handle, &query, &hit)) {
            return std::nullopt;
        }
        return unpack_surface_edge_hit(hit);
    }

    std::optional<TcMeshSurfaceEdgeHit> TcMesh::find_surface_edge_aligned(uint32_t start_triangle,
                                                                          const Vec3& point,
                                                                          const Vec3& normal,
                                                                          const Vec3& edge_direction,
                                                                          double max_angle_degrees,
                                                                          std::optional<Vec3> up,
                                                                          std::optional<Vec3> metric) const {
        if (!is_valid()) {
            tc_log_error("[TcMesh] Cannot find an aligned surface edge on an invalid or stale mesh handle");
            return std::nullopt;
        }
        PackedSurfaceEdgeInputs packed;
        tc_mesh_surface_edge_query query{};
        if (!try_pack_surface_edge_angle(max_angle_degrees, query.max_angle_degrees)) {
            return std::nullopt;
        }
        if (!try_pack_surface_edge_inputs(point, up, metric, packed) ||
            !try_pack_surface_edge_direction(normal, "normal", query.normal) ||
            !try_pack_surface_edge_direction(edge_direction, "edge direction", query.edge_direction)) {
            return std::nullopt;
        }
        if (!validate_surface_edge_metric_product(query.edge_direction, packed.metric, "edge direction")) {
            return std::nullopt;
        }

        query.start_triangle = start_triangle;
        query.point = packed.point;
        query.up = packed.up;
        query.metric = packed.metric;
        query.use_direction_filter = true;

        tc_mesh_surface_edge_hit hit{};
        if (!tc_mesh_find_surface_edge_query_handle(handle, &query, &hit)) {
            return std::nullopt;
        }
        return unpack_surface_edge_hit(hit);
    }

    std::optional<TcMeshSurfaceEdgeHit>
    TcMesh::find_nearest_surface_edge(const Vec3& point, std::optional<Vec3> up, std::optional<Vec3> metric) const {
        if (!is_valid()) {
            tc_log_error("[TcMesh] Cannot find the nearest surface edge on an invalid or stale mesh handle");
            return std::nullopt;
        }

        PackedSurfaceEdgeInputs packed;
        if (!try_pack_surface_edge_inputs(point, up, metric, packed)) {
            return std::nullopt;
        }

        tc_mesh_surface_edge_hit hit{};
        if (!tc_mesh_find_nearest_surface_edge_metric_handle(handle, packed.point, packed.up, packed.metric, &hit)) {
            return std::nullopt;
        }
        return unpack_surface_edge_hit(hit);
    }

    TcMesh TcMesh::from_mesh3(const Mesh3& mesh,
                              const std::string& override_name,
                              const std::string& override_uuid,
                              const tc_vertex_layout* custom_layout) {
        if (mesh.vertices.empty()) {
            return TcMesh();
        }

        // Use override_uuid if provided, otherwise use mesh.uuid
        std::string uuid_str = override_uuid.empty() ? mesh.uuid : override_uuid;

        if (!uuid_str.empty()) {
            auto existing = from_uuid(uuid_str);
            if (existing.version())
                return existing;
        }
        TcMeshDraft builder;
        if (!pack_mesh(builder, mesh, custom_layout))
            return {};
        if (uuid_str.empty()) {
            const auto& b = builder.data;
            uuid_str = geometry_uuid({b.vertices, b.vertex_count, b.indices, b.index_count, &b.layout});
        }
        auto result = get_or_create(uuid_str);
        const auto& label = override_name.empty() ? mesh.name : override_name;
        if (!result.version() &&
            !tc_mesh_data_builder_commit(result.handle, 0, &builder.data, label.empty() ? nullptr : label.c_str()) &&
            !result.version())
            return {};
        return result;
    }

    TcMeshDraft TcMeshDraft::from_mesh3(const Mesh3& mesh) {
        TcMeshDraft builder;
        if (!pack_mesh(builder, mesh, nullptr))
            return {};
        return builder;
    }

    static bool valid_input(const TcMeshCreateInfo& info) {
        const auto& data = info.data;
        if (!data.vertices || !data.vertex_count || !data.layout || (data.index_count && !data.indices) ||
            (info.submesh_count && !info.submeshes) || !data.layout->stride ||
            data.layout->attrib_count > TC_VERTEX_ATTRIBS_MAX || info.submesh_count > SIZE_MAX / sizeof(tc_submesh) ||
            data.vertex_count > SIZE_MAX / data.layout->stride || data.index_count > SIZE_MAX / sizeof(uint32_t))
            return false;
        if (data.morph_target_count > SIZE_MAX / sizeof(tc_vec3f) / data.vertex_count) {
            tc_log_error("[TcMesh] morph array dimensions overflow");
            return false;
        }
        return true;
    }

    TcMeshDraft TcMeshDraft::from_interleaved(const TcMeshCreateInfo& info) {
        if (!valid_input(info))
            return {};
        const auto& data = info.data;
        TcMeshDraft builder;
        auto& b = builder.data;
        if (!tc_mesh_data_builder_allocate(&b, data.vertex_count, data.layout, data.index_count, info.submesh_count))
            return {};
        std::memcpy(b.vertices, data.vertices, b.vertex_capacity_bytes);
        if (data.index_count)
            std::memcpy(b.indices, data.indices, data.index_count * sizeof(uint32_t));
        b.draw_mode = info.draw_mode;
        if (info.submesh_count)
            std::memcpy(b.submeshes, info.submeshes, info.submesh_count * sizeof(tc_submesh));
        else if (b.submesh_count)
            b.submeshes[0].draw_mode = b.draw_mode;
        if (data.morph_target_count) {
            if (!tc_mesh_data_builder_allocate_morphs(&b, data.morph_target_count))
                return {};
            const size_t bytes = data.morph_target_count * data.vertex_count * sizeof(tc_vec3f);
            if (data.morph_positions)
                std::memcpy(b.morph_positions, data.morph_positions, bytes);
            if (data.morph_normals)
                std::memcpy(b.morph_normals, data.morph_normals, bytes);
            if (data.morph_weights)
                std::memcpy(b.morph_weights, data.morph_weights, data.morph_target_count * sizeof(float));
        }
        return builder;
    }

    TcMesh TcMesh::from_interleaved(const TcMeshCreateInfo& info) {
        if (!valid_input(info))
            return {};
        const auto& data = info.data;
        std::string uuid = info.uuid_hint;
        if (uuid.empty())
            uuid = geometry_uuid(data, info.draw_mode, info.submeshes, info.submesh_count);
        auto result = get_or_create(uuid);
        if (!result.is_valid() || result.version())
            return result;
        auto builder = TcMeshDraft::from_interleaved(info);
        auto& b = builder.data;
        if (!b.vertices)
            return {};
        if (!tc_mesh_data_builder_commit(result.handle, 0, &b, info.name.empty() ? nullptr : info.name.c_str()) &&
            !result.version())
            return {};
        return result;
    }
} // namespace termin
