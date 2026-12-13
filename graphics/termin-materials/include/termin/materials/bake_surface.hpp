#pragma once

#include <termin/materials/termin_materials_api.h>

struct tc_shader;

namespace termin {
    // Additional requirements of a world-space bake. Other consumers may still
    // use view-dependent materials. Throws invalid_argument on incompatibility.
    TERMIN_MATERIALS_API void validate_bake_surface(const tc_shader* shader);
} // namespace termin
