// Linux diagnostic DSO for cold_relay_frames.py. Load only in the test Player.
#define _GNU_SOURCE
#include <core/tc_scene_render_state.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tc_profiler.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_texture_registry.h>
#include <time.h>
#include <unistd.h>

static double timestamp(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + 1e-9 * t.tv_nsec;
}

// Count actual transient publications separately from lookups. A build on
// the window thread is nested in the lookup for the same handle.
bool tc_mesh_data_builder_commit(tc_mesh_handle h, uint32_t version, tc_mesh_data_builder* builder, const char* name) {
    void* library = dlopen("libtermin_mesh.so.0", RTLD_LAZY | RTLD_NOLOAD);
    bool (*commit)(tc_mesh_handle, uint32_t, tc_mesh_data_builder*, const char*) =
        library ? dlsym(library, "tc_mesh_data_builder_commit") : NULL;
    if (!commit) {
        fprintf(stderr, "Cannot resolve tc_mesh_data_builder_commit: %s\n", dlerror());
        abort();
    }
    const bool ok = commit(h, version, builder, name);
    if (ok && name && !strcmp(name, "Lightmap instance"))
        fprintf(stderr, "BUILT %d %d %.9f %u\n", getpid(), gettid(), timestamp(), h.index);
    dlclose(library);
    return ok;
}

tc_mesh_handle tc_scene_get_lightmap_mesh_for_geometry(tc_entity_handle e, const tc_mesh* geometry, size_t* section) {
    void* library = dlopen("libtermin_render.so", RTLD_LAZY | RTLD_NOLOAD);
    tc_mesh_handle (*resolve)(tc_entity_handle, const tc_mesh*, size_t*) =
        library ? dlsym(library, "tc_scene_get_lightmap_mesh_for_geometry") : NULL;
    if (!resolve) {
        fprintf(stderr, "Cannot resolve tc_scene_get_lightmap_mesh_for_geometry: %s\n", dlerror());
        abort();
    }
    const double start = timestamp();
    const tc_mesh_handle result = resolve(e, geometry, section);
    const double end = timestamp();
    fprintf(stderr, "HOOK %d %d %.9f %.9f UV %u\n", getpid(), gettid(), start, end, result.index);
    dlclose(library);
    return result;
}

bool tc_lightmap_plan_build(tc_lightmap_plan* plan, bool (*cancelled)(void*), void* user) {
    void* library = dlopen("libtermin_render.so", RTLD_LAZY | RTLD_NOLOAD);
    bool (*build)(tc_lightmap_plan*, bool (*)(void*), void*) =
        library ? dlsym(library, "tc_lightmap_plan_build") : NULL;
    if (!build) {
        fprintf(stderr, "Cannot resolve tc_lightmap_plan_build: %s\n", dlerror());
        abort();
    }
    const double start = timestamp();
    const bool ok = build(plan, cancelled, user);
    fprintf(stderr, "LIGHTMAPS %d %d %.9f %.9f %d\n", getpid(), gettid(), start, timestamp(), ok);
    dlclose(library);
    return ok;
}

// Record work at image preparation, including preparations that never
// reach an upload. The Python host may load the SDK with local visibility.
bool tc_texture_build_levels(const tc_texture* source, tc_texture_upload* upload) {
    void* library = dlopen("libtermin_graphics.so.0", RTLD_LAZY | RTLD_NOLOAD);
    bool (*build)(const tc_texture*, tc_texture_upload*) =
        library ? dlsym(library, "tc_texture_build_levels") : NULL;
    if (!build) {
        fprintf(stderr, "Cannot resolve tc_texture_build_levels: %s\n", dlerror());
        abort();
    }
    const double start = timestamp();
    const bool ok = build(source, upload);
    const double end = timestamp();
    if (source->mipmap)
        fprintf(stderr, "LEVELS %d %d %.9f %.9f %u %zu %s\n", getpid(), gettid(), start, end,
                ok ? upload->count : 0, ok ? upload->extra_bytes : 0, source->name ? source->name : source->uuid);
    dlclose(library);
    return ok;
}

// The Linux shader bridge uses system() and waits for termin_shaderc.
// Children inherit LD_PRELOAD. Record both PID and TID to identify the window thread.
int system(const char* command) {
    int (*run)(const char*) = dlsym(RTLD_NEXT, "system");
    if (!run) {
        fprintf(stderr, "Cannot resolve system: %s\n", dlerror());
        abort();
    }
    const double start = timestamp();
    const int result = run(command);
    const double end = timestamp();
    if (command && strstr(command, "termin_shaderc"))
        fprintf(stderr, "SHADER %d %d %.9f %.9f %s\n", getpid(), gettid(), start, end, command);
    return result;
}

// The rolling history drops the first upload steps during a cold load.
static tc_profiler_capture* capture;

int begin_capture(void) {
    capture = tc_profiler_capture_create(4096);
    if (!capture)
        return -1;
    tc_profiler_capture_set_active(capture, true);
    return 0;
}

// Read after the following frames have supplied deferred GPU timestamps.
// Keep the original label bytes for diagnosing #4343.
int dump_frames(const char* path) {
    FILE* out = fopen(path, "w");
    if (!out) {
        perror(path);
        return -1;
    }
    const int lost = tc_profiler_capture_overwritten_count(capture);
    for (int i = 0; i < tc_profiler_capture_count(capture); ++i) {
        const tc_frame_profile* f = tc_profiler_capture_at(capture, i);
        fprintf(out, "F %d %.6f %.6f\n", f->frame_number, f->total_ms,
                f->has_gpu_duration ? f->gpu_duration_ms : -1.);
        for (int j = 0; j < f->section_count; ++j) {
            const tc_section_timing* s = &f->sections[j];
            fprintf(out, "S %d %.6f %.6f %d %s\n", s->parent_index, s->cpu_ms,
                    s->children_ms, s->call_count, s->name);
        }
    }
    tc_profiler_capture_destroy(capture);
    capture = NULL;
    const int failed = ferror(out);
    if (fclose(out) || failed) {
        fprintf(stderr, "Cannot write profile to %s\n", path);
        return -1;
    }
    if (lost) {
        fprintf(stderr, "Capture lost %d frames\n", lost);
        return -1;
    }
    return 0;
}
