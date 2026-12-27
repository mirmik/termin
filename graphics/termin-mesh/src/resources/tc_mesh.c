#include "mesh_internal.h"
#include "tgfx/resources/tc_mesh.h"
#include "tgfx/resources/tc_mesh_registry.h"
#include <float.h>
#include <geom/tc_vec3f.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>

// ============================================================================
// UUID computation (FNV-1a hash)
// ============================================================================

static uint64_t fnv1a_hash(const uint8_t* data, size_t len) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

void tc_mesh_compute_uuid(
    const void* vertices, size_t vertex_size, const uint32_t* indices, size_t index_count, char* uuid_out) {
    // Hash vertices
    uint64_t h1 = fnv1a_hash((const uint8_t*)vertices, vertex_size);

    // Hash indices
    uint64_t h2 = fnv1a_hash((const uint8_t*)indices, index_count * sizeof(uint32_t));

    // Combine hashes
    uint64_t combined = h1 ^ (h2 * 1099511628211ULL);

    // Format as hex string (16 chars)
    snprintf(uuid_out, 40, "%016llx", (unsigned long long)combined);
}

// ============================================================================
// Mesh queries
// ============================================================================

typedef struct tc_mesh_bounds_cache_entry {
    tc_aabb bounds;
    tc_mesh_skin_bounds* skin;
    uint32_t required_bones;
    bool valid_influences;
    bool reported_skinning_error;
    bool available;
} tc_mesh_bounds_cache_entry;

void tc_mesh_free_bounds_entries(tc_mesh_query_cache* cache) {
    if (!cache->entries)
        return;
    for (size_t i = 0; i < cache->count; ++i)
        free(cache->entries[i].skin);
    free(cache->entries);
}

static const tc_vertex_attrib* find_attribute(const tc_vertex_layout* layout, const char* name) {
    for (size_t i = 0; i < layout->attrib_count; ++i) {
        if (strncmp(layout->attribs[i].name, name, sizeof(layout->attribs[i].name)) == 0)
            return &layout->attribs[i];
    }
    return NULL;
}

static bool fits_float4(const tc_vertex_layout* layout, const tc_vertex_attrib* attribute) {
    return attribute && attribute->type == TC_ATTRIB_FLOAT32 && attribute->size == 4 &&
           (size_t)attribute->offset + 4 * sizeof(float) <= layout->stride;
}

// Dense scratch for the existing indexed scan. Keep only the referenced
// joints in the immutable cache, even for a sparse section of a large rig.
typedef struct skin_bounds_builder {
    tc_mesh_skin_bounds skin;
    bool used[TC_MESH_SKINNING_PALETTE_LIMIT];
    tc_aabb bounds[TC_MESH_SKINNING_PALETTE_LIMIT];
} skin_bounds_builder;

static void include_point(tc_aabb* bounds, bool* used, tc_vec3 point) {
    if (*used) {
        tc_aabb_extend(bounds, point);
    } else {
        *bounds = tc_aabb_new(point, point);
        *used = true;
    }
}

static bool include_vertex_influences(const uint8_t* vertex,
                                      const tc_vertex_attrib* joints,
                                      const tc_vertex_attrib* weights,
                                      tc_vec3 point,
                                      skin_bounds_builder* builder,
                                      uint32_t* required_bones) {
    float indices[4], values[4];
    memcpy(indices, vertex + joints->offset, sizeof(indices));
    memcpy(values, vertex + weights->offset, sizeof(values));
    double sum = 0;
    for (size_t i = 0; i < 4; ++i) {
        if (!isfinite(values[i]))
            return false;
        if (values[i] <= 0.0f)
            continue;
        const float index = indices[i];
        if (!isfinite(index) || index < 0 || index >= (float)INT32_MAX || index != truncf(index))
            return false;
        const uint32_t count = (uint32_t)index + 1;
        if (count > *required_bones)
            *required_bones = count;
        if (count <= TC_MESH_SKINNING_PALETTE_LIMIT) {
            const uint32_t joint = count - 1;
            if (!builder->used[joint])
                ++builder->skin.joint_count;
            include_point(&builder->bounds[joint], &builder->used[joint], point);
        }
        sum += values[i];
    }
    if (sum > 0) {
        builder->skin.min_weight_sum = fmin(builder->skin.min_weight_sum, sum);
        builder->skin.max_weight_sum = fmax(builder->skin.max_weight_sum, sum);
    } else {
        include_point(&builder->skin.unweighted, &builder->skin.has_unweighted, point);
    }
    return true;
}

static tc_mesh_skin_bounds* finish_skin_bounds(const skin_bounds_builder* builder, uint32_t required_bones) {
    tc_mesh_skin_bounds* skin = malloc(sizeof(*skin) + builder->skin.joint_count * sizeof(tc_mesh_joint_bounds));
    if (!skin)
        return NULL;
    *skin = builder->skin;
    tc_mesh_joint_bounds* joints = (tc_mesh_joint_bounds*)(skin + 1);
    skin->joints = joints;
    for (uint32_t i = 0; i < required_bones; ++i) {
        if (builder->used[i])
            *joints++ = (tc_mesh_joint_bounds){builder->bounds[i], i};
    }
    return skin;
}

typedef struct bounds_cancellation {
    bool (*requested)(void*);
    void* user;
    bool stopped;
} bounds_cancellation;

static bool tc_mesh_compute_section_bounds(const tc_mesh* mesh,
                                           const tc_submesh* section,
                                           const tc_vertex_attrib* position,
                                           tc_mesh_bounds_cache_entry* entry,
                                           bounds_cancellation* cancel) {
    if ((size_t)section->first_index > mesh->index_count ||
        (size_t)section->index_count > mesh->index_count - section->first_index) {
        return false;
    }
    const tc_vertex_attrib* joints = find_attribute(&mesh->layout, "joints");
    const tc_vertex_attrib* weights = find_attribute(&mesh->layout, "weights");
    entry->valid_influences = fits_float4(&mesh->layout, joints) && fits_float4(&mesh->layout, weights);
    skin_bounds_builder builder;
    if (entry->valid_influences) {
        builder.skin = (tc_mesh_skin_bounds){.min_weight_sum = DBL_MAX};
        memset(builder.used, 0, sizeof(builder.used));
    }
    tc_aabb bounds = tc_aabb_zero();
    for (size_t i = 0; i < section->index_count; ++i) {
        if (cancel && (i & 0x3fffu) == 0 && cancel->requested(cancel->user)) {
            cancel->stopped = true;
            return false;
        }
        const int64_t vertex_index = (int64_t)mesh->indices[(size_t)section->first_index + i] +
                                     (int64_t)section->vertex_offset;
        if (vertex_index < 0 || (uint64_t)vertex_index >= mesh->vertex_count) {
            return false;
        }
        const uint8_t* vertex = (const uint8_t*)mesh->vertices + (size_t)vertex_index * mesh->layout.stride;
        float coordinates[3];
        memcpy(coordinates, vertex + position->offset, sizeof(coordinates));
        const tc_vec3 point = TC_VEC3(coordinates[0], coordinates[1], coordinates[2]);
        if (!tc_vec3_is_finite(point)) {
            return false;
        }
        if (entry->valid_influences)
            entry->valid_influences = include_vertex_influences(vertex, joints, weights, point, &builder,
                                                                &entry->required_bones);
        if (i == 0) {
            bounds = tc_aabb_new(point, point);
        } else {
            tc_aabb_extend(&bounds, point);
        }
    }
    entry->bounds = bounds;
    if (mesh->_cache && entry->valid_influences && entry->required_bones <= TC_MESH_SKINNING_PALETTE_LIMIT)
        entry->skin = finish_skin_bounds(&builder, entry->required_bones);
    return true;
}

static const char* tc_mesh_refresh_bounds_cache(const tc_mesh* mesh, tc_mesh_query_cache* cache,
                                               bounds_cancellation* cancel) {
    cache->initialized = true;

    if (mesh->submesh_count == 0) {
        return NULL;
    }
    const char* invalid_reason = NULL;
    const tc_vertex_attrib* position = NULL;
    if (mesh->layout.attrib_count > TC_VERTEX_ATTRIBS_MAX) {
        invalid_reason = "vertex attribute count exceeds layout capacity";
        goto invalid;
    }
    position = find_attribute(&mesh->layout, "position");
    if (!position || position->type != TC_ATTRIB_FLOAT32 || position->size != 3) {
        return NULL; // A supported layout is a prerequisite, not a geometry error.
    }
    if (mesh->layout.stride < sizeof(float) * 3u ||
        (size_t)position->offset > mesh->layout.stride - sizeof(float) * 3u ||
        mesh->vertex_count > SIZE_MAX / mesh->layout.stride ||
        mesh->index_count > SIZE_MAX / sizeof(uint32_t)) {
        invalid_reason = "invalid vertex stride, position offset or buffer size";
        goto invalid;
    }
    if (!mesh->submeshes || !mesh->vertices || !mesh->indices || mesh->vertex_count == 0) {
        invalid_reason = "missing CPU geometry or submesh data";
        goto invalid;
    }
    if (mesh->submesh_count > SIZE_MAX / sizeof(tc_mesh_bounds_cache_entry)) {
        invalid_reason = "bounds cache size overflows size_t";
        goto invalid;
    }
    cache->entries = calloc(mesh->submesh_count, sizeof(tc_mesh_bounds_cache_entry));
    if (!cache->entries) {
        invalid_reason = "bounds cache allocation failed";
        goto invalid;
    }
    cache->count = mesh->submesh_count;
    for (size_t i = 0; i < mesh->submesh_count; ++i) {
        if (mesh->submeshes[i].index_count == 0) {
            continue;
        }
        tc_mesh_bounds_cache_entry* entry = &cache->entries[i];
        entry->available = tc_mesh_compute_section_bounds(mesh, &mesh->submeshes[i], position, entry, cancel);
        if (cancel && cancel->stopped)
            return NULL;
        if (!entry->available && !invalid_reason) {
            invalid_reason = "submesh index range, referenced vertex or position is invalid";
        } else if (mesh->_cache && entry->available && entry->valid_influences &&
                   entry->required_bones <= TC_MESH_SKINNING_PALETTE_LIMIT && !entry->skin) {
            invalid_reason = "skin bounds allocation failed";
        }
    }
invalid:
    return invalid_reason;
}

static void report_bounds_error(const tc_mesh* mesh, const char* reason) {
    if (reason)
        tc_log_error("tc_mesh_get_submesh_bounds: mesh '%s' version=%u: %s; unavailable bounds disable culling",
                     mesh->header.name ? mesh->header.name : mesh->header.uuid, mesh->header.version, reason);
}

bool tc_mesh_bounds_prepared(const tc_mesh* mesh) {
    if (!mesh || !mesh->_cache)
        return false;
    tc_mesh_query_cache* cache = mesh->_cache;
    mesh_lock(&cache->mutex);
    const bool ready = cache->initialized;
    mesh_unlock(&cache->mutex);
    return ready;
}

bool tc_mesh_prepare_bounds(const tc_mesh* mesh, bool (*cancelled)(void*), void* user) {
    if (!mesh || !mesh->_cache || !mesh->header.is_loaded || (cancelled && cancelled(user)))
        return false;
    if (tc_mesh_bounds_prepared(mesh))
        return true;

    // The active scene can be using this geometry too. Never hold its
    // query lock during a background scan or a cancellation callback.
    tc_mesh_query_cache local = {0};
    bounds_cancellation cancel = {cancelled, user, false};
    const char* reason = tc_mesh_refresh_bounds_cache(mesh, &local, cancelled ? &cancel : NULL);
    if (cancel.stopped || (cancelled && cancelled(user))) {
        tc_mesh_free_bounds_entries(&local);
        return false;
    }

    tc_mesh_query_cache* cache = mesh->_cache;
    mesh_lock(&cache->mutex);
    if (!cache->initialized) {
        cache->entries = local.entries;
        cache->count = local.count;
        cache->initialized = true;
        local.entries = NULL;
    } else {
        reason = NULL;
    }
    mesh_unlock(&cache->mutex);
    tc_mesh_free_bounds_entries(&local);
    report_bounds_error(mesh, reason);
    return true;
}

// Copy the result before unlocking. Logging can reenter any mesh query.
// Standalone CPU geometry has no private state and uses a transient scan.
static bool query_section(const tc_mesh* mesh, size_t index, tc_mesh_bounds_cache_entry* out,
                          const char** reason, uint32_t bones, uint32_t limit, bool skinning) {
    tc_mesh_query_cache local = {0};
    tc_mesh_query_cache* cache = mesh->_cache ? mesh->_cache : &local;
    if (mesh->_cache)
        mesh_lock(&cache->mutex);
    if (!cache->initialized)
        *reason = tc_mesh_refresh_bounds_cache(mesh, cache, NULL);
    bool found = index < cache->count;
    if (found) {
        tc_mesh_bounds_cache_entry* entry = &cache->entries[index];
        *out = *entry;
        if (skinning && (!entry->available || !entry->valid_influences ||
                         entry->required_bones > bones || entry->required_bones > limit))
            entry->reported_skinning_error = true;
    }
    if (mesh->_cache)
        mesh_unlock(&cache->mutex);
    else
        tc_mesh_free_bounds_entries(&local);
    return found;
}

bool tc_mesh_validate_submesh_skinning(const tc_mesh* mesh, size_t index, uint32_t bones, uint32_t limit) {
    if (!mesh || !mesh->header.is_loaded || index >= mesh->submesh_count) {
        tc_log_error("tc_mesh_validate_submesh_skinning: unavailable submesh %zu", index);
        return false;
    }
    const char* reason = NULL;
    const char* name = mesh->header.name ? mesh->header.name : mesh->header.uuid;
    tc_mesh_bounds_cache_entry entry;
    if (!query_section(mesh, index, &entry, &reason, bones, limit, true)) {
        tc_log_error("Cannot validate skinning for mesh '%s': %s (bones=%u, limit=%u)",
                     name, reason ? reason : "invalid geometry", bones, limit);
        return false;
    }
    const bool valid = entry.available && entry.valid_influences;
    if (valid && entry.required_bones <= bones && entry.required_bones <= limit)
        return true;
    if (!entry.reported_skinning_error)
        tc_log_error("Cannot skin mesh '%s' (%s) submesh %zu: %s (bones=%u, limit=%u, required=%u)",
                     name, mesh->header.uuid, index,
                     valid ? "weighted joint outside palette" : "invalid geometry or joint attributes",
                     bones, limit, entry.required_bones);
    return false;
}

bool tc_mesh_get_submesh_bounds(const tc_mesh* mesh, size_t index, tc_aabb* out_bounds) {
    if (!mesh || !out_bounds || !mesh->header.is_loaded || index >= mesh->submesh_count)
        return false;
    const char* reason = NULL;
    tc_mesh_bounds_cache_entry entry;
    bool available = query_section(mesh, index, &entry, &reason, 0, 0, false) && entry.available;
    if (available)
        *out_bounds = entry.bounds;
    report_bounds_error(mesh, reason);
    return available;
}

bool tc_mesh_get_submesh_skin_bounds(const tc_mesh* mesh, size_t index, tc_mesh_skin_bounds* out_bounds) {
    if (!mesh || !mesh->_cache || !out_bounds || !mesh->header.is_loaded || index >= mesh->submesh_count)
        return false;
    const char* reason = NULL;
    tc_mesh_bounds_cache_entry entry;
    bool available = query_section(mesh, index, &entry, &reason, 0, 0, false) && entry.skin;
    if (available)
        *out_bounds = *entry.skin;
    report_bounds_error(mesh, reason);
    return available;
}

static bool tc_mesh_vec3f_normalize(tc_vec3f* v) {
    return v && tc_vec3f_try_normalized(*v, 1.0e-10f, v);
}

static bool tc_mesh_vec3f_is_zero_metric(tc_vec3f metric) {
    return fabsf(metric.x) <= 1e-8f && fabsf(metric.y) <= 1e-8f && fabsf(metric.z) <= 1e-8f;
}

static tc_vec3f tc_mesh_make_metric(tc_vec3f metric) {
    if (tc_mesh_vec3f_is_zero_metric(metric)) {
        return tc_vec3f_one();
    }
    return tc_vec3f_new(fabsf(metric.x) > 1e-8f ? fabsf(metric.x) : 1e-8f,
                        fabsf(metric.y) > 1e-8f ? fabsf(metric.y) : 1e-8f,
                        fabsf(metric.z) > 1e-8f ? fabsf(metric.z) : 1e-8f);
}

static bool tc_mesh_vec3f_try_metric_direction(tc_vec3f direction,
                                               tc_vec3f metric,
                                               tc_vec3f* out_direction) {
    tc_vec3f original_direction;
    tc_vec3f metric_direction;
    if (!out_direction || !tc_vec3f_try_normalized(direction, 1.0e-10f, &original_direction) ||
        !tc_vec3f_try_cwise_product(original_direction, metric, &metric_direction) ||
        !tc_mesh_vec3f_normalize(&metric_direction)) {
        return false;
    }
    *out_direction = metric_direction;
    return true;
}

static bool tc_mesh_vec3f_try_metric_normal(tc_vec3f normal, tc_vec3f metric, tc_vec3f* out_normal) {
    if (!out_normal || !tc_vec3f_is_finite(metric) || metric.x <= 0.0f || metric.y <= 0.0f ||
        metric.z <= 0.0f) {
        return false;
    }

    tc_vec3f original_normal;
    if (!tc_vec3f_try_normalized(normal, 1.0e-10f, &original_normal)) {
        return false;
    }
    const tc_vec3f inverse_metric = tc_vec3f_new(1.0f / metric.x, 1.0f / metric.y, 1.0f / metric.z);
    tc_vec3f metric_normal;
    if (!tc_vec3f_is_finite(inverse_metric) ||
        !tc_vec3f_try_cwise_product(original_normal, inverse_metric, &metric_normal) ||
        !tc_mesh_vec3f_normalize(&metric_normal)) {
        return false;
    }
    *out_normal = metric_normal;
    return true;
}

static bool tc_mesh_vec3f_try_metric_edge_direction(
    tc_vec3f a, tc_vec3f b, tc_vec3f metric, tc_vec3f* out_direction) {
    if (!out_direction || !tc_vec3f_is_finite(a) || !tc_vec3f_is_finite(b)) {
        return false;
    }
    const tc_vec3f direction = tc_vec3f_sub(b, a);
    if (!tc_vec3f_is_finite(direction)) {
        return false;
    }
    return tc_mesh_vec3f_try_metric_direction(direction, metric, out_direction);
}

static bool tc_mesh_vec3f_try_mesh_normal(
    tc_vec3f a, tc_vec3f b, tc_vec3f c, tc_vec3f* out_normal) {
    if (!out_normal || !tc_vec3f_is_finite(a) || !tc_vec3f_is_finite(b) || !tc_vec3f_is_finite(c)) {
        return false;
    }
    const tc_vec3f ab = tc_vec3f_sub(b, a);
    const tc_vec3f ac = tc_vec3f_sub(c, a);
    tc_vec3f normal = tc_vec3f_cross(ab, ac);
    if (!tc_vec3f_is_finite(ab) || !tc_vec3f_is_finite(ac) || !tc_vec3f_is_finite(normal) ||
        !tc_mesh_vec3f_normalize(&normal)) {
        return false;
    }
    *out_normal = normal;
    return true;
}

static bool tc_mesh_closest_point_on_segment_metric(
    tc_vec3f point, tc_vec3f a, tc_vec3f b, tc_vec3f metric, tc_vec3f* out_point, float* out_distance) {
    if (!out_point || !out_distance) {
        return false;
    }
    tc_vec3f point_m;
    tc_vec3f a_m;
    tc_vec3f b_m;
    if (!tc_vec3f_try_cwise_product(point, metric, &point_m) ||
        !tc_vec3f_try_cwise_product(a, metric, &a_m) || !tc_vec3f_try_cwise_product(b, metric, &b_m)) {
        return false;
    }
    tc_vec3f ab_m = tc_vec3f_sub(b_m, a_m);
    tc_vec3f ap_m = tc_vec3f_sub(point_m, a_m);
    if (!tc_vec3f_is_finite(ab_m) || !tc_vec3f_is_finite(ap_m)) {
        return false;
    }
    float denom = tc_vec3f_dot(ab_m, ab_m);
    float t = 0.0f;
    if (!isfinite(denom) || denom < 0.0f) {
        return false;
    }
    if (denom > 1e-12f) {
        const float numerator = tc_vec3f_dot(ap_m, ab_m);
        if (!isfinite(numerator)) {
            return false;
        }
        t = numerator / denom;
        if (!isfinite(t)) {
            return false;
        }
        if (t < 0.0f)
            t = 0.0f;
        if (t > 1.0f)
            t = 1.0f;
    }

    tc_vec3f ab = tc_vec3f_sub(b, a);
    tc_vec3f candidate = tc_vec3f_add(a, tc_vec3f_scale(ab, t));
    tc_vec3f candidate_m;
    if (!tc_vec3f_is_finite(ab) || !tc_vec3f_is_finite(candidate) ||
        !tc_vec3f_try_cwise_product(candidate, metric, &candidate_m)) {
        return false;
    }
    tc_vec3f delta_m = tc_vec3f_sub(candidate_m, point_m);
    const float distance_sq = tc_vec3f_dot(delta_m, delta_m);
    if (!tc_vec3f_is_finite(delta_m) || !isfinite(distance_sq) || distance_sq < 0.0f) {
        return false;
    }
    const float distance = sqrtf(distance_sq);
    if (!isfinite(distance)) {
        return false;
    }
    *out_point = candidate;
    *out_distance = distance;
    return true;
}

static bool tc_mesh_closest_point_on_triangle(
    tc_vec3f point, tc_vec3f a, tc_vec3f b, tc_vec3f c, tc_vec3f* out_point, float* out_distance) {
    if (!out_point || !out_distance || !tc_vec3f_is_finite(point) || !tc_vec3f_is_finite(a) ||
        !tc_vec3f_is_finite(b) || !tc_vec3f_is_finite(c)) {
        return false;
    }
    tc_vec3f candidate;
    tc_vec3f ab = tc_vec3f_sub(b, a);
    tc_vec3f ac = tc_vec3f_sub(c, a);
    tc_vec3f ap = tc_vec3f_sub(point, a);
    float d1 = tc_vec3f_dot(ab, ap);
    float d2 = tc_vec3f_dot(ac, ap);
    if (!tc_vec3f_is_finite(ab) || !tc_vec3f_is_finite(ac) || !tc_vec3f_is_finite(ap) || !isfinite(d1) ||
        !isfinite(d2)) {
        return false;
    }
    if (d1 <= 0.0f && d2 <= 0.0f) {
        candidate = a;
    } else {
        tc_vec3f bp = tc_vec3f_sub(point, b);
        float d3 = tc_vec3f_dot(ab, bp);
        float d4 = tc_vec3f_dot(ac, bp);
        if (!tc_vec3f_is_finite(bp) || !isfinite(d3) || !isfinite(d4)) {
            return false;
        }
        if (d3 >= 0.0f && d4 <= d3) {
            candidate = b;
        } else {
            float vc = d1 * d4 - d3 * d2;
            if (!isfinite(vc)) {
                return false;
            }
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
                float v = d1 / (d1 - d3);
                if (!isfinite(v)) {
                    return false;
                }
                candidate = tc_vec3f_add(a, tc_vec3f_scale(ab, v));
            } else {
                tc_vec3f cp = tc_vec3f_sub(point, c);
                float d5 = tc_vec3f_dot(ab, cp);
                float d6 = tc_vec3f_dot(ac, cp);
                if (!tc_vec3f_is_finite(cp) || !isfinite(d5) || !isfinite(d6)) {
                    return false;
                }
                if (d6 >= 0.0f && d5 <= d6) {
                    candidate = c;
                } else {
                    float vb = d5 * d2 - d1 * d6;
                    if (!isfinite(vb)) {
                        return false;
                    }
                    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
                        float w = d2 / (d2 - d6);
                        if (!isfinite(w)) {
                            return false;
                        }
                        candidate = tc_vec3f_add(a, tc_vec3f_scale(ac, w));
                    } else {
                        float va = d3 * d6 - d5 * d4;
                        if (!isfinite(va)) {
                            return false;
                        }
                        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
                            tc_vec3f bc = tc_vec3f_sub(c, b);
                            const float denominator = (d4 - d3) + (d5 - d6);
                            if (!tc_vec3f_is_finite(bc) || !isfinite(denominator) || denominator == 0.0f) {
                                return false;
                            }
                            float w = (d4 - d3) / denominator;
                            if (!isfinite(w)) {
                                return false;
                            }
                            candidate = tc_vec3f_add(b, tc_vec3f_scale(bc, w));
                        } else {
                            const float denominator = va + vb + vc;
                            if (!isfinite(denominator) || denominator == 0.0f) {
                                return false;
                            }
                            float denom = 1.0f / denominator;
                            float v = vb * denom;
                            float w = vc * denom;
                            if (!isfinite(denom) || !isfinite(v) || !isfinite(w)) {
                                return false;
                            }
                            tc_vec3f sum = tc_vec3f_add(a, tc_vec3f_scale(ab, v));
                            if (!tc_vec3f_is_finite(sum)) {
                                return false;
                            }
                            candidate = tc_vec3f_add(sum, tc_vec3f_scale(ac, w));
                        }
                    }
                }
            }
        }
    }

    tc_vec3f delta = tc_vec3f_sub(candidate, point);
    const float distance_sq = tc_vec3f_dot(delta, delta);
    if (!tc_vec3f_is_finite(candidate) || !tc_vec3f_is_finite(delta) || !isfinite(distance_sq) ||
        distance_sq < 0.0f) {
        return false;
    }
    const float distance = sqrtf(distance_sq);
    if (!isfinite(distance)) {
        return false;
    }
    *out_point = candidate;
    *out_distance = distance;
    return true;
}

static bool tc_mesh_triangle_indices(const tc_mesh* mesh, uint32_t tri, uint32_t out[3]) {
    if (!mesh || !out || !mesh->indices || mesh->draw_mode != TC_DRAW_TRIANGLES ||
        (size_t)tri > (SIZE_MAX - 2u) / 3u) {
        return false;
    }
    size_t first = (size_t)tri * 3;
    if (first + 2 >= mesh->index_count) {
        return false;
    }
    out[0] = mesh->indices[first];
    out[1] = mesh->indices[first + 1];
    out[2] = mesh->indices[first + 2];
    return out[0] < mesh->vertex_count && out[1] < mesh->vertex_count && out[2] < mesh->vertex_count;
}

static bool tc_mesh_triangle_normals(const tc_mesh* mesh,
                                     uint32_t tri,
                                     tc_vec3f metric,
                                     tc_vec3f* out_mesh_normal,
                                     tc_vec3f* out_metric_normal) {
    tc_vec3f a;
    tc_vec3f b;
    tc_vec3f c;
    tc_vec3f a_m;
    tc_vec3f b_m;
    tc_vec3f c_m;
    tc_vec3f mesh_normal;
    tc_vec3f metric_normal;
    // Surface traversal stores original vertices, but all accepted triangles
    // must also be representable after applying the measurement metric.
    if (!out_mesh_normal || !out_metric_normal || !tc_mesh_get_triangle3f(mesh, tri, &a, &b, &c) ||
        !tc_mesh_vec3f_try_mesh_normal(a, b, c, &mesh_normal) ||
        !tc_mesh_vec3f_try_metric_normal(mesh_normal, metric, &metric_normal) ||
        !tc_vec3f_try_cwise_product(a, metric, &a_m) || !tc_vec3f_try_cwise_product(b, metric, &b_m) ||
        !tc_vec3f_try_cwise_product(c, metric, &c_m)) {
        return false;
    }
    *out_mesh_normal = mesh_normal;
    *out_metric_normal = metric_normal;
    return true;
}

typedef struct tc_mesh_edge_adjacency {
    uint64_t hash;
    int64_t key[6];
    uint32_t a;
    uint32_t b;
    uint32_t tris[2];
    uint32_t count;
} tc_mesh_edge_adjacency;

typedef struct tc_mesh_edge_index {
    // Zero denotes an empty slot; occupied slots store dense edge index + 1.
    size_t* slots;
    size_t capacity;
} tc_mesh_edge_index;

static bool tc_mesh_edge_index_capacity(size_t edge_capacity, size_t* out_capacity) {
    if (edge_capacity > SIZE_MAX / 2u) {
        return false;
    }
    // Reserve at least twice the maximum edge count, keeping probes short.
    const size_t minimum = edge_capacity * 2u;
    size_t capacity = 1;
    while (capacity < minimum) {
        if (capacity > SIZE_MAX / 2u) {
            return false;
        }
        capacity *= 2u;
    }
    if (capacity > SIZE_MAX / sizeof(size_t)) {
        return false;
    }
    *out_capacity = capacity;
    return true;
}

static bool tc_mesh_quantize_coord(float value, int64_t* out_quantized) {
    if (!out_quantized || !isfinite(value)) {
        return false;
    }
    const double inv_epsilon = 100000.0;
    const double scaled = (double)value * inv_epsilon;
    const double safe_min = nextafter((double)LLONG_MIN, 0.0);
    const double safe_max = nextafter((double)LLONG_MAX, 0.0);
    if (!isfinite(scaled) || scaled < safe_min || scaled > safe_max) {
        return false;
    }
    const long long rounded = llround(scaled);
    if (rounded < INT64_MIN || rounded > INT64_MAX) {
        return false;
    }
    *out_quantized = (int64_t)rounded;
    return true;
}

static bool tc_mesh_endpoint_less(const int64_t a[3], const int64_t b[3]) {
    if (a[0] != b[0])
        return a[0] < b[0];
    if (a[1] != b[1])
        return a[1] < b[1];
    return a[2] < b[2];
}

static uint64_t tc_mesh_hash_edge_key(const int64_t key[6]) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < 6; ++i) {
        uint64_t value = (uint64_t)key[i];
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (uint8_t)((value >> (byte * 8)) & 0xFFu);
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

static bool
tc_mesh_make_geometric_edge_key(const tc_mesh* mesh, uint32_t a, uint32_t b, int64_t out_key[6], uint64_t* out_hash) {
    tc_vec3f pa;
    tc_vec3f pb;
    if (!tc_mesh_get_position3f(mesh, a, &pa) || !tc_mesh_get_position3f(mesh, b, &pb)) {
        return false;
    }

    int64_t qa[3];
    int64_t qb[3];
    if (!tc_vec3f_is_finite(pa) || !tc_vec3f_is_finite(pb) || !tc_mesh_quantize_coord(pa.x, &qa[0]) ||
        !tc_mesh_quantize_coord(pa.y, &qa[1]) || !tc_mesh_quantize_coord(pa.z, &qa[2]) ||
        !tc_mesh_quantize_coord(pb.x, &qb[0]) || !tc_mesh_quantize_coord(pb.y, &qb[1]) ||
        !tc_mesh_quantize_coord(pb.z, &qb[2])) {
        return false;
    }

    const int64_t* first = qa;
    const int64_t* second = qb;
    if (tc_mesh_endpoint_less(qb, qa)) {
        first = qb;
        second = qa;
    }
    out_key[0] = first[0];
    out_key[1] = first[1];
    out_key[2] = first[2];
    out_key[3] = second[0];
    out_key[4] = second[1];
    out_key[5] = second[2];
    *out_hash = tc_mesh_hash_edge_key(out_key);
    return true;
}

static size_t tc_mesh_find_edge_slot(const tc_mesh_edge_adjacency* edges,
                                    const tc_mesh_edge_index* index,
                                    const int64_t key[6],
                                    uint64_t hash) {
    const size_t mask = index->capacity - 1u;
    size_t slot = (size_t)hash & mask;
    for (size_t probe = 0; probe < index->capacity; ++probe) {
        const size_t entry = index->slots[slot];
        if (entry == 0 ||
            (edges[entry - 1u].hash == hash && memcmp(edges[entry - 1u].key, key, sizeof(int64_t) * 6) == 0)) {
            return slot;
        }
        slot = (slot + 1u) & mask;
    }
    return SIZE_MAX;
}

static const tc_mesh_edge_adjacency* tc_mesh_find_edge_record(const tc_mesh_edge_adjacency* edges,
                                                            const tc_mesh_edge_index* index,
                                                            const int64_t key[6],
                                                            uint64_t hash) {
    const size_t slot = tc_mesh_find_edge_slot(edges, index, key, hash);
    return slot != SIZE_MAX && index->slots[slot] != 0 ? &edges[index->slots[slot] - 1u] : NULL;
}

static bool tc_mesh_add_prepared_edge_record(tc_mesh_edge_adjacency* edges,
                                             size_t* edge_count,
                                             size_t edge_capacity,
                                             const tc_mesh_edge_index* index,
                                             const int64_t key[6],
                                             uint64_t hash,
                                             uint32_t a,
                                             uint32_t b,
                                             uint32_t tri) {
    if (!edges || !edge_count || !key) {
        return false;
    }
    const size_t slot = tc_mesh_find_edge_slot(edges, index, key, hash);
    if (slot == SIZE_MAX) {
        return false;
    }
    tc_mesh_edge_adjacency* edge;
    if (index->slots[slot] == 0) {
        if (*edge_count >= edge_capacity) {
            return false;
        }
        edge = &edges[*edge_count];
        (*edge_count)++;
        index->slots[slot] = *edge_count;
        edge->hash = hash;
        memcpy(edge->key, key, sizeof(edge->key));
        edge->a = a;
        edge->b = b;
        edge->tris[0] = tri;
        edge->tris[1] = 0;
        edge->count = 1;
        return true;
    }
    edge = &edges[index->slots[slot] - 1u];
    if (edge->count < 2) {
        edge->tris[edge->count] = tri;
    }
    edge->count++;
    return true;
}

static bool tc_mesh_check_boundary_edge(const tc_mesh_edge_adjacency* edge,
                                        const bool* accepted,
                                        size_t triangle_count,
                                        uint32_t tri,
                                        bool* is_boundary) {
    *is_boundary = true;
    if (!edge) {
        return true;
    }
    size_t count = edge->count < 2 ? edge->count : 2;
    for (size_t i = 0; i < count; ++i) {
        uint32_t neighbor = edge->tris[i];
        if (neighbor >= triangle_count) {
            return false;
        }
        if (neighbor != tri && accepted[neighbor]) {
            *is_boundary = false;
            return true;
        }
    }
    return true;
}

bool tc_mesh_get_position3f(const tc_mesh* mesh, uint32_t vertex_index, tc_vec3f* out_position) {
    if (!mesh || !out_position || !mesh->vertices || vertex_index >= mesh->vertex_count) {
        return false;
    }

    const tc_vertex_attrib* pos = tc_vertex_layout_find(&mesh->layout, "position");
    if (!pos || pos->type != TC_ATTRIB_FLOAT32 || pos->size < 3) {
        return false;
    }

    const uint8_t* base = (const uint8_t*)mesh->vertices;
    const float* p = (const float*)(base + ((size_t)vertex_index * mesh->layout.stride) + pos->offset);
    *out_position = tc_vec3f_new(p[0], p[1], p[2]);
    return true;
}

bool tc_mesh_get_triangle3f(
    const tc_mesh* mesh, uint32_t triangle_index, tc_vec3f* out_a, tc_vec3f* out_b, tc_vec3f* out_c) {
    if (!mesh || !out_a || !out_b || !out_c || !mesh->indices) {
        return false;
    }
    if (mesh->draw_mode != TC_DRAW_TRIANGLES) {
        return false;
    }

    if ((size_t)triangle_index > (SIZE_MAX - 2u) / 3u) {
        return false;
    }
    size_t first_index = (size_t)triangle_index * 3;
    if (first_index + 2 >= mesh->index_count) {
        return false;
    }

    uint32_t i0 = mesh->indices[first_index];
    uint32_t i1 = mesh->indices[first_index + 1];
    uint32_t i2 = mesh->indices[first_index + 2];

    return tc_mesh_get_position3f(mesh, i0, out_a) && tc_mesh_get_position3f(mesh, i1, out_b) &&
           tc_mesh_get_position3f(mesh, i2, out_c);
}

static bool tc_mesh_hit_is_finite(const tc_mesh_hit* hit) {
    return hit && isfinite(hit->t) && tc_vec3f_is_finite(hit->position) && tc_vec3f_is_finite(hit->normal) &&
           tc_vec3f_is_finite(hit->barycentric);
}

// Keep source order (including the last-hit tie break on shared edges).
// Contiguous blocks exploit index locality without sorting or copying triangles.
enum { RAY_BLOCK_TRIANGLES = 32 };

static const tc_aabbf* ray_blocks(const tc_mesh* mesh, size_t triangles) {
    tc_mesh_query_cache* cache = mesh->_cache;
    if (!cache || triangles <= RAY_BLOCK_TRIANGLES)
        return NULL;
    mesh_lock(&cache->mutex);
    const tc_aabbf* ready = cache->ray_blocks;
    mesh_unlock(&cache->mutex);
    if (ready)
        return ready;

    const size_t count = (triangles + RAY_BLOCK_TRIANGLES - 1) / RAY_BLOCK_TRIANGLES;
    tc_aabbf* blocks = malloc(count * sizeof(*blocks));
    if (!blocks) {
        tc_log_error("tc_mesh_raycast: cannot allocate block bounds for %zu triangles", triangles);
        return NULL;
    }
    // Build outside the lock. Other readers can still query submesh bounds.
    for (size_t block = 0; block < count; ++block) {
        const size_t first = block * RAY_BLOCK_TRIANGLES;
        const size_t end = first + RAY_BLOCK_TRIANGLES < triangles ? first + RAY_BLOCK_TRIANGLES : triangles;
        tc_aabbf bounds = tc_aabbf_new(TC_VEC3F(FLT_MAX, FLT_MAX, FLT_MAX),
                                       TC_VEC3F(-FLT_MAX, -FLT_MAX, -FLT_MAX));
        for (size_t i = first * 3; i < end * 3; ++i) {
            tc_vec3f point;
            if (tc_mesh_get_position3f(mesh, mesh->indices[i], &point) && tc_vec3f_is_finite(point))
                tc_aabbf_extend(&bounds, point);
        }
        const tc_vec3f extent = tc_vec3f_max(tc_vec3f_abs(bounds.min_point), tc_vec3f_abs(bounds.max_point));
        blocks[block] = tc_aabbf_expanded(bounds, 8.0f * FLT_EPSILON * tc_vec3f_max_component(extent));
    }
    mesh_lock(&cache->mutex);
    if (!cache->ray_blocks) {
        cache->ray_blocks = blocks;
        blocks = NULL;
    }
    ready = cache->ray_blocks;
    mesh_unlock(&cache->mutex);
    free(blocks);
    return ready;
}

bool tc_mesh_raycast(const tc_mesh* mesh, const tc_mesh_ray* ray, tc_mesh_hit* out_hit) {
    if (!mesh || !ray || !out_hit) {
        tc_log(TC_LOG_ERROR, "tc_mesh_raycast: mesh, ray, and out_hit are required");
        return false;
    }
    if (!tc_vec3f_is_finite(ray->origin)) {
        tc_log(TC_LOG_ERROR, "tc_mesh_raycast: ray origin must contain only finite values");
        return false;
    }

    tc_vec3f dir;
    if (!tc_vec3f_try_normalized(ray->direction, 1.0e-10f, &dir)) {
        tc_log(TC_LOG_ERROR, "tc_mesh_raycast: ray direction must be finite and non-degenerate");
        return false;
    }
    if (!isfinite(ray->t_min) || !isfinite(ray->t_max)) {
        tc_log(TC_LOG_ERROR,
               "tc_mesh_raycast: ray range must be finite (t_min=%.9g, t_max=%.9g)",
               (double)ray->t_min,
               (double)ray->t_max);
        return false;
    }
    if (ray->t_min > ray->t_max) {
        tc_log(TC_LOG_ERROR,
               "tc_mesh_raycast: ray range must satisfy t_min <= t_max (t_min=%.9g, t_max=%.9g)",
               (double)ray->t_min,
               (double)ray->t_max);
        return false;
    }
    if (!mesh->header.is_loaded) {
        tc_log(TC_LOG_ERROR, "tc_mesh_raycast: mesh must be loaded; use tc_mesh_raycast_handle for lazy loading");
        return false;
    }
    if (mesh->draw_mode != TC_DRAW_TRIANGLES) {
        return false;
    }
    if (!mesh->indices || !mesh->vertices) {
        return false;
    }

    const tc_vertex_attrib* pos = tc_vertex_layout_find(&mesh->layout, "position");
    if (!pos || pos->type != TC_ATTRIB_FLOAT32 || pos->size < 3) {
        return false;
    }

    const float t_min = ray->t_min;
    const float t_max = ray->t_max;
    float best_t = t_max;
    tc_mesh_hit best_hit;
    memset(&best_hit, 0, sizeof(best_hit));
    // This stays a dedicated float C-ABI/storage specialization rather than
    // calling the double-precision Ray3 helper per packed vertex. Besides the
    // hot-loop representation, this API owns t_min/t_max and returns position,
    // normal, barycentric coordinates, triangle index and source indices.
    bool found = false;

    const size_t triangle_count = mesh->index_count / 3;
    const float epsilon = 1e-7f;

    const tc_aabbf* blocks = ray_blocks(mesh, triangle_count);
    tc_aabbf segment = tc_aabbf_zero();
    if (blocks) {
        const tc_vec3f start = tc_vec3f_add(ray->origin, tc_vec3f_scale(dir, t_min));
        const tc_vec3f end = tc_vec3f_add(ray->origin, tc_vec3f_scale(dir, t_max));
        // Include roundoff at both ends of a signed, closed interval. An
        // overflowing endpoint cannot safely reject any block.
        if (tc_vec3f_is_finite(start) && tc_vec3f_is_finite(end)) {
            segment = tc_aabbf_new(tc_vec3f_min(start, end), tc_vec3f_max(start, end));
            const float scale =
                fmaxf(tc_vec3f_max_component(tc_vec3f_abs(ray->origin)), fmaxf(fabsf(t_min), fabsf(t_max)));
            segment = tc_aabbf_expanded(segment, 8.0f * FLT_EPSILON * fmaxf(1.0f, scale));
        } else {
            blocks = NULL;
        }
    }
    for (size_t tri = 0; tri < triangle_count; ++tri) {
        if (blocks && tri % RAY_BLOCK_TRIANGLES == 0 &&
            !tc_aabbf_intersects(segment, blocks[tri / RAY_BLOCK_TRIANGLES])) {
            tri += RAY_BLOCK_TRIANGLES - 1;
            continue;
        }
        const size_t base_index = tri * 3;
        const uint32_t i0 = mesh->indices[base_index];
        const uint32_t i1 = mesh->indices[base_index + 1];
        const uint32_t i2 = mesh->indices[base_index + 2];
        if (i0 >= mesh->vertex_count || i1 >= mesh->vertex_count || i2 >= mesh->vertex_count) {
            continue;
        }

        tc_vec3f v0;
        tc_vec3f v1;
        tc_vec3f v2;
        if (!tc_mesh_get_position3f(mesh, i0, &v0) || !tc_mesh_get_position3f(mesh, i1, &v1) ||
            !tc_mesh_get_position3f(mesh, i2, &v2)) {
            continue;
        }
        if (!tc_vec3f_is_finite(v0) || !tc_vec3f_is_finite(v1) || !tc_vec3f_is_finite(v2)) {
            continue;
        }

        tc_vec3f edge1 = tc_vec3f_sub(v1, v0);
        tc_vec3f edge2 = tc_vec3f_sub(v2, v0);
        tc_vec3f pvec = tc_vec3f_cross(dir, edge2);
        if (!tc_vec3f_is_finite(edge1) || !tc_vec3f_is_finite(edge2) || !tc_vec3f_is_finite(pvec)) {
            continue;
        }

        float det = tc_vec3f_dot(edge1, pvec);
        if (!isfinite(det) || fabsf(det) < epsilon) {
            continue;
        }

        float inv_det = 1.0f / det;
        tc_vec3f tvec = tc_vec3f_sub(ray->origin, v0);
        if (!isfinite(inv_det) || !tc_vec3f_is_finite(tvec)) {
            continue;
        }

        float u = tc_vec3f_dot(tvec, pvec) * inv_det;
        if (!isfinite(u) || u < 0.0f || u > 1.0f) {
            continue;
        }

        tc_vec3f qvec = tc_vec3f_cross(tvec, edge1);
        if (!tc_vec3f_is_finite(qvec)) {
            continue;
        }

        float v = tc_vec3f_dot(dir, qvec) * inv_det;
        if (!isfinite(v) || v < 0.0f || u + v > 1.0f) {
            continue;
        }

        float t = tc_vec3f_dot(edge2, qvec) * inv_det;
        if (!isfinite(t) || t < t_min || t > best_t) {
            continue;
        }

        tc_vec3f normal = tc_vec3f_cross(edge1, edge2);
        if (!tc_mesh_vec3f_normalize(&normal)) {
            continue;
        }

        tc_mesh_hit candidate;
        memset(&candidate, 0, sizeof(candidate));
        candidate.t = t;
        candidate.position = tc_vec3f_add(ray->origin, tc_vec3f_scale(dir, t));
        candidate.normal = normal;
        candidate.barycentric = tc_vec3f_new(1.0f - u - v, u, v);
        candidate.triangle_index = (uint32_t)tri;
        candidate.indices[0] = i0;
        candidate.indices[1] = i1;
        candidate.indices[2] = i2;
        if (!tc_mesh_hit_is_finite(&candidate)) {
            continue;
        }

        best_t = t;
        best_hit = candidate;
        found = true;
    }

    if (!found || !tc_mesh_hit_is_finite(&best_hit)) {
        return false;
    }

    *out_hit = best_hit;
    return true;
}

static bool tc_mesh_surface_edge_validate_vec3(
    const char* api_name, const char* field_name, tc_vec3f value, bool require_direction) {
    if (!tc_vec3f_is_finite(value)) {
        tc_log(TC_LOG_ERROR, "%s: %s must contain only finite values", api_name, field_name);
        return false;
    }
    if (require_direction) {
        tc_vec3f normalized;
        if (!tc_vec3f_try_normalized(value, 1.0e-10f, &normalized)) {
            tc_log(TC_LOG_ERROR, "%s: %s must be non-degenerate", api_name, field_name);
            return false;
        }
    }
    return true;
}

static bool tc_mesh_surface_edge_validate_query(const char* api_name,
                                                const tc_mesh* mesh,
                                                const tc_mesh_surface_edge_query* query,
                                                tc_mesh_surface_edge_hit* out_hit) {
    if (!mesh || !query || !out_hit) {
        tc_log(TC_LOG_ERROR, "%s: mesh, query, and out_hit are required", api_name);
        return false;
    }
    if (!tc_mesh_surface_edge_validate_vec3(api_name, "point", query->point, false) ||
        !tc_mesh_surface_edge_validate_vec3(api_name, "normal", query->normal, true) ||
        !tc_mesh_surface_edge_validate_vec3(api_name, "up", query->up, true) ||
        !tc_mesh_surface_edge_validate_vec3(api_name, "metric", query->metric, false)) {
        return false;
    }
    if (query->use_direction_filter) {
        if (!tc_mesh_surface_edge_validate_vec3(api_name, "edge_direction", query->edge_direction, true)) {
            return false;
        }
        if (!isfinite(query->max_angle_degrees)) {
            tc_log(TC_LOG_ERROR, "%s: max_angle_degrees must be finite", api_name);
            return false;
        }
    }
    return true;
}

static bool tc_mesh_surface_edge_validate_nearest(const char* api_name,
                                                  const tc_mesh* mesh,
                                                  tc_vec3f point,
                                                  tc_vec3f up,
                                                  tc_vec3f metric,
                                                  tc_mesh_surface_edge_hit* out_hit) {
    if (!mesh || !out_hit) {
        tc_log(TC_LOG_ERROR, "%s: mesh and out_hit are required", api_name);
        return false;
    }
    return tc_mesh_surface_edge_validate_vec3(api_name, "point", point, false) &&
           tc_mesh_surface_edge_validate_vec3(api_name, "up", up, true) &&
           tc_mesh_surface_edge_validate_vec3(api_name, "metric", metric, false);
}

static bool tc_mesh_surface_edge_hit_is_finite(const tc_mesh_surface_edge_hit* hit) {
    return hit && tc_vec3f_is_finite(hit->point) && isfinite(hit->distance);
}

static bool tc_mesh_find_surface_edge_filtered(const char* api_name,
                                               const tc_mesh* mesh,
                                               const tc_mesh_surface_edge_query* query,
                                               tc_mesh_surface_edge_hit* out_hit) {
    if (!mesh || !query || !out_hit) {
        return false;
    }
    if (!mesh->header.is_loaded) {
        tc_log(TC_LOG_ERROR, "%s: mesh must be loaded; use a handle query for lazy loading", api_name);
        return false;
    }
    if (mesh->draw_mode != TC_DRAW_TRIANGLES) {
        return false;
    }
    if (!mesh->indices || !mesh->vertices) {
        return false;
    }

    size_t triangle_count = mesh->index_count / 3;
    if (query->start_triangle >= triangle_count) {
        tc_log(TC_LOG_ERROR,
               "%s: start_triangle is outside the mesh (start_triangle=%u, triangle_count=%zu)",
               api_name,
               query->start_triangle,
               triangle_count);
        return false;
    }

    tc_vec3f query_metric = tc_mesh_make_metric(query->metric);
    tc_vec3f point_m;
    tc_vec3f local_up_m;
    tc_vec3f n0_m;
    if (!tc_vec3f_try_cwise_product(query->point, query_metric, &point_m)) {
        tc_log(TC_LOG_ERROR, "%s: metric-space point overflows or underflows float representation", api_name);
        return false;
    }
    if (!tc_mesh_vec3f_try_metric_direction(query->up, query_metric, &local_up_m) ||
        !tc_mesh_vec3f_try_metric_normal(query->normal, query_metric, &n0_m)) {
        tc_log(TC_LOG_ERROR, "%s: metric collapses normal or up to a degenerate direction", api_name);
        return false;
    }
    tc_vec3f desired_edge_direction = tc_vec3f_zero();
    float min_edge_direction_dot = -1.0f;
    if (query->use_direction_filter) {
        if (!tc_mesh_vec3f_try_metric_direction(
                query->edge_direction, query_metric, &desired_edge_direction)) {
            tc_log(TC_LOG_ERROR, "%s: metric collapses edge_direction to a degenerate direction", api_name);
            return false;
        }
        float max_angle_degrees = query->max_angle_degrees;
        if (max_angle_degrees < 0.0f) {
            max_angle_degrees = 0.0f;
        }
        if (max_angle_degrees > 90.0f) {
            max_angle_degrees = 90.0f;
        }
        min_edge_direction_dot = cosf(max_angle_degrees * 0.01745329251994329577f);
        if (!isfinite(min_edge_direction_dot)) {
            return false;
        }
    }

    if (triangle_count > UINT32_MAX || triangle_count > SIZE_MAX / 3u) {
        tc_log(TC_LOG_ERROR, "%s: mesh topology is too large for surface-edge traversal", api_name);
        return false;
    }
    const size_t edge_capacity = triangle_count * 3u;
    size_t slot_capacity = 0;
    if (edge_capacity > SIZE_MAX / sizeof(tc_mesh_edge_adjacency) ||
        triangle_count > SIZE_MAX / sizeof(tc_vec3f) || triangle_count > SIZE_MAX / sizeof(bool) ||
        triangle_count > SIZE_MAX / sizeof(uint32_t) ||
        !tc_mesh_edge_index_capacity(edge_capacity, &slot_capacity)) {
        tc_log(TC_LOG_ERROR, "%s: mesh topology allocation size overflows size_t", api_name);
        return false;
    }

    tc_mesh_edge_adjacency* edges = (tc_mesh_edge_adjacency*)calloc(edge_capacity, sizeof(tc_mesh_edge_adjacency));
    const tc_mesh_edge_index edge_index = {
        .slots = (size_t*)calloc(slot_capacity, sizeof(size_t)),
        .capacity = slot_capacity,
    };
    tc_vec3f* normals = (tc_vec3f*)calloc(triangle_count, sizeof(tc_vec3f));
    bool* has_normal = (bool*)calloc(triangle_count, sizeof(bool));
    bool* accepted = (bool*)calloc(triangle_count, sizeof(bool));
    uint32_t* queue = (uint32_t*)calloc(triangle_count, sizeof(uint32_t));
    bool success = false;
    if (!edges || !edge_index.slots || !normals || !has_normal || !accepted || !queue) {
        tc_log(TC_LOG_ERROR, "%s: failed to allocate surface-edge traversal state", api_name);
        goto cleanup;
    }

    size_t edge_count = 0;
    for (uint32_t tri = 0; tri < (uint32_t)triangle_count; ++tri) {
        uint32_t idx[3];
        if (!tc_mesh_triangle_indices(mesh, tri, idx)) {
            continue;
        }
        int64_t checked_keys[3][6];
        uint64_t checked_hashes[3];
        tc_vec3f mesh_normal;
        tc_vec3f* metric_normal = &normals[tri];
        if (!tc_mesh_make_geometric_edge_key(mesh, idx[0], idx[1], checked_keys[0], &checked_hashes[0]) ||
            !tc_mesh_make_geometric_edge_key(mesh, idx[1], idx[2], checked_keys[1], &checked_hashes[1]) ||
            !tc_mesh_make_geometric_edge_key(mesh, idx[2], idx[0], checked_keys[2], &checked_hashes[2]) ||
            !tc_mesh_triangle_normals(mesh, tri, query_metric, &mesh_normal, metric_normal) ||
            edge_count > edge_capacity || edge_capacity - edge_count < 3u) {
            continue;
        }
        if (!tc_mesh_add_prepared_edge_record(edges,
                                              &edge_count,
                                              edge_capacity,
                                              &edge_index,
                                              checked_keys[0],
                                              checked_hashes[0],
                                              idx[0],
                                              idx[1],
                                              tri) ||
            !tc_mesh_add_prepared_edge_record(edges,
                                              &edge_count,
                                              edge_capacity,
                                              &edge_index,
                                              checked_keys[1],
                                              checked_hashes[1],
                                              idx[1],
                                              idx[2],
                                              tri) ||
            !tc_mesh_add_prepared_edge_record(edges,
                                              &edge_count,
                                              edge_capacity,
                                              &edge_index,
                                              checked_keys[2],
                                              checked_hashes[2],
                                              idx[2],
                                              idx[0],
                                              tri)) {
            tc_log(TC_LOG_ERROR, "%s: failed to index surface-edge topology", api_name);
            goto cleanup;
        }
        has_normal[tri] = true;
    }

    if (!has_normal[query->start_triangle]) {
        goto cleanup;
    }

    const float normal_cos_threshold = 0.9063077870366499f;
    const float plane_distance_threshold = 0.05f;
    size_t queue_begin = 0;
    size_t queue_end = 0;
    accepted[query->start_triangle] = true;
    queue[queue_end++] = query->start_triangle;

    while (queue_begin < queue_end) {
        uint32_t tri = queue[queue_begin++];
        uint32_t idx[3];
        if (!tc_mesh_triangle_indices(mesh, tri, idx)) {
            continue;
        }

        for (int e = 0; e < 3; ++e) {
            uint32_t a = idx[e];
            uint32_t b = idx[(e + 1) % 3];
            int64_t edge_key[6];
            uint64_t edge_hash = 0;
            if (!tc_mesh_make_geometric_edge_key(mesh, a, b, edge_key, &edge_hash)) {
                continue;
            }
            const tc_mesh_edge_adjacency* edge = tc_mesh_find_edge_record(edges, &edge_index, edge_key, edge_hash);
            if (!edge) {
                continue;
            }
            size_t count = edge->count < 2 ? edge->count : 2;
            for (size_t i = 0; i < count; ++i) {
                uint32_t next = edge->tris[i];
                if (next >= triangle_count) {
                    tc_log(TC_LOG_ERROR, "%s: adjacent triangle %u is outside the mesh (%zu triangles)",
                           api_name, next, triangle_count);
                    goto cleanup;
                }
                if (next == tri || accepted[next] || !has_normal[next]) {
                    continue;
                }
                tc_vec3f next_normal = normals[next];
                const float normal_dot = tc_vec3f_dot(next_normal, n0_m);
                if (!isfinite(normal_dot) || normal_dot < normal_cos_threshold) {
                    continue;
                }

                uint32_t next_idx[3];
                tc_vec3f v0;
                tc_vec3f v0_m;
                if (!tc_mesh_triangle_indices(mesh, next, next_idx) ||
                    !tc_mesh_get_position3f(mesh, next_idx[0], &v0) || !tc_vec3f_is_finite(v0) ||
                    !tc_vec3f_try_cwise_product(v0, query_metric, &v0_m)) {
                    continue;
                }
                tc_vec3f to_v0 = tc_vec3f_sub(v0_m, point_m);
                const float plane_distance = tc_vec3f_dot(to_v0, n0_m);
                if (!tc_vec3f_is_finite(to_v0) || !isfinite(plane_distance) ||
                    fabsf(plane_distance) > plane_distance_threshold) {
                    continue;
                }

                accepted[next] = true;
                queue[queue_end++] = next;
            }
        }
    }

    bool found = false;
    float best_distance = FLT_MAX;
    tc_vec3f best_point = tc_vec3f_zero();
    uint32_t best_a = 0;
    uint32_t best_b = 0;
    int32_t best_side = 0;

    const float up_dot = tc_vec3f_dot(n0_m, local_up_m);
    tc_vec3f up_part = tc_vec3f_scale(local_up_m, up_dot);
    tc_vec3f horizontal_normal = tc_vec3f_sub(n0_m, up_part);
    const float horizontal_length_sq = tc_vec3f_length_sq(horizontal_normal);
    bool has_tangent = isfinite(up_dot) && tc_vec3f_is_finite(up_part) && tc_vec3f_is_finite(horizontal_normal) &&
                       isfinite(horizontal_length_sq) && horizontal_length_sq > 1e-12f;
    tc_vec3f tangent = tc_vec3f_zero();
    if (has_tangent) {
        tc_mesh_vec3f_normalize(&horizontal_normal);
        tangent = tc_vec3f_cross(local_up_m, horizontal_normal);
        has_tangent = tc_mesh_vec3f_normalize(&tangent);
    }

    for (uint32_t tri = 0; tri < (uint32_t)triangle_count; ++tri) {
        if (!accepted[tri]) {
            continue;
        }
        uint32_t idx[3];
        if (!tc_mesh_triangle_indices(mesh, tri, idx)) {
            continue;
        }
        for (int e = 0; e < 3; ++e) {
            uint32_t ia = idx[e];
            uint32_t ib = idx[(e + 1) % 3];
            int64_t edge_key[6];
            uint64_t edge_hash = 0;
            if (!tc_mesh_make_geometric_edge_key(mesh, ia, ib, edge_key, &edge_hash)) {
                continue;
            }
            const tc_mesh_edge_adjacency* edge = tc_mesh_find_edge_record(edges, &edge_index, edge_key, edge_hash);
            bool is_boundary;
            if (!tc_mesh_check_boundary_edge(edge, accepted, triangle_count, tri, &is_boundary)) {
                tc_log(TC_LOG_ERROR, "%s: invalid triangle adjacency at edge (%u, %u)", api_name, ia, ib);
                goto cleanup;
            }
            if (!is_boundary) {
                continue;
            }

            tc_vec3f a;
            tc_vec3f b;
            if (!tc_mesh_get_position3f(mesh, ia, &a) || !tc_mesh_get_position3f(mesh, ib, &b) ||
                !tc_vec3f_is_finite(a) || !tc_vec3f_is_finite(b)) {
                continue;
            }
            if (query->use_direction_filter) {
                tc_vec3f edge_dir;
                if (!tc_mesh_vec3f_try_metric_edge_direction(a, b, query_metric, &edge_dir)) {
                    continue;
                }
                const float direction_dot = fabsf(tc_vec3f_dot(edge_dir, desired_edge_direction));
                if (!isfinite(direction_dot) || direction_dot < min_edge_direction_dot) {
                    continue;
                }
            }

            tc_vec3f candidate;
            float distance = FLT_MAX;
            if (!tc_mesh_closest_point_on_segment_metric(
                    query->point, a, b, query_metric, &candidate, &distance) ||
                !tc_vec3f_is_finite(candidate) || !isfinite(distance)) {
                continue;
            }
            if (distance < best_distance) {
                int32_t candidate_side = 0;
                if (has_tangent) {
                    tc_vec3f candidate_m;
                    if (!tc_vec3f_try_cwise_product(candidate, query_metric, &candidate_m)) {
                        continue;
                    }
                    tc_vec3f delta = tc_vec3f_sub(candidate_m, point_m);
                    float s = tc_vec3f_dot(delta, tangent);
                    if (!tc_vec3f_is_finite(delta) || !isfinite(s)) {
                        continue;
                    } else if (s > 1e-5f) {
                        candidate_side = 1;
                    } else if (s < -1e-5f) {
                        candidate_side = -1;
                    }
                }
                best_distance = distance;
                best_point = candidate;
                best_a = ia;
                best_b = ib;
                best_side = candidate_side;
                found = true;
            }
        }
    }

    if (found) {
        const tc_mesh_surface_edge_hit best_hit = {
            .point = best_point,
            .indices = {best_a, best_b},
            .distance = best_distance,
            .side = best_side,
        };
        if (tc_mesh_surface_edge_hit_is_finite(&best_hit)) {
            *out_hit = best_hit;
            success = true;
        }
    }

cleanup:
    free(edges);
    free(edge_index.slots);
    free(normals);
    free(has_normal);
    free(accepted);
    free(queue);
    return success;
}

static bool tc_mesh_find_surface_edge_checked(const char* api_name,
                                              const tc_mesh* mesh,
                                              const tc_mesh_surface_edge_query* query,
                                              tc_mesh_surface_edge_hit* out_hit) {
    if (!tc_mesh_surface_edge_validate_query(api_name, mesh, query, out_hit)) {
        return false;
    }
    return tc_mesh_find_surface_edge_filtered(api_name, mesh, query, out_hit);
}

bool tc_mesh_find_surface_edge(const tc_mesh* mesh,
                               uint32_t start_triangle,
                               tc_vec3f point,
                               tc_vec3f normal,
                               tc_vec3f up,
                               tc_mesh_surface_edge_hit* out_hit) {
    tc_mesh_surface_edge_query query = {0};
    query.start_triangle = start_triangle;
    query.point = point;
    query.normal = normal;
    query.up = up;
    query.metric = tc_vec3f_one();
    return tc_mesh_find_surface_edge_checked("tc_mesh_find_surface_edge", mesh, &query, out_hit);
}

bool tc_mesh_find_surface_edge_metric(const tc_mesh* mesh,
                                      uint32_t start_triangle,
                                      tc_vec3f point,
                                      tc_vec3f normal,
                                      tc_vec3f up,
                                      tc_vec3f metric,
                                      tc_mesh_surface_edge_hit* out_hit) {
    tc_mesh_surface_edge_query query = {0};
    query.start_triangle = start_triangle;
    query.point = point;
    query.normal = normal;
    query.up = up;
    query.metric = metric;
    return tc_mesh_find_surface_edge_checked("tc_mesh_find_surface_edge_metric", mesh, &query, out_hit);
}

bool tc_mesh_find_surface_edge_query(const tc_mesh* mesh,
                                     const tc_mesh_surface_edge_query* query,
                                     tc_mesh_surface_edge_hit* out_hit) {
    return tc_mesh_find_surface_edge_checked("tc_mesh_find_surface_edge_query", mesh, query, out_hit);
}

bool tc_mesh_find_surface_edge_aligned(const tc_mesh* mesh,
                                       const tc_mesh_surface_edge_query* query,
                                       tc_mesh_surface_edge_hit* out_hit) {
    if (!query) {
        tc_log(TC_LOG_ERROR, "tc_mesh_find_surface_edge_aligned: query is required");
        return false;
    }
    tc_mesh_surface_edge_query aligned_query = *query;
    aligned_query.use_direction_filter = true;
    return tc_mesh_find_surface_edge_checked("tc_mesh_find_surface_edge_aligned", mesh, &aligned_query, out_hit);
}

static bool tc_mesh_find_nearest_surface_edge_checked(const char* api_name,
                                                      const tc_mesh* mesh,
                                                      tc_vec3f point,
                                                      tc_vec3f up,
                                                      tc_vec3f metric,
                                                      tc_mesh_surface_edge_hit* out_hit) {
    if (!tc_mesh_surface_edge_validate_nearest(api_name, mesh, point, up, metric, out_hit)) {
        return false;
    }
    if (!mesh->header.is_loaded) {
        tc_log(TC_LOG_ERROR, "%s: mesh must be loaded; use a handle query for lazy loading", api_name);
        return false;
    }
    if (mesh->draw_mode != TC_DRAW_TRIANGLES) {
        return false;
    }
    if (!mesh->indices || !mesh->vertices) {
        return false;
    }

    size_t triangle_count = mesh->index_count / 3;
    if (triangle_count > UINT32_MAX) {
        tc_log(TC_LOG_ERROR, "%s: mesh topology is too large for surface-edge traversal", api_name);
        return false;
    }
    tc_vec3f query_metric = tc_mesh_make_metric(metric);
    tc_vec3f point_m;
    if (!tc_vec3f_try_cwise_product(point, query_metric, &point_m)) {
        tc_log(TC_LOG_ERROR, "%s: metric-space point overflows or underflows float representation", api_name);
        return false;
    }

    bool found = false;
    uint32_t best_triangle = 0;
    float best_distance = FLT_MAX;
    tc_vec3f best_mesh_normal = tc_vec3f_zero();

    for (uint32_t tri = 0; tri < (uint32_t)triangle_count; ++tri) {
        tc_vec3f a;
        tc_vec3f b;
        tc_vec3f c;
        uint32_t idx[3];
        int64_t checked_key[6];
        uint64_t checked_hash = 0;
        if (!tc_mesh_triangle_indices(mesh, tri, idx) || !tc_mesh_get_triangle3f(mesh, tri, &a, &b, &c) ||
            !tc_vec3f_is_finite(a) || !tc_vec3f_is_finite(b) || !tc_vec3f_is_finite(c) ||
            !tc_mesh_make_geometric_edge_key(mesh, idx[0], idx[1], checked_key, &checked_hash) ||
            !tc_mesh_make_geometric_edge_key(mesh, idx[1], idx[2], checked_key, &checked_hash) ||
            !tc_mesh_make_geometric_edge_key(mesh, idx[2], idx[0], checked_key, &checked_hash)) {
            continue;
        }

        tc_vec3f a_m;
        tc_vec3f b_m;
        tc_vec3f c_m;
        if (!tc_vec3f_try_cwise_product(a, query_metric, &a_m) ||
            !tc_vec3f_try_cwise_product(b, query_metric, &b_m) ||
            !tc_vec3f_try_cwise_product(c, query_metric, &c_m)) {
            continue;
        }
        tc_vec3f closest;
        float distance = FLT_MAX;
        if (!tc_mesh_closest_point_on_triangle(point_m, a_m, b_m, c_m, &closest, &distance) ||
            !tc_vec3f_is_finite(closest) || !isfinite(distance) || distance >= best_distance) {
            continue;
        }

        tc_vec3f mesh_normal;
        tc_vec3f metric_normal;
        if (!tc_mesh_triangle_normals(mesh, tri, query_metric, &mesh_normal, &metric_normal)) {
            continue;
        }

        best_distance = distance;
        best_triangle = tri;
        best_mesh_normal = mesh_normal;
        found = true;
    }

    if (!found) {
        return false;
    }

    tc_mesh_surface_edge_query query = {0};
    query.start_triangle = best_triangle;
    query.point = point;
    query.normal = best_mesh_normal;
    query.up = up;
    query.metric = query_metric;
    return tc_mesh_find_surface_edge_filtered(api_name, mesh, &query, out_hit);
}

bool tc_mesh_find_nearest_surface_edge(const tc_mesh* mesh,
                                       tc_vec3f point,
                                       tc_vec3f up,
                                       tc_mesh_surface_edge_hit* out_hit) {
    return tc_mesh_find_nearest_surface_edge_checked(
        "tc_mesh_find_nearest_surface_edge", mesh, point, up, tc_vec3f_one(), out_hit);
}

bool tc_mesh_find_nearest_surface_edge_metric(
    const tc_mesh* mesh, tc_vec3f point, tc_vec3f up, tc_vec3f metric, tc_mesh_surface_edge_hit* out_hit) {
    return tc_mesh_find_nearest_surface_edge_checked(
        "tc_mesh_find_nearest_surface_edge_metric", mesh, point, up, metric, out_hit);
}
