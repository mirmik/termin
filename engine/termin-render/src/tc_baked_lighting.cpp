#include <termin/render/baked_lighting.hpp>
#include <termin/render/lighting_pixels.hpp>

#include "tc_baked_lighting_file.h"
#include <tcbase/sha256.hpp>
#include <tcbase/tc_log.h>
#include <tcbase/tc_resource_load.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>

// The file reader and the programmatic constructor produce the same owned
// arrays. The derived atlas cache never modifies the published samples.
struct tc_baked_lighting {
    tc_baked_lighting_file content{};
    const tc_resource_snapshot* snapshot = nullptr;
    mutable std::mutex pixels_mutex;
    mutable std::shared_ptr<const termin::LightingPixels> pixels;

    ~tc_baked_lighting() {
        tc_baked_lighting_file_free(&content);
    }
};

namespace termin {
    std::shared_ptr<const LightingPixels> prepared_lighting_pixels(const tc_baked_lighting* version, uint32_t limit) {
        if (!version)
            return {};
        std::lock_guard lock(version->pixels_mutex);
        const auto& pixels = version->pixels;
        return pixels && pixels->limit == limit ? pixels : nullptr;
    }

    bool prepare_lighting_pixels(const tc_baked_lighting* version, uint32_t limit, std::stop_token stop) {
        if (stop.stop_requested())
            return false;
        if (!version || prepared_lighting_pixels(version, limit))
            return true;
        const auto* field = tc_baked_lighting_field(version);
        auto pixels = std::make_shared<LightingPixels>();
        pixels->limit = limit;
        if (!pack_sky_visibility(field, limit, *pixels, stop) ||
            (field->lightmap && !pack_lightmap(*field, limit, *pixels, stop)) || stop.stop_requested())
            return false;
        // Never hold the mutex during packing or destruction of an old atlas.
        std::shared_ptr<const LightingPixels> ready = std::move(pixels);
        std::lock_guard lock(version->pixels_mutex);
        if (!version->pixels || version->pixels->limit != limit)
            version->pixels.swap(ready);
        return true;
    }
} // namespace termin

namespace {
    std::atomic<tc_resource_store*> store{nullptr};
    std::mutex init_mutex;
    uint64_t provider_token = 0;
    tc_pool_generation_epoch epoch{};
    // GPU caches outlive records and may see versions from multiple store epochs.
    std::atomic<uint64_t> next_revision{1};

    bool valid_grid(const tc_sky_visibility& field) {
        const size_t planes = field.sh ? 4 : 1;
        if (!field.values || !field.size_x || !field.size_y || !field.size_z || (field.indirect && field.sh) ||
            field.size_z > (4096u / field.size_x) * (4096u / field.size_y) / planes || !std::isfinite(field.spacing) ||
            field.spacing <= 0 || !std::isfinite(field.origin[0]) || !std::isfinite(field.origin[1]) ||
            !std::isfinite(field.origin[2]))
            return false;
        const float* samples = field.sh ? field.sh : field.indirect;
        if (samples) {
            const size_t stride = planes * 3;
            const size_t count = size_t(field.size_x) * field.size_y * field.size_z * stride;
            for (size_t i = 0; i < count; ++i)
                if (!std::isfinite(samples[i]) || (i % stride < 3 && samples[i] < 0))
                    return false;
        }
        return tc_baked_lighting_valid_bsp(&field);
    }

    bool valid_field(const tc_sky_visibility& field) {
        termin::ProbeAtlasLayout layout{};
        if (!valid_grid(field) || (field.volumes != nullptr) != (field.volume_count != 0) ||
            (field.volume_count && (!field.sh || !field.bsp_roots || !termin::plan_probe_atlas(field, 4096, layout))))
            return false;
        for (uint32_t i = 0; i < field.volume_count; ++i) {
            const auto& volume = field.volumes[i];
            const auto& g = volume.grid;
            if (!g.sh || !g.bsp_roots || g.volumes || g.volume_count || g.lightmap || g.lightmap_width ||
                g.lightmap_height || !valid_grid(g) || !tc_baked_lighting_valid_volume_bounds(&volume) ||
                (i && field.volumes[i - 1].grid.spacing > g.spacing))
                return false;
        }
        if (!field.lightmap)
            return !field.lightmap_width && !field.lightmap_height;
        if (!field.sh || !field.lightmap_width || field.lightmap_width > 4096 || !field.lightmap_height ||
            field.lightmap_height > 4096)
            return false;
        const size_t count = size_t(field.lightmap_width) * field.lightmap_height * 4;
        for (size_t i = 0; i < count; ++i) {
            const float v = field.lightmap[i];
            if (!std::isfinite(v) || v < 0 || (i % 4 == 0 && v > 1))
                return false;
        }
        return true;
    }

    bool valid_input(const tc_sky_visibility& field, const tc_lightmap_binding* bindings, size_t count) {
        if ((field.lightmap != nullptr) != (count != 0) || (count && !bindings) || !valid_field(field))
            return false;
        // The serialized layout supports at most four million triangles.
        size_t remaining = 4194304u * 3;
        for (size_t i = 0; i < count; ++i) {
            const auto& binding = bindings[i];
            if (!binding.entity_uuid || !*binding.entity_uuid || !binding.uvs || !binding.corner_count ||
                binding.corner_count % 3 || binding.corner_count > remaining)
                return false;
            remaining -= binding.corner_count;
            for (size_t j = 0; j < binding.corner_count * 2; ++j)
                if (!(binding.uvs[j] >= 0 && binding.uvs[j] <= 1))
                    return false;
        }
        return true;
    }

    template <class T> T* duplicate(const T* values, size_t count) {
        if (!values)
            return nullptr;
        auto* result = static_cast<T*>(std::malloc(count * sizeof(T)));
        if (result)
            std::memcpy(result, values, count * sizeof(T));
        return result;
    }

    bool copy_grid(tc_sky_visibility& dst, const tc_sky_visibility& field) {
        const size_t n = size_t(field.size_x) * field.size_y * field.size_z;
        dst = field;
        dst.volumes = nullptr;
        dst.volume_count = 0;
        dst.lightmap = nullptr;
        dst.values = duplicate(field.values, n);
        dst.indirect = duplicate(field.indirect, 3 * n);
        dst.sh = duplicate(field.sh, 12 * n);
        dst.bsp_roots = duplicate(field.bsp_roots, n);
        dst.bsp_nodes = duplicate(field.bsp_nodes, field.bsp_node_count);
        return dst.values && (!field.indirect || dst.indirect) && (!field.sh || dst.sh) &&
               (!field.bsp_roots || dst.bsp_roots) && (!field.bsp_nodes || dst.bsp_nodes);
    }

    // Only the explicit in-memory API borrows caller buffers and must copy.
    bool copy_input(tc_baked_lighting_file& out,
                    const tc_sky_visibility& field,
                    const tc_lightmap_binding* bindings,
                    size_t count) {
        if (!copy_grid(out.field, field))
            return false;
        if (field.volume_count) {
            auto* volumes = static_cast<tc_probe_volume*>(std::calloc(field.volume_count, sizeof(tc_probe_volume)));
            if (!volumes)
                return false;
            out.field.volumes = volumes;
            for (uint32_t i = 0; i < field.volume_count; ++i) {
                volumes[i] = field.volumes[i];
                ++out.field.volume_count;
                if (!copy_grid(volumes[i].grid, field.volumes[i].grid))
                    return false;
            }
        }
        out.field.lightmap = duplicate(field.lightmap, size_t(field.lightmap_width) * field.lightmap_height * 4);
        if (field.lightmap && !out.field.lightmap)
            return false;
        if (!count)
            return true;
        out.bindings = static_cast<tc_lightmap_binding*>(std::calloc(count, sizeof(tc_lightmap_binding)));
        if (!out.bindings)
            return false;
        for (size_t i = 0; i < count; ++i) {
            const auto& src = bindings[i];
            auto& dst = out.bindings[out.binding_count++];
            dst.entity_uuid = duplicate(src.entity_uuid, std::strlen(src.entity_uuid) + 1);
            dst.uvs = duplicate(src.uvs, src.corner_count * 2);
            dst.corner_count = src.corner_count;
            if (!dst.entity_uuid || !dst.uvs)
                return false;
        }
        auto* start = out.bindings;
        std::sort(start, start + out.binding_count, [](const auto& a, const auto& b) {
            return std::strcmp(a.entity_uuid, b.entity_uuid) < 0;
        });
        for (size_t i = 1; i < out.binding_count; ++i) {
            if (!std::strcmp(start[i - 1].entity_uuid, start[i].entity_uuid)) {
                tc_log_error("[BakedLighting] Duplicate receiver %s", start[i].entity_uuid);
                return false;
            }
        }
        return true;
    }

    void dispose(void* data) {
        delete static_cast<tc_baked_lighting*>(data);
    }

    bool publish(tc_resource_store* resources, tc_handle handle, uint64_t expected, tc_baked_lighting* data) {
        data->content.field.revision = next_revision.fetch_add(1, std::memory_order_relaxed);
        return tc_resource_store_publish_named(resources, handle, expected, data, nullptr, &data->snapshot);
    }

    void* prepare_file(const tc_resource_load_context* context, void*) {
        tc_resource_record_info info{};
        const tc_resource_snapshot* old = nullptr;
        if (!tc_resource_store_read_info(context->store, context->handle, &info, &old))
            return nullptr;
        auto previous =
            termin::BakedLightingRead::adopt(static_cast<const tc_baked_lighting*>(tc_resource_snapshot_data(old)));
        auto data = std::unique_ptr<tc_baked_lighting>(new (std::nothrow) tc_baked_lighting);
        if (!data) {
            tc_log_error("[BakedLighting] Cannot allocate file data");
            return nullptr;
        }
        // The decoder validates array values and orders bindings while reading.
        if (!tc_baked_lighting_file_read(
                info.name, &data->content, previous ? previous.get()->content.digest : nullptr))
            return nullptr;
        return data.release();
    }

    bool commit_file(const tc_resource_load_context* context, void* candidate, void*) {
        auto* data = static_cast<tc_baked_lighting*>(candidate);
        // An unchanged file produces an empty result. Keep the existing revision.
        if (!data->content.field.values) {
            delete data;
            return true;
        }
        return publish(context->store, context->handle, context->expected_version, data);
    }

    tc_resource_store* registry() {
        auto* current = store.load();
        if (current)
            return current;
        std::lock_guard lock(init_mutex);
        if (!store) {
            current = tc_resource_store_create(&epoch, dispose);
            if (!current) {
                tc_log_error("[BakedLighting] Cannot initialize storage");
                return nullptr;
            }
            tc_resource_load_provider provider{};
            provider.prepare = prepare_file;
            provider.commit = commit_file;
            provider.discard = [](void* data, void*) {
                dispose(data);
            };
            provider_token = tc_resource_load_register(current, provider);
            if (!provider_token) {
                tc_resource_store_close(current);
                return nullptr;
            }
            store = current;
        }
        return store.load();
    }

    tc_handle load(tc_resource_store* resources, const char* path, bool& missing) {
        const auto source =
            std::filesystem::absolute(std::filesystem::path(reinterpret_cast<const char8_t*>(path))).lexically_normal();
        // Missing sidecars are normal. Avoid a declaration and a failed loader
        // request for every unbaked scene.
        if (!std::filesystem::exists(source)) {
            missing = true;
            return TC_HANDLE_INVALID;
        }
        const auto absolute = source.generic_u8string();
        const auto* utf8 = reinterpret_cast<const char*>(absolute.c_str());
        // A private key for the path, independent of the scene UUID and of
        // changes to the file contents. No public catalog or lookup by path.
        auto key = tc::sha256_hex({reinterpret_cast<const uint8_t*>(utf8), absolute.size()});
        key.resize(TC_UUID_SIZE - 1);
        auto owner = termin::BakedLighting::adopt(tc_resource_store_declare_named(resources, key.c_str(), utf8, false));
        if (tc_handle_is_invalid(owner.handle))
            return TC_HANDLE_INVALID;

        // Only this synchronous root operation waits. Scene attachment and frame
        // collection read an already selected version and never request I/O.
        tc_resource_load_ticket* pending = nullptr;
        auto result = tc_resource_load_request(resources, owner.handle, TC_LOAD_RELOAD, nullptr, &pending);
        if (result == TC_LOAD_PENDING) {
            result = tc_resource_load_wait(pending);
            tc_resource_load_release(pending);
        }
        if (result != TC_LOAD_LOADED) {
            missing = result == TC_LOAD_FAILED && !std::filesystem::exists(source);
            if (!missing)
                tc_log_error("[BakedLighting] Failed to load %s (status %d)", utf8, int(result));
            return TC_HANDLE_INVALID;
        }
        return std::exchange(owner.handle, TC_HANDLE_INVALID);
    }
} // namespace

void tc_baked_lighting_init() {
    registry();
}

void tc_baked_lighting_shutdown() {
    auto* closing = store.exchange(nullptr);
    if (closing) {
        tc_resource_load_unregister(std::exchange(provider_token, 0));
        tc_resource_store_close(closing);
    }
}

tc_baked_lighting_handle tc_baked_lighting_load_file(const char* path, bool* missing) {
    bool absent = false;
    if (missing)
        *missing = false;
    try {
        if (path && *path) {
            if (auto* resources = registry()) {
                auto h = load(resources, path, absent);
                if (missing)
                    *missing = absent;
                return h;
            }
        } else {
            tc_log_error("[BakedLighting] Empty path");
        }
    } catch (const std::exception& e) {
        tc_log_error("[BakedLighting] Cannot load %s: %s", path, e.what());
    }
    return TC_HANDLE_INVALID;
}

tc_baked_lighting_handle
tc_baked_lighting_create(const tc_sky_visibility* field, const tc_lightmap_binding* bindings, size_t count) {
    if (!field || !valid_input(*field, bindings, count)) {
        tc_log_error("[BakedLighting] Invalid field or UV bindings");
        return TC_HANDLE_INVALID;
    }
    auto data = std::unique_ptr<tc_baked_lighting>(new (std::nothrow) tc_baked_lighting);
    if (!data || !copy_input(data->content, *field, bindings, count)) {
        tc_log_error("[BakedLighting] Cannot prepare lighting arrays");
        return TC_HANDLE_INVALID;
    }
    char uuid[TC_UUID_SIZE];
    auto* resources = registry();
    if (!resources || !tc_generate_uuid(uuid))
        return TC_HANDLE_INVALID;
    auto h = tc_resource_store_declare_named(resources, uuid, nullptr, true);
    if (tc_handle_is_invalid(h))
        return TC_HANDLE_INVALID;
    if (!publish(resources, h, 0, data.get())) {
        tc_resource_store_release(resources, h);
        return TC_HANDLE_INVALID;
    }
    data.release();
    return h;
}

bool tc_baked_lighting_acquire(tc_baked_lighting_handle handle) {
    auto* resources = store.load();
    return resources && tc_resource_store_acquire(resources, handle);
}

void tc_baked_lighting_release(tc_baked_lighting_handle handle) {
    auto* resources = store.load();
    if (resources && !tc_handle_is_invalid(handle))
        tc_resource_store_release(resources, handle);
}

bool tc_baked_lighting_info(tc_baked_lighting_handle handle, tc_resource_record_info* out) {
    auto* resources = store.load();
    return resources && tc_resource_store_info(resources, handle, out);
}

size_t tc_baked_lighting_count() {
    auto* resources = store.load();
    return resources ? tc_resource_store_count(resources) : 0;
}

void tc_baked_lighting_inspect(tc_baked_lighting_visitor visit, void* user) {
    auto* resources = store.load();
    if (!resources || !visit)
        return;
    size_t count = 0;
    auto* handles = tc_resource_store_handles(resources, &count);
    for (size_t i = 0; i < count; ++i) {
        tc_resource_record_info info{};
        if (tc_resource_store_info(resources, handles[i], &info))
            visit(&info, user);
    }
    tc_resource_store_free_handles(handles);
}

const tc_baked_lighting* tc_baked_lighting_read(tc_baked_lighting_handle handle) {
    auto* resources = store.load();
    return resources ? static_cast<const tc_baked_lighting*>(
                           tc_resource_snapshot_data(tc_resource_store_read(resources, handle)))
                     : nullptr;
}

const tc_baked_lighting* tc_baked_lighting_read_retain(const tc_baked_lighting* data) {
    return data && tc_resource_snapshot_retain(data->snapshot) ? data : nullptr;
}

void tc_baked_lighting_read_release(const tc_baked_lighting* data) {
    if (data)
        tc_resource_snapshot_release(data->snapshot);
}

const tc_sky_visibility* tc_baked_lighting_field(const tc_baked_lighting* data) {
    return data ? &data->content.field : nullptr;
}

const tc_lightmap_binding* tc_baked_lighting_bindings(const tc_baked_lighting* data, size_t* count) {
    if (count)
        *count = data ? data->content.binding_count : 0;
    return data ? data->content.bindings : nullptr;
}
