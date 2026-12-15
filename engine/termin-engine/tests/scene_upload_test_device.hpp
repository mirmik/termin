#pragma once

#include "texture_test_device.hpp"
#include <tgfx/resources/tc_texture_registry.h>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx2/tc_dependency_retirements.hpp>
#include <tgfx2/tc_upload_queue.hpp>

namespace {
    struct DelayedUploadDevice final : TextureTestDevice, tgfx::ITcUploadQueue {
        tgfx::TcTextureCache cache;
        tgfx::TcMeshBufferCache mesh_cache;
        tgfx::TcDependencyRetirements retirements;
        // Tiny slots let a small test image exercise multiple packets.
        tgfx::TcTextureUploadBatch first{*this, 64, 4, 4}, second{*this, 64, 4, 4};
        tgfx::TcMeshUploadBatch first_buffers{*this, 1 << 20, 1 << 18}, second_buffers{*this, 1 << 20, 1 << 18};
        tgfx::TcUploadStats counters;
        std::vector<size_t> limits;
        std::vector<Clock::time_point> deadlines;
        bool enabled = true, signal = false, reject = false, lost = false, reject_mesh = false;
        uint32_t buffers = 0, discarded = 0, mesh_publications = 0;
        int publications = 0, polls = 0, presents = 0, waits = 0;

        ~DelayedUploadDevice() override {
            cache.clear(*this);
            mesh_cache.clear(*this);
        }
        tgfx::BufferHandle create_buffer(const tgfx::BufferDesc&) override { return {++buffers}; }
        void destroy(tgfx::BufferHandle) override { ++discarded; }
        ITcUploadQueue* upload_queue() override { return enabled ? this : nullptr; }
        void wait_idle() override { ++waits; }
        void present() override { ++presents; }

        tgfx::TcTextureTransfer begin(const tc_texture* source) override {
            return cache.begin_upload(*this, source);
        }
        tgfx::TcMeshTransfer begin(const tc_mesh* source) override {
            return mesh_cache.begin_upload(*this, source);
        }
        tgfx::TcMeshBufferCache::Buffers publish(tgfx::TcMeshTransfer& transfer) override {
            if (reject_mesh) return {};
            ++mesh_publications;
            return mesh_cache.publish(transfer);
        }
        Result submit(std::span<tgfx::TcTextureTransfer> transfers, std::span<tgfx::TcMeshTransfer> meshes,
                      size_t limit, Clock::time_point deadline) override {
            CHECK(deadline != Clock::time_point::max());
            CHECK(limit <= 32);
            if (reject) return Result::Failed;
            if (counters.allocating) return Result::Idle;
            if (counters.in_flight == 2) return Result::Busy;
            limits.push_back(limit);
            deadlines.push_back(deadline);
            auto& batch = counters.in_flight ? second : first;
            for (auto& transfer : transfers) {
                while (transfer.status() == tgfx::TcTextureTransferStatus::Recording && batch.count() < limit) {
                    const auto result = batch.append(transfer);
                    if (result == tgfx::TcTextureUploadBatch::Result::Failed) return Result::Failed;
                    if (result == tgfx::TcTextureUploadBatch::Result::Full) break;
                }
                if (transfer.status() == tgfx::TcTextureTransferStatus::Recording) break;
            }
            auto& ranges = counters.in_flight ? second_buffers : first_buffers;
            for (auto& mesh : meshes) {
                while (mesh.status() == tgfx::TcMeshTransferStatus::Recording &&
                       batch.count() + ranges.count() < limit) {
                    auto result = ranges.append(mesh, batch.size_bytes());
                    if (result == tgfx::TcMeshUploadBatch::Result::Failed) return Result::Failed;
                    if (result == tgfx::TcMeshUploadBatch::Result::Full) break;
                    counters.mesh_bytes += ranges.copy(ranges.count() - 1).bytes.size();
                }
                if (mesh.status() == tgfx::TcMeshTransferStatus::Recording) break;
            }
            if (!batch.count() && !ranges.count()) return Result::Idle;
            ++counters.submissions;
            ++counters.in_flight;
            counters.copies += batch.count() + ranges.count();
            return Result::Submitted;
        }
        void poll() override {
            ++polls;
            if (lost) throw std::runtime_error("controlled device failure");
            if (signal) counters.allocating = false;
            if (signal && counters.in_flight) {
                first.finish(true);
                second.finish(true);
                first_buffers.finish(true);
                second_buffers.finish(true);
                counters.in_flight = 0;
            }
        }
        tgfx::TextureHandle publish(tgfx::TcTextureTransfer& transfer) override {
            ++publications;
            return cache.publish(retirements, transfer);
        }
        tgfx::TcUploadStats stats() const override { return counters; }
    };

    struct UploadRegistries {
        UploadRegistries() { tc_texture_init(); tc_mesh_init(); }
        ~UploadRegistries() { tc_mesh_shutdown(); tc_texture_shutdown(); }
    };

    constexpr size_t test_mesh_bytes = (2 << 20) + 16;
    void publish_test_mesh(termin::TcMesh& mesh) {
        if (tc_mesh_handle_is_invalid(mesh.handle)) mesh = termin::TcMesh::adopt(tc_mesh_create(nullptr));
        const auto layout = tc_vertex_layout_pos();
        const uint32_t indices[]{0, 1, 2};
        REQUIRE(tc_mesh_set_data(mesh.handle, nullptr, (test_mesh_bytes - sizeof(indices)) / layout.stride,
                                 &layout, indices, 3, nullptr));
        auto read = mesh.read();
        REQUIRE(read);
        // Avoid needing a background bounds job in deterministic tick tests.
        REQUIRE(tc_mesh_prepare_bounds(read.get(), nullptr, nullptr));
    }
} // namespace
