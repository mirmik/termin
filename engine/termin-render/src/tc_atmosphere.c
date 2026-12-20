#include "tc_atmosphere_io.h"

#include <float.h>
#include <math.h>
#include <tcbase/tc_log.h>

void tc_atmosphere_volume_init(tc_atmosphere_volume* volume) {
    if (volume)
        *volume = (tc_atmosphere_volume){.region = {.radii = {1, 1, 1}, .feather = 0.5f},
                                         .scattering_color = {0.55f, 0.65f, 0.75f}};
}

void tc_atmosphere_init(tc_atmosphere* atmosphere) {
    if (!atmosphere)
        return;

    const tc_atmosphere defaults = {
        .scattering_color = {0.55f, 0.65f, 0.75f},
        .lower = {.bottom = 5, .top = 12, .feather = 0.5f, .coverage = 0.5f, .noise_scale = 64},
        .upper = {.bottom = 20, .top = 30, .feather = 0.5f, .coverage = 0.5f, .noise_scale = 128},
        .local_fog = {.radii = {1, 1, 1}, .feather = 0.5f},
        .gap = {.radii = {1, 1, 1}, .feather = 0.5f},
    };
    *atmosphere = defaults;
}

static bool unit_interval(float x) {
    return x >= 0 && x <= 1;
}

static bool valid_layer(const tc_cloud_layer* layer) {
    return isfinite(layer->bottom) && isfinite(layer->top) && layer->top > layer->bottom &&
           unit_interval(layer->coverage) && unit_interval(layer->feather) && isfinite(layer->density) &&
           layer->density >= 0 && isfinite(layer->noise_scale) && layer->noise_scale > 0 &&
           isfinite(layer->offset[0]) && isfinite(layer->offset[1]) && isfinite(layer->velocity[0]) &&
           isfinite(layer->velocity[1]);
}

static bool valid_region(const tc_atmosphere_region* region) {
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(region->center[i]) || !isfinite(region->radii[i]) || region->radii[i] <= 0)
            return false;
    }
    return unit_interval(region->feather);
}

static bool valid_volume(const tc_atmosphere_volume* v, double time) {
    if (v->shape > TC_ATMOSPHERE_BOX || !valid_region(&v->region) || !isfinite(v->density) || v->density < 0)
        return false;
    for (int i = 0; i < 3; ++i) {
        double center = v->region.center[i] + time * v->velocity[i];
        if (!isfinite(center) || fabs(center) + v->region.radii[i] > FLT_MAX ||
            !isfinite(v->scattering_color[i]) || v->scattering_color[i] < 0 ||
            !isfinite(v->emission[i]) || v->emission[i] < 0)
            return false;
    }
    return true;
}

bool tc_atmosphere_validate(const tc_atmosphere* a) {
    if (!a || !isfinite(a->time_seconds)) {
        tc_log_error("Atmosphere: expected parameters with finite time_seconds");
        return false;
    }
    if (!valid_layer(&a->lower) || !valid_layer(&a->upper)) {
        tc_log_error("Atmosphere: invalid %s layer. Expected finite values, top > bottom, noise_scale > 0, "
                     "density >= 0 and coverage and feather in [0,1]",
                     valid_layer(&a->lower) ? "upper" : "lower");
        return false;
    }
    if (!valid_region(&a->local_fog) || !valid_region(&a->gap)) {
        tc_log_error("Atmosphere: invalid %s. Expected finite center, positive radii and feather in [0,1]",
                     valid_region(&a->local_fog) ? "gap" : "local_fog");
        return false;
    }
    if (!isfinite(a->local_density) || a->local_density < 0 || a->gap_layers > 3) {
        tc_log_error("Atmosphere: expected nonnegative finite local_density and gap_layers in [0,3]");
        return false;
    }
    if (a->volume_count > TC_ATMOSPHERE_MAX_VOLUMES - (uint32_t)tc_atmosphere_has_local(a)) {
        tc_log_error("Atmosphere: at most %d volumes including active local_fog", TC_ATMOSPHERE_MAX_VOLUMES);
        return false;
    }
    for (uint32_t i = 0; i < a->volume_count; ++i) {
        if (!valid_volume(&a->volumes[i], a->time_seconds)) {
            tc_log_error("Atmosphere: invalid shape, moving region, density or RGB in volumes[%u]", i);
            return false;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(a->scattering_color[i]) || a->scattering_color[i] < 0) {
            tc_log_error("Atmosphere: expected finite nonnegative linear scattering_color");
            return false;
        }
        if (!isfinite(a->local_emission[i]) || a->local_emission[i] < 0) {
            tc_log_error("Atmosphere: expected finite nonnegative linear local_emission");
            return false;
        }
    }
    return true;
}

static tc_value write_vector(const float* v, int count) {
    tc_value list = tc_value_list_new();
    for (int i = 0; i < count; ++i)
        tc_value_list_push(&list, tc_value_double(v[i]));
    return list;
}

static tc_value write_layer(const tc_cloud_layer* layer) {
    tc_value data = tc_value_dict_new();
    tc_value_dict_set(&data, "bottom", tc_value_double(layer->bottom));
    tc_value_dict_set(&data, "top", tc_value_double(layer->top));
    tc_value_dict_set(&data, "feather", tc_value_double(layer->feather));
    tc_value_dict_set(&data, "coverage", tc_value_double(layer->coverage));
    tc_value_dict_set(&data, "density", tc_value_double(layer->density));
    tc_value_dict_set(&data, "noise_scale", tc_value_double(layer->noise_scale));
    tc_value_dict_set(&data, "offset", write_vector(layer->offset, 2));
    tc_value_dict_set(&data, "velocity", write_vector(layer->velocity, 2));
    return data;
}

static tc_value write_region(const tc_atmosphere_region* region) {
    tc_value data = tc_value_dict_new();
    tc_value_dict_set(&data, "center", write_vector(region->center, 3));
    tc_value_dict_set(&data, "radii", write_vector(region->radii, 3));
    tc_value_dict_set(&data, "feather", tc_value_double(region->feather));
    return data;
}

tc_value tc_atmosphere_serialize(const tc_atmosphere* a) {
    tc_value data = tc_value_dict_new();
    tc_value_dict_set(&data, "time_seconds", tc_value_double(a->time_seconds));
    tc_value_dict_set(&data, "scattering_color", write_vector(a->scattering_color, 3));
    tc_value_dict_set(&data, "lower", write_layer(&a->lower));
    tc_value_dict_set(&data, "upper", write_layer(&a->upper));
    tc_value_dict_set(&data, "local_fog", write_region(&a->local_fog));
    tc_value_dict_set(&data, "local_density", tc_value_double(a->local_density));
    tc_value_dict_set(&data, "local_emission", write_vector(a->local_emission, 3));
    tc_value_dict_set(&data, "gap", write_region(&a->gap));
    tc_value_dict_set(&data, "gap_layers", tc_value_int(a->gap_layers));
    if (a->volume_count) {
        tc_value volumes = tc_value_list_new();
        for (uint32_t i = 0; i < a->volume_count; ++i) {
            const tc_atmosphere_volume* v = &a->volumes[i];
            tc_value item = tc_value_dict_new();
            tc_value_dict_set(&item, "region", write_region(&v->region));
            tc_value_dict_set(&item, "shape", tc_value_int(v->shape));
            tc_value_dict_set(&item, "velocity", write_vector(v->velocity, 3));
            tc_value_dict_set(&item, "density", tc_value_double(v->density));
            tc_value_dict_set(&item, "scattering_color", write_vector(v->scattering_color, 3));
            tc_value_dict_set(&item, "emission", write_vector(v->emission, 3));
            tc_value_list_push(&volumes, item);
        }
        tc_value_dict_set(&data, "volumes", volumes);
    }
    return data;
}

static bool read_number(const tc_value* v, double* out) {
    if (!v)
        return false;
    switch (v->type) {
    case TC_VALUE_INT:
        *out = (double)v->data.i;
        break;
    case TC_VALUE_FLOAT:
        *out = v->data.f;
        break;
    case TC_VALUE_DOUBLE:
        *out = v->data.d;
        break;
    default:
        return false;
    }
    return isfinite(*out);
}

static bool read_scalar(const tc_value* v, float* out) {
    double x;
    if (!read_number(v, &x) || fabs(x) > FLT_MAX)
        return false;
    *out = (float)x;
    return true;
}

static bool read_vector(tc_value* list, float* out, int count) {
    if (!list || list->type != TC_VALUE_LIST || tc_value_list_size(list) != (size_t)count)
        return false;
    for (int i = 0; i < count; ++i) {
        if (!read_scalar(tc_value_list_get(list, i), out + i))
            return false;
    }
    return true;
}

static bool read_layer(tc_value* data, tc_cloud_layer* layer) {
    return data && data->type == TC_VALUE_DICT && read_scalar(tc_value_dict_get(data, "bottom"), &layer->bottom) &&
           read_scalar(tc_value_dict_get(data, "top"), &layer->top) &&
           read_scalar(tc_value_dict_get(data, "feather"), &layer->feather) &&
           read_scalar(tc_value_dict_get(data, "coverage"), &layer->coverage) &&
           read_scalar(tc_value_dict_get(data, "density"), &layer->density) &&
           read_scalar(tc_value_dict_get(data, "noise_scale"), &layer->noise_scale) &&
           read_vector(tc_value_dict_get(data, "offset"), layer->offset, 2) &&
           read_vector(tc_value_dict_get(data, "velocity"), layer->velocity, 2);
}

static bool read_region(tc_value* data, tc_atmosphere_region* region) {
    return data && data->type == TC_VALUE_DICT && read_vector(tc_value_dict_get(data, "center"), region->center, 3) &&
           read_vector(tc_value_dict_get(data, "radii"), region->radii, 3) &&
           read_scalar(tc_value_dict_get(data, "feather"), &region->feather);
}

static bool read_volumes(tc_value* list, tc_atmosphere* a) {
    if (!list)
        return true;
    if (list->type != TC_VALUE_LIST || tc_value_list_size(list) > TC_ATMOSPHERE_MAX_VOLUMES)
        return false;
    a->volume_count = (uint32_t)tc_value_list_size(list);
    for (uint32_t i = 0; i < a->volume_count; ++i) {
        tc_atmosphere_volume* v = &a->volumes[i];
        tc_value* item = tc_value_list_get(list, i);
        if (!item || item->type != TC_VALUE_DICT)
            return false;
        tc_value* shape = tc_value_dict_get(item, "shape");
        if (!shape || shape->type != TC_VALUE_INT || shape->data.i < 0 || shape->data.i > TC_ATMOSPHERE_BOX ||
            !read_region(tc_value_dict_get(item, "region"), &v->region) ||
            !read_vector(tc_value_dict_get(item, "velocity"), v->velocity, 3) ||
            !read_scalar(tc_value_dict_get(item, "density"), &v->density) ||
            !read_vector(tc_value_dict_get(item, "scattering_color"), v->scattering_color, 3) ||
            !read_vector(tc_value_dict_get(item, "emission"), v->emission, 3))
            return false;
        v->shape = (uint32_t)shape->data.i;
    }
    return true;
}

bool tc_atmosphere_deserialize(tc_value* data, tc_atmosphere* out) {
    tc_atmosphere a = {0};
    tc_value* mask = tc_value_dict_get(data, "gap_layers");
    tc_value* emission = tc_value_dict_get(data, "local_emission");
    if (!mask || mask->type != TC_VALUE_INT || mask->data.i < 0 || mask->data.i > 3 ||
        !read_number(tc_value_dict_get(data, "time_seconds"), &a.time_seconds) ||
        !read_vector(tc_value_dict_get(data, "scattering_color"), a.scattering_color, 3) ||
        !read_layer(tc_value_dict_get(data, "lower"), &a.lower) ||
        !read_layer(tc_value_dict_get(data, "upper"), &a.upper) ||
        !read_region(tc_value_dict_get(data, "local_fog"), &a.local_fog) ||
        !read_scalar(tc_value_dict_get(data, "local_density"), &a.local_density) ||
        (emission && !read_vector(emission, a.local_emission, 3)) ||
        !read_region(tc_value_dict_get(data, "gap"), &a.gap) ||
        !read_volumes(tc_value_dict_get(data, "volumes"), &a)) {
        tc_log_error("render_state.atmosphere: missing or malformed atmospheric parameters");
        return false;
    }
    a.gap_layers = (uint32_t)mask->data.i;
    if (!tc_atmosphere_validate(&a))
        return false;
    *out = a;
    return true;
}
