#pragma once

// TcMesh - RAII wrapper with handle-based access to tc_mesh
// Uses tc_mesh_handle with generation checking for safety

#include <tcbase/tc_log.h>
#include <tcbase/tc_value.h>
#include <termin/geom/ray3.hpp>
#include <tgfx/resources/tc_mesh.h>
#include <tgfx/resources/tc_mesh_registry.h>

#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <tgfx/tgfx_api.h>
#include <utility>
#include <vector>

namespace termin {

    // Forward declaration
    class Mesh3;

    struct TcMeshInterleavedDataView {
        const void* vertices = nullptr;
        size_t vertex_count = 0;
        const uint32_t* indices = nullptr;
        size_t index_count = 0;
        const tc_vertex_layout* layout = nullptr;
        // Optional target-major arrays. Missing inputs are zero-filled.
        size_t morph_target_count = 0;
        const tc_vec3f* morph_positions = nullptr;
        const tc_vec3f* morph_normals = nullptr;
        const float* morph_weights = nullptr;
    };

    struct TcMeshCreateInfo {
        TcMeshInterleavedDataView data;
        const tc_submesh* submeshes = nullptr;
        size_t submesh_count = 0;
        std::string name;
        std::string uuid_hint;
        tc_draw_mode draw_mode = TC_DRAW_TRIANGLES;
    };

    // Not registered or published. The final owner either transfers all
    // buffers to a builder or releases them in termin-mesh.
    struct TcMeshDraft {
        tc_mesh_data_builder data{};
        TcMeshDraft() = default;
        TcMeshDraft(const TcMeshDraft&) = delete;
        TcMeshDraft& operator=(const TcMeshDraft&) = delete;
        TcMeshDraft(TcMeshDraft&& other) noexcept : data(std::exchange(other.data, {})) {}
        ~TcMeshDraft() { tc_mesh_data_builder_discard(&data); }
        static TGFX_API TcMeshDraft from_mesh3(const Mesh3& mesh);
        static TGFX_API TcMeshDraft from_interleaved(const TcMeshCreateInfo& info);
    };

    /** Rich result of a mesh-local metric raycast. */
    struct TcMeshRayHit {
        double distance = 0.0;
        Vec3 position{};
        Vec3 normal{};
        Vec3 barycentric{};
        uint32_t triangle_index = 0;
        std::array<uint32_t, 3> indices{};
    };

    /** Rich result of a mesh-local surface-edge query. */
    struct TcMeshSurfaceEdgeHit {
        Vec3 point{};
        std::array<uint32_t, 2> indices{};
        double distance = 0.0;
        int32_t side = 0;
    };

    // A copy pins the same version. Never extract a pointer from a temporary.
    class TcMeshRead {
        const tc_mesh* data_ = nullptr;
        explicit TcMeshRead(const tc_mesh* data)
            : data_(data) {}

    public:
        TcMeshRead() = default;
        static TcMeshRead read(tc_mesh_handle h) {
            return TcMeshRead(tc_mesh_read(h));
        }
        static TcMeshRead read_loaded(tc_mesh_handle h) {
            return TcMeshRead(tc_mesh_read_loaded(h));
        }
        static TcMeshRead for_frame(tc_mesh_handle h) {
            return TcMeshRead(tc_mesh_read_for_frame(h));
        }
        static TcMeshRead retain(const tc_mesh* data) {
            return TcMeshRead(tc_mesh_read_retain(data));
        }
        TcMeshRead(const TcMeshRead& other)
            : data_(tc_mesh_read_retain(other.data_)) {}
        TcMeshRead(TcMeshRead&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        TcMeshRead& operator=(TcMeshRead other) noexcept {
            std::swap(data_, other.data_);
            return *this;
        }
        ~TcMeshRead() {
            tc_mesh_read_release(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        const tc_mesh* get() const& {
            return data_;
        }
        const tc_mesh* get() const&& = delete;
        const tc_mesh* operator->() const& {
            return data_;
        }
        const tc_mesh* operator->() const&& = delete;
        const tc_mesh& operator*() const& {
            return *data_;
        }
        const tc_mesh& operator*() const&& = delete;
    };

    // TcMesh - GPU-ready mesh wrapper
    // Stores handle (index + generation) instead of raw pointer
    class TGFX_API TcMesh {
    public:
        tc_mesh_handle handle = tc_mesh_handle_invalid();

        TcMesh() = default;

        // Construct from a weak handle. adopt consumes a strong result of
        // create/declare/get_or_create without an extra increment.
        explicit TcMesh(tc_mesh_handle h) {
            if (tc_mesh_acquire(h))
                handle = h;
        }

        static TcMesh adopt(tc_mesh_handle owned) {
            TcMesh result;
            result.handle = owned;
            return result;
        }

        TcMesh(const TcMesh& other)
            : TcMesh(other.handle) {}
        TcMesh(TcMesh&& other) noexcept
            : handle(std::exchange(other.handle, tc_mesh_handle_invalid())) {}
        TcMesh& operator=(TcMesh other) noexcept {
            std::swap(handle, other.handle);
            return *this;
        }
        ~TcMesh() {
            if (!tc_mesh_handle_is_invalid(handle))
                tc_mesh_release(handle);
        }

        [[nodiscard]] TcMeshRead read() const {
            return TcMeshRead::read(handle);
        }
        [[nodiscard]] TcMeshRead read_loaded() const {
            return TcMeshRead::read_loaded(handle);
        }
        bool is_valid() const {
            return tc_mesh_is_valid(handle);
        }
        std::string uuid() const {
            tc_mesh_info info{};
            return tc_mesh_get_info(handle, &info) ? info.uuid : "";
        }
        const char* name() const {
            tc_mesh_info info{};
            return tc_mesh_get_info(handle, &info) && info.name ? info.name : "";
        }
        uint32_t version() const {
            return tc_mesh_version(handle);
        }
        size_t vertex_count() const {
            auto m = read_loaded();
            return m ? m->vertex_count : 0;
        }
        size_t index_count() const {
            auto m = read_loaded();
            return m ? m->index_count : 0;
        }
        size_t triangle_count() const {
            return index_count() / 3;
        }
        uint16_t stride() const {
            auto m = read_loaded();
            return m ? m->layout.stride : 0;
        }
        tc_draw_mode draw_mode() const {
            auto m = read_loaded();
            return m ? static_cast<tc_draw_mode>(m->draw_mode) : TC_DRAW_TRIANGLES;
        }
        size_t submesh_count() const {
            auto m = read_loaded();
            return m ? m->submesh_count : 0;
        }
        bool set_submeshes(const std::vector<tc_submesh>& submeshes) {
            return tc_mesh_set_submeshes(handle, submeshes.data(), submeshes.size());
        }
        bool set_draw_mode(tc_draw_mode mode) {
            return tc_mesh_set_draw_mode(handle, mode);
        }

        // Trigger lazy load if mesh is declared but not loaded
        bool ensure_loaded() {
            return tc_mesh_ensure_loaded(handle);
        }

        tc_value serialize_to_value() const {
            tc_value d = tc_value_dict_new();
            if (!is_valid()) {
                tc_value_dict_set(&d, "type", tc_value_string("none"));
                return d;
            }
            tc_value_dict_set(&d, "uuid", tc_value_string(uuid().c_str()));
            tc_value_dict_set(&d, "name", tc_value_string(name()));
            tc_value_dict_set(&d, "type", tc_value_string("uuid"));
            tc_value_dict_set(&d, "kind", tc_value_string("tc_mesh"));
            return d;
        }

        void deserialize_from(const tc_value* data, void* = nullptr) {
            const char* mesh_name = nullptr;
            if (data && data->type == TC_VALUE_STRING) {
                mesh_name = data->data.s;
            } else if (data && data->type == TC_VALUE_DICT) {
                const tc_value* name_val = tc_value_dict_get(const_cast<tc_value*>(data), "name");
                if (name_val && name_val->type == TC_VALUE_STRING)
                    mesh_name = name_val->data.s;
                const tc_value* uuid_val = tc_value_dict_get(const_cast<tc_value*>(data), "uuid");
                if (uuid_val && uuid_val->type == TC_VALUE_STRING && uuid_val->data.s && uuid_val->data.s[0]) {
                    TcMesh existing(tc_mesh_find(uuid_val->data.s));
                    *this =
                        existing.is_valid() ? std::move(existing) : adopt(tc_mesh_declare(uuid_val->data.s, mesh_name));
                    return;
                }
            }

            tc_mesh_handle h = tc_mesh_handle_invalid();
            if (mesh_name && mesh_name[0] && strcmp(mesh_name, "(None)") != 0) {
                h = tc_mesh_find_by_name(mesh_name);
                if (tc_mesh_handle_is_invalid(h))
                    tc_log_error("[TcMesh] Mesh '%s' not found", mesh_name);
            }
            *this = TcMesh(h);
        }

        // Populate existing TcMesh with data from Mesh3
        bool set_from_mesh3(const Mesh3& mesh, const tc_vertex_layout* custom_layout = nullptr);

        /**
         * Finds the nearest triangle hit in the closed metric-distance range.
         *
         * Direction magnitude is ignored. For a non-unit direction, position
         * is origin + normalized(direction) * distance rather than
         * ray.point_at(distance). Range endpoints are rounded inward at the
         * packed-float boundary. Invalid inputs are logged and return no hit.
         */
        [[nodiscard]] std::optional<TcMeshRayHit>
        raycast(const Ray3& ray, double min_distance = 0.0, double max_distance = 1000000.0) const;

        /**
         * Finds the nearest boundary edge of the connected surface containing
         * start_triangle. Direction magnitudes are ignored; metric contains
         * finite per-axis distance multipliers no smaller than 1e-8. Invalid
         * inputs are logged and return no hit. Points and tangent directions
         * transform by metric; normals transform by its inverse transpose.
         */
        [[nodiscard]] std::optional<TcMeshSurfaceEdgeHit>
        find_surface_edge(uint32_t start_triangle,
                          const Vec3& point,
                          const Vec3& normal,
                          std::optional<Vec3> up = std::nullopt,
                          std::optional<Vec3> metric = std::nullopt) const;

        /** Same query, restricted to unoriented edge directions within [0, 90] degrees. */
        [[nodiscard]] std::optional<TcMeshSurfaceEdgeHit>
        find_surface_edge_aligned(uint32_t start_triangle,
                                  const Vec3& point,
                                  const Vec3& normal,
                                  const Vec3& edge_direction,
                                  double max_angle_degrees,
                                  std::optional<Vec3> up = std::nullopt,
                                  std::optional<Vec3> metric = std::nullopt) const;

        /** Finds the nearest surface first when no starting triangle is available. */
        [[nodiscard]] std::optional<TcMeshSurfaceEdgeHit> find_nearest_surface_edge(
            const Vec3& point, std::optional<Vec3> up = std::nullopt, std::optional<Vec3> metric = std::nullopt) const;

        // Create TcMesh from Mesh3 (CPU mesh)
        static TcMesh from_mesh3(const Mesh3& mesh,
                                 const std::string& override_name = "",
                                 const std::string& override_uuid = "",
                                 const tc_vertex_layout* custom_layout = nullptr);

        // Create TcMesh from raw interleaved vertex data.
        static TcMesh from_interleaved(const TcMeshCreateInfo& create_info);

        // Get by UUID from registry
        static TcMesh from_uuid(const std::string& uuid) {
            tc_mesh_handle h = tc_mesh_find(uuid.c_str());
            if (tc_mesh_handle_is_invalid(h)) {
                return TcMesh();
            }
            return TcMesh(h);
        }

        // Get or create by UUID
        static TcMesh get_or_create(const std::string& uuid) {
            return adopt(tc_mesh_get_or_create(uuid.c_str()));
        }
    };

} // namespace termin
