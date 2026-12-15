#ifdef TGFX2_HAS_VULKAN

#include "tgfx2/tc_upload_queue.hpp"
#include "tgfx2/vulkan/internal/buffer_transfer_sync.hpp"
#include "vulkan_texture_copy.hpp"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace tgfx {
    namespace {
        constexpr size_t slot_bytes = 16 * 1024 * 1024;
        constexpr size_t max_regions = 32;

        void check_upload(VkResult result, const char* operation) {
            if (result != VK_SUCCESS) {
                tc_log_error("[Vulkan upload] %s failed: VkResult=%d", operation, int(result));
                throw std::runtime_error(operation);
            }
        }
    } // namespace

    class VulkanRenderDevice::Uploads final : public ITcUploadQueue {
        struct Slot {
            VulkanRenderDevice& owner;
            TcTextureUploadBatch textures;
            TcMeshUploadBatch meshes;
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            VkFence fence = VK_NULL_HANDLE;
            VkBuffer staging = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            VmaAllocationInfo memory{};
            uint64_t generation = 0; // Zero until submitted, then unique until observed.

            Slot(VulkanRenderDevice& device, size_t alignment)
                : owner(device),
                  textures(device, slot_bytes, alignment),
                  meshes(device, slot_bytes) {}

            size_t count() const {
                return textures.count() + meshes.count();
            }

            size_t size_bytes() const {
                return std::max(textures.size_bytes(), meshes.size_bytes());
            }

            void finish(bool success) {
                textures.finish(success);
                meshes.finish(success);
            }

            void initialize() {
                VkBufferCreateInfo buffer{};
                buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                buffer.size = slot_bytes;
                buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
                VmaAllocationCreateInfo alloc{};
                alloc.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
                alloc.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
                check_upload(vmaCreateBuffer(owner.allocator_, &buffer, &alloc, &staging, &allocation, &memory),
                             "create staging buffer");
                if (!memory.pMappedData) {
                    tc_log_error("[Vulkan upload] staging allocation is not mapped");
                    throw std::runtime_error("Unmapped staging allocation");
                }
                VkCommandBufferAllocateInfo commands{};
                commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                commands.commandPool = owner.command_pool_;
                commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                commands.commandBufferCount = 1;
                check_upload(vkAllocateCommandBuffers(owner.device_, &commands, &cmd), "allocate command buffer");
                VkFenceCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                check_upload(vkCreateFence(owner.device_, &info, nullptr, &fence), "create upload fence");
            }

            ~Slot() {
                if (!owner.device_)
                    return; // Failed teardown wait. Batch destruction fails any remaining transfers.
                // In-flight slots are destroyed only after a successful teardown idle wait.
                if (generation)
                    finish(true);
                if (cmd)
                    vkFreeCommandBuffers(owner.device_, owner.command_pool_, 1, &cmd);
                if (fence)
                    vkDestroyFence(owner.device_, fence, nullptr);
                if (staging)
                    vmaDestroyBuffer(owner.allocator_, staging, allocation);
            }
        };

        VulkanRenderDevice& owner_;
        std::array<std::unique_ptr<Slot>, 2> slots_;
        TcUploadStats stats_;
        size_t alignment_ = 4;

        Slot* available() {
            for (auto& slot : slots_) {
                if (!slot) {
                    auto fresh = std::make_unique<Slot>(owner_, alignment_);
                    fresh->initialize();
                    stats_.staging_capacity += slot_bytes;
                    stats_.staging_allocation_bytes += fresh->memory.size;
                    slot = std::move(fresh);
                }
                if (!slot->generation)
                    return slot.get();
            }
            return nullptr;
        }

        struct Packet {
            std::array<VkBufferImageCopy, max_regions> images;
            std::array<VkBufferCopy, max_regions> buffers;
            size_t texture_bytes = 0;
            size_t mesh_bytes = 0;
        };

        bool prepare(Packet& packet, size_t index, const TcTextureCopy& copy) {
            auto* image = owner_.get_texture(copy.destination);
            if (!image || !vulkan_detail::prepare_texture_copy(*image,
                                                               copy.mip,
                                                               0,
                                                               copy.row,
                                                               copy.width,
                                                               copy.height,
                                                               copy.offset,
                                                               copy.bytes.size(),
                                                               packet.images[index])) {
                tc_log_error("[Vulkan upload] invalid strip for image %u", copy.destination.id);
                return false;
            }
            packet.texture_bytes += copy.bytes.size();
            return true;
        }

        bool prepare(Packet& packet, size_t index, const TcMeshBufferCopy& copy) {
            const auto* buffer = owner_.get_buffer(copy.destination);
            if (!buffer || !buffer->buffer || !has_flag(buffer->desc.usage, BufferUsage::CopyDst) ||
                copy.destination_offset > buffer->desc.size ||
                copy.bytes.size() > buffer->desc.size - copy.destination_offset) {
                tc_log_error("[Vulkan upload] invalid range for mesh buffer %u", copy.destination.id);
                return false;
            }
            packet.buffers[index] = {copy.offset, copy.destination_offset, copy.bytes.size()};
            packet.mesh_bytes += copy.bytes.size();
            return true;
        }

        void send(Slot& slot, const Packet& packet) {
            // VMA rounds non-coherent ranges to atom boundaries and skips coherent allocations.
            check_upload(vmaFlushAllocation(owner_.allocator_, slot.allocation, 0, slot.size_bytes()),
                         "flush staging buffer");
            VkCommandBufferBeginInfo begin{};
            begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            // The pool supports implicit reset on begin. Only idle slots reach this point.
            check_upload(vkBeginCommandBuffer(slot.cmd, &begin), "begin upload commands");
            for (size_t first = 0; first < slot.textures.count();) {
                const auto handle = slot.textures.copy(first).destination;
                size_t end = first + 1;
                while (end < slot.textures.count() && slot.textures.copy(end).destination == handle)
                    ++end;
                auto& image = *owner_.get_texture(handle);
                vulkan_detail::record_texture_copies(
                    owner_, slot.cmd, slot.staging, image, {packet.images.data() + first, end - first});
                first = end;
            }
            // Each range is written once into a private destination. Adjacent
            // ranges of a buffer share a barrier for vertex/index input and readback.
            for (size_t first = 0; first < slot.meshes.count();) {
                const auto handle = slot.meshes.copy(first).destination;
                size_t end = first + 1;
                while (end < slot.meshes.count() && slot.meshes.copy(end).destination == handle)
                    ++end;
                const auto& dst = *owner_.get_buffer(handle);
                vkCmdCopyBuffer(slot.cmd,
                                slot.staging,
                                dst.buffer,
                                static_cast<uint32_t>(end - first),
                                packet.buffers.data() + first);
                const auto start = packet.buffers[first].dstOffset;
                const auto& last = packet.buffers[end - 1];
                vulkan_detail::buffer_after_transfer_write(
                    slot.cmd, dst.buffer, dst.desc.usage, start, last.dstOffset + last.size - start);
                first = end;
            }
            check_upload(vkEndCommandBuffer(slot.cmd), "end upload commands");
            VkSubmitInfo submit{};
            submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &slot.cmd;
            vulkan_detail::submit_or_fail(owner_.device_failure_,
                                          owner_.device_ops_,
                                          owner_.graphics_queue_,
                                          submit,
                                          slot.fence,
                                          "upload submit");
            // Nothing that can throw between successful submission and recording ownership.
            slot.generation = ++stats_.submissions;
            ++stats_.in_flight;
        }

    public:
        explicit Uploads(VulkanRenderDevice& owner)
            : owner_(owner) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(owner.physical_device_, &props);
            alignment_ = std::max<size_t>(4, props.limits.optimalBufferCopyOffsetAlignment);
        }

        TcTextureTransfer begin(const tc_texture* source) override {
            owner_.device_failure_.require_operational("begin texture upload");
            return owner_.tc_texture_cache_.begin_upload(owner_, source);
        }

        TcMeshTransfer begin(const tc_mesh* source) override {
            owner_.device_failure_.require_operational("begin mesh upload");
            return owner_.tc_mesh_cache_.begin_upload(owner_, source);
        }

        Result submit(std::span<TcTextureTransfer> textures,
                      std::span<TcMeshTransfer> meshes,
                      size_t max_copies,
                      Clock::time_point deadline) override {
            owner_.device_failure_.require_operational("submit uploads");
            const auto limit = std::min(max_copies, max_regions);
            if (!limit || Clock::now() >= deadline)
                return Result::Idle;

            // Do not allocate a slot for cache hits or transfers awaiting a fence.
            bool recording = false;
            auto inspect = [&](const auto& transfer) {
                using Status = decltype(transfer.status());
                const auto status = transfer.status();
                recording |= status == Status::Recording;
                return status == Status::Failed;
            };
            if (std::ranges::any_of(textures, inspect) || std::ranges::any_of(meshes, inspect))
                return Result::Failed;
            if (!recording)
                return Result::Idle;
            Slot* slot = available();
            if (!slot)
                return Result::Busy;

            Packet packet;
            auto fill = [&](auto transfers, auto& batch, auto append) {
                for (auto& transfer : transfers) {
                    using Status = decltype(transfer.status());
                    while (transfer.status() == Status::Recording) {
                        if (slot->count() == limit || Clock::now() >= deadline)
                            return true;
                        const auto result = append(transfer);
                        if (result == decltype(result)::Full)
                            return true;
                        if (result == decltype(result)::Failed)
                            return false;
                        const auto index = batch.count() - 1;
                        const auto copy = batch.copy(index);
                        if (!prepare(packet, index, copy))
                            return false;
                        std::memcpy(static_cast<uint8_t*>(slot->memory.pMappedData) + copy.offset,
                                    copy.bytes.data(),
                                    copy.bytes.size());
                    }
                }
                return true;
            };
            try {
                // Texture strips occupy the prefix, mesh ranges can use even
                // a tail too small for the next row. Both use the same fence.
                if (!fill(textures, slot->textures, [&](auto& t) { return slot->textures.append(t); }) ||
                    !fill(meshes, slot->meshes, [&](auto& m) {
                        return slot->meshes.append(m, slot->textures.size_bytes());
                    })) {
                    slot->finish(false);
                    return Result::Failed;
                }
                if (!slot->count())
                    return Result::Idle;
                send(*slot, packet);
                stats_.copies += slot->count();
                stats_.texture_bytes += packet.texture_bytes;
                stats_.mesh_bytes += packet.mesh_bytes;
                return Result::Submitted;
            } catch (...) {
                if (!slot->generation)
                    slot->finish(false);
                throw;
            }
        }

        void poll() override {
            owner_.device_failure_.require_operational("poll uploads");
            for (auto& slot : slots_) {
                if (!slot || !slot->generation)
                    continue;
                const auto& ops = owner_.device_ops_;
                auto result = ops.get_fence_status(owner_.device_, slot->fence);
                if (result == VK_NOT_READY)
                    continue;
                if (result != VK_SUCCESS)
                    owner_.device_failure_.fail("upload fence status", result);
                result = ops.reset_fences(owner_.device_, 1, &slot->fence);
                if (result != VK_SUCCESS)
                    owner_.device_failure_.fail("upload fence reset", result);
                slot->generation = 0;
                --stats_.in_flight;
                slot->finish(true);
            }
        }

        TextureHandle publish(TcTextureTransfer& transfer) override {
            owner_.device_failure_.require_operational("publish texture upload");
            return owner_.tc_texture_cache_.publish(owner_.tc_retirements_, transfer);
        }

        TcMeshBufferCache::Buffers publish(TcMeshTransfer& transfer) override {
            owner_.device_failure_.require_operational("publish mesh upload");
            return owner_.tc_mesh_cache_.publish(transfer);
        }

        TcUploadStats stats() const override {
            auto result = stats_;
            result.texture_allocation_bytes = owner_.upload_image_bytes_;
            result.mesh_allocation_bytes = owner_.upload_buffer_bytes_;
            return result;
        }
    };

    ITcUploadQueue* VulkanRenderDevice::upload_queue() {
        if (!uploads_)
            uploads_ = std::make_unique<Uploads>(*this);
        return uploads_.get();
    }

    BufferHandle VulkanRenderDevice::create_upload_buffer(const BufferDesc& desc) {
        auto readable = desc;
        readable.usage = desc.usage | BufferUsage::CopySrc;
        auto buffer = create_buffer(readable);
        if (!buffer)
            return {}; // The cache reports which allocation failed.
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(allocator_, get_buffer(buffer)->allocation, &info);
        upload_buffer_bytes_ += info.size;
        return buffer;
    }

    void VulkanRenderDevice::discard_upload_buffer(BufferHandle buffer) {
        if (device_)
            destroy_buffer_now(buffer);
    }

    TextureHandle VulkanRenderDevice::create_upload_image(const TextureDesc& desc) {
        // This image is private. Its first transition belongs to the upload
        // queue, never to the next frame's (possibly unsubmitted) prelude.
        auto image = create_texture_impl(desc, false);
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(allocator_, get_texture(image)->allocation, &info);
        upload_image_bytes_ += info.size;
        return image;
    }

    void VulkanRenderDevice::discard_upload_image(TextureHandle image) {
        // A failed teardown wait detaches the device before dropping CPU reads.
        // Otherwise no frame can reference this image and its last batch has finished.
        if (device_)
            destroy_texture_now(image);
    }
} // namespace tgfx

#endif
