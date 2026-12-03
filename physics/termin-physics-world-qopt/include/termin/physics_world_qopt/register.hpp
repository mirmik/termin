#pragma once

#include <string_view>
#include <termin/physics_world_qopt/export.h>

namespace termin::physics_world_qopt {

    inline constexpr std::string_view backend_id = "termin.qopt";

    [[nodiscard]] TERMIN_PHYSICS_WORLD_QOPT_EXPORT bool register_backend();

}
