#include "runtime_package_pipeline_plan.hpp"
#include "runtime_package_manifest.hpp"

#include <stdexcept>
#include <string_view>
#include <unordered_set>

#include <core/tc_scene_render_mount.h>
#include <tcbase/trent/json.h>
#include <termin/engine/scene_resources.hpp>
#include <tgfx/tgfx_material_handle.hpp>

namespace termin::runtime::detail {

    void PackagePipelinePlan::index(const nos::trent& entry, const tc_pipeline_template& definition) {
        const auto uuid = string_field(entry, "uuid");
        auto name = string_field(entry, "name");
        if (name.empty() && definition.header.name) {
            name = definition.header.name;
        }
        // Even a pipeline without dependencies must win over the target's fallback name.
        auto& refs = materials_[uuid];
        if (!name.empty()) {
            uuid_by_name_.insert_or_assign(name, uuid);
        }

        // Compiled templates contain the lowered pass data directly in parameters.
        // Match material_pass_references without walking unrelated JSON fields.
        for (uint32_t i = 0; i < definition.pass_count; ++i) {
            const auto& pass = definition.passes[i];
            if (!pass.type_name || std::string_view(pass.type_name) != "MaterialPass" || !pass.parameters ||
                !*pass.parameters) {
                continue;
            }
            const auto params = nos::json::parse(pass.parameters);
            const auto* material = dict_get(params, "material");
            if (!material) {
                continue;
            }
            const auto id = string_field(*material, "uuid");
            if (!id.empty()) {
                refs.emplace(id, "");
            } else {
                const auto display_name =
                    material->is_string() ? material->as_string() : string_field(*material, "name");
                if (!display_name.empty()) {
                    refs.emplace("", display_name);
                }
            }
        }
    }

    void PackagePipelinePlan::collect(tc_scene_handle scene, ResourceSet& additions) const {
        const auto* mount = tc_scene_render_mount_get(scene);
        if (!mount || materials_.empty()) {
            return;
        }

        std::unordered_set<const MaterialRefs*> visited;
        for (size_t i = 0; i < mount->render_target_config_count; ++i) {
            const auto& target = mount->render_target_configs[i];
            auto pipeline = target.pipeline_uuid ? materials_.find(target.pipeline_uuid) : materials_.end();
            if (pipeline == materials_.end() && target.pipeline_name) {
                const auto named = uuid_by_name_.find(target.pipeline_name);
                if (named != uuid_by_name_.end()) {
                    pipeline = materials_.find(named->second);
                }
            }
            if (pipeline == materials_.end() || !visited.insert(&pipeline->second).second) {
                continue;
            }
            for (const auto& [uuid, name] : pipeline->second) {
                const auto material = uuid.empty() ? TcMaterial::from_name(name) : TcMaterial::from_uuid(uuid);
                if (!material.is_valid() || !additions.add(material)) {
                    throw std::runtime_error("pipeline '" + pipeline->first + "' cannot resolve material '" +
                                             (uuid.empty() ? name : uuid) + "'");
                }
            }
        }
    }

} // namespace termin::runtime::detail
