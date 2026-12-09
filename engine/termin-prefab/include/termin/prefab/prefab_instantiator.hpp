#pragma once

#include <optional>
#include <string>

#include <termin/entity/entity.hpp>
#include <termin/prefab/export.hpp>
#include <trent/trent.h>

namespace termin::prefab {

    class PrefabDocument;

    enum class PrefabInstantiateError {
        None = 0,
        InvalidDocument,
        InvalidTargetScene,
        InvalidParent,
        DuplicateSourceUuid,
        HierarchyCreationFailed,
        InstanceStatePublicationFailed,
        InvalidPlacementKey,
        PlacementConflict,
    };

    struct PrefabInstantiateOptions {
        std::string root_name;
        bool has_position = false;
        double position[3] = {0.0, 0.0, 0.0};
        // With a canonical document and a persistent target scene UUID, assign
        // identities from this key, which must be unique within the scene.
        std::optional<std::string> placement_key;
    };

    struct PrefabInstantiateResult {
        Entity root;
        PrefabInstantiateError error = PrefabInstantiateError::None;
        std::string message;

        bool ok() const {
            return error == PrefabInstantiateError::None && root.valid();
        }
    };

    class TERMIN_PREFAB_API PrefabInstantiator {
    public:
        static PrefabInstantiateResult instantiate(const PrefabDocument& document,
                                                   tc_scene_handle target_scene,
                                                   const Entity& parent = Entity(),
                                                   const PrefabInstantiateOptions& options = {});

        // Legacy hierarchy adapter. Canonical v3 callers should pass a validated
        // PrefabDocument through the overload above.
        static PrefabInstantiateResult instantiate(const nos::trent& source_hierarchy,
                                                   tc_scene_handle target_scene,
                                                   const Entity& parent = Entity(),
                                                   const PrefabInstantiateOptions& options = {});
    };

} // namespace termin::prefab
