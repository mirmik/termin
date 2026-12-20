// navmesh_module.cpp - NavMesh bindings module

#include "common.hpp"
#include "termin/navmesh/detour_navmesh_asset_utils.hpp"
#include "termin/navmesh/detour_pathfinding_world_component.hpp"
#include "termin/navmesh/navmesh_bake_source.hpp"
#include "termin/navmesh/navmesh_keeper_component.hpp"
#include "termin/navmesh/navmesh_query_space.hpp"
#include "termin/navmesh/off_mesh_link_component.hpp"
#include "termin/navmesh/pathfinding_world.hpp"
#include "termin/navmesh/recast_navmesh_builder_component.hpp"
#include "termin/navmesh/tc_navmesh_handle.hpp"
#include "termin/navmesh/surface_graph_resource.hpp"
#include "termin/navmesh/world_navmesh_link_component.hpp"
#include "termin/navmesh/world_navmesh_seam_component.hpp"
#include <inspect/tc_inspect_python.hpp>
#include <limits>
#include <nanobind/stl/array.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <termin/bindings/entity_helpers.hpp>
#include <termin/entity/component.hpp>
#include <termin/geom/general_pose3.hpp>
#include <termin/geom/pose3.hpp>
#include <termin/inspect/tc_kind_cpp_ext.hpp>
#include <termin/tc_scene.hpp>
#include <utility>

namespace termin {

    namespace {
        void register_navmesh_kind_handlers() {
            static bool registered = false;
            if (registered) {
                return;
            }

            tc::register_cpp_handle_kind<TcNavMesh>("navmesh_handle");

            nb::module_ navmesh_module = nb::module_::import_("termin.navmesh._navmesh_native");
            nb::object navmesh_type = navmesh_module.attr("TcNavMesh");
            tc::KindRegistry::instance().register_type(navmesh_type, "navmesh_handle");
            tc::KindRegistry::instance().register_python(
                "navmesh_handle",
                navmesh_type.attr("serialize"), navmesh_type.attr("deserialize"));

            registered = true;
        }

        Vec3f py_vec3(nb::handle value) {
            nb::sequence seq = nb::cast<nb::sequence>(value);
            return {
                nb::cast<float>(seq[0]),
                nb::cast<float>(seq[1]),
                nb::cast<float>(seq[2]),
            };
        }

        nb::list path_to_python(const std::vector<Vec3f>& path) {
            nb::list result;
            for (const auto& p : path) {
                nb::list item;
                item.append(p[0]);
                item.append(p[1]);
                item.append(p[2]);
                result.append(item);
            }
            return result;
        }

        nb::list point_to_python(const Vec3f& point) {
            nb::list result;
            result.append(point[0]);
            result.append(point[1]);
            result.append(point[2]);
            return result;
        }

        nb::list detailed_path_to_python(const DetourPathResult& path) {
            nb::list result;
            if (!path.success) {
                return result;
            }
            for (const DetourPathPoint& p : path.points) {
                nb::dict item;
                item["point"] = point_to_python(p.point);
                item["flags"] = p.flags;
                item["poly_ref"] = p.poly_ref;
                item["poly_type"] = p.poly_type;
                item["off_mesh_connection"] = p.off_mesh_connection;
                item["off_mesh_user_id"] = p.off_mesh_user_id;
                item["linear_segment"] = p.linear_segment;
                item["linear_user_id"] = p.linear_user_id;
                item["area"] = p.area;
                result.append(item);
            }
            return result;
        }

        nb::bytes bytes_from_vector(const std::vector<unsigned char>& data) {
            if (data.empty()) {
                return nb::bytes("", 0);
            }
            return nb::bytes(reinterpret_cast<const char*>(data.data()), data.size());
        }

        std::vector<unsigned char> bytes_to_vector(nb::handle value) {
            nb::bytes data = nb::cast<nb::bytes>(value);
            char* raw = nullptr;
            Py_ssize_t size = 0;
            if (PyBytes_AsStringAndSize(data.ptr(), &raw, &size) != 0 || raw == nullptr || size <= 0) {
                return {};
            }
            const unsigned char* begin = reinterpret_cast<const unsigned char*>(raw);
            return std::vector<unsigned char>(begin, begin + size);
        }

        tc_vec3 tc_vec3_from_vec3(const Vec3& value) {
            return {
                value.x,
                value.y,
                value.z,
            };
        }

        Vec3 tc_vec3_to_vec3(const tc_vec3& point) {
            return Vec3{point.x, point.y, point.z};
        }

        tc_navmesh_tile tile_from_python(nb::handle tile) {
            tc_navmesh_tile result{};
            result.x = nb::cast<int32_t>(tile.attr("x"));
            result.y = nb::cast<int32_t>(tile.attr("y"));
            result.layer = nb::cast<int32_t>(tile.attr("layer"));

            nb::bytes data = nb::cast<nb::bytes>(tile.attr("data"));
            char* raw = nullptr;
            Py_ssize_t size = 0;
            if (PyBytes_AsStringAndSize(data.ptr(), &raw, &size) == 0 && raw && size > 0) {
                result.data = reinterpret_cast<unsigned char*>(raw);
                result.data_size = static_cast<size_t>(size);
            }
            return result;
        }
    } // namespace

    void bind_recast_navmesh_builder(nb::module_& m) {
        // Import scene native so nanobind can find Component type for inheritance.
        nb::module_::import_("termin.scene._scene_native");

        nb::class_<TcNavMesh>(m, "TcNavMesh")
            .def(nb::init<>())
            .def_static("from_uuid", &TcNavMesh::from_uuid, nb::arg("uuid"))
            .def_static("from_name", &TcNavMesh::from_name, nb::arg("name"))
            .def_static("declare", &TcNavMesh::declare, nb::arg("uuid"), nb::arg("name") = "")
            .def_prop_ro("is_valid", &TcNavMesh::is_valid)
            .def_prop_ro("is_loaded", &TcNavMesh::is_loaded)
            .def_prop_ro("uuid", [](const TcNavMesh& self) { return std::string(self.uuid()); })
            .def_prop_ro("name", [](const TcNavMesh& self) { return std::string(self.name()); })
            .def_prop_ro("version", &TcNavMesh::version)
            .def_prop_ro("tile_version", &TcNavMesh::tile_version)
            .def("ensure_loaded", &TcNavMesh::ensure_loaded)
            .def("serialize",
                 [](const TcNavMesh& self) {
                     nb::dict result;
                     if (self.is_valid()) {
                         result["uuid"] = std::string(self.uuid());
                         result["name"] = std::string(self.name());
                         result["type"] = "uuid";
                     }
                     return result;
                 })
            .def_static(
                "deserialize",
                [](nb::object data) {
                    if (nb::isinstance<nb::str>(data))
                        return TcNavMesh::declare(nb::cast<std::string>(data));
                    tc_value value = tc::nb_to_tc_value(data);
                    TcNavMesh navmesh;
                    navmesh.deserialize_from(&value);
                    tc_value_free(&value);
                    return navmesh;
                },
                nb::arg("data"));

        m.attr("NavMeshHandle") = m.attr("TcNavMesh");

        m.def("validate_detour_navmesh", [](const std::string& content) {
            read_detour_navmesh(content, nullptr);
        });

        m.def(
            "declare_navmesh_asset",
            [](const std::string& uuid, const std::string& name) {
                TcNavMesh navmesh = TcNavMesh::declare(uuid, name);
                return navmesh.is_valid();
            },
            nb::arg("uuid"),
            nb::arg("name") = "");

        m.def(
            "set_navmesh_bake_visitor_registration_owner",
            [](const std::string& owner) { NavMeshBakeVisitorRegistry::instance().set_registration_owner(owner); },
            nb::arg("owner"));
        m.def("navmesh_bake_visitor_registration_owner",
              []() { return NavMeshBakeVisitorRegistry::instance().registration_owner(); });
        m.def(
            "unregister_navmesh_bake_visitor_owner",
            [](const std::string& owner) { return NavMeshBakeVisitorRegistry::instance().unregister_owner(owner); },
            nb::arg("owner"));

        m.def(
            "set_detour_navmesh_asset_data",
            [](const std::string& uuid,
               const std::string& name,
               const std::string& agent_type,
               const std::string& coordinate_system,
               nb::sequence tiles,
               std::optional<nb::bytes> surface_graph) {
                TcNavMesh navmesh = TcNavMesh::declare(uuid, name);
                tc_navmesh* raw = navmesh.get();
                if (!raw) {
                    return false;
                }

                std::vector<tc_navmesh_tile> c_tiles;
                c_tiles.reserve(static_cast<size_t>(nb::len(tiles)));
                for (nb::handle tile : tiles) {
                    c_tiles.push_back(tile_from_python(tile));
                }
                if (surface_graph) {
                    if (c_tiles.size() != 1)
                        throw std::runtime_error("A baked surface graph requires exactly one Detour tile");
                    const auto data = bytes_to_vector(*surface_graph);
                    set_baked_navmesh_tile(*raw, c_tiles.front(), data);
                } else if (!tc_navmesh_set_tiles(raw, c_tiles.data(), c_tiles.size())) {
                    return false;
                }
                return tc_navmesh_set_metadata(raw,
                                               name.empty() ? nullptr : name.c_str(),
                                               agent_type.empty() ? nullptr : agent_type.c_str(),
                                               coordinate_system.empty() ? nullptr : coordinate_system.c_str());
            },
            nb::arg("uuid"),
            nb::arg("name"),
            nb::arg("agent_type"),
            nb::arg("coordinate_system"),
            nb::arg("tiles"),
            nb::arg("surface_graph") = nb::none());

        // MeshSource enum
        nb::enum_<MeshSource>(m, "MeshSource")
            .value("CurrentMesh", MeshSource::CurrentMesh)
            .value("AllDescendants", MeshSource::AllDescendants);

        // RecastBuildResult - result of navmesh build
        nb::class_<RecastBuildResult>(m, "RecastBuildResult")
            .def_ro("success", &RecastBuildResult::success)
            .def_ro("error", &RecastBuildResult::error)
            .def("has_poly_mesh", [](const RecastBuildResult& r) { return r.poly_mesh != nullptr; })
            .def("has_detail_mesh", [](const RecastBuildResult& r) { return r.detail_mesh != nullptr; })
            .def("poly_count", [](const RecastBuildResult& r) -> int { return r.poly_mesh ? r.poly_mesh->npolys : 0; })
            .def("vert_count", [](const RecastBuildResult& r) -> int { return r.poly_mesh ? r.poly_mesh->nverts : 0; });

        nb::class_<DetourNavMeshTileBuildResult>(m, "DetourNavMeshTileBuildResult")
            .def_ro("success", &DetourNavMeshTileBuildResult::success)
            .def_ro("error", &DetourNavMeshTileBuildResult::error)
            .def("data_size", &DetourNavMeshTileBuildResult::data_size)
            .def_prop_ro("data", [](const DetourNavMeshTileBuildResult& self) { return bytes_from_vector(self.data); });

        nb::class_<NavMeshKeeperComponent, CxxComponent>(m, "NavMeshKeeperComponent")
            .def("__init__", [](nb::handle self) { cxx_component_init<NavMeshKeeperComponent>(self); })
            .def_rw("navmesh_uuid", &NavMeshKeeperComponent::navmesh_uuid)
            .def_prop_rw(
                "navmesh",
                [](NavMeshKeeperComponent& self) {
                    nb::dict value;
                    value["uuid"] = self.navmesh_uuid;
                    value["name"] = "";
                    return value;
                },
                [](NavMeshKeeperComponent& self, nb::dict value) {
                    if (value.contains("uuid")) {
                        self.navmesh_uuid = nb::cast<std::string>(value["uuid"]);
                    } else {
                        self.navmesh_uuid.clear();
                    }
                });

        nb::enum_<OffMeshLinkType>(m, "OffMeshLinkType")
            .value("Generic", OffMeshLinkType::Generic)
            .value("JumpDown", OffMeshLinkType::JumpDown)
            .value("Jump", OffMeshLinkType::Jump)
            .value("Climb", OffMeshLinkType::Climb);

        nb::class_<WorldNavMeshLinkComponent, CxxComponent>(m, "WorldNavMeshLinkComponent")
            .def("__init__", [](nb::handle self) { cxx_component_init<WorldNavMeshLinkComponent>(self); })
            .def_rw("start_surface", &WorldNavMeshLinkComponent::start_surface)
            .def_rw("end_surface", &WorldNavMeshLinkComponent::end_surface)
            .def_rw("snap_radius", &WorldNavMeshLinkComponent::snap_radius)
            .def_rw("bidirectional", &WorldNavMeshLinkComponent::bidirectional)
            .def_prop_rw(
                "start_local",
                [](WorldNavMeshLinkComponent& self) { return tc_vec3_to_vec3(self.start_local); },
                [](WorldNavMeshLinkComponent& self, const Vec3& value) { self.start_local = tc_vec3_from_vec3(value); })
            .def_prop_rw(
                "end_local",
                [](WorldNavMeshLinkComponent& self) { return tc_vec3_to_vec3(self.end_local); },
                [](WorldNavMeshLinkComponent& self, const Vec3& value) { self.end_local = tc_vec3_from_vec3(value); });

        nb::class_<WorldNavMeshSeamComponent, CxxComponent>(m, "WorldNavMeshSeamComponent")
            .def("__init__", [](nb::handle self) { cxx_component_init<WorldNavMeshSeamComponent>(self); })
            .def_rw("start_surface", &WorldNavMeshSeamComponent::start_surface)
            .def_rw("end_surface", &WorldNavMeshSeamComponent::end_surface)
            .def_rw("max_extension", &WorldNavMeshSeamComponent::max_extension)
            .def_rw("bidirectional", &WorldNavMeshSeamComponent::bidirectional)
            .def_prop_rw(
                "start_a",
                [](WorldNavMeshSeamComponent& self) { return tc_vec3_to_vec3(self.start_a); },
                [](WorldNavMeshSeamComponent& self, const Vec3& value) { self.start_a = tc_vec3_from_vec3(value); })
            .def_prop_rw(
                "start_b",
                [](WorldNavMeshSeamComponent& self) { return tc_vec3_to_vec3(self.start_b); },
                [](WorldNavMeshSeamComponent& self, const Vec3& value) { self.start_b = tc_vec3_from_vec3(value); })
            .def_prop_rw(
                "end_a",
                [](WorldNavMeshSeamComponent& self) { return tc_vec3_to_vec3(self.end_a); },
                [](WorldNavMeshSeamComponent& self, const Vec3& value) { self.end_a = tc_vec3_from_vec3(value); })
            .def_prop_rw(
                "end_b",
                [](WorldNavMeshSeamComponent& self) { return tc_vec3_to_vec3(self.end_b); },
                [](WorldNavMeshSeamComponent& self, const Vec3& value) { self.end_b = tc_vec3_from_vec3(value); });

        nb::class_<OffMeshLinkComponent, CxxComponent>(m, "OffMeshLinkComponent")
            .def("__init__", [](nb::handle self) { cxx_component_init<OffMeshLinkComponent>(self); })
            .def_rw("enabled", &OffMeshLinkComponent::enabled)
            .def_rw("link_type", &OffMeshLinkComponent::link_type)
            .def_rw("agent_type", &OffMeshLinkComponent::agent_type)
            .def_rw("area_id", &OffMeshLinkComponent::area_id)
            .def_rw("stable_user_id", &OffMeshLinkComponent::stable_user_id)
            .def_prop_rw(
                "start_local",
                [](OffMeshLinkComponent& self) { return tc_vec3_to_vec3(self.start_local); },
                [](OffMeshLinkComponent& self, const Vec3& value) { self.start_local = tc_vec3_from_vec3(value); })
            .def_prop_rw(
                "end_local",
                [](OffMeshLinkComponent& self) { return tc_vec3_to_vec3(self.end_local); },
                [](OffMeshLinkComponent& self, const Vec3& value) { self.end_local = tc_vec3_from_vec3(value); })
            .def_rw("radius", &OffMeshLinkComponent::radius)
            .def_rw("bidirectional", &OffMeshLinkComponent::bidirectional)
            .def("start_world", [](OffMeshLinkComponent& self) { return self.start_world(); })
            .def("end_world", [](OffMeshLinkComponent& self) { return self.end_world(); })
            .def("center_entity", &OffMeshLinkComponent::center_entity);

        nb::class_<DetourClosestPointResult>(m, "DetourClosestPointResult")
            .def_ro("success", &DetourClosestPointResult::success)
            .def_ro("over_poly", &DetourClosestPointResult::over_poly)
            .def_ro("poly_ref", &DetourClosestPointResult::poly_ref)
            .def_prop_ro("point", [](const DetourClosestPointResult& self) { return point_to_python(self.point); });

        nb::class_<DetourRaycastResult>(m, "DetourRaycastResult")
            .def_ro("success", &DetourRaycastResult::success)
            .def_ro("hit", &DetourRaycastResult::hit)
            .def_ro("t", &DetourRaycastResult::t)
            .def_ro("visited", &DetourRaycastResult::visited)
            .def_prop_ro("hit_position",
                         [](const DetourRaycastResult& self) { return point_to_python(self.hit_position); })
            .def_prop_ro("hit_normal",
                         [](const DetourRaycastResult& self) { return point_to_python(self.hit_normal); });

        nb::class_<DetourQuerySession>(m, "DetourQuerySession")
            .def(nb::init<>())
            .def_prop_rw(
                "query_extent_x",
                [](const DetourQuerySession& self) { return self.query_extents.x; },
                [](DetourQuerySession& self, float value) { self.query_extents.x = value; })
            .def_prop_rw(
                "query_extent_y",
                [](const DetourQuerySession& self) { return self.query_extents.y; },
                [](DetourQuerySession& self, float value) { self.query_extents.y = value; })
            .def_prop_rw(
                "query_extent_z",
                [](const DetourQuerySession& self) { return self.query_extents.z; },
                [](DetourQuerySession& self, float value) { self.query_extents.z = value; })
            .def_rw("max_polys", &DetourQuerySession::max_polys)
            .def_rw("max_straight_path", &DetourQuerySession::max_straight_path)
            .def(
                "load_tile_data",
                [](DetourQuerySession& self, nb::handle data, const std::string& asset_name) {
                    std::vector<unsigned char> tile_data = bytes_to_vector(data);
                    return self.load_single_tile_data(tile_data, asset_name);
                },
                nb::arg("data"),
                nb::arg("asset_name") = "")
            .def("clear", &DetourQuerySession::clear)
            .def("is_ready", &DetourQuerySession::is_ready)
            .def(
                "closest_point",
                [](DetourQuerySession& self, nb::handle point) { return self.closest_point(py_vec3(point)); },
                nb::arg("point"))
            .def(
                "closest_point_world",
                [](DetourQuerySession& self, const Pose3& bake_frame, nb::handle point) {
                    return self.closest_point_world(bake_frame, py_vec3(point));
                },
                nb::arg("bake_frame"),
                nb::arg("point"))
            .def(
                "find_path",
                [](DetourQuerySession& self, nb::handle start, nb::handle end) {
                    return path_to_python(self.find_path(py_vec3(start), py_vec3(end)));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_path_world",
                [](DetourQuerySession& self, const Pose3& bake_frame, nb::handle start, nb::handle end) {
                    return path_to_python(self.find_path_world(bake_frame, py_vec3(start), py_vec3(end)));
                },
                nb::arg("bake_frame"),
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_detailed_path",
                [](DetourQuerySession& self, nb::handle start, nb::handle end) {
                    return detailed_path_to_python(self.find_detailed_path(py_vec3(start), py_vec3(end)));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_detailed_path_world",
                [](DetourQuerySession& self, const Pose3& bake_frame, nb::handle start, nb::handle end) {
                    return detailed_path_to_python(
                        self.find_detailed_path_world(bake_frame, py_vec3(start), py_vec3(end)));
                },
                nb::arg("bake_frame"),
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "raycast",
                [](DetourQuerySession& self, nb::handle start, nb::handle end) {
                    return self.raycast(py_vec3(start), py_vec3(end));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "raycast_world",
                [](DetourQuerySession& self, const Pose3& bake_frame, nb::handle start, nb::handle end) {
                    return self.raycast_world(bake_frame, py_vec3(start), py_vec3(end));
                },
                nb::arg("bake_frame"),
                nb::arg("start"),
                nb::arg("end"));

        nb::class_<DetourPathfindingWorldComponent, CxxComponent>(m, "DetourPathfindingWorldComponent")
            .def("__init__", [](nb::handle self) { cxx_component_init<DetourPathfindingWorldComponent>(self); })
            .def_rw("navmesh_uuid", &DetourPathfindingWorldComponent::navmesh_uuid)
            .def_prop_rw(
                "query_extent_x",
                [](const DetourPathfindingWorldComponent& self) { return self.query_extents.x; },
                [](DetourPathfindingWorldComponent& self, float value) { self.query_extents.x = value; })
            .def_prop_rw(
                "query_extent_y",
                [](const DetourPathfindingWorldComponent& self) { return self.query_extents.y; },
                [](DetourPathfindingWorldComponent& self, float value) { self.query_extents.y = value; })
            .def_prop_rw(
                "query_extent_z",
                [](const DetourPathfindingWorldComponent& self) { return self.query_extents.z; },
                [](DetourPathfindingWorldComponent& self, float value) { self.query_extents.z = value; })
            .def_rw("max_polys", &DetourPathfindingWorldComponent::max_polys)
            .def_rw("max_straight_path", &DetourPathfindingWorldComponent::max_straight_path)
            .def_prop_rw(
                "navmesh",
                [](DetourPathfindingWorldComponent& self) {
                    nb::dict value;
                    value["uuid"] = self.navmesh_uuid;
                    value["name"] = "";
                    return value;
                },
                [](DetourPathfindingWorldComponent& self, nb::dict value) {
                    std::string uuid;
                    if (value.contains("uuid")) {
                        uuid = nb::cast<std::string>(value["uuid"]);
                    }
                    if (self.navmesh_uuid != uuid) {
                        self.navmesh_uuid = std::move(uuid);
                        self.clear();
                    }
                })
            .def("rebuild", &DetourPathfindingWorldComponent::rebuild)
            .def("clear", &DetourPathfindingWorldComponent::clear)
            .def("is_ready", &DetourPathfindingWorldComponent::is_ready)
            .def(
                "closest_point",
                [](DetourPathfindingWorldComponent& self, nb::handle point) {
                    return self.closest_point(py_vec3(point));
                },
                nb::arg("point"))
            .def(
                "closest_point_world",
                [](DetourPathfindingWorldComponent& self, const Pose3& bake_frame, nb::handle point) {
                    return self.closest_point_world(bake_frame, py_vec3(point));
                },
                nb::arg("bake_frame"),
                nb::arg("point"))
            .def(
                "find_path",
                [](DetourPathfindingWorldComponent& self, nb::handle start, nb::handle end) {
                    return path_to_python(self.find_path(py_vec3(start), py_vec3(end)));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_path_world",
                [](DetourPathfindingWorldComponent& self, const Pose3& bake_frame, nb::handle start, nb::handle end) {
                    return path_to_python(self.find_path_world(bake_frame, py_vec3(start), py_vec3(end)));
                },
                nb::arg("bake_frame"),
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_detailed_path",
                [](DetourPathfindingWorldComponent& self, nb::handle start, nb::handle end) {
                    return detailed_path_to_python(self.find_detailed_path(py_vec3(start), py_vec3(end)));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_detailed_path_world",
                [](DetourPathfindingWorldComponent& self, const Pose3& bake_frame, nb::handle start, nb::handle end) {
                    return detailed_path_to_python(
                        self.find_detailed_path_world(bake_frame, py_vec3(start), py_vec3(end)));
                },
                nb::arg("bake_frame"),
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "raycast",
                [](DetourPathfindingWorldComponent& self, nb::handle start, nb::handle end) {
                    return self.raycast(py_vec3(start), py_vec3(end));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "raycast_world",
                [](DetourPathfindingWorldComponent& self, const Pose3& bake_frame, nb::handle start, nb::handle end) {
                    return self.raycast_world(bake_frame, py_vec3(start), py_vec3(end));
                },
                nb::arg("bake_frame"),
                nb::arg("start"),
                nb::arg("end"));

        nb::class_<PathfindingWorldCandidate>(m, "PathfindingWorldCandidate")
            .def_prop_ro("valid", &PathfindingWorldCandidate::valid)
            .def_prop_ro("entity_name", &PathfindingWorldCandidate::entity_name)
            .def_prop_ro("navmesh_uuid", &PathfindingWorldCandidate::navmesh_uuid)
            .def_ro("start_distance_sq", &PathfindingWorldCandidate::start_distance_sq)
            .def_ro("end_distance_sq", &PathfindingWorldCandidate::end_distance_sq)
            .def_prop_ro("start_over_poly",
                         [](const PathfindingWorldCandidate& self) { return self.start_closest.over_poly; })
            .def_prop_ro("end_over_poly",
                         [](const PathfindingWorldCandidate& self) { return self.end_closest.over_poly; })
            .def_prop_ro(
                "start_closest_point",
                [](const PathfindingWorldCandidate& self) { return point_to_python(self.start_closest.point); })
            .def_prop_ro("end_closest_point",
                         [](const PathfindingWorldCandidate& self) { return point_to_python(self.end_closest.point); });

        nb::class_<PathfindingWorldPointCandidate>(m, "PathfindingWorldPointCandidate")
            .def_prop_ro("valid", &PathfindingWorldPointCandidate::valid)
            .def_prop_ro("entity_name", &PathfindingWorldPointCandidate::entity_name)
            .def_prop_ro("navmesh_uuid", &PathfindingWorldPointCandidate::navmesh_uuid)
            .def_ro("distance_sq", &PathfindingWorldPointCandidate::distance_sq)
            .def_prop_ro("over_poly", [](const PathfindingWorldPointCandidate& self) { return self.closest.over_poly; })
            .def_prop_ro("closest_point", [](const PathfindingWorldPointCandidate& self) {
                return point_to_python(self.closest.point);
            });

        nb::class_<PathfindingWorldPathSpan>(m, "PathfindingWorldPathSpan")
            .def_ro("entity", &PathfindingWorldPathSpan::entity)
            .def_ro("component", &PathfindingWorldPathSpan::component)
            .def_ro("bake_frame", &PathfindingWorldPathSpan::bake_frame)
            .def_ro("point_begin", &PathfindingWorldPathSpan::point_begin)
            .def_ro("point_end", &PathfindingWorldPathSpan::point_end)
            .def_ro("poly_ref", &PathfindingWorldPathSpan::poly_ref)
            .def_ro("generation", &PathfindingWorldPathSpan::generation)
            .def_ro("normal", &PathfindingWorldPathSpan::normal);

        nb::class_<PathfindingWorldPathResult>(m, "PathfindingWorldPathResult")
            .def_ro("success", &PathfindingWorldPathResult::success)
            .def_prop_ro("partial", [](const PathfindingWorldPathResult& self) { return self.path.partial; })
            .def_ro("candidate", &PathfindingWorldPathResult::candidate)
            .def_ro("spans", &PathfindingWorldPathResult::spans)
            .def_prop_ro("path",
                         [](const PathfindingWorldPathResult& self) { return detailed_path_to_python(self.path); });

        nb::class_<SurfaceTraversalPolicy>(m, "SurfaceTraversalPolicy")
            .def(nb::init<>())
            .def_rw("area_mask", &SurfaceTraversalPolicy::area_mask)
            .def_rw("area_costs", &SurfaceTraversalPolicy::area_costs)
            .def("allows", &SurfaceTraversalPolicy::allows)
            .def("valid", &SurfaceTraversalPolicy::valid);

        nb::class_<PathfindingWorld>(m, "PathfindingWorld")
            .def_static(
                "from_scene",
                [](TcSceneRef& scene) { return PathfindingWorld::from_scene(scene.handle()); },
                nb::arg("scene"),
                nb::rv_policy::reference)
            .def_static(
                "ensure_scene",
                [](TcSceneRef& scene) { return PathfindingWorld::ensure_scene(scene.handle()); },
                nb::arg("scene"),
                nb::rv_policy::reference)
            .def_prop_ro("size", &PathfindingWorld::size)
            .def("rebuild_from_scene", &PathfindingWorld::rebuild_from_scene)
            .def(
                "candidates_for_world_point",
                [](PathfindingWorld& self, nb::handle point) {
                    return self.candidates_for_world_point(py_vec3(point));
                },
                nb::arg("point"))
            .def(
                "candidates_for_world_points",
                [](PathfindingWorld& self, nb::handle start, nb::handle end) {
                    return self.candidates_for_world_points(py_vec3(start), py_vec3(end));
                },
                nb::arg("start"),
                nb::arg("end"))
            .def(
                "find_detailed_path_world",
                [](PathfindingWorld& self,
                   nb::handle start,
                   nb::handle end,
                   bool navmesh_precast,
                   const SurfaceTraversalPolicy& traversal) {
                    PathfindingWorldQueryOptions options;
                    options.navmesh_precast = navmesh_precast;
                    options.traversal = traversal;
                    return self.find_detailed_path_world(py_vec3(start), py_vec3(end), options);
                },
                nb::arg("start"),
                nb::arg("end"),
                nb::arg("navmesh_precast") = true,
                nb::arg("traversal") = SurfaceTraversalPolicy{});

        m.def("navmesh_bake_frame_from_pose", &navmesh_bake_frame_from_pose, nb::arg("base_pose"));
        m.def("navmesh_bake_frame_from_transform", &navmesh_bake_frame_from_transform, nb::arg("transform"));
        m.def(
            "navmesh_world_to_bake_point",
            [](const Pose3& bake_frame, nb::handle point) {
                return point_to_python(navmesh_world_to_bake_point(bake_frame, py_vec3(point)));
            },
            nb::arg("bake_frame"),
            nb::arg("point"));
        m.def(
            "navmesh_bake_to_world_point",
            [](const Pose3& bake_frame, nb::handle point) {
                return point_to_python(navmesh_bake_to_world_point(bake_frame, py_vec3(point)));
            },
            nb::arg("bake_frame"),
            nb::arg("point"));

        // RecastNavMeshBuilderComponent
        nb::class_<RecastNavMeshBuilderComponent, CxxComponent>(m, "RecastNavMeshBuilderComponent")
            .def("__init__", [](nb::handle self) { cxx_component_init<RecastNavMeshBuilderComponent>(self); })
            // Agent type selection
            .def_rw("agent_type_name", &RecastNavMeshBuilderComponent::agent_type_name)
            .def_rw("area_id", &RecastNavMeshBuilderComponent::area_id)
            // Rasterization parameters
            .def_rw("cell_size", &RecastNavMeshBuilderComponent::cell_size)
            .def_rw("cell_height", &RecastNavMeshBuilderComponent::cell_height)
            // Agent parameters (internal, set via apply_agent_type)
            .def_rw("agent_height", &RecastNavMeshBuilderComponent::agent_height)
            .def_rw("agent_radius", &RecastNavMeshBuilderComponent::agent_radius)
            .def_rw("agent_max_climb", &RecastNavMeshBuilderComponent::agent_max_climb)
            .def_rw("agent_max_slope", &RecastNavMeshBuilderComponent::agent_max_slope)
            // Apply agent type parameters
            .def("apply_agent_type",
                 &RecastNavMeshBuilderComponent::apply_agent_type,
                 nb::arg("height"),
                 nb::arg("radius"),
                 nb::arg("max_climb"),
                 nb::arg("max_slope"),
                 "Apply agent type parameters (height, radius, max_climb, max_slope)")
            // Region building
            .def_rw("min_region_area", &RecastNavMeshBuilderComponent::min_region_area)
            .def_rw("merge_region_area", &RecastNavMeshBuilderComponent::merge_region_area)
            // Polygonization
            .def_rw("max_edge_length", &RecastNavMeshBuilderComponent::max_edge_length)
            .def_rw("max_simplification_error", &RecastNavMeshBuilderComponent::max_simplification_error)
            .def_rw("max_verts_per_poly", &RecastNavMeshBuilderComponent::max_verts_per_poly)
            // Detail mesh
            .def_rw("detail_sample_dist", &RecastNavMeshBuilderComponent::detail_sample_dist)
            .def_rw("detail_sample_max_error", &RecastNavMeshBuilderComponent::detail_sample_max_error)
            .def_rw("build_detail_mesh", &RecastNavMeshBuilderComponent::build_detail_mesh)
            // Mesh source
            .def_rw("mesh_source", &RecastNavMeshBuilderComponent::mesh_source)
            .def_rw("walkable_layer_mask", &RecastNavMeshBuilderComponent::walkable_layer_mask)
            .def_rw("obstacle_layer_mask", &RecastNavMeshBuilderComponent::obstacle_layer_mask)
            // Debug capture flags
            .def_rw("capture_heightfield", &RecastNavMeshBuilderComponent::capture_heightfield)
            .def_rw("capture_compact", &RecastNavMeshBuilderComponent::capture_compact)
            .def_rw("capture_contours", &RecastNavMeshBuilderComponent::capture_contours)
            .def_rw("capture_poly_mesh", &RecastNavMeshBuilderComponent::capture_poly_mesh)
            .def_rw("capture_detail_mesh", &RecastNavMeshBuilderComponent::capture_detail_mesh)
            // Debug visualization flags
            .def_rw("show_input_mesh", &RecastNavMeshBuilderComponent::show_input_mesh)
            .def_rw("show_heightfield", &RecastNavMeshBuilderComponent::show_heightfield)
            .def_rw("show_regions", &RecastNavMeshBuilderComponent::show_regions)
            .def_rw("show_distance_field", &RecastNavMeshBuilderComponent::show_distance_field)
            .def_rw("show_contours", &RecastNavMeshBuilderComponent::show_contours)
            .def_rw("show_poly_mesh", &RecastNavMeshBuilderComponent::show_poly_mesh)
            .def_rw("show_detail_mesh", &RecastNavMeshBuilderComponent::show_detail_mesh)
            // Last build result
            .def_prop_ro(
                "last_result",
                [](const RecastNavMeshBuilderComponent& self) { return self.last_result; })
            // Build method - accepts numpy arrays
            .def(
                "build",
                [](RecastNavMeshBuilderComponent& self,
                   nb::ndarray<float, nb::shape<-1, 3>, nb::c_contig> verts,
                   nb::ndarray<int, nb::shape<-1, 3>, nb::c_contig> tris) {
                    int nverts = static_cast<int>(verts.shape(0));
                    int ntris = static_cast<int>(tris.shape(0));
                    const float* verts_ptr = verts.data();
                    const int* tris_ptr = tris.data();
                    return self.build(verts_ptr, nverts, tris_ptr, ntris);
                },
                nb::arg("vertices"),
                nb::arg("triangles"),
                "Build navmesh from vertices (Nx3 float array) and triangles (Mx3 int array)")
            .def(
                "build_with_areas",
                [](RecastNavMeshBuilderComponent& self,
                   nb::ndarray<float, nb::shape<-1, 3>, nb::c_contig> verts,
                   nb::ndarray<int, nb::shape<-1, 3>, nb::c_contig> tris,
                   nb::ndarray<unsigned char, nb::shape<-1>, nb::c_contig> triangle_area_ids) {
                    int nverts = static_cast<int>(verts.shape(0));
                    int ntris = static_cast<int>(tris.shape(0));
                    if (static_cast<int>(triangle_area_ids.shape(0)) != ntris) {
                        throw std::runtime_error("triangle_area_ids length must match triangle count");
                    }
                    const float* verts_ptr = verts.data();
                    const int* tris_ptr = tris.data();
                    const unsigned char* areas_ptr = triangle_area_ids.data();
                    return self.build_with_areas(verts_ptr, nverts, tris_ptr, ntris, areas_ptr);
                },
                nb::arg("vertices"),
                nb::arg("triangles"),
                nb::arg("triangle_area_ids"),
                "Build navmesh from vertices, triangles, and per-triangle Detour area ids")
            // Build from entity
            .def("build_from_entity", &RecastNavMeshBuilderComponent::build_from_entity)
            .def("build_from_entity_geometry", &RecastNavMeshBuilderComponent::build_from_entity_geometry)
            .def("build_detour_tile_data",
                 &RecastNavMeshBuilderComponent::build_detour_tile_data,
                 nb::arg("recast_result"))
            .def(
                "bake_detour_asset",
                [](RecastNavMeshBuilderComponent& self, const std::filesystem::path& path, const std::string& uuid) {
                    return self.bake_detour_asset(path, uuid);
                },
                nb::arg("path"),
                nb::arg("uuid"),
                "Bake the builder's entity geometry to a .navmesh and .meta. Returns the supplied UUID.")
            .def(
                "bake_detour_asset",
                [](RecastNavMeshBuilderComponent& self,
                   const std::filesystem::path& path,
                   const std::string& uuid,
                   nb::ndarray<float, nb::shape<-1, 3>, nb::c_contig> verts,
                   nb::ndarray<int, nb::shape<-1, 3>, nb::c_contig> tris,
                   std::optional<nb::ndarray<unsigned char, nb::shape<-1>, nb::c_contig>> areas) {
                    constexpr size_t max_count = std::numeric_limits<int>::max() / 3;
                    if (verts.shape(0) > max_count || tris.shape(0) > max_count) {
                        throw std::invalid_argument("vertex or triangle count exceeds Recast capacity");
                    }
                    if (areas && areas->shape(0) != tris.shape(0)) {
                        throw std::invalid_argument("triangle_area_ids length must match triangle count");
                    }
                    return self.bake_detour_asset(path, uuid,
                                                  verts.data(), static_cast<int>(verts.shape(0)),
                                                  tris.data(), static_cast<int>(tris.shape(0)),
                                                  areas ? areas->data() : nullptr);
                },
                nb::arg("path"),
                nb::arg("uuid"),
                nb::arg("vertices").noconvert(),
                nb::arg("triangles").noconvert(),
                nb::arg("triangle_area_ids").none().noconvert() = nb::none(),
                "Bake contiguous Recast-space float32 vertices and int32 triangles. Returns the supplied UUID.")
            // Clear debug data
            .def("clear_debug_data", &RecastNavMeshBuilderComponent::clear_debug_data)
            // Free result
            .def_static("free_result", &RecastNavMeshBuilderComponent::free_result);
    }

} // namespace termin

NB_MODULE(_navmesh_native, m) {
    m.doc() = "NavMesh native module (RecastNavMeshBuilderComponent)";
    termin::bind_recast_navmesh_builder(m);
    m.def("tc_navmesh_get_all_info", []() {
        nb::list result;
        size_t count = 0;
        tc_navmesh_info* infos = tc_navmesh_get_all_info(&count);
        for (size_t i = 0; i < count; ++i) {
            nb::dict info;
            info["handle"] = nb::make_tuple(infos[i].handle.index, infos[i].handle.generation);
            info["uuid"] = std::string(infos[i].uuid);
            info["name"] = infos[i].name ? std::string(infos[i].name) : "";
            info["agent_type"] = infos[i].agent_type ? std::string(infos[i].agent_type) : "";
            info["ref_count"] = infos[i].ref_count;
            info["version"] = infos[i].version;
            info["tile_count"] = infos[i].tile_count;
            info["memory_bytes"] = infos[i].memory_bytes;
            info["is_loaded"] = infos[i].is_loaded != 0;
            result.append(info);
        }
        free(infos);
        return result;
    });
    m.def("register_navmesh_kind_handlers",
          &termin::register_navmesh_kind_handlers,
          "Register navmesh_handle kind handlers explicitly.");
}
