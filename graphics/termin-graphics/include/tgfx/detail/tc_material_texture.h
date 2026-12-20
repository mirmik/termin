#pragma once

#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_texture_registry.h>

// A material without a declared schema accepts dynamic slots. Otherwise
// the slot must be declared in at least one phase.
static inline bool tc_material_schema_accepts_slot(const tc_material* mat, const char* name) {
    bool has_schema = false;
    for (size_t i = 0; i < mat->phase_count; ++i) {
        const tc_material_phase* phase = &mat->phases[i];
        for (size_t j = 0; j < phase->texture_count; ++j) {
            const tc_material_texture* slot = &phase->textures[j];
            if (!slot->is_declared)
                continue;
            has_schema = true;
            if (strcmp(slot->name, name) == 0)
                return true;
        }
    }
    return !has_schema;
}

// A retained publication can still be read after its UUID was reissued.
// Such a handle must take the regular write path and report the failure.
static inline bool tc_material_still_published(const tc_material* mat) {
    return mat && tc_handle_eq(tc_material_find(mat->header.uuid), mat->self_handle);
}

static inline bool tc_material_phase_has_texture(const tc_material_phase* phase, const char* name,
                                                 tc_texture_handle texture) {
    if (!name || !*name)
        return false;
    const tc_material_texture* slot = tc_material_phase_find_texture(phase, name);
    return slot && tc_texture_handle_eq(slot->texture, texture);
}

// Ordinary material assignment also updates the inspector and clears any
// symbolic source. Neither side effect is implied by matching phase slots.
static inline bool tc_material_texture_unchanged(const tc_material* mat, const char* name, tc_texture_handle texture) {
    if (!mat || !mat->phase_count || !name || !*name || tc_material_find_texture_source(mat, name))
        return false;
    for (size_t i = 0; i < mat->phase_count; ++i)
        if (!tc_material_phase_has_texture(&mat->phases[i], name, texture))
            return false;
    for (size_t i = 0; i < mat->texture_handle_count; ++i) {
        const tc_material_texture* slot = &mat->texture_handles[i];
        if (strcmp(slot->name, name) == 0)
            return tc_texture_handle_eq(slot->texture, texture) && tc_texture_is_valid(texture) &&
                   tc_material_schema_accepts_slot(mat, name) && tc_material_still_published(mat);
    }
    return false;
}
