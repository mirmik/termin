#pragma once

#include <render/tc_render_category_flags.h>
#include <termin/render/debug_geometry.hpp>

namespace termin {

    inline const DebugGeometryTypeRegistration& navmesh_debug_geometry_type() {
        static const DebugGeometryTypeRegistration registration("navigation.navmesh", "NavMesh", "Navigation", false);
        return registration;
    }

    inline bool navmesh_debug_geometry_enabled(tc_scene_handle scene) {
        return tc_scene_debug_geometry_enabled(scene, navmesh_debug_geometry_type().type_id());
    }

    inline bool navmesh_debug_geometry_visible(tc_scene_handle scene, uint64_t render_category_mask) {
        return (render_category_mask & TC_RENDER_CATEGORY_DEBUG_GEOMETRY) != 0 &&
               navmesh_debug_geometry_enabled(scene);
    }

} // namespace termin
