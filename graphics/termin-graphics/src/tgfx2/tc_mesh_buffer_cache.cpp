#include "tgfx2/tc_mesh_buffer_cache.hpp"

#include <mutex>
#include <span>
#include <stdexcept>
#include <unordered_map>

#include "tgfx2/i_render_device.hpp"
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_mesh_registry.h>

namespace tgfx {

    struct TcMeshBufferCache::Impl {
        using Buffers = std::pair<BufferHandle, BufferHandle>;

        struct Key {
            uint32_t index;
            uint32_t generation;
            uint32_t version;

            bool operator==(const Key&) const = default;
        };

        struct Hash {
            size_t operator()(const Key& key) const noexcept {
                size_t hash = key.index;
                hash = hash * 16777619u ^ key.generation;
                return hash * 16777619u ^ key.version;
            }
        };

        struct Entry {
            Buffers buffers;
            const Key* next = nullptr;
        };

        // References to unordered_map nodes remain stable across rehashes.
        // Each buffer pair dies exactly once. Link its node into the pending list
        // without allocating in the hook or queuing uncached assets.
        std::mutex mutex;
        std::unordered_map<Key, Entry, Hash> entries;
        const Key* retired = nullptr;

        static void retire(tc_mesh_handle handle, uint32_t version, void* user) {
            auto& cache = *static_cast<Impl*>(user);
            std::lock_guard lock(cache.mutex);
            auto it = cache.entries.find({handle.index, handle.generation, version});
            if (it != cache.entries.end()) {
                it->second.next = cache.retired;
                cache.retired = &it->first;
            }
        }

        static void release(IRenderDevice& device, Buffers buffers) {
            if (buffers.first)
                device.destroy(buffers.first);
            if (buffers.second)
                device.destroy(buffers.second);
        }
    };

    TcMeshBufferCache::TcMeshBufferCache()
        : impl_(std::make_unique<Impl>()) {
        if (!tc_mesh_registry_add_buffer_destroy_hook(&Impl::retire, impl_.get()))
            throw std::runtime_error("Cannot subscribe to mesh retirement");
    }

    TcMeshBufferCache::~TcMeshBufferCache() {
        // Unsubscribe before the hook target starts destruction.
        tc_mesh_registry_remove_buffer_destroy_hook(&Impl::retire, impl_.get());
    }

    std::pair<BufferHandle, BufferHandle> TcMeshBufferCache::ensure(IRenderDevice& device, const tc_mesh* mesh) {
        const uint32_t buffer_version = tc_mesh_buffer_version(mesh);
        if (!buffer_version || !mesh->vertices || !mesh->vertex_count || !mesh->indices || !mesh->index_count ||
            !mesh->layout.stride) {
            tc_log_error("TcMeshBufferCache: expected a retained mesh version with indexed CPU geometry");
            return {};
        }
        const Impl::Key key{mesh->handle.index, mesh->handle.generation, buffer_version};
        {
            std::lock_guard lock(impl_->mutex);
            auto it = impl_->entries.find(key);
            if (it != impl_->entries.end())
                return it->second.buffers;
        }

        // No cache lock around GPU operations or diagnostics. On failure,
        // including an exception, discard any partially allocated buffers.
        struct Upload {
            IRenderDevice& device;
            Impl::Buffers buffers;
            ~Upload() {
                Impl::release(device, buffers);
            }
        } upload{device, {}};
        auto& [vbo, ebo] = upload.buffers;
        const size_t vertex_bytes = tc_mesh_vertices_size(mesh);
        const size_t index_bytes = tc_mesh_indices_size(mesh);
        vbo = device.create_buffer({vertex_bytes, BufferUsage::Vertex | BufferUsage::CopyDst});
        if (!vbo) {
            tc_log_error("TcMeshBufferCache: vertex allocation failed for '%s'", mesh->header.uuid);
            return {};
        }
        device.upload_buffer(vbo, std::span(static_cast<const uint8_t*>(mesh->vertices), vertex_bytes));
        ebo = device.create_buffer({index_bytes, BufferUsage::Index | BufferUsage::CopyDst});
        if (!ebo) {
            tc_log_error("TcMeshBufferCache: index allocation failed for '%s'", mesh->header.uuid);
            return {};
        }
        device.upload_buffer(ebo, std::span(reinterpret_cast<const uint8_t*>(mesh->indices), index_bytes));

        std::lock_guard lock(impl_->mutex);
        auto [it, inserted] = impl_->entries.emplace(key, Impl::Entry{upload.buffers});
        if (inserted)
            upload.buffers = {};
        return it->second.buffers;
    }

    void TcMeshBufferCache::collect(IRenderDevice& device) {
        for (;;) {
            Impl::Buffers buffers;
            {
                std::lock_guard lock(impl_->mutex);
                if (!impl_->retired)
                    return;
                auto it = impl_->entries.find(*impl_->retired);
                impl_->retired = it->second.next;
                buffers = it->second.buffers;
                impl_->entries.erase(it);
            }
            Impl::release(device, buffers);
        }
    }

    void TcMeshBufferCache::clear(IRenderDevice& device) {
        decltype(impl_->entries) entries;
        {
            std::lock_guard lock(impl_->mutex);
            impl_->entries.swap(entries);
            impl_->retired = nullptr;
        }
        for (const auto& [_, entry] : entries)
            Impl::release(device, entry.buffers);
    }

} // namespace tgfx
