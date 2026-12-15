#pragma once

#include <termin/render/mesh_upload_selection.hpp>
#include <termin/render/texture_upload_selection.hpp>
#include <tgfx2/tc_upload_queue.hpp>

#include <algorithm>
#include <exception>
#include <memory>
#include <span>
#include <vector>

namespace termin::engine_detail {
    // Lives on the engine owner, beyond individual requests and sessions.
    // The device owns its queue and keeps submitted batches alive.
    class SceneUploadPoller {
    public:
        struct Watch {
            tgfx::ITcUploadQueue* queue;
            std::weak_ptr<const void> lifetime;
            std::exception_ptr failure;
        };

        std::shared_ptr<Watch> watch(tgfx::IRenderDevice& device, tgfx::ITcUploadQueue& queue);
        void poll();
        bool pending() const { return !queues_.empty(); }

    private:
        std::vector<std::shared_ptr<Watch>> queues_;
    };

    class SceneUploadPreparation {
        using Roots = std::span<const tc_graphics_resource>;
        using Queue = tgfx::ITcUploadQueue;

        // Snapshots keep publications alive through the switch, independently
        // of the copy cursor. Only device keys matter on the final comparison.
        template <class Selection, class Transfer> struct Group {
            Group() = default;
            Group(const Group&) = delete; // The cursor may point to this map's end.
            Group& operator=(const Group&) = delete;

            Selection sources;
            typename Selection::const_iterator next = sources.end();
            std::vector<Transfer> active;

            bool pending() const { return !active.empty() || next != sources.end(); }
            bool recording() const {
                return std::ranges::any_of(active, [](const auto& t) {
                    return t.status() == decltype(t.status())::Recording;
                });
            }
            void select(Selection current) {
                if (std::equal(current.begin(), current.end(), sources.begin(), sources.end(),
                               [](const auto& a, const auto& b) { return a.first == b.first; }))
                    return;
                sources = std::move(current);
                next = sources.begin();
            }
        };

    public:
        // A direct switch can use spare ticks during driver pipeline creation.
        // Only an explicit preload promises the complete selection.
        enum class MeshPolicy { Preload, PipelinesPending, FinishOnly };
        void select_textures(tgfx::IRenderDevice* device, Roots roots);
        void select_meshes(std::span<const TcMeshRead> meshes);
        bool pending() const {
            // Unstarted optional pairs must not wake the owner while the
            // shader worker is busy, or hold up a switch once it is ready.
            return textures_.pending() || (preload_ ? meshes_.pending() : !meshes_.active.empty());
        }
        bool advance(tgfx::IRenderDevice* device, SceneUploadPoller& poller, tc_scene_handle scene,
                     Roots roots, bool cpu_done, MeshPolicy policy);

    private:
        bool publish(tgfx::TcTextureTransfer& transfer);
        bool publish(tgfx::TcMeshTransfer& transfer);
        bool preload_ = false;
        Queue* queue_ = nullptr;
        std::weak_ptr<const void> lifetime_;
        std::shared_ptr<SceneUploadPoller::Watch> watch_;
        Group<TextureUploadSelection, tgfx::TcTextureTransfer> textures_;
        Group<MeshUploadSelection, tgfx::TcMeshTransfer> meshes_;
    };
} // namespace termin::engine_detail
