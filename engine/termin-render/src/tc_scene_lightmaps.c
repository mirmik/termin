#include "tc_scene_lightmaps.h"

#include "core/tc_scene.h"
#include <geom/tc_vec3f.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_mesh_registry.h>

// Sorted by receiver UUID. The source key is weak. Only the cached derived
// mesh is owned, alongside the serialized UVs used to rebuild it.
typedef struct lightmap_instance {
    char* entity_uuid;
    float* uvs;
    size_t corner_count;
    tc_mesh_handle source;
    uint32_t version;
    tc_mesh_handle derived;
    size_t section_count;
    size_t* section_map;
} lightmap_instance;

struct tc_scene_lightmaps {
    size_t count;
    lightmap_instance instances[];
};

typedef struct lightmap_corner {
    uint32_t vertex;
    uint32_t order;
    float uv[2];
} lightmap_corner;

static int compare_corners(const void* lhs, const void* rhs) {
    const lightmap_corner* a = lhs;
    const lightmap_corner* b = rhs;
    if (a->vertex != b->vertex)
        return a->vertex < b->vertex ? -1 : 1;
    if (a->uv[0] != b->uv[0])
        return a->uv[0] < b->uv[0] ? -1 : 1;
    return (a->uv[1] > b->uv[1]) - (a->uv[1] < b->uv[1]);
}

static bool lightmap_layout(tc_vertex_layout* layout, bool* flat_normals) {
    if (layout->attrib_count >= TC_VERTEX_ATTRIBS_MAX || !layout->stride)
        return false;
    bool occupied[16] = {false};
    for (size_t i = 0; i < layout->attrib_count; ++i) {
        const tc_vertex_attrib* attr = layout->attribs + i;
        const size_t bytes = tgfx_attrib_type_size((tgfx_attrib_type)attr->type) * attr->size;
        if (!memchr(attr->name, 0, sizeof(attr->name)) || attr->location >= 16 || !bytes ||
            attr->offset + bytes > layout->stride)
            return false;
        occupied[attr->location] = true;
    }
    if (tc_vertex_layout_find(layout, "lightmap_uv"))
        return false;
    *flat_normals = !tc_vertex_layout_find(layout, "normal");
    // Match the standard material contract and the inputs used by the baker.
    // Shader reflection selects by semantic even if an extra source attribute
    // already occupies the preferred location.
    static const char* const names[] = {"position", "normal", "uv", "tangent", "lightmap_uv"};
    static const uint8_t sizes[] = {3, 3, 2, 4, 2};
    for (uint8_t i = 0; i < sizeof(sizes); ++i) {
        const tc_vertex_attrib* attr = tc_vertex_layout_find(layout, names[i]);
        if (attr) {
            if (attr->type != TC_ATTRIB_FLOAT32 || attr->size != sizes[i])
                return false;
            continue;
        }
        const size_t offset = ((size_t)layout->stride + 3u) & ~(size_t)3u;
        if (i == 0 || offset + sizes[i] * sizeof(float) > UINT16_MAX)
            return false;
        uint8_t location = occupied[i] ? 5 : i;
        while (location < 16 && occupied[location])
            ++location;
        layout->stride = (uint16_t)offset;
        if (location == 16 || !tc_vertex_layout_add(layout, names[i], sizes[i], TC_ATTRIB_FLOAT32, location))
            return false;
        occupied[location] = true;
    }
    return true;
}

// Without authored normals, adjacent triangles may have different face
// normals even at a shared position and UV. Each corner has its own vertex.
static bool write_face_normals(tc_mesh_data_builder* builder) {
    const tc_vertex_layout* layout = &builder->layout;
    const size_t position = tc_vertex_layout_find(layout, "position")->offset;
    const size_t normal = tc_vertex_layout_find(layout, "normal")->offset;
    for (size_t i = 0; i < builder->vertex_count; i += 3) {
        unsigned char* triangle = (unsigned char*)builder->vertices + i * layout->stride;
        tc_vec3f p[3];
        for (size_t j = 0; j < 3; ++j)
            memcpy(&p[j], triangle + j * layout->stride + position, sizeof(tc_vec3f));
        const tc_vec3f face = tc_vec3f_cross(tc_vec3f_sub(p[1], p[0]), tc_vec3f_sub(p[2], p[0]));
        tc_vec3f unit;
        if (!tc_vec3f_try_normalized(face, 0, &unit)) {
            tc_log(TC_LOG_ERROR, "Cannot compute lightmap surface normal for triangle %zu", i / 3);
            return false;
        }
        for (size_t j = 0; j < 3; ++j)
            memcpy(triangle + j * layout->stride + normal, &unit, sizeof(unit));
    }
    return true;
}

static bool build_instance_from_geometry(lightmap_instance* dst, const tc_mesh* src) {
    if (!src->vertices || !src->indices ||
        !src->vertex_count || src->vertex_count > UINT32_MAX || src->index_count > UINT32_MAX ||
        (src->submesh_count && !src->submeshes)) {
        tc_log(TC_LOG_WARN, "Lightmap requires an indexed mesh");
        return false;
    }
    tc_vertex_layout layout = src->layout;
    bool flat_normals;
    if (!lightmap_layout(&layout, &flat_normals) || src->vertex_count > SIZE_MAX / src->layout.stride) {
        tc_log(TC_LOG_WARN, "Cannot build standard lightmapped layout for mesh %s", src->header.uuid);
        return false;
    }
    const tc_submesh implicit = {.index_count = (uint32_t)src->index_count, .draw_mode = src->draw_mode};
    const tc_submesh* sections = src->submesh_count ? src->submeshes : &implicit;
    dst->section_count = src->submesh_count ? src->submesh_count : 1;
    size_t total = 0;
    size_t nonempty = 0;
    for (size_t i = 0; i < dst->section_count; ++i) {
        const tc_submesh* section = sections + i;
        if (!section->index_count)
            continue;
        if (section->draw_mode != TC_DRAW_TRIANGLES || section->index_count % 3 ||
            section->first_index > src->index_count ||
            section->index_count > src->index_count - section->first_index ||
            section->index_count > dst->corner_count - total) {
            tc_log(TC_LOG_WARN, "Incompatible lightmap for %s at section %zu", dst->entity_uuid, i);
            return false;
        }
        ++nonempty;
        total += section->index_count;
    }
    if (total != dst->corner_count) {
        tc_log(TC_LOG_WARN, "Lightmap for %s needs %zu UV pairs, received %zu",
                   dst->entity_uuid, total, dst->corner_count);
        return false;
    }

    lightmap_corner* corners = malloc(total * sizeof(*corners));
    if (nonempty != dst->section_count)
        dst->section_map = calloc(dst->section_count, sizeof(*dst->section_map));
    if (!corners || (nonempty != dst->section_count && !dst->section_map)) {
        tc_log(TC_LOG_ERROR, "Cannot allocate lightmap geometry workspace");
        free(corners);
        return false;
    }
    size_t order = 0;
    for (size_t i = 0; i < dst->section_count; ++i) {
        const tc_submesh* section = sections + i;
        for (size_t j = 0; j < section->index_count; ++j, ++order) {
            const int64_t vertex = (int64_t)src->indices[section->first_index + j] + section->vertex_offset;
            const float* uv = dst->uvs + 2 * order;
            if (vertex < 0 || (uint64_t)vertex >= src->vertex_count) {
                tc_log(TC_LOG_ERROR, "Invalid source vertex at corner %zu", order);
                free(corners);
                return false;
            }
            corners[order] = (lightmap_corner){(uint32_t)vertex, (uint32_t)order, {uv[0], uv[1]}};
        }
    }

    // Keep vertices shared across sections and split only at UV seams. The
    // original corner order is restored in the new index buffer.
    size_t unique = total;
    if (!flat_normals) {
        qsort(corners, total, sizeof(*corners), compare_corners);
        unique = 1;
        for (size_t i = 1; i < total; ++i)
            unique += compare_corners(&corners[i - 1], &corners[i]) != 0;
    }
    tc_mesh_data_builder builder = {0};
    if (!tc_mesh_data_builder_allocate(&builder, unique, &layout, total, nonempty)) {
        tc_log(TC_LOG_ERROR, "Cannot allocate lightmap mesh");
        free(corners);
        return false;
    }
    size_t vertex = 0;
    const size_t offset = layout.attribs[layout.attrib_count - 1].offset;
    for (size_t i = 0; i < total; ++i) {
        const lightmap_corner* corner = corners + i;
        if (flat_normals || !i || compare_corners(corner - 1, corner)) {
            unsigned char* out = (unsigned char*)builder.vertices + vertex * layout.stride;
            const unsigned char* in = (const unsigned char*)src->vertices + (size_t)corner->vertex * src->layout.stride;
            memcpy(out, in, src->layout.stride);
            // Absent UV0 samples the origin. A zero tangent disables the TBN path.
            memset(out + src->layout.stride, 0, offset - src->layout.stride);
            memcpy(out + offset, corner->uv, sizeof(corner->uv));
            ++vertex;
        }
        builder.indices[corner->order] = (uint32_t)(vertex - 1);
    }
    free(corners);
    if (flat_normals && !write_face_normals(&builder)) {
        tc_mesh_data_builder_discard(&builder);
        return false;
    }
    size_t compact = 0;
    uint32_t first = 0;
    for (size_t i = 0; i < dst->section_count; ++i) {
        if (dst->section_map)
            dst->section_map[i] = sections[i].index_count ? compact : SIZE_MAX;
        if (!sections[i].index_count)
            continue;
        tc_submesh* section = builder.submeshes + compact++;
        *section = sections[i];
        section->first_index = first;
        section->vertex_offset = 0;
        first += section->index_count;
    }

    // The derived resource never appears in the asset catalog.
    const tc_mesh_handle handle = tc_mesh_create(NULL);
    if (tc_mesh_handle_is_invalid(handle) || !tc_mesh_data_builder_commit(handle, 0, &builder, "Lightmap instance") ||
        !tc_mesh_unpublish(handle)) {
        tc_log(TC_LOG_ERROR, "Cannot register transient lightmap mesh");
        tc_mesh_data_builder_discard(&builder);
        if (!tc_mesh_handle_is_invalid(handle))
            tc_mesh_release(handle);
        return false;
    }
    dst->derived = handle;
    return true;
}

static int compare_instances(const void* lhs, const void* rhs) {
    const lightmap_instance* a = lhs;
    const lightmap_instance* b = rhs;
    return strcmp(a->entity_uuid, b->entity_uuid);
}

static void clear_geometry(lightmap_instance* instance) {
    free(instance->section_map);
    instance->section_map = NULL;
    instance->section_count = 0;
    if (!tc_mesh_handle_is_invalid(instance->derived))
        tc_mesh_release(instance->derived);
    instance->derived = tc_mesh_handle_invalid();
}

void tc_scene_lightmaps_destroy(struct tc_scene_lightmaps* maps) {
    if (!maps)
        return;
    for (size_t i = 0; i < maps->count; ++i) {
        lightmap_instance* instance = &maps->instances[i];
        clear_geometry(instance);
        free(instance->entity_uuid);
        free(instance->uvs);
    }
    free(maps);
}

static bool copy_binding(lightmap_instance* dst, const tc_lightmap_binding* binding) {
    const size_t count = binding->corner_count;
    if (!binding->entity_uuid || !*binding->entity_uuid || !binding->uvs || !count || count % 3 ||
        count > UINT32_MAX || count > SIZE_MAX / sizeof(lightmap_corner))
        return false;
    for (size_t i = 0; i < 2 * count; ++i) {
        const float uv = binding->uvs[i];
        if (!(uv >= 0 && uv <= 1))
            return false;
    }

    const size_t bytes = strlen(binding->entity_uuid) + 1;
    dst->entity_uuid = malloc(bytes);
    dst->uvs = malloc(2 * count * sizeof(float));
    if (!dst->entity_uuid || !dst->uvs)
        return false;
    memcpy(dst->entity_uuid, binding->entity_uuid, bytes);
    memcpy(dst->uvs, binding->uvs, 2 * count * sizeof(float));
    dst->corner_count = count;
    return true;
}

struct tc_scene_lightmaps* tc_scene_lightmaps_create(const tc_lightmap_binding* bindings,
                                                     size_t count) {
    struct tc_scene_lightmaps* maps = NULL;
    if (count && bindings && count <= (SIZE_MAX - sizeof(*maps)) / sizeof(lightmap_instance))
        maps = calloc(1, sizeof(*maps) + count * sizeof(lightmap_instance));
    if (!maps) {
        tc_log(TC_LOG_ERROR, "Cannot allocate %zu lightmap bindings", count);
        return NULL;
    }
    for (size_t i = 0; i < count; ++i) {
        lightmap_instance* instance = &maps->instances[maps->count++];
        instance->derived = tc_mesh_handle_invalid();
        instance->source = tc_mesh_handle_invalid();
        if (!copy_binding(instance, &bindings[i])) {
            tc_log(TC_LOG_ERROR, "Cannot copy lightmap binding %zu (UUID or corner UVs)", i);
            tc_scene_lightmaps_destroy(maps);
            return NULL;
        }
    }
    qsort(maps->instances, count, sizeof(lightmap_instance), compare_instances);
    for (size_t i = 1; i < count; ++i) {
        if (!compare_instances(&maps->instances[i - 1], &maps->instances[i])) {
            tc_log(TC_LOG_ERROR, "Duplicate lightmap binding for entity %s", maps->instances[i].entity_uuid);
            tc_scene_lightmaps_destroy(maps);
            return NULL;
        }
    }
    return maps;
}

tc_mesh_handle tc_scene_get_lightmap_mesh(tc_entity_handle entity, tc_mesh_handle source, size_t* submesh_index) {
    const tc_mesh* geometry = tc_mesh_read(source);
    tc_mesh_handle result = tc_scene_get_lightmap_mesh_for_geometry(entity, geometry, submesh_index);
    tc_mesh_read_release(geometry);
    return result;
}

static int compare_uuid(const void* key, const void* element) {
    const lightmap_instance* instance = element;
    return strcmp(key, instance->entity_uuid);
}

tc_mesh_handle tc_scene_get_lightmap_mesh_for_geometry(tc_entity_handle entity, const tc_mesh* geometry,
                                                       size_t* submesh_index) {
    tc_entity_pool* pool = tc_entity_pool_registry_get(entity.pool);
    if (!pool || !tc_entity_pool_alive(pool, entity.id) || !geometry || !geometry->header.is_loaded || !submesh_index)
        return tc_mesh_handle_invalid();
    const tc_scene_render_state* state = tc_scene_render_state_get(tc_entity_pool_get_scene(pool));
    struct tc_scene_lightmaps* maps = state ? state->lightmaps : NULL;
    if (!maps)
        return tc_mesh_handle_invalid();
    const char* uuid = tc_entity_pool_uuid(pool, entity.id);
    if (!uuid || !*uuid)
        return tc_mesh_handle_invalid();
    lightmap_instance* instance = bsearch(uuid, maps->instances, maps->count, sizeof(lightmap_instance),
                                          compare_uuid);
    if (!instance)
        return tc_mesh_handle_invalid();

    // Cache incompatibility too. Retry when either the source or the bake changes.
    if (!tc_mesh_handle_eq(instance->source, geometry->handle) || instance->version != geometry->header.version) {
        clear_geometry(instance);
        instance->source = geometry->handle;
        instance->version = geometry->header.version;
        if (!build_instance_from_geometry(instance, geometry))
            clear_geometry(instance);
    }
    if (*submesh_index >= instance->section_count)
        return tc_mesh_handle_invalid();
    if (instance->section_map) {
        const size_t mapped = instance->section_map[*submesh_index];
        if (mapped == SIZE_MAX)
            return tc_mesh_handle_invalid();
        *submesh_index = mapped;
    }
    return instance->derived;
}
