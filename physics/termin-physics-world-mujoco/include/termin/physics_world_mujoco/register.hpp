#pragma once

#include <string_view>
#include <termin/physics_world_mujoco/export.h>

namespace termin::physics_world_mujoco {

    inline constexpr std::string_view backend_id = "mujoco";

    [[nodiscard]] TERMIN_PHYSICS_WORLD_MUJOCO_EXPORT bool register_backend();

}
