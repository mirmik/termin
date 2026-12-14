// The original budget experiment uses private images. The optional queue
// experiment publishes through the device cache while the menu keeps drawing.
#include <tgfx/tgfx2_interop.h>
#include <tgfx/tgfx_texture_handle.hpp>
#include <tgfx/resources/tc_material_registry.h>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pixel_format_utils.hpp>
#include <tgfx2/tc_texture_cache.hpp>
#include <tgfx2/tc_texture_transfer.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
    struct Image {
        termin::TcTextureRead source;
        const tc_texture_upload* upload;
        tgfx::TextureDesc desc;
        tgfx::TextureHandle handle{};
    };

    struct Probe {
        tgfx::IRenderDevice& device;
        std::set<tgfx::TcTextureKey> keys;
        std::vector<Image> images;
        std::vector<tgfx::TcTextureTransfer> transfers;
        tgfx::ITcTextureUploadQueue* queue = nullptr;
        size_t index = 0;
        uint32_t mip = 0, row = 0;

        explicit Probe(tgfx::IRenderDevice& owner) : device(owner) {}
        ~Probe() {
            if (queue)
                return; // Published images belong to the device cache.
            for (const auto& image : images)
                if (image.handle)
                    device.destroy(image.handle);
        }

        void add(tc_texture_handle handle) {
            if (!handle.generation || tc_texture_handle_is_invalid(handle))
                return;
            auto source = termin::TcTextureRead::read(handle);
            if (!source)
                throw std::runtime_error("material texture not resident after preload");
            if (tc_texture_is_gpu_first(source.get()) ||
                !keys.insert({source->pool_index, source->pool_generation, source->version}).second)
                return;
            const auto* upload = tc_texture_get_upload(source.get());
            if (!upload || !upload->count)
                throw std::runtime_error("texture has no CPU levels");
            tgfx::TextureDesc desc;
            desc.width = source->width;
            desc.height = source->height;
            desc.mip_levels = upload->count;
            desc.format = tgfx::pixel_format_for_tc_texture(upload->format, tc_texture_encoding(source->encoding));
            desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopySrc | tgfx::TextureUsage::CopyDst;
            if (desc.format != tgfx::PixelFormat::RGBA8_UNorm && desc.format != tgfx::PixelFormat::RGBA8_sRGB)
                throw std::runtime_error("expected ColdRelay RGBA8 data");
            size_t bytes = 0;
            for (uint32_t m = 0; m < upload->count; ++m)
                bytes += upload->levels[m].size;
            std::fprintf(stderr, "PLAN %zu %u %s\n", bytes, upload->count, source->name ? source->name : source->uuid);
            images.push_back({std::move(source), upload, desc});
        }

        size_t queue_step(int micros) {
            using Queue = tgfx::ITcTextureUploadQueue;
            using Status = tgfx::TcTextureTransferStatus;
            const auto deadline = micros ? Queue::Clock::now() + std::chrono::microseconds(micros)
                                         : Queue::Clock::time_point::max();
            queue->poll();
            unsigned ops = 0;
            while (transfers.size() < images.size() && ops < 32 && Queue::Clock::now() < deadline) {
                transfers.push_back(queue->begin(images[transfers.size()].source.get()));
                if (transfers.back().status() == Status::Failed)
                    throw std::runtime_error("cannot start texture transfer");
                ++ops;
            }
            while (index < transfers.size() && transfers[index].status() == Status::Complete) {
                auto& image = images[index];
                image.handle = queue->publish(transfers[index]);
                if (!image.handle || device.ensure_tc_texture(image.source.get()) != image.handle)
                    throw std::runtime_error("publication or cache hit failed");
                ++index;
            }
            const auto before = queue->stats();
            if (index == images.size()) {
                std::fprintf(stderr, "QUEUE submitted=%llu strips=%llu payload=%llu staging=%llu "
                                     "allocation=%llu destination=%llu pending=%zu\n",
                             static_cast<unsigned long long>(before.submissions),
                             static_cast<unsigned long long>(before.copies),
                             static_cast<unsigned long long>(before.copied_bytes),
                             static_cast<unsigned long long>(before.staging_capacity),
                             static_cast<unsigned long long>(before.staging_allocation_bytes),
                             static_cast<unsigned long long>(before.destination_allocation_bytes),
                             before.in_flight);
                return 0;
            }
            auto work = std::span(transfers).subspan(index);
            if (queue->submit(work, 32 - ops, deadline) == Queue::Result::Failed)
                throw std::runtime_error("texture queue submission failed");
            return queue->stats().copied_bytes - before.copied_bytes;
        }

        size_t step(size_t limit, int micros) {
            using Clock = std::chrono::steady_clock;
            const auto deadline = Clock::now() + std::chrono::microseconds(micros);
            size_t used = 0;
            for (unsigned ops = 0; index < images.size() && ops < 32; ++ops) {
                if (ops && micros && Clock::now() >= deadline)
                    break;
                auto& image = images[index];
                if (!image.handle) {
                    image.handle = device.create_texture(image.desc);
                    if (!image.handle)
                        throw std::runtime_error("image allocation failed");
                    continue;
                }
                const auto& level = image.upload->levels[mip];
                const uint32_t width = std::max(1u, image.desc.width >> mip);
                const uint32_t height = std::max(1u, image.desc.height >> mip);
                const size_t stride = size_t(width) * 4;
                if (!level.data || level.size != stride * height || stride > limit)
                    throw std::runtime_error("bad texture level or byte limit");
                const auto count = std::min<size_t>(height - row, std::min(limit - used, size_t{2} << 20) / stride);
                if (!count)
                    break;
                device.upload_texture_region(image.handle, 0, row, width, count,
                                             {level.data + stride * row, stride * count}, mip);
                used += stride * count;
                row += count;
                if (row == height) {
                    row = 0;
                    if (++mip == image.desc.mip_levels) {
                        mip = 0;
                        ++index;
                    }
                }
                if (used == limit)
                    break;
            }
            return used;
        }
    };
}

extern "C" void* plan_images(const char** materials, size_t count, int use_queue) {
    try {
        auto* device = tgfx::get_tgfx2_device();
        if (!device)
            throw std::runtime_error("no active render device");
        auto probe = std::make_unique<Probe>(*device);
        if (use_queue) {
            probe->queue = device->texture_upload_queue();
            if (!probe->queue)
                throw std::runtime_error("device does not support texture uploads in batches");
        }
        for (size_t i = 0; i < count; ++i) {
            std::unique_ptr<const tc_material, decltype(&tc_material_read_release)> mat(
                tc_material_read(tc_material_find(materials[i])), tc_material_read_release);
            if (!mat)
                throw std::runtime_error("material not resident after preload");
            for (size_t p = 0; p < mat->phase_count; ++p) {
                const auto& phase = mat->phases[p];
                for (size_t j = 0; j < phase.texture_count; ++j) {
                    const auto& slot = phase.textures[j];
                    if (!tc_material_find_texture_source(mat.get(), slot.name))
                        probe->add(slot.texture);
                }
            }
        }
        if (probe->images.empty())
            throw std::runtime_error("no material images");
        return probe.release();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "plan_images: %s\n", e.what());
        return nullptr;
    }
}

extern "C" int upload_step(Probe* probe, size_t limit, int micros, size_t* bytes) {
    try {
        *bytes = probe->queue ? probe->queue_step(micros) : probe->step(limit, micros);
        return probe->index == probe->images.size();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "upload_step: %s\n", e.what());
        return -1;
    }
}

// Synchronous readback is deliberately outside the timed interval.
extern "C" int verify_images(Probe* probe) {
    try {
        for (const auto& image : probe->images) {
            const auto& level = image.upload->levels[0];
            std::vector<float> out(level.size);
            if (!probe->device.read_texture_rgba_float(image.handle, out.data()))
                throw std::runtime_error("readback failed");
            for (size_t i = 0; i < out.size(); ++i)
                if (std::lround(out[i] * 255) != level.data[i])
                    throw std::runtime_error("base level mismatch");
        }
        return int(probe->images.size());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "verify_images: %s\n", e.what());
        return -1;
    }
}

extern "C" void free_images(Probe* probe) {
    delete probe;
}
