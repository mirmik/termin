#include <termin/navmesh/recast_navmesh_builder_component.hpp>

#include <fstream>
#include <locale>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tcbase/tc_log.hpp>
#include <tcbase/tc_uuid.h>
#include <termin/navmesh/detour_navmesh_asset_utils.hpp>
#include <termin/navmesh/tc_navmesh_handle.hpp>
#include <termin/navmesh/detour_query_session.hpp>
#include <termin/navmesh/surface_graph_codec.hpp>

namespace termin {
    namespace {
        namespace fs = std::filesystem;

        std::string utf8_path(const fs::path& path) {
            const auto utf8 = path.u8string();
            return std::string(utf8.begin(), utf8.end());
        }

        class AssetStagingDirectory {
        public:
            explicit AssetStagingDirectory(const fs::path& asset_path)
                : path(asset_path) {
                path += ".staging";
                if (!fs::create_directory(path)) {
                    throw std::runtime_error("staging directory is already in use: " + utf8_path(path));
                }
            }

            ~AssetStagingDirectory() {
                if (keep_for_recovery) {
                    return;
                }
                std::error_code error;
                fs::remove_all(path, error);
                if (error) {
                    tc_log_error("[NavMesh] Cannot clean staging directory '%s': %s",
                                 utf8_path(path).c_str(), error.message().c_str());
                }
            }

            fs::path path;
            bool keep_for_recovery = false;
        };

        bool check_destination(const fs::path& path) {
            const fs::file_status status = fs::symlink_status(path);
            if (status.type() == fs::file_type::not_found) {
                return false;
            }
            if (!fs::is_regular_file(status)) {
                throw std::runtime_error("expected a regular file at " + utf8_path(path));
            }
            return true;
        }

        void write_document(const fs::path& path, const std::string& document) {
            std::ofstream output(path, std::ios::binary);
            output << document;
            output.close();
            if (!output) {
                throw std::runtime_error("cannot write " + utf8_path(path));
            }
        }

        void publish_asset(const fs::path& path, const std::string& payload, const std::string& metadata) {
            fs::create_directories(path.parent_path());
            AssetStagingDirectory stage(path);
            fs::path meta_path(path);
            meta_path += ".meta";
            check_destination(path);
            const bool had_meta = check_destination(meta_path);
            const fs::path staged_payload = stage.path / "payload";
            const fs::path staged_meta = stage.path / "meta";
            const fs::path previous_meta = stage.path / "previous-meta";

            write_document(staged_payload, payload);
            write_document(staged_meta, metadata);
            if (had_meta) {
                fs::copy_file(meta_path, previous_meta);
            }
            // Publish the sidecar first so an importer seeing a new payload
            // can read its UUID immediately. Restore it if payload replacement fails.
            fs::rename(staged_meta, meta_path);
            std::error_code publish_error;
            fs::rename(staged_payload, path, publish_error);
            if (publish_error) {
                std::error_code rollback_error;
                if (had_meta) {
                    fs::rename(previous_meta, meta_path, rollback_error);
                } else {
                    fs::remove(meta_path, rollback_error);
                }
                if (rollback_error) {
                    stage.keep_for_recovery = true;
                    throw std::runtime_error(
                        "cannot publish payload (" + publish_error.message() + ") or restore its sidecar (" +
                        rollback_error.message() + "); staging files retained in " + utf8_path(stage.path));
                }
                throw std::runtime_error("cannot publish payload: " + publish_error.message());
            }
        }
    } // namespace

    void RecastNavMeshBuilderComponent::save_detour_asset(const RecastBuildResult& result,
                                                         const std::filesystem::path& path,
                                                         const std::string& uuid,
                                                         const Entity& source) {
        try {
            if (path.extension() != ".navmesh") {
                throw std::invalid_argument("output path must have a .navmesh suffix");
            }
            if (uuid.empty() || uuid.size() >= TC_UUID_SIZE || uuid.find('\0') != std::string::npos) {
                throw std::invalid_argument(
                    "UUID must contain 1 to " + std::to_string(TC_UUID_SIZE - 1) + " bytes without NUL characters");
            }
            if (!result.success) {
                throw std::runtime_error(result.error);
            }
            const DetourNavMeshTileBuildResult tile = build_detour_tile_data(result);
            if (!tile.success) {
                throw std::runtime_error(tile.error);
            }

            const std::string asset_name = utf8_path(path.stem());
            DetourQuerySession session;
            if (!session.load_single_tile_data(tile.data, asset_name))
                throw std::runtime_error("cannot read baked Detour tile");
            const auto graph = encode_surface_graph(bake_surface_graph(session.surface_snapshot()), tile.data);
            if (graph.size() > std::numeric_limits<int>::max() / 4 * 3)
                throw std::runtime_error("surface graph exceeds Base64 encoder size limit");
            const char* source_uuid = source.valid() ? source.uuid() : nullptr;
            const char* source_name = source.valid() ? source.name() : nullptr;
            std::ostringstream payload;
            payload.imbue(std::locale::classic());
            payload << "{\n"
                    << "  \"format\": \"termin.detour_navmesh\",\n"
                    << "  \"version\": 3,\n"
                    << "  \"name\": \"" << json_escape(asset_name) << "\",\n"
                    << "  \"agent_type\": \"" << json_escape(agent_type_name) << "\",\n"
                    << "  \"coordinate_system\": \"recast_y_up\",\n"
                    << "  \"source_entity_uuid\": \"" << json_escape(source_uuid ? source_uuid : "") << "\",\n"
                    << "  \"source_entity_name\": \"" << json_escape(source_name ? source_name : "navmesh") << "\",\n"
                    << "  \"build\": {\n"
                    << "    \"cell_size\": " << cell_size << ",\n"
                    << "    \"cell_height\": " << cell_height << ",\n"
                    << "    \"agent_height\": " << agent_height << ",\n"
                    << "    \"agent_radius\": " << agent_radius << ",\n"
                    << "    \"agent_max_climb\": " << agent_max_climb << ",\n"
                    << "    \"agent_max_slope\": " << agent_max_slope << ",\n"
                    << "    \"max_verts_per_poly\": " << max_verts_per_poly << ",\n"
                    << "    \"off_mesh_link_count\": " << last_bake_input.off_mesh_link_count() << ",\n"
                    << "    \"linear_segment_count\": " << last_bake_input.linear_segment_count() << ",\n"
                    << "    \"linear_link_count\": " << last_bake_input.linear_link_count() << "\n"
                    << "  },\n"
                    << "  \"surface_graph\": {\n"
                    << "    \"data_encoding\": \"base64\",\n"
                    << "    \"data_size\": " << graph.size() << ",\n"
                    << "    \"data\": \"" << base64_encode(graph.data(), static_cast<int>(graph.size())) << "\"\n"
                    << "  },\n"
                    << "  \"tiles\": [\n"
                    << "    {\n"
                    << "      \"x\": 0,\n"
                    << "      \"y\": 0,\n"
                    << "      \"layer\": 0,\n"
                    << "      \"data_encoding\": \"base64\",\n"
                    << "      \"data_size\": " << tile.data_size() << ",\n"
                    << "      \"data\": \"" << base64_encode(tile.data.data(), tile.data_size()) << "\"\n"
                    << "    }\n"
                    << "  ]\n"
                    << "}\n";

            std::ostringstream metadata;
            metadata << "{\n"
                     << "  \"uuid\": \"" << json_escape(uuid) << "\",\n"
                     << "  \"type\": \"navmesh\",\n"
                     << "  \"format\": \"termin.detour_navmesh\",\n"
                     << "  \"version\": 3\n"
                     << "}\n";
            publish_asset(fs::absolute(path), payload.str(), metadata.str());
            if (!TcNavMesh::declare(uuid, asset_name).is_valid()) {
                throw std::runtime_error("cannot declare the published navmesh with UUID " + uuid);
            }
            tc_log_info("[NavMesh] Saved Detour navmesh '%s' (%d bytes, uuid=%s)",
                        utf8_path(path).c_str(), tile.data_size(), uuid.c_str());
        } catch (const std::exception& error) {
            const std::string message = "Cannot save Detour navmesh '" + utf8_path(path) + "': " + error.what();
            tc_log_error("[NavMesh] %s", message.c_str());
            throw std::runtime_error(message);
        }
    }

    std::string RecastNavMeshBuilderComponent::bake_detour_asset(const std::filesystem::path& path,
                                                              const std::string& uuid) {
        const auto result = build_from_entity_geometry();
        save_detour_asset(result, path, uuid, entity());
        return uuid;
    }

    std::string RecastNavMeshBuilderComponent::bake_detour_asset(const std::filesystem::path& path,
                                                              const std::string& uuid,
                                                              const float* verts,
                                                              int nverts,
                                                              const int* tris,
                                                              int ntris,
                                                              const unsigned char* triangle_area_ids) {
        const auto result = build_with_areas(verts, nverts, tris, ntris, triangle_area_ids);
        save_detour_asset(result, path, uuid, {});
        return uuid;
    }

    void RecastNavMeshBuilderComponent::build_from_entity() {
        const auto result = build_from_entity_geometry();
        if (!result.success) {
            return;
        }
        Entity source = entity();
        const fs::path path = resolve_navmesh_output_path(source, agent_type_name);
        if (path.empty()) {
            tc_log_error("[NavMesh] Cannot save Detour navmesh: scene has no file path");
            return;
        }

        auto* keeper = source.get_component<NavMeshKeeperComponent>();
        const std::string uuid = keeper && !keeper->navmesh_uuid.empty()
                                     ? keeper->navmesh_uuid
                                     : stable_uuid(std::string(source.uuid() ? source.uuid() : "navmesh") +
                                                   ":" + agent_type_name);
        try {
            save_detour_asset(result, path, uuid, source);
        } catch (const std::exception&) {
            return; // The writer has already logged the addressed failure.
        }
        if (!keeper) {
            keeper = new NavMeshKeeperComponent();
            source.add_component(keeper);
        }
        keeper->navmesh_uuid = uuid;
        // Publishing a file can unblock a failed lazy load without changing
        // the handle or tile version of an already declared resource.
        keeper->retry_failed_debug_mesh_load();
    }
} // namespace termin
