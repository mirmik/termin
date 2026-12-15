#include "tgfx2/tc_mesh_buffer_cache.hpp"

#include <algorithm>
#include <limits>
#include <mutex>
#include <span>
#include <stdexcept>
#include <unordered_map>

#include "tgfx2/i_render_device.hpp"
#include "tgfx2/tc_mesh_transfer.hpp"
#include <tcbase/tc_log.h>
#include <tgfx/tgfx_mesh_handle.hpp>

namespace tgfx {

    TcMeshBufferInfo describe_mesh_buffers(const tc_mesh* mesh) {
        const uint32_t version = tc_mesh_buffer_version(mesh);
        if (!version || !mesh->vertices || !mesh->vertex_count || !mesh->indices || !mesh->index_count ||
            !mesh->layout.stride)
            return {};
        constexpr auto limit = std::numeric_limits<size_t>::max();
        if (mesh->vertex_count > limit / mesh->layout.stride)
            return {};
        const auto vertices = tc_mesh_vertices_size(mesh);
        if (mesh->index_count > (limit - vertices) / sizeof(uint32_t))
            return {};
        return {{mesh->handle.index, mesh->handle.generation, version}, vertices, tc_mesh_indices_size(mesh)};
    }

    namespace {
        using Buffers = TcMeshBufferCache::Buffers;

        void release(IRenderDevice& device, Buffers buffers) {
            if (buffers.first)
                device.destroy(buffers.first);
            if (buffers.second)
                device.destroy(buffers.second);
        }

    } // namespace

    struct TcMeshBufferCache::PendingBuffers {
        enum class Path {
            Frame,
            Upload
        };
        IRenderDevice& device;
        std::weak_ptr<const void> lifetime;
        Path path;
        Buffers buffers{};

        PendingBuffers(IRenderDevice& device, Path path)
            : device(device),
              lifetime(device.lifetime_token()),
              path(path) {}
        PendingBuffers(const PendingBuffers&) = delete;
        PendingBuffers& operator=(const PendingBuffers&) = delete;
        ~PendingBuffers() {
            discard();
        }

        bool allocate(const TcMeshBufferInfo& info, const tc_mesh& mesh) {
            const BufferDesc vertices{info.vertex_bytes, BufferUsage::Vertex | BufferUsage::CopyDst};
            const BufferDesc indices{info.index_bytes, BufferUsage::Index | BufferUsage::CopyDst};
            auto& [vbo, ibo] = buffers;
            if (path == Path::Upload) {
                device.create_upload_buffers(vertices, indices, buffers);
            } else {
                vbo = device.create_buffer(vertices);
                if (vbo)
                    ibo = device.create_buffer(indices);
            }
            if (!vbo) {
                tc_log_error("TcMeshBufferCache: vertex allocation failed for '%s'", mesh.header.uuid);
                return false;
            }
            if (!ibo) {
                tc_log_error("TcMeshBufferCache: index allocation failed for '%s'", mesh.header.uuid);
                return false;
            }
            return true;
        }

        void discard() {
            if (lifetime.expired())
                return;
            const auto pair = std::exchange(buffers, {});
            if (path == Path::Frame)
                return release(device, pair);
            if (pair.first)
                device.discard_upload_buffer(pair.first);
            if (pair.second)
                device.discard_upload_buffer(pair.second);
        }
    };

    struct TcMeshBufferCache::Impl {
        using Key = TcMeshBufferKey;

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

        Buffers find(Key key) {
            std::lock_guard lock(mutex);
            auto it = entries.find(key);
            return it == entries.end() ? Buffers{} : it->second.buffers;
        }

        Buffers publish(Key key, PendingBuffers& pending) {
            std::lock_guard lock(mutex);
            auto [it, inserted] = entries.try_emplace(key, Entry{pending.buffers});
            if (inserted)
                pending.buffers = {};
            return it->second.buffers;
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

    TcMeshBufferCache::Buffers TcMeshBufferCache::ensure(IRenderDevice& device, const tc_mesh* mesh) {
        const auto info = describe_mesh_buffers(mesh);
        if (!info) {
            tc_log_error("TcMeshBufferCache: expected a retained mesh version with indexed CPU geometry");
            return {};
        }
        if (auto hit = impl_->find(info.key); hit.first)
            return hit;

        PendingBuffers pending(device, PendingBuffers::Path::Frame);
        if (!pending.allocate(info, *mesh))
            return {};
        auto [vbo, ibo] = pending.buffers;
        device.upload_buffer(vbo, {static_cast<const uint8_t*>(mesh->vertices), info.vertex_bytes});
        device.upload_buffer(ibo, {reinterpret_cast<const uint8_t*>(mesh->indices), info.index_bytes});
        return impl_->publish(info.key, pending);
    }

    struct TcMeshTransfer::State {
        TcMeshBufferCache& cache;
        termin::TcMeshRead source;
        TcMeshBufferInfo info;
        TcMeshBufferCache::PendingBuffers pending;
        size_t cursor = 0;
        size_t outstanding = 0;
        bool failed = false;

        State(TcMeshBufferCache& owner, IRenderDevice& device, const tc_mesh* mesh, TcMeshBufferInfo info)
            : cache(owner),
              source(termin::TcMeshRead::retain(mesh)),
              info(info),
              pending(device, TcMeshBufferCache::PendingBuffers::Path::Upload) {
            if (!source)
                throw std::runtime_error("cannot retain mesh version");
        }
    };

    TcMeshTransferStatus TcMeshTransfer::status() const {
        if (!state_ || state_->failed || state_->pending.lifetime.expired())
            return TcMeshTransferStatus::Failed;
        if (state_->cursor < state_->info.size_bytes())
            return TcMeshTransferStatus::Recording;
        return state_->outstanding ? TcMeshTransferStatus::Waiting : TcMeshTransferStatus::Complete;
    }

    TcMeshTransfer TcMeshBufferCache::begin_upload(IRenderDevice& device, const tc_mesh* mesh) {
        const auto info = describe_mesh_buffers(mesh);
        if (!info) {
            tc_log_error("TcMeshBufferCache: upload requires retained indexed CPU geometry");
            return {};
        }
        try {
            TcMeshTransfer transfer;
            transfer.state_ = std::make_shared<TcMeshTransfer::State>(*this, device, mesh, info);
            auto& state = *transfer.state_;
            if (impl_->find(info.key).first)
                state.cursor = info.size_bytes();
            else if (!state.pending.allocate(info, *mesh))
                return {};
            return transfer;
        } catch (const std::exception& e) {
            tc_log_error("TcMeshBufferCache: cannot begin upload for '%s': %s", mesh->header.uuid, e.what());
            return {};
        }
    }

    TcMeshBufferCache::Buffers TcMeshBufferCache::publish(TcMeshTransfer& transfer) {
        if (transfer.status() != TcMeshTransferStatus::Complete || &transfer.state_->cache != this) {
            tc_log_error("TcMeshBufferCache: cannot publish an incomplete or foreign transfer");
            return {};
        }
        auto& state = *transfer.state_;
        try {
            if (!state.pending.buffers.first) {
                if (auto hit = impl_->find(state.info.key); hit.first)
                    return hit;
                throw std::runtime_error("cached buffers were invalidated");
            }
            auto result = impl_->publish(state.info.key, state.pending);
            state.pending.discard(); // A synchronous ensure may have won.
            return result;
        } catch (const std::exception& e) {
            state.failed = true;
            state.pending.discard();
            tc_log_error("TcMeshBufferCache: cannot publish '%s': %s", state.source->header.uuid, e.what());
            return {};
        }
    }

    TcMeshUploadBatch::TcMeshUploadBatch(IRenderDevice& device, size_t capacity, size_t max_copy_bytes)
        : device_(device),
          capacity_(capacity),
          max_copy_bytes_(max_copy_bytes) {
        if (std::min(capacity, max_copy_bytes) < sizeof(uint32_t)) {
            tc_log_error("TcMeshUploadBatch: limits must fit at least one index");
            throw std::invalid_argument("TcMeshUploadBatch: limits must fit at least one index");
        }
    }

    TcMeshUploadBatch::~TcMeshUploadBatch() {
        if (!entries_.empty())
            finish(false);
    }

    TcMeshUploadBatch::Result TcMeshUploadBatch::append(TcMeshTransfer& transfer, size_t staging_prefix) {
        if (transfer.status() != TcMeshTransferStatus::Recording || &transfer.state_->pending.device != &device_) {
            tc_log_error("TcMeshUploadBatch: expected a recording transfer from this device");
            return Result::Failed;
        }
        auto& state = *transfer.state_;
        const auto& info = state.info;
        const bool vertices = state.cursor < info.vertex_bytes;
        const size_t destination_offset = vertices ? state.cursor : state.cursor - info.vertex_bytes;
        const size_t remaining = (vertices ? info.vertex_bytes : info.index_bytes) - destination_offset;

        // Keep staging and interior destination offsets word-aligned, without
        // rounding up past capacity or reading beyond a final partial word.
        constexpr size_t word = sizeof(uint32_t);
        const size_t start = std::max(used_, staging_prefix);
        const size_t padding = (word - start % word) % word;
        if (start > capacity_ || padding > capacity_ - start)
            return Result::Full;
        const size_t offset = start + padding;
        size_t bytes = std::min({remaining, capacity_ - offset, max_copy_bytes_});
        if (bytes < remaining)
            bytes -= bytes % word;
        if (!bytes)
            return Result::Full;

        const auto [vbo, ibo] = state.pending.buffers;
        const auto* data = vertices ? static_cast<const uint8_t*>(state.source->vertices)
                                    : reinterpret_cast<const uint8_t*>(state.source->indices);
        TcMeshBufferCopy copy{vertices ? vbo : ibo, destination_offset, offset, {data + destination_offset, bytes}};
        entries_.push_back({transfer.state_, copy});
        ++state.outstanding;
        state.cursor += bytes;
        used_ = offset + bytes;
        return Result::Recorded;
    }

    void TcMeshUploadBatch::finish(bool success) {
        for (auto& entry : entries_) {
            auto& state = *entry.state;
            if (!success && !state.failed) {
                state.failed = true;
                tc_log_error("TcMeshUploadBatch: discarded upload for '%s'", state.source->header.uuid);
            }
            if (--state.outstanding == 0 && state.failed)
                state.pending.discard();
        }
        entries_.clear();
        used_ = 0;
    }

    void TcMeshBufferCache::collect(IRenderDevice& device) {
        for (;;) {
            Buffers buffers;
            {
                std::lock_guard lock(impl_->mutex);
                if (!impl_->retired)
                    return;
                auto it = impl_->entries.find(*impl_->retired);
                impl_->retired = it->second.next;
                buffers = it->second.buffers;
                impl_->entries.erase(it);
            }
            release(device, buffers);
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
            release(device, entry.buffers);
    }

} // namespace tgfx
