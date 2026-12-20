// Compile against both SDKs. See 2026-12-15-material-cost.md.
#include "material_alloc.hpp"
#include <tgfx/resources/tc_material_registry.h>

#include <cstdio>
#include <unistd.h>

static long resident_bytes() {
    auto* file = std::fopen("/proc/self/statm", "r");
    long pages;
    if (!file || std::fscanf(file, "%*d %ld", &pages) != 1) {
        std::perror("statm");
        std::exit(1);
    }
    std::fclose(file);
    return pages * sysconf(_SC_PAGESIZE);
}

int main() {
    constexpr size_t count = 1024;
    tc_material_handle handles[count];
    char uuids[count][37];
    for (size_t i = 0; i < count; ++i)
        std::snprintf(uuids[i], 37, "00000000-0000-4000-8000-%012zu", i);
    tc_material_init();
    Requests stats;
    const long before = resident_bytes();
    active = &stats;
    for (size_t i = 0; i < count; ++i)
        handles[i] = tc_material_declare(uuids[i], nullptr);
    active = nullptr;
    const long after = resident_bytes();
    std::printf("records=%zu sizeof=%zu calls=%zu bytes=%zu largest=%zu full=%zu rss_delta=%ld\n",
                tc_material_count(),
                sizeof(tc_material),
                stats.count,
                stats.bytes,
                stats.largest,
                stats.full_materials,
                after - before);
    bool ok = tc_material_count() == count && stats.count;
    for (auto h : handles) {
#ifdef BEFORE_STORE
        const auto* mat = tc_material_get(h);
        ok &= mat && mat->header.version == 0 && !mat->header.is_loaded;
#else
        const auto* mat = tc_material_read(h);
        ok &= tc_material_is_valid(h) && tc_material_version(h) == 0 && !mat;
        tc_material_read_release(mat);
        ok &= tc_material_release(h);
#endif
    }
    tc_material_shutdown();
    return ok ? 0 : 1;
}
