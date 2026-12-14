#pragma once
#include <stdatomic.h>
#include <tcbase/tc_resource_store.h>
#include <tgfx/resources/tc_shader_registry.h>

#include "tc_dependency_registry_internal.h"

// Private protocol for atomic program + phase publication. A prepared shader
// belongs to the caller until successful commit. Restore it on any rejection.
bool tc_shader_prepare_publication(tc_shader* edit,
                                   tc_resource_publication* out,
                                   const tc_resource_snapshot** retained);
void tc_shader_restore_edit(tc_shader* edit);
tc_resource_publication tc_shader_validate_version(const tc_shader* data);

bool tc_shader_targets(const tc_shader* edit, tc_handle h, uint32_t expected);
