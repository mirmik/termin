// tc_scene_render_state.c - Render scene state extension implementation
#include "core/tc_scene_render_state.h"
#include "core/tc_scene.h"
#include "core/tc_scene_extension.h"
#include "tc_scene_lightmaps.h"
#include "tc_value.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_mesh.h>
#include <tgfx/resources/tc_mesh_registry.h>

static void release_skybox_material(tc_scene_skybox* skybox) {
    if (!skybox || tc_material_handle_is_invalid(skybox->material))
        return;
    tc_material* material = tc_material_get(skybox->material);
    if (material) {
        tc_material_release(material);
    }
    skybox->material = tc_material_handle_invalid();
}

void tc_scene_lighting_init(tc_scene_lighting* lighting) {
    if (!lighting)
        return;
    lighting->ambient_color.r = 1.0f;
    lighting->ambient_color.g = 1.0f;
    lighting->ambient_color.b = 1.0f;
    lighting->ambient_color.a = 1.0f;
    lighting->ambient_intensity = 0.1f;
    lighting->shadow_method = TC_SHADOW_METHOD_PCF;
    lighting->shadow_softness = 1.0f;
    lighting->shadow_bias = 0.0f;
}

static bool value_to_float(const tc_value* v, float* out) {
    if (!v || !out)
        return false;
    switch (v->type) {
    case TC_VALUE_INT:
        *out = (float)v->data.i;
        return true;
    case TC_VALUE_FLOAT:
        *out = v->data.f;
        return true;
    case TC_VALUE_DOUBLE:
        *out = (float)v->data.d;
        return true;
    default:
        return false;
    }
}

static bool skybox_exponent_valid(float exponent) {
    return isfinite(exponent) && exponent > 0.0f;
}

static tc_value make_color3(float r, float g, float b) {
    tc_value list = tc_value_list_new();
    tc_value_list_push(&list, tc_value_double((double)r));
    tc_value_list_push(&list, tc_value_double((double)g));
    tc_value_list_push(&list, tc_value_double((double)b));
    return list;
}

static tc_value make_color4(float r, float g, float b, float a) {
    tc_value list = tc_value_list_new();
    tc_value_list_push(&list, tc_value_double((double)r));
    tc_value_list_push(&list, tc_value_double((double)g));
    tc_value_list_push(&list, tc_value_double((double)b));
    tc_value_list_push(&list, tc_value_double((double)a));
    return list;
}

static bool read_color3(const tc_value* v, float out_color[3]) {
    if (!v || v->type != TC_VALUE_LIST)
        return false;
    if (tc_value_list_size(v) < 3)
        return false;

    tc_value* c0 = tc_value_list_get((tc_value*)v, 0);
    tc_value* c1 = tc_value_list_get((tc_value*)v, 1);
    tc_value* c2 = tc_value_list_get((tc_value*)v, 2);
    if (!c0 || !c1 || !c2)
        return false;
    if (!value_to_float(c0, &out_color[0]))
        return false;
    if (!value_to_float(c1, &out_color[1]))
        return false;
    if (!value_to_float(c2, &out_color[2]))
        return false;
    return true;
}

static bool read_color4(const tc_value* v, float out_color[4]) {
    if (!v || v->type != TC_VALUE_LIST)
        return false;
    if (tc_value_list_size(v) < 4)
        return false;

    tc_value* c0 = tc_value_list_get((tc_value*)v, 0);
    tc_value* c1 = tc_value_list_get((tc_value*)v, 1);
    tc_value* c2 = tc_value_list_get((tc_value*)v, 2);
    tc_value* c3 = tc_value_list_get((tc_value*)v, 3);
    if (!c0 || !c1 || !c2 || !c3)
        return false;
    if (!value_to_float(c0, &out_color[0]))
        return false;
    if (!value_to_float(c1, &out_color[1]))
        return false;
    if (!value_to_float(c2, &out_color[2]))
        return false;
    if (!value_to_float(c3, &out_color[3]))
        return false;
    return true;
}

static void* render_state_create(tc_scene_handle scene, void* type_userdata) {
    (void)scene;
    (void)type_userdata;

    tc_scene_render_state* state = (tc_scene_render_state*)calloc(1, sizeof(tc_scene_render_state));
    if (!state)
        return NULL;

    tc_scene_lighting_init(&state->lighting);
    tc_scene_skybox_init(&state->skybox);
    state->background_color.r = 0.0f;
    state->background_color.g = 0.0f;
    state->background_color.b = 0.0f;
    state->background_color.a = 0.0f;
    return state;
}

static void release_sky_visibility(tc_sky_visibility* field) {
    free((void*)field->values);
    free((void*)field->indirect);
    free((void*)field->sh);
    free((void*)field->lightmap);
}

static void render_state_destroy(void* ext, void* type_userdata) {
    (void)type_userdata;
    if (!ext)
        return;

    tc_scene_render_state* state = (tc_scene_render_state*)ext;
    tc_scene_skybox_free(&state->skybox);
    release_sky_visibility(&state->sky_visibility);
    tc_scene_lightmaps_destroy(state->lightmaps);
    free(state);
}

static bool render_state_serialize(void* ext, tc_value* out_data, void* type_userdata) {
    (void)type_userdata;
    if (!ext || !out_data)
        return false;
    if (out_data->type != TC_VALUE_DICT)
        return false;

    tc_scene_render_state* state = (tc_scene_render_state*)ext;

    tc_value_dict_set(out_data,
                      "background_color",
                      make_color4(state->background_color.r,
                                  state->background_color.g,
                                  state->background_color.b,
                                  state->background_color.a));

    tc_value lighting = tc_value_dict_new();
    tc_value_dict_set(&lighting,
                      "ambient_color",
                      make_color3(state->lighting.ambient_color.r,
                                  state->lighting.ambient_color.g,
                                  state->lighting.ambient_color.b));
    tc_value_dict_set(&lighting, "ambient_intensity", tc_value_double((double)state->lighting.ambient_intensity));
    tc_value shadow = tc_value_dict_new();
    tc_value_dict_set(&shadow, "method", tc_value_int((int64_t)state->lighting.shadow_method));
    tc_value_dict_set(&shadow, "softness", tc_value_double((double)state->lighting.shadow_softness));
    tc_value_dict_set(&shadow, "bias", tc_value_double((double)state->lighting.shadow_bias));
    tc_value_dict_set(&lighting, "shadow_settings", shadow);
    tc_value_dict_set(out_data, "lighting", lighting);

    tc_value skybox = tc_value_dict_new();
    tc_value_dict_set(&skybox, "type", tc_value_int((int64_t)state->skybox.type));
    tc_value_dict_set(
        &skybox, "color", make_color3(state->skybox.color.r, state->skybox.color.g, state->skybox.color.b));
    tc_value_dict_set(&skybox,
                      "top_color",
                      make_color3(state->skybox.top_color.r, state->skybox.top_color.g, state->skybox.top_color.b));
    tc_value_dict_set(&skybox,
                      "horizon_color",
                      make_color3(state->skybox.horizon_color.r,
                                  state->skybox.horizon_color.g,
                                  state->skybox.horizon_color.b));
    tc_value_dict_set(
        &skybox,
        "bottom_color",
        make_color3(state->skybox.bottom_color.r, state->skybox.bottom_color.g, state->skybox.bottom_color.b));
    tc_value_dict_set(&skybox, "top_exponent", tc_value_double((double)state->skybox.top_exponent));
    tc_value_dict_set(&skybox, "bottom_exponent", tc_value_double((double)state->skybox.bottom_exponent));
    tc_value_dict_set(out_data, "skybox", skybox);

    return true;
}

static bool render_state_deserialize(void* ext, const tc_value* in_data, void* type_userdata) {
    (void)type_userdata;
    if (!ext || !in_data)
        return false;
    if (in_data->type != TC_VALUE_DICT)
        return false;

    tc_scene_render_state* state = (tc_scene_render_state*)ext;

    tc_value* bg = tc_value_dict_get((tc_value*)in_data, "background_color");
    if (bg) {
        float values[4];
        if (read_color4(bg, values)) {
            state->background_color = (tc_srgb_color){values[0], values[1], values[2], values[3]};
        }
    }

    tc_value* lighting = tc_value_dict_get((tc_value*)in_data, "lighting");
    if (lighting && lighting->type == TC_VALUE_DICT) {
        tc_value* ambient_color = tc_value_dict_get(lighting, "ambient_color");
        if (ambient_color) {
            float values[3];
            if (read_color3(ambient_color, values)) {
                state->lighting.ambient_color.r = values[0];
                state->lighting.ambient_color.g = values[1];
                state->lighting.ambient_color.b = values[2];
                state->lighting.ambient_color.a = 1.0f;
            }
        }

        tc_value* ambient_intensity = tc_value_dict_get(lighting, "ambient_intensity");
        if (ambient_intensity) {
            value_to_float(ambient_intensity, &state->lighting.ambient_intensity);
        }

        tc_value* shadow = tc_value_dict_get(lighting, "shadow_settings");
        if (shadow && shadow->type == TC_VALUE_DICT) {
            tc_value* method = tc_value_dict_get(shadow, "method");
            tc_value* softness = tc_value_dict_get(shadow, "softness");
            tc_value* bias = tc_value_dict_get(shadow, "bias");
            if (method && method->type == TC_VALUE_INT) {
                state->lighting.shadow_method = (int)method->data.i;
            }
            if (softness)
                value_to_float(softness, &state->lighting.shadow_softness);
            if (bias)
                value_to_float(bias, &state->lighting.shadow_bias);
        }
    }

    tc_value* skybox = tc_value_dict_get((tc_value*)in_data, "skybox");
    if (skybox && skybox->type == TC_VALUE_DICT) {
        tc_value* type = tc_value_dict_get(skybox, "type");
        if (type && type->type == TC_VALUE_INT) {
            state->skybox.type = (int)type->data.i;
        }

        tc_value* color = tc_value_dict_get(skybox, "color");
        if (color) {
            float values[3];
            if (read_color3(color, values)) {
                state->skybox.color.r = values[0]; state->skybox.color.g = values[1];
                state->skybox.color.b = values[2]; state->skybox.color.a = 1.0f;
            }
        }
        tc_value* top_color = tc_value_dict_get(skybox, "top_color");
        if (top_color) {
            float values[3];
            if (read_color3(top_color, values)) {
                state->skybox.top_color.r = values[0]; state->skybox.top_color.g = values[1];
                state->skybox.top_color.b = values[2]; state->skybox.top_color.a = 1.0f;
            }
        }
        tc_value* bottom_color = tc_value_dict_get(skybox, "bottom_color");
        if (bottom_color) {
            float values[3];
            if (read_color3(bottom_color, values)) {
                state->skybox.bottom_color.r = values[0]; state->skybox.bottom_color.g = values[1];
                state->skybox.bottom_color.b = values[2]; state->skybox.bottom_color.a = 1.0f;
            }
        }
        tc_value* horizon_color = tc_value_dict_get(skybox, "horizon_color");
        if (horizon_color) {
            float values[3];
            if (read_color3(horizon_color, values)) {
                state->skybox.horizon_color.r = values[0]; state->skybox.horizon_color.g = values[1];
                state->skybox.horizon_color.b = values[2]; state->skybox.horizon_color.a = 1.0f;
            }
        } else {
            // Legacy two-color skyboxes had no authored horizon. Migrate them
            // to the perceptual midpoint of their authored sRGB endpoints.
            state->skybox.horizon_color.r = (state->skybox.top_color.r + state->skybox.bottom_color.r) * 0.5f;
            state->skybox.horizon_color.g = (state->skybox.top_color.g + state->skybox.bottom_color.g) * 0.5f;
            state->skybox.horizon_color.b = (state->skybox.top_color.b + state->skybox.bottom_color.b) * 0.5f;
            state->skybox.horizon_color.a = 1.0f;
        }
        tc_value* top_exponent = tc_value_dict_get(skybox, "top_exponent");
        float exponent = 1.0f;
        if (top_exponent && value_to_float(top_exponent, &exponent) && skybox_exponent_valid(exponent)) {
            state->skybox.top_exponent = exponent;
        } else if (top_exponent) {
            tc_log(TC_LOG_ERROR, "render_state_deserialize: skybox.top_exponent must be finite and positive");
        }
        tc_value* bottom_exponent = tc_value_dict_get(skybox, "bottom_exponent");
        exponent = 1.0f;
        if (bottom_exponent && value_to_float(bottom_exponent, &exponent) && skybox_exponent_valid(exponent)) {
            state->skybox.bottom_exponent = exponent;
        } else if (bottom_exponent) {
            tc_log(TC_LOG_ERROR, "render_state_deserialize: skybox.bottom_exponent must be finite and positive");
        }
    }

    return true;
}

void tc_scene_render_state_extension_init(void) {
    if (tc_scene_ext_is_registered(TC_SCENE_EXT_TYPE_RENDER_STATE))
        return;

    tc_scene_ext_vtable vtable = {
        .create = render_state_create,
        .destroy = render_state_destroy,
        .serialize = render_state_serialize,
        .deserialize = render_state_deserialize,
    };

    if (!tc_scene_ext_register(TC_SCENE_EXT_TYPE_RENDER_STATE, "render_state", "render_state", &vtable, NULL)) {
        return;
    }
}

tc_scene_render_state* tc_scene_render_state_get(tc_scene_handle scene) {
    return (tc_scene_render_state*)tc_scene_ext_get(scene, TC_SCENE_EXT_TYPE_RENDER_STATE);
}

bool tc_scene_render_state_ensure(tc_scene_handle scene) {
    if (tc_scene_ext_has(scene, TC_SCENE_EXT_TYPE_RENDER_STATE))
        return true;
    return tc_scene_ext_attach(scene, TC_SCENE_EXT_TYPE_RENDER_STATE);
}

const tc_sky_visibility* tc_scene_get_sky_visibility(tc_scene_handle h) {
    const tc_scene_render_state* state = tc_scene_render_state_get(h);
    return state && state->sky_visibility.values ? &state->sky_visibility : NULL;
}

bool tc_scene_set_sky_visibility(tc_scene_handle h, const tc_sky_visibility* field) {
    return tc_scene_set_sky_visibility_with_lightmaps(h, field, NULL, 0);
}

static float* copy_lightmap(const tc_sky_visibility* field) {
    if (!field->sh || !field->lightmap_width || !field->lightmap_height ||
        field->lightmap_width > 4096 || field->lightmap_height > 4096) {
        tc_log(TC_LOG_ERROR, "Lightmap requires SH probes and dimensions in [1, 4096]");
        return NULL;
    }
    const size_t count = (size_t)field->lightmap_width * field->lightmap_height * 4;
    for (size_t i = 0; i < count; ++i) {
        const float value = field->lightmap[i];
        if (!isfinite(value) || value < 0 || (i % 4 == 0 && value > 1)) {
            tc_log(TC_LOG_ERROR, "Invalid lightmap value at pixel %zu, channel %zu", i / 4, i % 4);
            return NULL;
        }
    }
    float* pixels = malloc(count * sizeof(float));
    if (!pixels) {
        tc_log(TC_LOG_ERROR, "Cannot allocate scene lightmap");
        return NULL;
    }
    memcpy(pixels, field->lightmap, count * sizeof(float));
    return pixels;
}

bool tc_scene_set_sky_visibility_with_lightmaps(tc_scene_handle h,
                                                 const tc_sky_visibility* field,
                                                 const tc_lightmap_binding* bindings,
                                                 size_t binding_count) {
    static atomic_uint_fast64_t next_revision = 1;
    if (!tc_scene_alive(h) || !tc_scene_render_state_ensure(h)) {
        tc_log(TC_LOG_ERROR, "tc_scene_set_sky_visibility: scene render state unavailable");
        return false;
    }
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    tc_sky_visibility next = {0};
    struct tc_scene_lightmaps* next_maps = NULL;
    const bool has_map = field && field->lightmap;
    if (has_map != (binding_count > 0) || (has_map && !bindings) ||
        (!has_map && field && (field->lightmap_width || field->lightmap_height))) {
        tc_log(TC_LOG_ERROR, "Lightmap atlas and nonempty bindings must be supplied together");
        return false;
    }
    if (field) {
        if (field->indirect && field->sh) {
            tc_log(TC_LOG_ERROR, "tc_scene_set_sky_visibility: provide either indirect RGB or SH coefficients");
            return false;
        }
        // The standard consumers tile the XY layers into a single 2D texture.
        const uint32_t planes = field->sh ? 4u : 1u;
        if (!field->values || !field->size_x || !field->size_y || !field->size_z ||
            field->size_z > (4096u / field->size_x) * (4096u / field->size_y) / planes ||
            !isfinite(field->spacing) || field->spacing <= 0 ||
            !isfinite(field->origin[0]) || !isfinite(field->origin[1]) || !isfinite(field->origin[2])) {
            tc_log(TC_LOG_ERROR, "tc_scene_set_sky_visibility: invalid grid dimensions, origin or spacing");
            return false;
        }
        // The atlas limit bounds count by 4096^2 even on 32-bit platforms.
        const size_t count = (size_t)field->size_x * field->size_y * field->size_z;
        const size_t stride = planes * 3;
        const float* input = field->sh ? field->sh : field->indirect;
        if (input) {
            for (size_t i = 0; i < count; ++i) {
                for (size_t component = 0; component < stride; ++component) {
                    const float value = input[i * stride + component];
                    if (!isfinite(value) || (component < 3 && value < 0.0f)) {
                        tc_log(TC_LOG_ERROR,
                               "tc_scene_set_sky_visibility: invalid light at probe %zu, component %zu", i, component);
                        return false;
                    }
                }
            }
        }
        uint8_t* values = (uint8_t*)malloc(count);
        float* samples = input ? (float*)malloc(count * stride * sizeof(float)) : NULL;
        if (!values || (input && !samples)) {
            free(samples);
            free(values);
            tc_log(TC_LOG_ERROR, "tc_scene_set_sky_visibility: cannot allocate probe grid");
            return false;
        }
        memcpy(values, field->values, count);
        if (samples)
            memcpy(samples, input, count * stride * sizeof(float));
        next = *field;
        next.values = values;
        next.indirect = field->indirect ? samples : NULL;
        next.sh = field->sh ? samples : NULL;
        if (has_map) {
            next.lightmap = copy_lightmap(field);
            if (next.lightmap)
                next_maps = tc_scene_lightmaps_create(h, bindings, binding_count);
            if (!next_maps) {
                release_sky_visibility(&next);
                return false;
            }
        }
        next.revision = atomic_fetch_add_explicit(&next_revision, 1, memory_order_relaxed);
    }
    tc_sky_visibility previous = state->sky_visibility;
    struct tc_scene_lightmaps* previous_maps = state->lightmaps;
    state->sky_visibility = next;
    state->lightmaps = next_maps;
    release_sky_visibility(&previous);
    tc_scene_lightmaps_destroy(previous_maps);
    // The light collector also switches Baked sources in and out of the direct list.
    tc_scene_request_render(h);
    return true;
}

void tc_scene_set_background_srgb_color(tc_scene_handle h, tc_srgb_color color) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->background_color = color;
}

void tc_scene_get_background_srgb_color(tc_scene_handle h, tc_srgb_color* out_color) {
    if (!tc_scene_alive(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    if (out_color)
        *out_color = state->background_color;
}

tc_scene_skybox* tc_scene_get_skybox(tc_scene_handle h) {
    if (!tc_scene_alive(h))
        return NULL;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    return state ? &state->skybox : NULL;
}

void tc_scene_set_skybox_type(tc_scene_handle h, int type) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->skybox.type = type;
}

int tc_scene_get_skybox_type(tc_scene_handle h) {
    if (!tc_scene_alive(h))
        return TC_SKYBOX_GRADIENT;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    return state ? state->skybox.type : TC_SKYBOX_GRADIENT;
}

void tc_scene_set_skybox_srgb_color(tc_scene_handle h, tc_srgb_color color) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->skybox.color = color;
}

void tc_scene_get_skybox_srgb_color(tc_scene_handle h, tc_srgb_color* out_color) {
    if (!tc_scene_alive(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    if (out_color)
        *out_color = state->skybox.color;
}

void tc_scene_set_skybox_top_srgb_color(tc_scene_handle h, tc_srgb_color color) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->skybox.top_color = color;
}

void tc_scene_get_skybox_top_srgb_color(tc_scene_handle h, tc_srgb_color* out_color) {
    if (!tc_scene_alive(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    if (out_color)
        *out_color = state->skybox.top_color;
}

void tc_scene_set_skybox_horizon_srgb_color(tc_scene_handle h, tc_srgb_color color) {
    if (!tc_scene_alive(h) || !tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (state)
        state->skybox.horizon_color = color;
}

void tc_scene_get_skybox_horizon_srgb_color(tc_scene_handle h, tc_srgb_color* out_color) {
    if (!tc_scene_alive(h) || !out_color)
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (state)
        *out_color = state->skybox.horizon_color;
}

void tc_scene_set_skybox_bottom_srgb_color(tc_scene_handle h, tc_srgb_color color) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->skybox.bottom_color = color;
}

void tc_scene_get_skybox_bottom_srgb_color(tc_scene_handle h, tc_srgb_color* out_color) {
    if (!tc_scene_alive(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    if (out_color)
        *out_color = state->skybox.bottom_color;
}

void tc_scene_set_skybox_top_exponent(tc_scene_handle h, float exponent) {
    if (!skybox_exponent_valid(exponent)) {
        tc_log(TC_LOG_ERROR, "tc_scene_set_skybox_top_exponent: exponent must be finite and positive");
        return;
    }
    if (!tc_scene_alive(h) || !tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (state)
        state->skybox.top_exponent = exponent;
}

float tc_scene_get_skybox_top_exponent(tc_scene_handle h) {
    tc_scene_render_state* state = tc_scene_alive(h) ? tc_scene_render_state_get(h) : NULL;
    return state ? state->skybox.top_exponent : 1.0f;
}

void tc_scene_set_skybox_bottom_exponent(tc_scene_handle h, float exponent) {
    if (!skybox_exponent_valid(exponent)) {
        tc_log(TC_LOG_ERROR, "tc_scene_set_skybox_bottom_exponent: exponent must be finite and positive");
        return;
    }
    if (!tc_scene_alive(h) || !tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (state)
        state->skybox.bottom_exponent = exponent;
}

float tc_scene_get_skybox_bottom_exponent(tc_scene_handle h) {
    tc_scene_render_state* state = tc_scene_alive(h) ? tc_scene_render_state_get(h) : NULL;
    return state ? state->skybox.bottom_exponent : 1.0f;
}

void tc_scene_set_skybox_mesh(tc_scene_handle h, tc_mesh* mesh) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    tc_scene_skybox* skybox = &state->skybox;
    tc_mesh_handle mesh_handle = tc_mesh_handle_invalid();
    if (mesh) {
        mesh_handle = tc_mesh_find(mesh->header.uuid);
        if (tc_mesh_handle_is_invalid(mesh_handle)) {
            mesh_handle = tc_mesh_find_by_name(mesh->header.name);
        }
        if (tc_mesh_handle_is_invalid(mesh_handle)) {
            return;
        }
        if (tc_mesh_handle_eq(skybox->mesh, mesh_handle)) {
            return;
        }
    }
    if (!tc_mesh_handle_is_invalid(skybox->mesh)) {
        tc_mesh* old_mesh = tc_mesh_get(skybox->mesh);
        if (old_mesh) {
            tc_mesh_release(old_mesh);
        }
    }
    skybox->mesh = tc_mesh_handle_invalid();
    if (mesh) {
        skybox->mesh = mesh_handle;
        tc_mesh_add_ref(mesh);
    }
}

tc_mesh* tc_scene_get_skybox_mesh(tc_scene_handle h) {
    if (!tc_scene_alive(h))
        return NULL;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return NULL;
    return tc_scene_skybox_ensure_mesh(&state->skybox);
}

void tc_scene_set_skybox_material(tc_scene_handle h, tc_material* material) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    tc_scene_skybox* skybox = &state->skybox;
    tc_material_handle material_handle = tc_material_handle_invalid();
    if (material) {
        material_handle = tc_material_find(material->header.uuid);
        if (tc_material_handle_is_invalid(material_handle)) {
            material_handle = tc_material_find_by_name(material->header.name);
        }
        if (tc_material_handle_is_invalid(material_handle)) {
            return;
        }
        if (tc_material_handle_eq(skybox->material, material_handle)) {
            return;
        }
    }
    release_skybox_material(skybox);
    skybox->material = tc_material_handle_invalid();
    if (material) {
        skybox->material = material_handle;
        tc_material_add_ref(material);
    }
}

tc_material* tc_scene_get_skybox_material(tc_scene_handle h) {
    if (!tc_scene_alive(h))
        return NULL;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    return state ? tc_material_get(state->skybox.material) : NULL;
}

tc_scene_lighting* tc_scene_get_lighting(tc_scene_handle h) {
    if (!tc_scene_alive(h))
        return NULL;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    return state ? &state->lighting : NULL;
}

void tc_scene_set_ambient_srgb_color(tc_scene_handle h, tc_srgb_color color, float intensity) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->lighting.ambient_color = color;
    state->lighting.ambient_intensity = intensity;
}

void tc_scene_set_shadow_settings(tc_scene_handle h, int method, float softness, float bias) {
    if (!tc_scene_alive(h))
        return;
    if (!tc_scene_render_state_ensure(h))
        return;
    tc_scene_render_state* state = tc_scene_render_state_get(h);
    if (!state)
        return;
    state->lighting.shadow_method = method;
    state->lighting.shadow_softness = softness;
    state->lighting.shadow_bias = bias;
}
