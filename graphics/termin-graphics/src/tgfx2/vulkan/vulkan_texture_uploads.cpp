#ifdef TGFX2_HAS_VULKAN

#include "tgfx2/tc_texture_transfer.hpp"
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
                tc_log_error("[Vulkan texture upload] %s failed: VkResult=%d", operation, int(result));
                throw std::runtime_error(operation);
            }
        }
    } // namespace

    class VulkanRenderDevice::TextureUploads final : public ITcTextureUploadQueue {
        struct Slot {
            VulkanRenderDevice& owner;
            TcTextureUploadBatch batch;
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            VkFence fence = VK_NULL_HANDLE;
            VkBuffer staging = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            VmaAllocationInfo memory{};
            uint64_t generation = 0; // Zero until submitted, then unique until observed.

            Slot(VulkanRenderDevice& device, size_t alignment)
                : owner(device), batch(device, slot_bytes, alignment) {}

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
                    tc_log_error("[Vulkan texture upload] staging allocation is not mapped");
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
                    batch.finish(true);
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
        TcTextureUploadStats stats_;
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

        void send(Slot& slot, std::span<const VkBufferImageCopy> regions) {
            // VMA rounds non-coherent ranges to atom boundaries and skips coherent allocations.
            check_upload(vmaFlushAllocation(owner_.allocator_, slot.allocation, 0, slot.batch.size_bytes()),
                         "flush staging buffer");
            VkCommandBufferBeginInfo begin{};
            begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            // The pool supports implicit reset on begin. Only idle slots reach this point.
            check_upload(vkBeginCommandBuffer(slot.cmd, &begin), "begin upload commands");
            for (size_t first = 0; first < regions.size();) {
                const auto handle = slot.batch.copy(first).destination;
                size_t end = first + 1;
                while (end < regions.size() && slot.batch.copy(end).destination == handle)
                    ++end;
                auto& image = *owner_.get_texture(handle);
                vulkan_detail::record_texture_copies(owner_, slot.cmd, slot.staging, image,
                                                     regions.subspan(first, end - first));
                first = end;
            }
            check_upload(vkEndCommandBuffer(slot.cmd), "end upload commands");
            VkSubmitInfo submit{};
            submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &slot.cmd;
            vulkan_detail::submit_or_fail(owner_.device_failure_, owner_.device_ops_, owner_.graphics_queue_,
                                          submit, slot.fence, "texture upload submit");
            // Nothing that can throw between successful submission and recording ownership.
            slot.generation = ++stats_.submissions;
            ++stats_.in_flight;
        }

    public:
        explicit TextureUploads(VulkanRenderDevice& owner) : owner_(owner) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(owner.physical_device_, &props);
            alignment_ = std::max<size_t>(4, props.limits.optimalBufferCopyOffsetAlignment);
        }

        TcTextureTransfer begin(const tc_texture* source) override {
            owner_.device_failure_.require_operational("begin texture upload");
            return owner_.tc_texture_cache_.begin_upload(owner_, source);
        }

        Result submit(std::span<TcTextureTransfer> transfers, size_t max_copies, Clock::time_point deadline) override {
            owner_.device_failure_.require_operational("submit texture upload");
            const auto limit = std::min(max_copies, max_regions);
            if (!limit || Clock::now() >= deadline)
                return Result::Idle;
            Slot* slot = nullptr;
            std::array<VkBufferImageCopy, max_regions> regions;
            size_t bytes = 0;
            try {
                for (auto& transfer : transfers) {
                    if (transfer.status() == TcTextureTransferStatus::Failed) {
                        if (slot)
                            slot->batch.finish(false);
                        return Result::Failed;
                    }
                    while (transfer.status() == TcTextureTransferStatus::Recording) {
                        if (!slot) {
                            slot = available();
                            if (!slot)
                                return Result::Busy;
                        }
                        auto& batch = slot->batch;
                        if (batch.count() == limit || Clock::now() >= deadline)
                            break;
                        auto result = batch.append(transfer);
                        if (result == TcTextureUploadBatch::Result::Full)
                            break;
                        if (result == TcTextureUploadBatch::Result::Failed) {
                            batch.finish(false);
                            return Result::Failed;
                        }
                        const auto copy = batch.copy(batch.count() - 1);
                        auto* image = owner_.get_texture(copy.destination);
                        if (!image || !vulkan_detail::prepare_texture_copy(*image, copy.mip, 0, copy.row, copy.width,
                                                                          copy.height, copy.offset, copy.bytes.size(),
                                                                          regions[batch.count() - 1])) {
                            tc_log_error("[Vulkan texture upload] invalid strip for image %u", copy.destination.id);
                            batch.finish(false);
                            return Result::Failed;
                        }
                        std::memcpy(static_cast<uint8_t*>(slot->memory.pMappedData) + copy.offset,
                                    copy.bytes.data(), copy.bytes.size());
                        bytes += copy.bytes.size();
                    }
                    if (transfer.status() == TcTextureTransferStatus::Recording)
                        break;
                }
                if (!slot || !slot->batch.count())
                    return Result::Idle;
                send(*slot, {regions.data(), slot->batch.count()});
                stats_.copies += slot->batch.count();
                stats_.copied_bytes += bytes;
                return Result::Submitted;
            } catch (...) {
                if (slot && !slot->generation)
                    slot->batch.finish(false);
                throw;
            }
        }

        void poll() override {
            owner_.device_failure_.require_operational("poll texture uploads");
            for (auto& slot : slots_) {
                if (!slot || !slot->generation)
                    continue;
                const auto& ops = owner_.device_ops_;
                auto result = ops.get_fence_status(owner_.device_, slot->fence);
                if (result == VK_NOT_READY)
                    continue;
                if (result != VK_SUCCESS)
                    owner_.device_failure_.fail("texture upload fence status", result);
                result = ops.reset_fences(owner_.device_, 1, &slot->fence);
                if (result != VK_SUCCESS)
                    owner_.device_failure_.fail("texture upload fence reset", result);
                slot->generation = 0;
                --stats_.in_flight;
                slot->batch.finish(true);
            }
        }

        TextureHandle publish(TcTextureTransfer& transfer) override {
            owner_.device_failure_.require_operational("publish texture upload");
            return owner_.tc_texture_cache_.publish(owner_.tc_retirements_, transfer);
        }

        TcTextureUploadStats stats() const override {
            auto result = stats_;
            result.destination_allocation_bytes = owner_.upload_image_bytes_;
            return result;
        }
    };

    ITcTextureUploadQueue* VulkanRenderDevice::texture_upload_queue() {
        if (!texture_uploads_)
            texture_uploads_ = std::make_unique<TextureUploads>(*this);
        return texture_uploads_.get();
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
