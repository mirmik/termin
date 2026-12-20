#pragma once

#include "tgfx/resources/tc_texture_registry.h"

#ifdef __cplusplus
extern "C" {
#endif

// One allocation, freed with free(upload.levels) by the image owner.
bool tc_texture_build_levels(const tc_texture* source, tc_texture_upload* upload);

#ifdef __cplusplus
}
#endif
