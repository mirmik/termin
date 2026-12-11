#include "recast_navmesh_bake_space.hpp"
#include <exception>
#include <physics/tc_collision_world.h>
#include <tcbase/tc_log.hpp>
#include <termin/colliders/attached_collider.hpp>
#include <termin/colliders/convex_hull_collider.hpp>
#include <termin/geom/mat44.hpp>
#include <termin/navmesh/navmesh_bake_source.hpp>
#include <termin/navmesh/recast_navmesh_builder_component.hpp>
#include <vector>

namespace termin {

    namespace {

        void append_bake_geometry(const NavMeshBakeInput& input,
                                  std::vector<float>& verts,
                                  std::vector<int>& tris,
                                  std::vector<unsigned char>& area_ids) {
            for (const NavMeshGeometryBatch& batch : input.geometry) {
                const int base_vert = static_cast<int>(verts.size() / 3);
                verts.insert(verts.end(), batch.verts.begin(), batch.verts.end());
                for (int index : batch.tris) {
                    tris.push_back(index + base_vert);
                }
                area_ids.insert(area_ids.end(), batch.triangle_area_ids.begin(), batch.triangle_area_ids.end());
            }
        }

        void collect_builder_scope_entities(Entity root, bool include_descendants, std::vector<Entity>& out) {
            if (!root.valid()) {
                return;
            }
            out.push_back(root);
            if (!include_descendants) {
                return;
            }
            for (Entity child : root.children()) {
                collect_builder_scope_entities(child, true, out);
            }
        }

        bool collect_obstacles(const std::vector<Entity>& entities,
                               uint64_t layer_mask,
                               const Pose3& world_to_bake,
                               std::vector<std::unique_ptr<colliders::ColliderPrimitive>>& obstacles,
                               std::string& error) {
            if (layer_mask == 0) {
                return true;
            }
            const auto capability = tc_collision_shape_source_capability();
            for (Entity entity : entities) {
                if (!(layer_mask & (uint64_t{1} << entity.layer()))) {
                    continue;
                }
                for (size_t i = 0; i < entity.component_count(); ++i) {
                    tc_component* component = entity.component_at(i);
                    if (!component || !component->enabled) {
                        continue;
                    }
                    const auto* source = static_cast<const tc_collision_shape_source*>(
                        tc_component_get_capability(component, capability));
                    if (!source) {
                        continue;
                    }
                    const auto* collider = source->get_attached_collider
                        ? static_cast<const colliders::AttachedCollider*>(source->get_attached_collider(component))
                        : nullptr;
                    const auto* primitive = collider ? collider->collider() : nullptr;
                    const auto* hull = dynamic_cast<const colliders::ConvexHullCollider*>(primitive);
                    if (!primitive || (hull && hull->faces.empty())) {
                        error = std::string("No solid obstacle collider on entity '") + entity.name() + "'";
                        return false;
                    }
                    try {
                        const GeneralPose3 world = collider->world_transform();
                        const GeneralPose3 bake_pose{
                            world_to_bake.ang * world.ang, world_to_bake.transform_point(world.lin), world.scale};
                        obstacles.push_back(primitive->clone_at(bake_pose));
                    } catch (const std::exception& cause) {
                        error = std::string("Cannot collect obstacle on entity '") + entity.name() + "': " + cause.what();
                        return false;
                    }
                }
            }
            return true;
        }

    } // namespace

    RecastBuildResult RecastNavMeshBuilderComponent::build_from_entity_geometry() {
        if (!entity().valid()) {
            tc_log_error("RecastNavMeshBuilderComponent: no entity");
            RecastBuildResult result;
            result.success = false;
            result.error = "builder component has no entity";
            return result;
        }

        double b_data[16];
        entity().get_world_matrix(b_data);
        const GeneralTransform3 base_transform = entity().transform();
        const Pose3 world_to_bake = navmesh_bake_frame_from_transform(base_transform).inverse();

        bool recurse = (mesh_source == static_cast<int>(MeshSource::AllDescendants));
        tc_log_info("[NavMesh] Build mode: %s, base entity: %s",
                    recurse ? "AllDescendants" : "CurrentMesh",
                    entity().name() ? entity().name() : "(unnamed)");
        tc_log_info(
            "[NavMesh] Base world matrix col0: (%.2f, %.2f, %.2f, %.2f)", b_data[0], b_data[1], b_data[2], b_data[3]);
        tc_log_info(
            "[NavMesh] Base world matrix col1: (%.2f, %.2f, %.2f, %.2f)", b_data[4], b_data[5], b_data[6], b_data[7]);
        tc_log_info(
            "[NavMesh] Base world matrix col2: (%.2f, %.2f, %.2f, %.2f)", b_data[8], b_data[9], b_data[10], b_data[11]);
        tc_log_info("[NavMesh] Base world matrix col3 (pos): (%.2f, %.2f, %.2f, %.2f)",
                    b_data[12],
                    b_data[13],
                    b_data[14],
                    b_data[15]);
        const Vec3 base_position = base_transform.global_position();
        tc_log_info("[NavMesh] Base bake frame keeps logical TR only: "
                    "position=(%.2f, %.2f, %.2f), exact linear transform "
                    "preserved in geometry, transform_kind=%d",
                    base_position.x,
                    base_position.y,
                    base_position.z,
                    static_cast<int>(base_transform.kind()));

        NavMeshBakeContext context;
        context.builder_entity = entity();
        context.world_to_bake = world_to_bake.as_mat44();
        context.agent_type_name = agent_type_name;
        context.agent_radius = agent_radius;
        context.agent_height = agent_height;
        context.agent_max_climb = agent_max_climb;
        context.default_area_id = area_id;
        context.walkable_layer_mask = walkable_layer_mask;

        std::vector<Entity> source_entities;
        collect_builder_scope_entities(entity(), recurse, source_entities);
        std::vector<std::unique_ptr<colliders::ColliderPrimitive>> obstacles;
        std::string obstacle_error;
        if (!collect_obstacles(source_entities, obstacle_layer_mask, world_to_bake, obstacles, obstacle_error)) {
            tc_log_error("[NavMesh] %s", obstacle_error.c_str());
            return {false, std::move(obstacle_error)};
        }
        NavMeshBakeInput bake_input = collect_navmesh_bake_input(context, source_entities);

        std::vector<float> verts;
        std::vector<int> tris;
        std::vector<unsigned char> area_ids;

        append_bake_geometry(bake_input, verts, tris, area_ids);
        tc_log_info("[NavMesh] Collected %d navmesh bake geometry batch(es), %d off-mesh link(s), %zu obstacle(s)",
                    static_cast<int>(bake_input.geometry.size()),
                    bake_input.off_mesh_link_count(), obstacles.size());

        last_bake_input = std::move(bake_input);

        if (verts.empty() || tris.empty()) {
            tc_log_error("RecastNavMeshBuilderComponent: no mesh geometry found");
            RecastBuildResult result;
            result.success = false;
            result.error = "no mesh geometry found";
            return result;
        }

        int nverts = static_cast<int>(verts.size() / 3);
        int ntris = static_cast<int>(tris.size() / 3);

        tc_log_info("RecastNavMeshBuilderComponent: building from %d vertices, %d triangles", nverts, ntris);

        RecastBuildResult result = build_internal(verts.data(), nverts, tris.data(), ntris,
                                                   area_ids.empty() ? nullptr : area_ids.data(), false, obstacles);

        if (result.success) {
            tc_log_info("RecastNavMeshBuilderComponent: build successful (%d polys)",
                        result.poly_mesh ? result.poly_mesh->npolys : 0);
        } else {
            tc_log_error("RecastNavMeshBuilderComponent: build failed - %s", result.error.c_str());
        }
        return result;
    }

} // namespace termin
