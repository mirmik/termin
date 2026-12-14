#pragma once

#include <termin/render/texture_upload_selection.hpp>
#include <tgfx2/tc_texture_transfer.hpp>
#include <exception>

namespace termin::engine_detail {
    // Lives on the engine owner, beyond individual requests and sessions.
    // The device owns its queue and keeps submitted batches alive.
    class SceneUploadPoller {
    public:
        struct Watch {
            tgfx::ITcTextureUploadQueue* queue;
            std::weak_ptr<const void> lifetime;
            std::exception_ptr failure;
        };

        std::shared_ptr<Watch> watch(tgfx::IRenderDevice& device, tgfx::ITcTextureUploadQueue& queue);
        void poll();
        bool pending() const { return !queues_.empty(); }

    private:
        std::vector<std::shared_ptr<Watch>> queues_;
    };

    class SceneTexturePreparation {
        using Roots = std::span<const tc_graphics_resource>;
        using Queue = tgfx::ITcTextureUploadQueue;

    public:
        void select(tgfx::IRenderDevice* device, Roots roots);
        bool pending() const { return !active_.empty() || (queue_ && next_ != sources_.end()); }
        bool advance(tgfx::IRenderDevice* device, SceneUploadPoller& poller, Roots roots, bool cpu_done);

    private:
        Queue* queue_ = nullptr;
        std::weak_ptr<const void> lifetime_;
        std::shared_ptr<SceneUploadPoller::Watch> watch_;
        TextureUploadSelection sources_;
        TextureUploadSelection::const_iterator next_;
        std::vector<tgfx::TcTextureTransfer> active_;
    };
} // namespace termin::engine_detail
