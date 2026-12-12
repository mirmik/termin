#include <charconv>
#include <climits>
#include <stdexcept>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/unordered_map.h>
#include <nanobind/stl/vector.h>

#include "inspect/tc_inspect_python.hpp"
#include "termin/inspect/tc_kind.hpp"
#include "termin/voxels/voxel_grid.hpp"
#include "termin/voxels/voxel_grid_handle.hpp"
#include <tcbase/tc_log.hpp>

namespace nb = nanobind;
using namespace termin::voxels;
using namespace termin;

using FloatArray = nb::ndarray<const double, nb::c_contig, nb::device::cpu>;
using IndexArray = nb::ndarray<nb::numpy, nb::ro, nb::device::cpu>;

[[noreturn]] void reject_input(const std::string& message) {
    tc::Log::error("[voxels] %s", message.c_str());
    throw std::invalid_argument(message);
}

Vec3 array_vec3(const FloatArray& arr) {
    if (arr.ndim() != 1 || arr.shape(0) != 3)
        reject_input("expected a vector with shape (3,)");
    const auto* ptr = arr.data();
    return {ptr[0], ptr[1], ptr[2]};
}

Vec3 read_vec3(nb::handle value) {
    if (nb::isinstance<Vec3>(value))
        return nb::cast<Vec3>(value);
    if (nb::isinstance<nb::tuple>(value) || nb::isinstance<nb::list>(value)) {
        const auto seq = nb::cast<nb::sequence>(value);
        if (nb::len(seq) != 3)
            reject_input("expected a sequence of three coordinates");
        return {nb::cast<double>(seq[0]), nb::cast<double>(seq[1]), nb::cast<double>(seq[2])};
    }
    FloatArray arr;
    if (!nb::try_cast(value, arr))
        reject_input("expected a vector with shape (3,)");
    return array_vec3(arr);
}

std::vector<Vec3> numpy_to_vec3_vector(const FloatArray& arr) {
    if (arr.ndim() != 2 || arr.shape(1) != 3)
        reject_input("vertices must have shape (N, 3)");
    std::vector<Vec3> result;
    result.reserve(arr.shape(0));
    const auto* ptr = arr.data();
    for (size_t i = 0; i < arr.shape(0); ++i)
        result.emplace_back(ptr[i * 3], ptr[i * 3 + 1], ptr[i * 3 + 2]);
    return result;
}

std::vector<std::tuple<int, int, int>> numpy_to_triangles(IndexArray arr) {
    if (arr.ndim() != 2 || arr.shape(1) != 3)
        reject_input("triangles must have shape (M, 3)");
    const auto code = static_cast<nb::dlpack::dtype_code>(arr.dtype().code);
    if (code != nb::dlpack::dtype_code::Int && code != nb::dlpack::dtype_code::UInt)
        reject_input("triangles must contain integer indices");

    // Do not let an implicit conversion to int32 turn e.g. 2**32 into vertex zero.
    const auto indices = nb::cast<nb::ndarray<const int64_t, nb::c_contig, nb::device::cpu>>(arr.cast());
    const auto* ptr = indices.data();
    const auto index_at = [&](size_t i) {
        if (ptr[i] < 0 || ptr[i] > INT_MAX)
            reject_input("triangle " + std::to_string(i / 3) + ": vertex index outside the non-negative int range");
        return static_cast<int>(ptr[i]);
    };
    std::vector<std::tuple<int, int, int>> result;
    result.reserve(arr.shape(0));
    for (size_t i = 0; i < arr.shape(0); ++i)
        result.emplace_back(index_at(i * 3), index_at(i * 3 + 1), index_at(i * 3 + 2));
    return result;
}

// Helper: surface normals to dict (list of normals per voxel)
nb::dict surface_normals_to_dict(const std::unordered_map<VoxelKey, std::vector<Vec3>, ChunkKeyHash>& normals) {
    nb::dict result;
    for (const auto& [key, normal_list] : normals) {
        nb::tuple py_key = nb::make_tuple(std::get<0>(key), std::get<1>(key), std::get<2>(key));
        nb::list py_normals;
        for (const auto& normal : normal_list) {
            double* data = new double[3]{normal.x, normal.y, normal.z};
            nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
            auto py_normal = nb::ndarray<nb::numpy, double, nb::shape<3>>(data, {3}, owner);
            py_normals.append(py_normal);
        }
        result[py_key] = py_normals;
    }
    return result;
}

void serialize_surface_normals(nb::dict& result, const VoxelGrid& grid) {
    const auto& normals = grid.surface_normals();
    if (normals.empty()) {
        return;
    }
    nb::dict normals_dict;
    for (const auto& [key, normal_list] : normals) {
        int vx = std::get<0>(key);
        int vy = std::get<1>(key);
        int vz = std::get<2>(key);
        std::string key_str = std::to_string(vx) + "," + std::to_string(vy) + "," + std::to_string(vz);
        nb::list py_normals;
        for (const auto& normal : normal_list) {
            py_normals.append(nb::make_tuple(normal.x, normal.y, normal.z));
        }
        normals_dict[nb::str(key_str.c_str())] = py_normals;
    }
    result["surface_normals"] = normals_dict;
}

VoxelKey parse_key(const std::string& key) {
    int coordinates[3]{};
    const char* cursor = key.data();
    const char* end = cursor + key.size();
    for (int i = 0; i < 3; ++i) {
        const auto [next, error] = std::from_chars(cursor, end, coordinates[i]);
        if (error != std::errc{} || (i < 2 ? next == end || *next != ',' : next != end))
            reject_input("expected three comma-separated voxel indices, got " + key);
        cursor = i < 2 ? next + 1 : next;
    }
    return {coordinates[0], coordinates[1], coordinates[2]};
}

VoxelChunk deserialize_chunk(const nb::dict& data) {
    const auto base64 = nb::module_::import_("base64");
    const auto gzip = nb::module_::import_("gzip");
    const auto compressed = base64.attr("b64decode")(data["data"]);
    const auto raw = nb::cast<nb::bytes>(gzip.attr("decompress")(compressed));
    if (raw.size() != CHUNK_VOLUME)
        reject_input("chunk payload must contain exactly " + std::to_string(CHUNK_VOLUME) + " bytes");

    const auto* bytes = reinterpret_cast<const uint8_t*>(raw.c_str());
    VoxelChunk chunk;
    for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int y = 0; y < CHUNK_SIZE; ++y)
            for (int x = 0; x < CHUNK_SIZE; ++x)
                chunk.set(x, y, z, bytes[chunk.index(x, y, z)]);
    return chunk;
}

void deserialize_surface_normals(VoxelGrid& grid, const nb::dict& data) {
    if (!data.contains("surface_normals")) {
        return;
    }
    nb::dict normals_dict = nb::cast<nb::dict>(data["surface_normals"]);
    for (auto item : normals_dict) {
        const auto [vx, vy, vz] = parse_key(nb::cast<std::string>(item.first));
        nb::sequence normal_data = nb::cast<nb::sequence>(item.second);
        std::vector<Vec3> normals;
        if (nb::len(normal_data) == 3 && !nb::isinstance<nb::sequence>(normal_data[0])) {
            normals.push_back(read_vec3(item.second));
        } else {
            for (nb::handle normal : normal_data) {
                normals.push_back(read_vec3(normal));
            }
        }
        grid.set_surface_normals(vx, vy, vz, normals);
    }
}

VoxelGrid voxel_grid_from_dict(const nb::dict& data) {
    Vec3 origin = Vec3::zero();
    if (data.contains("origin")) {
        origin = read_vec3(data["origin"]);
    }
    double cell_size = data.contains("cell_size") ? nb::cast<double>(data["cell_size"]) : 0.25;
    std::string name = data.contains("name") ? nb::cast<std::string>(data["name"]) : "";
    std::string source_path = data.contains("path") ? nb::cast<std::string>(data["path"]) : "";

    VoxelGrid grid(cell_size, origin, name, source_path);

    if (data.contains("chunks")) {
        nb::dict chunks_dict = nb::cast<nb::dict>(data["chunks"]);
        for (auto item : chunks_dict) {
            const auto [cx, cy, cz] = parse_key(nb::cast<std::string>(item.first));
            for (int coordinate : {cx, cy, cz}) {
                if (coordinate < INT_MIN / CHUNK_SIZE || coordinate > INT_MAX / CHUNK_SIZE)
                    reject_input("chunk index outside the voxel index range");
            }
            const auto chunk = deserialize_chunk(nb::cast<nb::dict>(item.second));
            for (const auto& [x, y, z, value] : chunk.iter_non_empty())
                grid.set(cx * CHUNK_SIZE + x, cy * CHUNK_SIZE + y, cz * CHUNK_SIZE + z, value);
        }
    }

    deserialize_surface_normals(grid, data);
    return grid;
}

void register_voxel_grid_kind_handlers() {
    static bool registered = false;
    if (registered) {
        return;
    }

    // The legacy kind name is kept for scene compatibility; the value type is TcVoxelGrid.
    tc::register_cpp_handle_kind<TcVoxelGrid>("voxel_grid_handle");

    nb::module_ voxels_module = nb::module_::import_("termin.voxels._voxels_native");
    nb::object voxel_grid_type = voxels_module.attr("TcVoxelGrid");
    tc::KindRegistry::instance().register_type(voxel_grid_type, "voxel_grid_handle");
    tc::KindRegistry::instance().register_python(
        "voxel_grid_handle", voxel_grid_type.attr("serialize"), voxel_grid_type.attr("deserialize"));

    registered = true;
}

NB_MODULE(_voxels_native, m) {
    m.doc() = "Native C++ voxelization module";

    // Constants
    m.attr("CHUNK_SIZE") = CHUNK_SIZE;
    m.attr("VOXEL_EMPTY") = VOXEL_EMPTY;
    m.attr("VOXEL_SOLID") = VOXEL_SOLID;
    m.attr("VOXEL_SURFACE") = VOXEL_SURFACE;

    // VoxelChunk class
    nb::class_<VoxelChunk>(m, "VoxelChunk")
        .def(nb::init<>())
        .def("get", &VoxelChunk::get)
        .def("set", &VoxelChunk::set)
        .def("fill", &VoxelChunk::fill)
        .def("clear", &VoxelChunk::clear)
        .def_prop_ro("is_empty", &VoxelChunk::is_empty)
        .def_prop_ro("non_empty_count", &VoxelChunk::non_empty_count)
        .def("iter_non_empty", &VoxelChunk::iter_non_empty)
        .def_prop_ro(
            "data",
            [](const VoxelChunk& c) {
                // Return as numpy array
                uint8_t* data = new uint8_t[CHUNK_VOLUME];
                const auto& chunk_data = c.data();
                for (int z = 0; z < CHUNK_SIZE; z++) {
                    for (int y = 0; y < CHUNK_SIZE; y++) {
                        for (int x = 0; x < CHUNK_SIZE; x++) {
                            data[x + y * CHUNK_SIZE + z * CHUNK_SIZE * CHUNK_SIZE] =
                                chunk_data[x + y * CHUNK_SIZE + z * CHUNK_SIZE * CHUNK_SIZE];
                        }
                    }
                }
                nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<uint8_t*>(p); });
                size_t shape[3] = {CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE};
                return nb::ndarray<nb::numpy, uint8_t>(data, 3, shape, owner);
            },
            nb::rv_policy::move)
        .def("serialize",
             [](const VoxelChunk& c) {
                 nb::module_ gzip = nb::module_::import_("gzip");
                 nb::module_ base64 = nb::module_::import_("base64");

                 // Get raw data as bytes
                 const auto& data = c.data();
                 nb::bytes raw_bytes(reinterpret_cast<const char*>(data.data()), CHUNK_VOLUME);

                 // Compress and encode
                 nb::bytes compressed = nb::cast<nb::bytes>(gzip.attr("compress")(raw_bytes));
                 nb::object encoded = base64.attr("b64encode")(compressed).attr("decode")("ascii");

                 nb::dict result;
                 result["data"] = encoded;
                 result["count"] = c.non_empty_count();
                 return result;
             })
        .def_static("deserialize", &deserialize_chunk)
        .def("recalculate_count", [](VoxelChunk& c) {
            // Recalculate count by iterating all data
            // For C++ VoxelChunk, count is always accurate, but we provide this for compatibility
        });

    // VoxelGrid class
    nb::class_<VoxelGrid>(m, "VoxelGrid")
        .def(
            "__init__",
            [](VoxelGrid* self, double cell_size, nb::object origin, std::string name, std::string source_path) {
                const Vec3 o = origin.is_none() ? Vec3::zero() : read_vec3(origin);
                new (self) VoxelGrid(cell_size, o, name, source_path);
            },
            nb::arg("cell_size") = 0.25,
            nb::arg("origin") = nb::none(),
            nb::arg("name") = "",
            nb::arg("source_path") = "")

        // Properties (as Python properties, not methods, for compatibility)
        .def_prop_ro("cell_size", &VoxelGrid::cell_size)
        .def_prop_ro("chunk_count", &VoxelGrid::chunk_count)
        .def_prop_ro("voxel_count", &VoxelGrid::voxel_count)
        .def_prop_rw(
            "name",
            [](const VoxelGrid& g) { return g.name(); },
            [](VoxelGrid& g, const std::string& n) { g.set_name(n); })
        .def_prop_rw(
            "source_path",
            [](const VoxelGrid& g) { return g.source_path(); },
            [](VoxelGrid& g, const std::string& p) { g.set_source_path(p); })
        .def_prop_ro(
            "origin",
            [](const VoxelGrid& g) {
                Vec3 o = g.origin();
                double* data = new double[3]{o.x, o.y, o.z};
                nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                return nb::ndarray<nb::numpy, double, nb::shape<3>>(data, {3}, owner);
            },
            nb::rv_policy::move)
        .def_prop_ro(
            "surface_normals",
            [](const VoxelGrid& grid) { return surface_normals_to_dict(grid.surface_normals()); },
            nb::rv_policy::move)

        // Voxel access
        .def("get", &VoxelGrid::get)
        .def("set", &VoxelGrid::set)
        .def("clear", &VoxelGrid::clear)

        .def("get_at_world", [](const VoxelGrid& grid, FloatArray pos) { return grid.get_at_world(array_vec3(pos)); })
        .def("set_at_world",
             [](VoxelGrid& grid, FloatArray pos, uint8_t value) { grid.set_at_world(array_vec3(pos), value); })

        .def("world_to_voxel",
             [](const VoxelGrid& grid, FloatArray pos) { return grid.world_to_voxel(array_vec3(pos)); })

        .def("voxel_to_world",
             [](const VoxelGrid& grid, int vx, int vy, int vz) {
                 Vec3 w = grid.voxel_to_world(vx, vy, vz);
                 double* data = new double[3]{w.x, w.y, w.z};
                 nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 return nb::ndarray<nb::numpy, double, nb::shape<3>>(data, {3}, owner);
             })

        .def("voxel_to_chunk",
             [](const VoxelGrid& grid, int vx, int vy, int vz) {
                 auto [chunk_key, local] = grid.voxel_to_chunk(vx, vy, vz);
                 return nb::make_tuple(
                     nb::make_tuple(std::get<0>(chunk_key), std::get<1>(chunk_key), std::get<2>(chunk_key)),
                     nb::make_tuple(std::get<0>(local), std::get<1>(local), std::get<2>(local)));
             })

        // Chunk access
        .def("get_chunk",
             [](const VoxelGrid& grid, int cx, int cy, int cz) -> nb::object {
                 const VoxelChunk* chunk = grid.get_chunk(cx, cy, cz);
                 if (!chunk)
                     return nb::none();
                 // Return copy to avoid dangling pointer issues
                 return nb::cast(*chunk);
             })
        .def("iter_chunks",
             [](const VoxelGrid& grid) {
                 nb::list result;
                 for (const auto& [key, chunk_ptr] : grid.iter_chunks()) {
                     nb::tuple py_key = nb::make_tuple(std::get<0>(key), std::get<1>(key), std::get<2>(key));
                     result.append(nb::make_tuple(py_key, *chunk_ptr));
                 }
                 return result;
             })

        .def("iter_non_empty", &VoxelGrid::iter_non_empty)

        // Bounds
        .def("bounds",
             [](const VoxelGrid& grid) -> nb::object {
                 auto b = grid.bounds();
                 if (!b)
                     return nb::none();
                 auto [min_v, max_v] = *b;
                 return nb::make_tuple(nb::make_tuple(std::get<0>(min_v), std::get<1>(min_v), std::get<2>(min_v)),
                                       nb::make_tuple(std::get<0>(max_v), std::get<1>(max_v), std::get<2>(max_v)));
             })
        .def("world_bounds",
             [](const VoxelGrid& grid) -> nb::object {
                 auto b = grid.world_bounds();
                 if (!b)
                     return nb::none();
                 auto [min_w, max_w] = *b;
                 double* min_data = new double[3]{min_w.x, min_w.y, min_w.z};
                 double* max_data = new double[3]{max_w.x, max_w.y, max_w.z};
                 nb::capsule min_owner(min_data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 nb::capsule max_owner(max_data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 auto min_arr = nb::ndarray<nb::numpy, double, nb::shape<3>>(min_data, {3}, min_owner);
                 auto max_arr = nb::ndarray<nb::numpy, double, nb::shape<3>>(max_data, {3}, max_owner);
                 return nb::make_tuple(min_arr, max_arr);
             })

        // Voxelization
        .def(
            "voxelize_mesh",
            [](VoxelGrid& grid, FloatArray vertices, IndexArray triangles, uint8_t voxel_type) {
                auto verts = numpy_to_vec3_vector(vertices);
                auto tris = numpy_to_triangles(triangles);
                return grid.voxelize_mesh(verts, tris, voxel_type);
            },
            nb::arg("vertices"),
            nb::arg("triangles"),
            nb::arg("voxel_type") = VOXEL_SOLID)

        .def("fill_interior", &VoxelGrid::fill_interior, nb::arg("fill_value") = VOXEL_SOLID)

        .def("mark_surface", &VoxelGrid::mark_surface, nb::arg("surface_value") = VOXEL_SURFACE)

        .def("clear_by_type", &VoxelGrid::clear_by_type, nb::arg("type_to_clear") = VOXEL_SOLID)

        .def("extract_surface", &VoxelGrid::extract_surface, nb::arg("surface_value") = VOXEL_SOLID)

        // Surface normals
        .def("compute_surface_normals",
             [](VoxelGrid& grid, FloatArray vertices, IndexArray triangles) {
                 auto verts = numpy_to_vec3_vector(vertices);
                 auto tris = numpy_to_triangles(triangles);
                 return grid.compute_surface_normals(verts, tris);
             })

        .def("get_surface_normal",
             [](const VoxelGrid& grid, int vx, int vy, int vz) -> nb::object {
                 if (!grid.has_surface_normal(vx, vy, vz)) {
                     return nb::none();
                 }
                 Vec3 n = grid.get_surface_normal(vx, vy, vz);
                 double* data = new double[3]{n.x, n.y, n.z};
                 nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 return nb::cast(nb::ndarray<nb::numpy, double, nb::shape<3>>(data, {3}, owner));
             })

        .def("get_surface_normals",
             [](const VoxelGrid& grid, int vx, int vy, int vz) -> nb::object {
                 const auto& normals = grid.get_surface_normals(vx, vy, vz);
                 if (normals.empty())
                     return nb::none();
                 nb::list result;
                 for (const auto& n : normals) {
                     double* data = new double[3]{n.x, n.y, n.z};
                     nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                     result.append(nb::cast(nb::ndarray<nb::numpy, double, nb::shape<3>>(data, {3}, owner)));
                 }
                 return result;
             })

        .def("has_surface_normal", &VoxelGrid::has_surface_normal)

        .def("add_surface_normal",
             [](VoxelGrid& grid, int vx, int vy, int vz, FloatArray normal) {
                 grid.add_surface_normal(vx, vy, vz, array_vec3(normal));
             })

        .def("set_surface_normals",
             [](VoxelGrid& grid, int vx, int vy, int vz, nb::list normals) {
                 std::vector<Vec3> vec_normals;
                 for (auto item : normals)
                     vec_normals.push_back(read_vec3(item));
                 grid.set_surface_normals(vx, vy, vz, vec_normals);
             })

        // Serialization
        .def("serialize",
             [](const VoxelGrid& grid) {
                 if (!grid.source_path().empty()) {
                     nb::dict result;
                     result["type"] = "path";
                     result["path"] = grid.source_path();
                     return result;
                 }
                 // Inline serialization
                 nb::dict result;
                 result["type"] = "inline";
                 result["name"] = grid.name();
                 Vec3 o = grid.origin();
                 result["origin"] = nb::make_tuple(o.x, o.y, o.z);
                 result["cell_size"] = grid.cell_size();

                 nb::dict chunks_dict;
                 for (const auto& [key, chunk_ptr] : grid.iter_chunks()) {
                     int cx = std::get<0>(key);
                     int cy = std::get<1>(key);
                     int cz = std::get<2>(key);
                     std::string key_str = std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz);

                     // Serialize chunk
                     nb::module_ gzip = nb::module_::import_("gzip");
                     nb::module_ base64 = nb::module_::import_("base64");
                     const auto& data = chunk_ptr->data();
                     nb::bytes raw_bytes(reinterpret_cast<const char*>(data.data()), CHUNK_VOLUME);
                     nb::bytes compressed = nb::cast<nb::bytes>(gzip.attr("compress")(raw_bytes));
                     nb::object encoded = base64.attr("b64encode")(compressed).attr("decode")("ascii");

                     nb::dict chunk_data;
                     chunk_data["data"] = encoded;
                     chunk_data["count"] = chunk_ptr->non_empty_count();
                     chunks_dict[nb::str(key_str.c_str())] = chunk_data;
                 }
                 result["chunks"] = chunks_dict;
                 serialize_surface_normals(result, grid);
                 return result;
             })
        .def("direct_serialize",
             [](const VoxelGrid& grid) {
                 nb::dict result;
                 result["type"] = "inline";
                 result["name"] = grid.name();
                 Vec3 o = grid.origin();
                 result["origin"] = nb::make_tuple(o.x, o.y, o.z);
                 result["cell_size"] = grid.cell_size();

                 nb::dict chunks_dict;
                 for (const auto& [key, chunk_ptr] : grid.iter_chunks()) {
                     int cx = std::get<0>(key);
                     int cy = std::get<1>(key);
                     int cz = std::get<2>(key);
                     std::string key_str = std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz);

                     nb::module_ gzip = nb::module_::import_("gzip");
                     nb::module_ base64 = nb::module_::import_("base64");
                     const auto& data = chunk_ptr->data();
                     nb::bytes raw_bytes(reinterpret_cast<const char*>(data.data()), CHUNK_VOLUME);
                     nb::bytes compressed = nb::cast<nb::bytes>(gzip.attr("compress")(raw_bytes));
                     nb::object encoded = base64.attr("b64encode")(compressed).attr("decode")("ascii");

                     nb::dict chunk_data;
                     chunk_data["data"] = encoded;
                     chunk_data["count"] = chunk_ptr->non_empty_count();
                     chunks_dict[nb::str(key_str.c_str())] = chunk_data;
                 }
                 result["chunks"] = chunks_dict;
                 serialize_surface_normals(result, grid);
                 return result;
             })
        .def_static("deserialize", [](const nb::dict& data) { return voxel_grid_from_dict(data); })
        .def_static("direct_deserialize", [](const nb::dict& data) { return voxel_grid_from_dict(data); });

    // ========== TcVoxelGrid ==========
    nb::class_<TcVoxelGrid>(m, "TcVoxelGrid")
        .def(nb::init<>())
        .def_static("from_uuid", &TcVoxelGrid::from_uuid, nb::arg("uuid"))
        .def_static("from_name", &TcVoxelGrid::from_name, nb::arg("name"))
        .def_static("declare", &TcVoxelGrid::declare, nb::arg("uuid"), nb::arg("name") = "")
        .def_prop_ro("is_valid", &TcVoxelGrid::is_valid)
        .def_prop_ro("is_loaded", &TcVoxelGrid::is_loaded)
        .def_prop_ro("uuid", [](const TcVoxelGrid& self) { return std::string(self.uuid()); })
        .def_prop_ro("name", [](const TcVoxelGrid& self) { return std::string(self.name()); })
        .def_prop_ro("source_path", [](const TcVoxelGrid& self) { return std::string(self.source_path()); })
        .def_prop_ro("version", &TcVoxelGrid::version)
        .def_prop_ro("grid",
                     [](const TcVoxelGrid& self) -> nb::object {
                         VoxelGrid* grid = self.grid();
                         if (!grid) {
                             return nb::none();
                         }
                         return nb::cast(grid, nb::rv_policy::reference);
                     })
        .def("ensure_loaded", &TcVoxelGrid::ensure_loaded)
        .def("set_grid", &TcVoxelGrid::set_grid, nb::arg("grid"))
        .def("serialize",
             [](const TcVoxelGrid& self) {
                 nb::dict result;
                 if (self.is_valid()) {
                     result["uuid"] = std::string(self.uuid());
                     result["name"] = std::string(self.name());
                     std::string path = std::string(self.source_path());
                     result["type"] = path.empty() ? "uuid" : "path";
                     if (!path.empty()) {
                         result["path"] = path;
                     }
                 }
                 return result;
             })
        .def_static(
            "deserialize",
            [](nb::object data) {
                if (nb::isinstance<nb::str>(data))
                    return TcVoxelGrid::declare(nb::cast<std::string>(data));
                tc_value value = tc::nb_to_tc_value(data);
                TcVoxelGrid grid;
                grid.deserialize_from(&value);
                tc_value_free(&value);
                return grid;
            },
            nb::arg("data"));

    m.def(
        "declare_voxel_grid_asset",
        [](const std::string& uuid, const std::string& name) {
            TcVoxelGrid grid = TcVoxelGrid::declare(uuid, name);
            return grid.is_valid();
        },
        nb::arg("uuid"),
        nb::arg("name") = "");

    m.def("tc_voxel_grid_get_all_info", []() {
        nb::list result;
        size_t count = 0;
        tc_voxel_grid_info* infos = tc_voxel_grid_get_all_info(&count);
        for (size_t i = 0; i < count; ++i) {
            nb::dict info;
            info["handle"] = nb::make_tuple(infos[i].handle.index, infos[i].handle.generation);
            info["uuid"] = std::string(infos[i].uuid);
            info["name"] = infos[i].name ? std::string(infos[i].name) : "";
            info["source_path"] = infos[i].source_path ? std::string(infos[i].source_path) : "";
            info["ref_count"] = infos[i].ref_count;
            info["version"] = infos[i].version;
            info["is_loaded"] = infos[i].is_loaded != 0;
            result.append(info);
        }
        free(infos);
        return result;
    });

    m.def(
        "set_voxel_grid_asset_metadata",
        [](const std::string& uuid, const std::string& name, const std::string& source_path) {
            TcVoxelGrid grid = TcVoxelGrid::declare(uuid, name);
            tc_voxel_grid* raw = grid.get();
            if (!raw) {
                return false;
            }
            return tc_voxel_grid_set_metadata(
                raw, name.empty() ? nullptr : name.c_str(), source_path.empty() ? nullptr : source_path.c_str());
        },
        nb::arg("uuid"),
        nb::arg("name") = "",
        nb::arg("source_path") = "");

    m.def(
        "set_voxel_grid_asset_data",
        [](const std::string& uuid, const std::string& name, const std::string& source_path, const VoxelGrid& payload) {
            TcVoxelGrid grid = TcVoxelGrid::declare(uuid, name);
            tc_voxel_grid* raw = grid.get();
            if (!raw) {
                return false;
            }
            tc_voxel_grid_set_metadata(
                raw, name.empty() ? nullptr : name.c_str(), source_path.empty() ? nullptr : source_path.c_str());
            return grid.set_grid(payload);
        },
        nb::arg("uuid"),
        nb::arg("name"),
        nb::arg("source_path"),
        nb::arg("payload"));

    m.attr("VoxelGridHandle") = m.attr("TcVoxelGrid");

    m.def("register_voxel_grid_kind_handlers",
          &register_voxel_grid_kind_handlers,
          "Register voxel_grid_handle kind handlers explicitly.");

    // Standalone function for testing
    m.def("triangle_aabb_intersect",
          [](FloatArray v0, FloatArray v1, FloatArray v2, FloatArray center, FloatArray half_size) {
              return triangle_aabb_intersect(
                  array_vec3(v0), array_vec3(v1), array_vec3(v2), array_vec3(center), array_vec3(half_size));
          });
}
