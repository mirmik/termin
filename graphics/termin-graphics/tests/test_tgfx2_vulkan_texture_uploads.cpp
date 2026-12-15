#include "tgfx/tgfx_texture_handle.hpp"
#include "tgfx2/tc_texture_transfer.hpp"
#include "tgfx2/vulkan/vulkan_render_device.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace tgfx;
using Queue = ITcTextureUploadQueue;
using Result = Queue::Result;
using Status = TcTextureTransferStatus;

static void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

static struct {
    bool hold = false, fail = false;
    unsigned submits = 0, waits = 0, polls = 0, resets = 0;
} trace;

static VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue q, uint32_t n, const VkSubmitInfo* infos, VkFence fence) {
    ++trace.submits;
    if (trace.fail)
        return VK_ERROR_DEVICE_LOST;
    return vkQueueSubmit(q, n, infos, fence);
}

static VKAPI_ATTR VkResult VKAPI_CALL status(VkDevice device, VkFence fence) {
    ++trace.polls;
    return trace.hold ? VK_NOT_READY : vkGetFenceStatus(device, fence);
}

static VKAPI_ATTR VkResult VKAPI_CALL reset(VkDevice device, uint32_t n, const VkFence* fences) {
    ++trace.resets;
    return vkResetFences(device, n, fences);
}

static VKAPI_ATTR VkResult VKAPI_CALL
wait(VkDevice device, uint32_t n, const VkFence* fences, VkBool32 all, uint64_t time) {
    ++trace.waits;
    return vkWaitForFences(device, n, fences, all, time);
}

static VKAPI_ATTR VkResult VKAPI_CALL idle(VkDevice device) {
    ++trace.waits;
    return vkDeviceWaitIdle(device);
}

static VKAPI_ATTR VkResult VKAPI_CALL queue_idle(VkQueue queue) {
    ++trace.waits;
    return vkQueueWaitIdle(queue);
}

static vulkan_detail::DeviceOps device_ops() {
    vulkan_detail::DeviceOps ops;
    ops.queue_submit = submit;
    ops.get_fence_status = status;
    ops.reset_fences = reset;
    ops.wait_for_fences = wait;
    ops.device_wait_idle = idle;
    ops.queue_wait_idle = queue_idle;
    return ops;
}

static void drain(Queue& queue) {
    auto deadline = Queue::Clock::now() + std::chrono::seconds(10);
    while (queue.stats().in_flight) {
        queue.poll();
        require(Queue::Clock::now() < deadline, "upload fence timeout");
        std::this_thread::yield();
    }
}

static termin::TcTexture make_texture(uint32_t w, uint32_t h, bool mips) {
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    std::vector<uint8_t> pixels(w * h * 4);
    for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = (i * 59 + (i / 257) * 13) % 256;
    require(owner.set_data({pixels.data(), pixels.size(), w, h, 4}) && owner.set_mipmap(mips), "texture setup failed");
    return owner;
}

// Sample every level only after publication. This is the first draw in the test.
static void verify_mips(VulkanRenderDevice& device, TextureHandle source, const tc_texture* version) {
    const auto* levels = tc_texture_get_upload(version);
    const auto w = version->width, h = version->height;
    uint32_t rows = 0;
    for (uint32_t m = 0; m < levels->count; ++m)
        rows += std::max(1u, h >> m);
    TextureDesc desc;
    desc.width = w;
    desc.height = rows;
    desc.usage = TextureUsage::ColorAttachment | TextureUsage::CopySrc;
    const auto target = device.create_texture(desc);
    RenderPassDesc pass;
    pass.colors.push_back(ColorAttachmentDesc{});
    std::unique_ptr<ICommandList> commands;
    ShaderDesc shader;
    shader.stage = ShaderStage::Vertex;
    shader.source = R"(
#version 450
void main() {
    vec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));
    gl_Position=vec4(p[gl_VertexIndex],0,1);
})";
    const auto vertex = device.create_shader(shader);
    shader.stage = ShaderStage::Fragment;
    shader.source = R"(
#version 450
layout(binding=0) uniform sampler2D source_texture;

layout(location=0) out vec4 result;
void main(){
    ivec2 p=ivec2(gl_FragCoord.xy);
    result=vec4(0.0);
    for(int i=0;i<textureQueryLevels(source_texture);++i){
        ivec2 s=textureSize(source_texture,i);
        if(p.y<s.y){
            if(p.x<s.x) result=texelFetch(source_texture,p,i);
            break;
        }
        p.y-=s.y;
    }
})";
    const auto fragment = device.create_shader(shader);
    PipelineDesc pipeline_desc;
    pipeline_desc.vertex_shader = vertex;
    pipeline_desc.fragment_shader = fragment;
    pipeline_desc.color_formats = {PixelFormat::RGBA8_UNorm};
    pipeline_desc.depth_format = PixelFormat::Undefined;
    pipeline_desc.depth_stencil.depth_test = false;
    pipeline_desc.depth_stencil.depth_write = false;
    pipeline_desc.raster.cull = CullMode::None;
    const auto pipeline = device.create_pipeline(pipeline_desc);
    SamplerDesc sampler_desc;
    sampler_desc.min_filter = sampler_desc.mag_filter = sampler_desc.mip_filter = FilterMode::Nearest;
    const auto sampler = device.create_sampler(sampler_desc);
    BoundResourceBinding binding{};
    binding.slot.placement.kind = BackendPlacementKind::VulkanDescriptor;
    binding.slot.placement.vulkan.binding = 0;
    binding.slot.placement.vulkan.descriptor_kind = BackendDescriptorKind::SampledTexture;
    binding.value.kind = BoundResourceKind::SampledTexture;
    binding.value.texture = source;
    binding.value.sampler = sampler;
    BoundResourceSetStorage storage;
    storage.set_resource_layout_token(device.pipeline_resource_layout_token(pipeline));

    storage.append_group(ShaderResourceScope::Material, true, &binding, 1);
    const auto resources = device.create_bound_resource_set(storage.view());
    require(bool(resources), "sampling bindings failed");
    commands = device.create_command_list();
    commands->begin();
    pass.colors[0].texture = target;
    pass.has_depth = false;
    commands->begin_render_pass(pass);
    commands->set_viewport(0, 0, w, rows);
    commands->bind_pipeline(pipeline);
    commands->bind_resource_set(resources);
    commands->draw(3);
    commands->end_render_pass();
    commands->end();
    device.submit(*commands);

    std::vector<float> atlas(w * rows * 4);
    require(device.read_texture_rgba_float(target, atlas.data()), "atlas readback failed");
    size_t cursor = 0, compared = 0;
    for (uint32_t m = 0; m < levels->count; ++m) {
        size_t stride = 4 * std::max(1u, w >> m);
        for (size_t j = 0; j < levels->levels[m].size; ++j) {
            auto byte = std::lround(255 * atlas[cursor + (j / stride) * w * 4 + j % stride]);
            require(byte == levels->levels[m].data[j], "mip byte mismatch");
            ++compared;
        }
        cursor += w * 4 * std::max(1u, h >> m);
    }
    std::printf("Verified %zu bytes across %u mip levels\n", compared, levels->count);
    device.wait_idle();
    commands.reset();
    device.destroy(resources);
    device.destroy(pipeline);
    device.destroy(sampler);
    device.destroy(vertex);
    device.destroy(fragment);
    device.destroy(target);
}

static void test_progress() {
    VulkanRenderDevice device(VulkanDeviceCreateInfo{}, device_ops());
    trace = {};
    auto& queue = *device.texture_upload_queue();
    require(queue.stats().staging_capacity == 0, "eager staging allocation");
    auto owner = make_texture(1025, 1025, true);
    auto read = owner.read();
    auto transfer = queue.begin(read.get());
    std::span work{&transfer, 1u};
    require(queue.submit(work, 0) == Result::Idle && queue.submit(work, 1, Queue::Clock::now()) == Result::Idle,
            "empty step consumed work");
    trace.hold = true;
    require(queue.submit(work, 1) == Result::Submitted && queue.submit(work, 1) == Result::Submitted,
            "submit two strips");
    queue.poll();
    require(queue.submit(work) == Result::Busy && trace.submits == 2 && trace.polls == 2 && trace.resets == 0,
            "occupied slots must not reset or accept more work");
    auto stats = queue.stats();
    require(stats.in_flight == 2 && stats.copies == 2 && stats.staging_capacity == 32u * 1024 * 1024 &&
                stats.staging_allocation_bytes >= stats.staging_capacity &&
                stats.destination_allocation_bytes >= 1025 * 1025 * 4,
            "incorrect staging or image accounting");
    require(transfer.status() == Status::Recording, "busy consumed a strip");
    trace.hold = false;
    drain(queue);
    require(trace.resets == 2 && queue.submit(work) == Result::Submitted, "reuse after completion failed");
    require(transfer.status() == Status::Waiting, "published before fence");
    drain(queue);
    require(transfer.status() == Status::Complete && trace.waits == 0 && trace.submits == 3 && trace.resets == 3,
            "progress needed a wait or frame");
    auto image = queue.publish(transfer);
    require(image && device.ensure_tc_texture(read.get()) == image, "cache publication mismatch");
    auto hit = queue.begin(read.get());
    require(hit.status() == Status::Complete && queue.publish(hit) == image &&
                queue.submit({&hit, 1}) == Result::Idle && trace.submits == 3,
            "cache hit issued work");
    stats = queue.stats();
    std::printf("submits=%llu strips=%llu payload=%llu staging=%llu allocation=%llu destination=%llu waits=%u\n",
                (unsigned long long)stats.submissions,
                (unsigned long long)stats.copies,
                (unsigned long long)stats.copied_bytes,
                (unsigned long long)stats.staging_capacity,
                (unsigned long long)stats.staging_allocation_bytes,
                (unsigned long long)stats.destination_allocation_bytes,
                trace.waits);
    verify_mips(device, image, read.get());
}

static void test_limits_and_cancellation() {
    VulkanRenderDevice device(VulkanDeviceCreateInfo{}, device_ops());
    auto& queue = *device.texture_upload_queue();
    auto owner = make_texture(2049, 2049, false);
    auto read = owner.read();
    auto transfer = queue.begin(read.get());
    trace = {};
    trace.hold = true;
    require(queue.submit({&transfer, 1}) == Result::Submitted && transfer.status() == Status::Recording &&
                queue.stats().copied_bytes <= 16 * 1024 * 1024,
            "packet exceeded byte budget");
    require(queue.submit({&transfer, 1}) == Result::Submitted && transfer.status() == Status::Waiting,
            "missing final strip");
    transfer = {};
    queue.poll();
    require(queue.stats().in_flight == 2 && !trace.resets, "cancel released busy storage");
    trace.hold = false;
    drain(queue);
    auto retry = queue.begin(read.get());
    require(retry.status() == Status::Recording, "cancelled image published");
    retry = {};

    // Distinct one-pixel versions share a packet. Stop at 32 copies even if
    // the caller offers more work, then release the last packet on shutdown.
    std::vector<termin::TcTexture> owners;
    std::vector<TcTextureTransfer> items;
    for (unsigned i = 0; i < 33; ++i) {
        owners.push_back(make_texture(1, 1, false));
        auto version = owners.back().read();
        items.push_back(queue.begin(version.get()));
    }
    const auto before = queue.stats();
    require(queue.submit(items, 100) == Result::Submitted && queue.stats().copies == before.copies + 32 &&
                items.back().status() == Status::Recording,
            "operation limit ignored");
    drain(queue);
    require(bool(queue.publish(items.front())), "first small image unavailable");
    require(queue.submit(items) == Result::Submitted && queue.stats().staging_capacity == 32u * 1024 * 1024 &&
                trace.waits == 0,
            "last packet required wait or extra storage");
}

static VKAPI_ATTR VkResult VKAPI_CALL lost_fence(VkDevice, VkFence) {
    ++trace.polls;
    return VK_ERROR_DEVICE_LOST;
}

static void test_staging_retirement(bool close_early) {
    VulkanRenderDevice device(VulkanDeviceCreateInfo{}, device_ops());
    TextureDesc desc;
    desc.width = desc.height = 1;
    desc.format = PixelFormat::RGBA8_UNorm;
    desc.usage = TextureUsage::Sampled | TextureUsage::CopyDst;
    const uint8_t bytes[] = {7, 42, 0, 255};
    for (unsigned i = 0; i < 80; ++i) {
        auto texture = device.create_texture(desc);
        device.upload_texture(texture, bytes);
        device.destroy(texture);
    }
    trace = {};
    auto advance = [&] {
        auto commands = device.create_command_list();
        commands->begin();
        commands->end();
        device.submit(*commands);
    };
    for (unsigned i = 0; i < 10 && !trace.waits; ++i) {
        require(!device.completed_staging_bytes(), "staging retired before slot fence");
        advance();
    }
    auto pending = device.completed_staging_bytes();
    require(trace.waits && pending >= 64 * sizeof(bytes), "staging burst was not spread over submissions");
    if (close_early) {
        auto texture = device.create_texture(desc);
        device.upload_texture(texture, bytes);
        device.destroy(texture);
        return; // Teardown must drain both completed and unsubmitted staging.
    }
    while (pending) {
        advance();
        require(device.completed_staging_bytes() < pending, "completed staging did not make progress");
        pending = device.completed_staging_bytes();
    }
}

static void test_failed_poll() {
    auto owner = make_texture(3, 5, true);
    auto read = owner.read();
    TcTextureTransfer transfer;
    {
        auto ops = device_ops();
        ops.get_fence_status = lost_fence;
        VulkanRenderDevice device(VulkanDeviceCreateInfo{}, ops);
        auto& queue = *device.texture_upload_queue();
        transfer = queue.begin(read.get());
        trace = {};
        require(queue.submit({&transfer, 1}) == Result::Submitted, "submit before failed poll");
        bool threw = false;
        try {
            queue.poll();
        } catch (const std::runtime_error&) {
            threw = true;
        }
        require(threw && device.has_terminal_error() && transfer.status() == Status::Waiting &&
                    queue.stats().in_flight == 1 && trace.polls == 1 && !trace.resets && !trace.waits,
                "fence failure released or published an unconfirmed image");
    }
    require(transfer.status() == Status::Failed, "transfer survived device teardown");
}

static void test_failed_submission() {
    auto owner = make_texture(3, 5, true);
    auto read = owner.read();
    VulkanRenderDevice device(VulkanDeviceCreateInfo{}, device_ops());
    auto& queue = *device.texture_upload_queue();
    auto transfer = queue.begin(read.get());
    trace = {};
    trace.fail = true;
    bool threw = false;
    try {
        (void)queue.submit({&transfer, 1});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    trace.fail = false;
    require(threw && device.has_terminal_error() && transfer.status() == Status::Failed && !queue.stats().in_flight &&
                !queue.stats().submissions && trace.submits == 1 && !trace.polls && !trace.waits,
            "failed submission left an unsignalable fence");
}

int main() {
    tc_texture_init();
    try {
        test_progress();
        test_limits_and_cancellation();
        test_staging_retirement(false);
        test_staging_retirement(true);
        test_failed_submission();
        test_failed_poll();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Vulkan texture upload test: %s\n", e.what());
        tc_texture_shutdown();
        return 1;
    }
    tc_texture_shutdown();
    return 0;
}
