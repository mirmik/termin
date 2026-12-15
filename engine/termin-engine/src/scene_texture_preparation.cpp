#include "scene_texture_preparation.hpp"

#include <tcbase/profiler_scope.hpp>
#include <tcbase/tc_log.h>
#include <tgfx2/i_render_device.hpp>
#include <algorithm>
#include <stdexcept>

namespace termin::engine_detail {
    std::shared_ptr<SceneUploadPoller::Watch> SceneUploadPoller::watch(
        tgfx::IRenderDevice& device, tgfx::ITcTextureUploadQueue& queue) {
        for (auto& entry : queues_)
            if (entry->queue == &queue && !entry->lifetime.expired()) return entry;
        return queues_.emplace_back(std::make_shared<Watch>(Watch{&queue, device.lifetime_token(), {}}));
    }

    void SceneUploadPoller::poll() {
        if (queues_.empty()) return;
        const tc::ProfilerScope scope("Scene texture poll", tc_profiler_enabled());
        std::erase_if(queues_, [](auto& entry) {
            if (entry->lifetime.expired()) return true;
            try {
                entry->queue->poll();
                return entry->queue->stats().in_flight == 0;
            } catch (...) {
                entry->failure = std::current_exception();
                tc_log_error("[EngineCore] Texture upload queue poll failed");
                return true; // Terminal device failure. Do not retry on every tick.
            }
        });
    }

    void SceneTexturePreparation::select(tgfx::IRenderDevice* device, Roots roots) {
        queue_ = device ? device->texture_upload_queue() : nullptr;
        if (!queue_) return;
        lifetime_ = device->lifetime_token();
        const tc::ProfilerScope scope("Scene texture selection", tc_profiler_enabled());
        sources_ = collect_texture_uploads(roots);
        next_ = sources_.begin();
    }

    bool SceneTexturePreparation::advance(tgfx::IRenderDevice* device, SceneUploadPoller& poller,
                                          Roots roots, bool cpu_done) {
        if (!queue_) return cpu_done;
        if (lifetime_.expired() || !device || device->texture_upload_queue() != queue_)
            throw std::runtime_error("render device changed during texture preparation");
        if (watch_ && watch_->failure) std::rethrow_exception(watch_->failure);

        const tc::ProfilerScope scope("Scene texture upload", tc_profiler_enabled());
        using Status = tgfx::TcTextureTransferStatus;
        auto publish = [&](tgfx::TcTextureTransfer& transfer) {
            const auto status = transfer.status();
            if (status == Status::Failed) throw std::runtime_error("texture upload failed");
            if (status != Status::Complete) return false;
            if (!queue_->publish(transfer)) throw std::runtime_error("texture publication failed");
            return true;
        };
        std::erase_if(active_, publish);

        constexpr size_t max_operations = 32;
        const auto deadline = Queue::Clock::now() + std::chrono::milliseconds(2);
        size_t remaining = max_operations;
        // Bound both the lookahead and the number of new allocations. Cache
        // hits consume neither an allocation nor a copy.
        while (next_ != sources_.end() && active_.size() < max_operations && remaining &&
               Queue::Clock::now() < deadline) {
            auto transfer = queue_->begin(next_->second.get());
            ++next_;
            if (publish(transfer)) continue;
            active_.push_back(std::move(transfer));
            --remaining;
        }
        // Fill a second free staging slot only with the time and operations
        // left from this tick. Never poll for space or wait between submits.
        for (unsigned packet = 0; packet < 2 && remaining && Queue::Clock::now() < deadline; ++packet) {
            if (std::none_of(active_.begin(), active_.end(), [](const auto& t) {
                    return t.status() == Status::Recording;
                })) break;
            watch_ = poller.watch(*device, *queue_);
            const auto before = queue_->stats().copies;
            const auto result = queue_->submit(active_, remaining, deadline);
            if (result == Queue::Result::Failed)
                throw std::runtime_error("texture upload submission failed");
            if (result != Queue::Result::Submitted) break;
            const auto copies = queue_->stats().copies - before;
            if (!copies || copies >= remaining) break;
            remaining -= static_cast<size_t>(copies);
        }
        if (pending() || !cpu_done) return false;

        // A material can point at a different image even if the project's
        // root list hasn't changed. Compare device keys, not read addresses.
        auto current = collect_texture_uploads(roots);
        if (std::equal(current.begin(), current.end(), sources_.begin(), sources_.end(),
                       [](const auto& a, const auto& b) { return a.first == b.first; })) return true;
        sources_ = std::move(current);
        next_ = sources_.begin();
        return sources_.empty();
    }
} // namespace termin::engine_detail
