// Linux diagnostic for the source Player, scoped by material_trace.py.
#include <termin/render/material_ubo_apply.hpp>
#include <termin/render/render_item_submission.hpp>
#include <tgfx/resources/tc_material_registry.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

namespace {
    std::atomic<int> frame{-1};

    template <class T> T next(const char* symbol) {
        auto fn = reinterpret_cast<T>(dlsym(RTLD_NEXT, symbol));
        if (!fn) {
            std::fprintf(stderr, "missing trace symbol %s: %s\n", symbol, dlerror());
            std::abort();
        }
        return fn;
    }

    // Conservative comparison of a copy-on-edit draft with its published base.
    // Skip only the registry pointers. Different storage for source_path or
    // differences in padding can undercount, never mask changed field bytes.
    bool unchanged(const tc_material& a, const tc_material& b) {
        constexpr auto start = offsetof(tc_material, shader_name);
        if (a.header.version != b.header.version ||
            std::strcmp(a.header.name ? a.header.name : "", b.header.name ? b.header.name : "") ||
            std::memcmp(a.shader_name, b.shader_name, offsetof(tc_material, phases) - start))
            return false;
        for (size_t i = 0; i < a.phase_count; ++i) {
            constexpr auto offset = offsetof(tc_material_phase, owner_material);
            if (std::memcmp(
                    &a.phases[i].owner_material, &b.phases[i].owner_material, sizeof(tc_material_phase) - offset))
                return false;
        }
        return true;
    }

    template <class F> auto trace_commit(tc_material* draft, F publish) {
        const int i = frame.load();
        if (i < 0 || !draft)
            return publish(draft);
        const auto* base = tc_material_read(draft->self_handle);
        const bool same = base && unchanged(*base, *draft);
        tc_material_read_release(base);
        char name[TC_MATERIAL_NAME_MAX];
        std::snprintf(name, sizeof(name), "%s", draft->header.name ? draft->header.name : draft->header.uuid);
        const auto phases = draft->phase_count;
        auto result = publish(draft);
        std::fprintf(stderr, "MAT %d %s %zu %s\n", i, !result ? "failed" : same ? "same" : "changed", phases, name);
        return result;
    }
} // namespace

extern "C" void material_frame(int i) {
    frame = i;
}

bool tc_material_edit_commit(tc_material* draft) {
    static auto publish = next<decltype(&tc_material_edit_commit)>(__func__);
    return trace_commit(draft, publish);
}

const tc_material* tc_material_edit_commit_read(tc_material* draft) {
    static auto publish = next<decltype(&tc_material_edit_commit_read)>(__func__);
    return trace_commit(draft, publish);
}

bool tc_material_set_uniform_in_place(
    tc_material_handle h, size_t index, const char* name, tc_uniform_type type, const void* value) {
    static auto write = next<decltype(&tc_material_set_uniform_in_place)>(__func__);
    if (const int i = frame.load(); i >= 0)
        std::fprintf(stderr, "MAT %d live %s\n", i, name);
    return write(h, index, name, type, value);
}

bool tc_material_set_uniform(tc_material* mat, const char* name, tc_uniform_type type, const void* value) {
    static auto write = next<decltype(&tc_material_set_uniform)>(__func__);
    if (const int i = frame.load(); i >= 0 && mat && mat->_edit)
        std::fprintf(stderr, "MAT %d draft %s %s\n", i, name, mat->header.name ? mat->header.name : mat->header.uuid);
    return write(mat, name, type, value);
}

size_t tc_material_set_texture(tc_material* mat, const char* name, tc_texture_handle texture) {
    static auto write = next<decltype(&tc_material_set_texture)>(__func__);
    if (const int i = frame.load(); i >= 0 && mat)
        std::fprintf(stderr, "MAT %d texture %s %s\n", i, name, mat->header.name ? mat->header.name : mat->header.uuid);
    return write(mat, name, texture);
}

bool termin::set_render_item_inline_uniform(tc_render_item& item, const char* name, const void* data, uint32_t size) {
    static auto write = next<decltype(&termin::set_render_item_inline_uniform)>(
        "_ZN6termin30set_render_item_inline_uniformER14tc_render_itemPKcPKvj");
    if (const int i = frame.load(); i >= 0)
        std::fprintf(stderr, "MAT %d draw %s %u\n", i, name, size);
    return write(item, name, data, size);
}

std::span<const uint8_t> termin::pack_material_phase_uniforms(const tc_material_phase* phase,
                                                              const tc_shader* shader,
                                                              tgfx::FrameDataCache& cache) {
    static auto pack = next<decltype(&termin::pack_material_phase_uniforms)>(
        "_ZN6termin28pack_material_phase_uniformsEPK17tc_material_phasePK9tc_shaderRN4tgfx14FrameDataCacheE");
    auto result = pack(phase, shader, cache);
    if (const int i = frame.load(); i >= 0) {
        const auto* owner = phase ? phase->owner_version : nullptr;
        std::fprintf(stderr,
                     "MAT %d pack %zu %s\n",
                     i,
                     result.size(),
                     owner && owner->header.name ? owner->header.name : "<anonymous>");
    }
    return result;
}
