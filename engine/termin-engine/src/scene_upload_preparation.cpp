#include "scene_upload_preparation.hpp"

#include <tcbase/profiler_scope.hpp>
#include <tcbase/tc_log.h>
#include <tgfx2/i_render_device.hpp>
#include <stdexcept>

namespace termin::engine_detail {
    std::shared_ptr<SceneUploadPoller::Watch> SceneUploadPoller::watch(
        tgfx::IRenderDevice& device, tgfx::ITcUploadQueue& queue) {
        for (auto& entry : queues_)
            if (entry->queue == &queue && !entry->lifetime.expired()) return entry;
        return queues_.emplace_back(std::make_shared<Watch>(Watch{&queue, device.lifetime_token(), {}}));
    }

    void SceneUploadPoller::poll() {
        if (queues_.empty()) return;
        const tc::ProfilerScope scope("Scene upload poll", tc_profiler_enabled());
        std::erase_if(queues_, [](auto& entry) {
            if (entry->lifetime.expired()) return true;
            try {
                entry->queue->poll();
                const auto stats = entry->queue->stats();
                return !stats.in_flight && !stats.allocating;
            } catch (...) {
                entry->failure = std::current_exception();
                tc_log_error("[EngineCore] Upload queue poll failed");
                return true; // Terminal device failure. Do not retry on every tick.
            }
        });
    }

    void SceneUploadPreparation::select_textures(tgfx::IRenderDevice* device, Roots roots) {
        queue_ = device ? device->upload_queue() : nullptr;
        if (!queue_) return;
        lifetime_ = device->lifetime_token();
        const tc::ProfilerScope scope("Scene texture selection", tc_profiler_enabled());
        textures_.select(collect_texture_uploads(roots));
    }

    void SceneUploadPreparation::select_meshes(std::span<const TcMeshRead> meshes) {
        if (!queue_) return;
        const tc::ProfilerScope scope("Scene mesh upload selection", tc_profiler_enabled());
        meshes_.select(collect_mesh_uploads(meshes));
    }

    bool SceneUploadPreparation::publish(tgfx::TcTextureTransfer& transfer) {
        const auto status = transfer.status();
        if (status == tgfx::TcTextureTransferStatus::Failed) throw std::runtime_error("texture upload failed");
        if (status != tgfx::TcTextureTransferStatus::Complete) return false;
        if (!queue_->publish(transfer)) throw std::runtime_error("texture publication failed");
        return true;
    }

    bool SceneUploadPreparation::publish(tgfx::TcMeshTransfer& transfer) {
        const auto status = transfer.status();
        if (status == tgfx::TcMeshTransferStatus::Failed) throw std::runtime_error("mesh upload failed");
        if (status != tgfx::TcMeshTransferStatus::Complete) return false;
        const auto [vbo, ibo] = queue_->publish(transfer);
        if (!vbo || !ibo) throw std::runtime_error("mesh publication failed");
        return true;
    }

    bool SceneUploadPreparation::advance(tgfx::IRenderDevice* device, SceneUploadPoller& poller,
                                         tc_scene_handle scene, Roots roots, bool cpu_done, MeshPolicy policy) {
        if (!queue_) return cpu_done;
        if (lifetime_.expired() || !device || device->upload_queue() != queue_)
            throw std::runtime_error("render device changed during resource upload");
        if (watch_ && watch_->failure) std::rethrow_exception(watch_->failure);

        const tc::ProfilerScope scope("Scene resource upload", tc_profiler_enabled());
        preload_ = policy == MeshPolicy::Preload;
        std::erase_if(textures_.active, [&](auto& t) { return publish(t); });
        std::erase_if(meshes_.active, [&](auto& t) { return publish(t); });

        constexpr size_t max_operations = 32;
        const auto deadline = Queue::Clock::now() + std::chrono::milliseconds(2);
        size_t remaining = max_operations;
        auto recording = [&] { return textures_.recording() || meshes_.recording(); };
        auto prepare_group = [&](auto& group, size_t allocations, size_t max_active) {
            // Reserve enough operations for both buffers before beginning
            // a mesh. A cache hit needs neither allocation nor copy.
            while (group.next != group.sources.end() && remaining >= allocations && group.active.size() < max_active &&
                   textures_.active.size() + meshes_.active.size() < max_operations &&
                   Queue::Clock::now() < deadline) {
                auto transfer = queue_->begin(group.next->second.get());
                ++group.next;
                if (publish(transfer)) continue;
                group.active.push_back(std::move(transfer));
                remaining -= allocations;
            }
        };
        auto prepare = [&] {
            prepare_group(textures_, 1, max_operations);
            if (preload_)
                prepare_group(meshes_, 2, max_operations);
            else if (policy == MeshPolicy::PipelinesPending && !textures_.pending())
                prepare_group(meshes_, 2, 1);
        };
        // Copy ready data before spending a tick on a slow device allocation.
        const bool copy_first = recording();
        if (!copy_first) prepare();
        // Both slots share this tick's time and operations. No polling between submits.
        for (unsigned packet = 0; packet < 2 && remaining && Queue::Clock::now() < deadline; ++packet) {
            if (!recording()) break;
            watch_ = poller.watch(*device, *queue_);
            const auto before = queue_->stats().copies;
            const auto result = queue_->submit(textures_.active, meshes_.active, remaining, deadline);
            if (result == Queue::Result::Failed)
                throw std::runtime_error("resource upload submission failed");
            if (result != Queue::Result::Submitted) return false;
            const auto copies = queue_->stats().copies - before;
            if (!copies || copies >= remaining) return false;
            remaining -= static_cast<size_t>(copies);
        }
        if (copy_first) prepare();
        // A direct switch drains the single pair already in flight. Never
        // abandon half a pair and upload it again on the first draw.
        if (!cpu_done || pending()) return false;

        // Material slots, mesh buffers and derived UV bindings can change
        // independently of the roots while the worker and queue are active.
        textures_.select(collect_texture_uploads(roots));
        select_meshes(collect_scene_meshes(scene, roots));
        return !pending();
    }
} // namespace termin::engine_detail
