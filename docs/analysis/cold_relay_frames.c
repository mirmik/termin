// Linux diagnostic DSO for cold_relay_frames.py. Load only in the test Player.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tc_profiler.h>
#include <tgfx/resources/tc_texture_registry.h>
#include <time.h>
#include <unistd.h>

static double timestamp(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + 1e-9 * t.tv_nsec;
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

// Read after the following frames have supplied deferred GPU timestamps.
// Keep the original label bytes for diagnosing #4343.
int dump_frames(const char* path) {
    FILE* out = fopen(path, "w");
    if (!out) {
        perror(path);
        return -1;
    }
    for (int i = 0; i < tc_profiler_history_count(); ++i) {
        const tc_frame_profile* f = tc_profiler_history_at(i);
        fprintf(out, "F %d %.6f %.6f\n", f->frame_number, f->total_ms,
                f->has_gpu_duration ? f->gpu_duration_ms : -1.);
        for (int j = 0; j < f->section_count; ++j) {
            const tc_section_timing* s = &f->sections[j];
            fprintf(out, "S %d %.6f %.6f %d %s\n", s->parent_index, s->cpu_ms,
                    s->children_ms, s->call_count, s->name);
        }
    }
    const int failed = ferror(out);
    if (fclose(out) || failed) {
        fprintf(stderr, "Cannot write profile to %s\n", path);
        return -1;
    }
    return 0;
}
