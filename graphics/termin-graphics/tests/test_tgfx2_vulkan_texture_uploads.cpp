#include "tgfx/tgfx_mesh_handle.hpp"
#include "tgfx/tgfx_texture_handle.hpp"
#include "tgfx2/tc_upload_queue.hpp"
#include "tgfx2/vulkan/vulkan_render_device.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace tgfx;
using Queue = ITcUploadQueue;
using Result = Queue::Result;
using Status = TcTextureTransferStatus;
using MeshStatus = TcMeshTransferStatus;
constexpr size_t mib = 1024 * 1024;

static void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

static struct {
    bool hold = false, fail = false;
    VkFence first = VK_NULL_HANDLE;
    bool hold_first = false;
    unsigned submits = 0, waits = 0, polls = 0, resets = 0;
} trace;

static VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue q, uint32_t n, const VkSubmitInfo* infos, VkFence fence) {
    ++trace.submits;
    if (trace.submits == 1)
        trace.first = fence;
    if (trace.fail)
        return VK_ERROR_DEVICE_LOST;
    return vkQueueSubmit(q, n, infos, fence);
}

static VKAPI_ATTR VkResult VKAPI_CALL status(VkDevice device, VkFence fence) {
    ++trace.polls;
    return trace.hold || (trace.hold_first && fence == trace.first) ? VK_NOT_READY : vkGetFenceStatus(device, fence);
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

static void drain(Queue& queue, size_t remaining = 0) {
    auto deadline = Queue::Clock::now() + std::chrono::seconds(10);
    while (queue.stats().in_flight > remaining || queue.stats().allocating) {
        queue.poll();
        require(Queue::Clock::now() < deadline, "upload fence timeout");
        std::this_thread::yield();
    }
}

// Observe the private handles only to check their lifetime under cancellation.
struct TrackedDevice final : VulkanRenderDevice {
    TrackedDevice()
        : VulkanRenderDevice(VulkanDeviceCreateInfo{}, device_ops()) {}
    TcMeshBufferCache::Buffers last{};
    bool reject_index = false;

    BufferHandle create_buffer(const BufferDesc& desc) override {
        if (reject_index && has_flag(desc.usage, BufferUsage::Index))
            return {};
        const auto handle = VulkanRenderDevice::create_buffer(desc);
        if (has_flag(desc.usage, BufferUsage::Vertex))
            last.first = handle;
        if (has_flag(desc.usage, BufferUsage::Index))
            last.second = handle;
        return handle;
    }
};

static termin::TcMesh make_mesh(bool large = false) {
    auto owner = termin::TcMesh::adopt(tc_mesh_create(nullptr));
    const auto layout = tc_vertex_layout_pos();
    const size_t count = large ? 18 * mib / layout.stride : 3;
    std::vector<float> vertices(3 * count);
    std::vector<uint32_t> indices(large ? 3 * mib / sizeof(uint32_t) : 3);
    for (size_t i = 0; i < vertices.size(); ++i)
        vertices[i] = static_cast<float>((i * 181 + i / 101) % 65521);
    for (size_t i = 0; i < indices.size(); ++i)
        indices[i] = static_cast<uint32_t>((i * 263) % count);
    // Draw with vertices on opposite sides of the slot boundary and indices
    // from the end of the buffer, including the final word.
    const uint32_t triangle[] = {0, static_cast<uint32_t>(count / 2), static_cast<uint32_t>(count - 1)};
    const float positions[][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
    for (size_t i = 0; i < 3; ++i) {
        std::memcpy(vertices.data() + triangle[i] * 3, positions[i], sizeof(positions[i]));
        indices[indices.size() - 3 + i] = triangle[i];
    }
    require(tc_mesh_set_data(owner.handle, vertices.data(), count, &layout, indices.data(), indices.size(), nullptr),
            "mesh setup failed");
    return owner;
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
static void verify_mips(VulkanRenderDevice& device,
                        TextureHandle source,
                        const tc_texture* version,
                        TcMeshBufferCache::Buffers geometry = {},
                        uint32_t first_index = 0) {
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
    shader.source = geometry.first ? R"(
#version 450
layout(location=0) in vec3 position;
void main() { gl_Position=vec4(position,1); }
)"
                                   : R"(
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
    if (geometry.first) {
        VertexBufferLayout layout;
        layout.stride = 3 * sizeof(float);
        layout.attributes = {{0, VertexFormat::Float3, 0}};
        pipeline_desc.vertex_layouts.push_back(make_vertex_layout_desc(layout));
    }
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
    if (geometry.first) {
        commands->bind_vertex_buffer(0, geometry.first);
        commands->bind_index_buffer(geometry.second, IndexType::Uint32);
        commands->draw_indexed(3, first_index);
    } else {
        commands->draw(3);
    }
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
    auto& queue = *device.upload_queue();
    require(queue.stats().staging_capacity == 0, "eager staging allocation");
    auto owner = make_texture(1025, 1025, true);
    auto read = owner.read();
    auto transfer = queue.begin(read.get());
    std::span work{&transfer, 1u};
    require(queue.submit(work, {}, 0) == Result::Idle && queue.submit(work, {}, 1, Queue::Clock::now()) == Result::Idle,
            "empty step consumed work");
    trace.hold = true;
    require(queue.submit(work, {}, 1) == Result::Submitted && queue.submit(work, {}, 1) == Result::Submitted,
            "submit two strips");
    queue.poll();
    require(queue.submit(work) == Result::Busy && trace.submits == 2 && trace.polls == 2 && trace.resets == 0,
            "occupied slots must not reset or accept more work");
    auto stats = queue.stats();
    require(stats.in_flight == 2 && stats.copies == 2 && stats.staging_capacity == 32u * 1024 * 1024 &&
                stats.staging_allocation_bytes >= stats.staging_capacity &&
                stats.texture_allocation_bytes >= 1025 * 1025 * 4,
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
                (unsigned long long)stats.texture_bytes,
                (unsigned long long)stats.staging_capacity,
                (unsigned long long)stats.staging_allocation_bytes,
                (unsigned long long)stats.texture_allocation_bytes,
                trace.waits);
    verify_mips(device, image, read.get());
}

// Exercise both allocation policies independently of the test machine's adapter.
struct UploadTestDevice final : VulkanRenderDevice {
    AdapterClass hardware;
    UploadTestDevice(AdapterClass hardware, const vulkan_detail::DeviceOps& ops)
        : VulkanRenderDevice(VulkanDeviceCreateInfo{}, ops),
          hardware(hardware) {}

    AdapterInfo adapter_info() const override {
        auto info = VulkanRenderDevice::adapter_info();
        info.hardware_class = hardware;
        return info;
    }
};

#if defined(__linux__) && !defined(__ANDROID__)
static struct {
    std::thread::id owner;
    std::atomic<bool> hold{false}, started{false}, timed_out{false}, on_owner{false}, reject_index{false};
} allocation;

static VKAPI_ATTR VkResult VKAPI_CALL controlled_create_buffer(VkDevice device,
                                                               const VkBufferCreateInfo* info,
                                                               const VkAllocationCallbacks* callbacks,
                                                               VkBuffer* out) {
    if (info->usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
        if (std::this_thread::get_id() == allocation.owner)
            allocation.on_owner = true;
        if ((info->usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) && allocation.reject_index)
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        allocation.started = true;
        const auto limit = Queue::Clock::now() + std::chrono::seconds(5);
        while (allocation.hold) {
            if (Queue::Clock::now() >= limit) {
                allocation.timed_out = true;
                return VK_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            std::this_thread::yield();
        }
    }
    return vkCreateBuffer(device, info, callbacks, out);
}

static void test_deferred_mesh_allocations() {
    auto ops = device_ops();
    ops.create_buffer = controlled_create_buffer;
    auto mesh = make_mesh(true);
    auto read = mesh.read();
    allocation.owner = std::this_thread::get_id();
    {
        UploadTestDevice device(AdapterClass::IntegratedGpu, ops);
        auto& queue = *device.upload_queue();
        trace = {};
        allocation.started = allocation.on_owner = false;
        allocation.hold = true;
        auto geometry = queue.begin(read.get());
        std::span meshes{&geometry, 1u};
        require(queue.submit({}, meshes, 0) == Result::Idle &&
                    queue.submit({}, meshes, 32, Queue::Clock::now()) == Result::Idle && !allocation.started &&
                    !queue.stats().allocating,
                "allocated a mesh outside the submit budget");
        geometry = {}; // Cancel before the worker starts.
        geometry = queue.begin(read.get());
        require(queue.submit({}, meshes) == Result::Idle && queue.stats().allocating, "allocation did not start");
        auto deadline = Queue::Clock::now() + std::chrono::seconds(5);
        while (!allocation.started) {
            require(Queue::Clock::now() < deadline, "worker did not enter vkCreateBuffer");
            std::this_thread::yield();
        }
        queue.poll();
        require(queue.submit({}, meshes) == Result::Idle && !queue.stats().staging_capacity &&
                    !queue.stats().in_flight && geometry.status() == MeshStatus::Recording,
                "recorded into an unfinished buffer");
        auto texture = make_texture(1, 1, false);
        auto pixels = texture.read();
        auto image = queue.begin(pixels.get());
        require(queue.submit({&image, 1}, meshes) == Result::Submitted && !queue.stats().mesh_bytes,
                "pending mesh blocked an independent texture");
        geometry = {};
        require(queue.stats().allocating && !allocation.timed_out, "cancellation waited for the driver");
        allocation.hold = false;
        drain(queue);
        const size_t bytes = tc_mesh_vertices_size(read.get()) + tc_mesh_indices_size(read.get());
        require(queue.stats().mesh_allocation_bytes == bytes && !allocation.on_owner && trace.submits == 1 &&
                    queue.publish(image),
                "cancelled allocation ran on owner, leaked reservations or submitted commands");

        allocation.reject_index = true;
        geometry = queue.begin(read.get());
        require(queue.submit({}, meshes) == Result::Idle, "failed to start retry");
        drain(queue);
        require(queue.submit({}, meshes) == Result::Failed && geometry.status() == MeshStatus::Failed &&
                    !queue.publish(geometry).first && trace.submits == 1,
                "failed index allocation exposed a partial pair");
        allocation.reject_index = false;
        geometry = queue.begin(read.get());
        require(queue.submit({}, meshes) == Result::Idle, "failed to retry after allocation failure");
        drain(queue);
        require(queue.submit({}, meshes) == Result::Submitted && queue.submit({}, meshes) == Result::Submitted,
                "deferred pair did not fill both slots");
        drain(queue);
        const auto buffers = queue.publish(geometry);
        auto hit = queue.begin(read.get());
        require(buffers.first && buffers.second && queue.publish(hit) == buffers && !queue.stats().allocating &&
                    queue.stats().mesh_bytes == bytes && !trace.waits && !allocation.on_owner,
                "deferred pair was not published exactly once");
        std::vector<uint8_t> data(tc_mesh_vertices_size(read.get()));
        device.read_buffer(buffers.first, data);
        require(!std::memcmp(data.data(), read->vertices, data.size()), "deferred vertex readback mismatch");
        data.resize(tc_mesh_indices_size(read.get()));
        device.read_buffer(buffers.second, data);
        require(!std::memcmp(data.data(), read->indices, data.size()), "deferred index readback mismatch");
    }
    // Leave the job uncollected. Teardown must join before destroying VMA.
    UploadTestDevice device(AdapterClass::IntegratedGpu, ops);
    auto& queue = *device.upload_queue();
    auto geometry = queue.begin(read.get());
    require(queue.submit({}, {&geometry, 1}) == Result::Idle && queue.stats().allocating, "missing teardown job");
}
#endif

static void test_mixed_progress() {
    UploadTestDevice device(AdapterClass::DiscreteGpu, device_ops());
    auto& queue = *device.upload_queue();
    auto texture = make_texture(31, 13, true);
    auto pixels = texture.read();
    const auto* levels = tc_texture_get_upload(pixels.get());
    size_t texture_bytes = 0;
    for (uint32_t m = 0; m < levels->count; ++m)
        texture_bytes += levels->levels[m].size;
    auto mesh = make_mesh(true);
    auto read = mesh.read();
    auto image = queue.begin(pixels.get());
    auto geometry = queue.begin(read.get());
    std::span images{&image, 1u};
    std::span meshes{&geometry, 1u};
    trace = {};
    trace.hold = true;
    require(queue.submit(images, meshes, 0) == Result::Idle &&
                queue.submit(images, meshes, 32, Queue::Clock::now()) == Result::Idle &&
                !queue.stats().staging_capacity,
            "zero budget allocated staging");
    require(queue.submit(images, meshes) == Result::Submitted, "mixed submit failed");
    const auto first = queue.stats();
    require(first.texture_bytes == texture_bytes && first.mesh_bytes > 15 * mib &&
                first.texture_bytes + first.mesh_bytes <= 16 * mib && first.staging_capacity == 16 * mib &&
                image.status() == Status::Waiting && geometry.status() == MeshStatus::Recording,
            "texture and mesh ranges did not share the first slot");
    require(queue.submit(images, meshes) == Result::Submitted && geometry.status() == MeshStatus::Waiting,
            "remaining mesh ranges not submitted");
    const auto both = queue.stats();
    require(both.in_flight == 2 && both.submissions == 2 && both.staging_capacity == 32 * mib &&
                both.texture_bytes == texture_bytes && both.mesh_bytes == 21 * mib &&
                both.mesh_allocation_bytes >= both.mesh_bytes && both.texture_allocation_bytes >= texture_bytes,
            "incorrect mixed allocation or payload counters");
    auto extra = make_mesh();
    auto extra_read = extra.read();
    auto next = queue.begin(extra_read.get());
    require(queue.submit({}, {&next, 1}) == Result::Busy && next.status() == MeshStatus::Recording,
            "occupied slots consumed the next mesh");
    trace.hold_first = true;
    trace.hold = false;
    drain(queue, 1);
    require(trace.resets == 1 && image.status() == Status::Waiting && geometry.status() == MeshStatus::Waiting &&
                !queue.publish(geometry).first,
            "later fence exposed buffers before the first fence");
    require(queue.submit({}, {&next, 1}) == Result::Submitted, "could not reuse second slot");
    drain(queue, 1);
    require(next.status() == MeshStatus::Complete && queue.publish(next).first &&
                geometry.status() == MeshStatus::Waiting && queue.stats().staging_capacity == 32 * mib,
            "unrelated mesh was coupled to the first fence");
    trace.hold_first = false;
    drain(queue);
    require(image.status() == Status::Complete && geometry.status() == MeshStatus::Complete,
            "mixed packet not completed");
    auto handle = queue.publish(image);
    auto buffers = queue.publish(geometry);
    require(handle && buffers.first && buffers.second && device.ensure_tc_mesh(read.get()) == buffers,
            "published mesh was not reused by the device cache");
    auto hit = queue.begin(read.get());
    require(hit.status() == MeshStatus::Complete && queue.publish(hit) == buffers &&
                queue.submit({}, {&hit, 1}) == Result::Idle && trace.submits == 3 && !trace.waits,
            "mixed uploads needed a frame, a wait or a repeated copy");
    std::printf("Mixed upload: texture=%zu mesh=%zu staging=%zu waits=%u\n",
                texture_bytes,
                size_t(both.mesh_bytes),
                size_t(both.staging_capacity),
                trace.waits);
    // The first frame consumes both resources. Readbacks may wait only after
    // the non-blocking transfer and publication checks above.
    verify_mips(device, handle, pixels.get(), buffers, static_cast<uint32_t>(read->index_count - 3));
    auto compare = [&](BufferHandle buffer, const void* expected, size_t size) {
        std::vector<uint8_t> bytes(size);
        device.read_buffer(buffer, bytes);
        require(std::memcmp(bytes.data(), expected, size) == 0, "mesh readback mismatch");
    };
    compare(buffers.first, read->vertices, tc_mesh_vertices_size(read.get()));
    compare(buffers.second, read->indices, tc_mesh_indices_size(read.get()));
}

static void test_mixed_limit_and_cancellation() {
    TrackedDevice device;
    auto& queue = *device.upload_queue();
    auto mesh = make_mesh();
    auto read = mesh.read();
    device.reject_index = true;
    require(queue.begin(read.get()).status() == MeshStatus::Failed && device.last.first &&
                !device.get_buffer(device.last.first),
            "failed index allocation retained the private vertex buffer");
    device.reject_index = false;
    auto geometry = queue.begin(read.get());
    const auto [vbo, ibo] = device.last;
    std::vector<termin::TcTexture> owners;
    std::vector<TcTextureTransfer> images;
    for (unsigned i = 0; i < 31; ++i) {
        owners.push_back(make_texture(1, 1, false));
        auto version = owners.back().read();
        images.push_back(queue.begin(version.get()));
    }
    trace = {};
    trace.hold = true;
    require(queue.submit(images, {&geometry, 1}, 100) == Result::Submitted && queue.stats().copies == 32 &&
                queue.stats().texture_bytes == 124 && queue.stats().mesh_bytes == 36 &&
                geometry.status() == MeshStatus::Recording,
            "copy limit was not shared across resource kinds");
    require(queue.submit({}, {&geometry, 1}, 1) == Result::Submitted && queue.stats().mesh_bytes == 48 &&
                geometry.status() == MeshStatus::Waiting,
            "second slot did not start at the index buffer");
    geometry = {};
    images.clear();
    queue.poll();
    require(device.get_buffer(vbo) && device.get_buffer(ibo) && queue.stats().in_flight == 2,
            "cancelled destinations released before device completion");
    trace.hold_first = true;
    trace.hold = false;
    drain(queue, 1);
    require(device.get_buffer(vbo) && device.get_buffer(ibo), "cancelled pair released on only one fence");
    trace.hold_first = false;
    drain(queue);
    require(!device.get_buffer(vbo) && !device.get_buffer(ibo) && !trace.waits,
            "cancelled mesh leaked until frame submission");
    auto retry = queue.begin(read.get());
    require(retry.status() == MeshStatus::Recording, "cancelled mesh was published");
    require(queue.submit({}, {&retry, 1}) == Result::Submitted, "cancelled mesh retry failed");
    drain(queue);
    require(queue.publish(retry) == device.last && !trace.waits, "retry did not publish the new pair");
}

static void test_limits_and_cancellation() {
    VulkanRenderDevice device(VulkanDeviceCreateInfo{}, device_ops());
    auto& queue = *device.upload_queue();
    auto owner = make_texture(2049, 2049, false);
    auto read = owner.read();
    auto transfer = queue.begin(read.get());
    trace = {};
    trace.hold = true;
    require(queue.submit({&transfer, 1}) == Result::Submitted && transfer.status() == Status::Recording &&
                queue.stats().texture_bytes <= 16 * 1024 * 1024,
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
    require(queue.submit(items, {}, 100) == Result::Submitted && queue.stats().copies == before.copies + 32 &&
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
    auto mesh = make_mesh();
    auto version = mesh.read();
    TcTextureTransfer transfer;
    TcMeshTransfer geometry;
    {
        auto ops = device_ops();
        ops.get_fence_status = lost_fence;
        VulkanRenderDevice device(VulkanDeviceCreateInfo{}, ops);
        auto& queue = *device.upload_queue();
        transfer = queue.begin(read.get());
        geometry = queue.begin(version.get());
        trace = {};
        require(queue.submit({&transfer, 1}, {&geometry, 1}) == Result::Submitted, "submit before failed poll");
        bool threw = false;
        try {
            queue.poll();
        } catch (const std::runtime_error&) {
            threw = true;
        }
        require(threw && device.has_terminal_error() && transfer.status() == Status::Waiting &&
                    geometry.status() == MeshStatus::Waiting && queue.stats().in_flight == 1 && trace.polls == 1 &&
                    !trace.resets && !trace.waits,
                "fence failure released or published unconfirmed resources");
    }
    require(transfer.status() == Status::Failed && geometry.status() == MeshStatus::Failed,
            "transfer survived device teardown");
}

static void test_failed_submission(bool pending_vertices) {
    auto owner = make_texture(3, 5, true);
    auto read = owner.read();
    TrackedDevice device;
    auto& queue = *device.upload_queue();
    auto transfer = queue.begin(read.get());
    auto mesh = make_mesh();
    auto version = mesh.read();
    auto geometry = queue.begin(version.get());
    const auto [vbo, ibo] = device.last;
    require(device.get_buffer(vbo) && device.get_buffer(ibo), "missing private mesh buffers");
    trace = {};
    if (pending_vertices)
        require(queue.submit({}, {&geometry, 1}, 1) == Result::Submitted, "first vertex packet failed");
    trace.fail = true;
    bool threw = false;
    try {
        (void)queue.submit({&transfer, 1}, {&geometry, 1});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    trace.fail = false;
    const unsigned submitted = pending_vertices ? 1 : 0;
    require(threw && device.has_terminal_error() && transfer.status() == Status::Failed &&
                geometry.status() == MeshStatus::Failed && queue.stats().in_flight == submitted &&
                queue.stats().mesh_bytes == submitted * 36 && !queue.stats().texture_bytes &&
                queue.stats().submissions == submitted && trace.submits == submitted + 1 && !trace.polls &&
                !trace.waits,
            "failed submission left an unsignalable fence");
    geometry = {};
    require(bool(device.get_buffer(vbo)) == pending_vertices && bool(device.get_buffer(ibo)) == pending_vertices,
            "private buffers must survive exactly as long as submitted work");
}

int main() {
    tc_texture_init();
    tc_mesh_init();
    try {
        test_progress();
        test_mixed_progress();
#if defined(__linux__) && !defined(__ANDROID__)
        test_deferred_mesh_allocations();
#endif
        test_mixed_limit_and_cancellation();
        test_limits_and_cancellation();
        test_staging_retirement(false);
        test_staging_retirement(true);
        test_failed_submission(false);
        test_failed_submission(true);
        test_failed_poll();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Vulkan upload test: %s\n", e.what());
        tc_mesh_shutdown();
        tc_texture_shutdown();
        return 1;
    }
    tc_mesh_shutdown();
    tc_texture_shutdown();
    return 0;
}
