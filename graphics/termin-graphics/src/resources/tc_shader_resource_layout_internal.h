#pragma once

#include "tgfx/resources/tc_shader_registry.h"

int tc_shader_resource_requirement_compare(const void* a, const void* b);

void tc_shader_free_resource_requirement_array(tc_shader_resource_requirement* requirements, uint32_t count);

bool tc_shader_material_ubo_matches(const tc_shader* shader,
                                    const tc_material_ubo_entry* entries,
                                    uint32_t count,
                                    uint32_t block_size);
bool tc_shader_bindings_match(const tc_shader* shader, const tc_shader_resource_binding* bindings, uint32_t count);
