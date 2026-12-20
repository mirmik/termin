// Linux/x86-64 source Player probe for cold_relay_frames.py. This DSO is
// specific to the C++ ABI of the local SDK. Never link it into the runtime.
#include <tgfx2/vulkan/vulkan_render_device.hpp>
#include <tgfx2/tc_texture_cache.hpp>
#include <tgfx2/tc_upload_queue.hpp>
#include <tgfx2/tc_mesh_buffer_cache.hpp>
#include "../../graphics/termin-render-core/src/render_item_mesh.hpp"
#include "../../termin-thirdparty/vulkan-memory-allocator/include/vk_mem_alloc.h"
#include <tgfx/resources/tc_texture_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <core/tc_baked_lighting.h>
#include <core/tc_scene_render_state.h>
#include <termin/lighting/lightmap.hpp>
#include <termin/lighting/sky_visibility.hpp>
#include <termin/materials/shader_parser.hpp>
#include <termin/render/mesh_upload_selection.hpp>
#include <termin/render/render_item_culling.hpp>
#include <termin/render/shader_usage_collector.hpp>
#include <termin/render/texture_upload_selection.hpp>
#include <tcbase/profiler_scope.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {
    template <class Function>
    Function resolve(const char* name, const char* library = "libtermin_graphics2.so.0") {
        // Python can load the SDK with local symbol visibility.
        auto* handle = dlopen(library, RTLD_LAZY | RTLD_NOLOAD);
        auto* entry = handle ? dlsym(handle, name) : nullptr;
        if (!entry) {
            std::fprintf(stderr, "Cannot resolve %s: %s\n", name, dlerror());
            std::abort();
        }
        return reinterpret_cast<Function>(entry);
    }

    // The test Player uses one window and records on the main thread.
    struct Transfers {
        uint64_t images = 0, buffers = 0;
        unsigned copies = 0, uploads = 0;
    } frame;

    const bool trace_selection = std::getenv("PROBE_TEXTURE_SELECTION") != nullptr;
    const char* mesh_memory = std::getenv("PROBE_MESH_MEMORY");
    const bool delay_ice = std::getenv("PROBE_DELAY_ICE") != nullptr;
    const bool trace_allocations = mesh_memory || std::getenv("PROBE_IMAGE_ALLOCATIONS");
    using Clock = std::chrono::steady_clock;
    double elapsed_ms(Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    // One device. Restrict nested measurements to the Player's owner thread.
    struct Allocation {
        uint64_t image_bytes = 0, block_bytes = 0;
        unsigned blocks = 0;
        double create_ms = 0, vma_ms = 0, allocate_ms = 0;
    };
    Allocation* current = nullptr;
    const tc_mesh* allocating_mesh = nullptr;
    std::atomic<unsigned> compiling{0};
    tgfx::VulkanRenderDevice* buffer_device = nullptr;
    uint64_t inline_bytes = 0;
    std::vector<tgfx::BufferHandle> unresolved;
    double thread_ms() {
        timespec t{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) {
            std::perror("thread clock");
            std::abort();
        }
        return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
    }
    PFN_vkAllocateMemory allocate_memory = nullptr;
    VkResult measure_memory(VkDevice device, const VkMemoryAllocateInfo* info,
                            const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) {
        const auto cpu = mesh_memory ? thread_ms() : 0;
        const auto programs = compiling.load();
        const auto start = Clock::now();
        const auto result = allocate_memory(device, info, callbacks, memory);
        // Separate controlled runs only. Hold the dedicated ice allocation
        // inside VMA as long as the original slow call in pipeMesh8Cold.
        if (delay_ice && info->allocationSize == 87273936) {
            std::fprintf(stderr, "DELAY_ICE %.6f\n", elapsed_ms(start));
            std::this_thread::sleep_until(start + std::chrono::milliseconds(17));
        }
        const auto ms = elapsed_ms(start);
        if (mesh_memory && result == VK_SUCCESS)
            std::fprintf(stderr, "DRIVER_ALLOC %p %d %lu %.6f %.6f %u\n", static_cast<void*>(*memory),
                         gettid(), info->allocationSize, ms, thread_ms() - cpu, programs);
        const bool image = gettid() == getpid() && current;
        if (image)
            current->allocate_ms += ms;
        if (image && result == VK_SUCCESS) {
            current->block_bytes += info->allocationSize;
            ++current->blocks;
        }
        std::fprintf(stderr, "ALLOC_BLOCK %lu %u %.6f %d %d\n", info->allocationSize,
                     info->memoryTypeIndex, ms, image, result);
        return result;
    }

    void release_memory(VmaAllocator, uint32_t, VkDeviceMemory, VkDeviceSize size, void*) {
        std::fprintf(stderr, "FREE_BLOCK %lu\n", size);
    }

    const bool trace_shaders = std::getenv("PROBE_SHADER_SELECTION") != nullptr;
    const bool trace_bounds = std::getenv("PROBE_MESH_BOUNDS") != nullptr;
    const bool trace_geometry = std::getenv("PROBE_GEOMETRY") != nullptr;
    const char* mesh_mode = std::getenv("PROBE_MESH_UPLOADS");
    std::map<VkBuffer, uint32_t> queued_buffers;
    const char* preload_mib = std::getenv("PROBE_GEOMETRY_MIB");
    const size_t preload_minimum = preload_mib ? std::stoul(preload_mib) << 20 : 0;
    tgfx::IRenderDevice* mesh_device = nullptr;
    std::vector<tc_mesh_handle> mesh_roots;
    const tc_render_item* draw = nullptr;
    const char* draw_pass = nullptr;

    uint32_t buffer_version(const tc_mesh* mesh) {
        static auto version = resolve<decltype(&tc_mesh_buffer_version)>("tc_mesh_buffer_version", "libtermin_mesh.so.0");
        return version(mesh);
    }

    void candidate(tc_mesh_handle handle, tc_mesh_handle source) {
        static auto read = resolve<decltype(&tc_mesh_read)>("tc_mesh_read", "libtermin_mesh.so.0");
        static auto release = resolve<decltype(&tc_mesh_read_release)>("tc_mesh_read_release", "libtermin_mesh.so.0");
        const auto* mesh = read(handle);
        if (!mesh) {
            std::fprintf(stderr, "Missing planned mesh %u/%u\n", handle.index, handle.generation);
            std::abort();
        }
        const auto vertices = tc_mesh_vertices_size(mesh);
        const auto indices = tc_mesh_indices_size(mesh);
        if (trace_geometry)
            std::fprintf(stderr, "MESH_PLAN %u %u %u %u %zu %zu %zu %u %u %s\n",
                         handle.index, handle.generation, buffer_version(mesh), mesh->header.version,
                         vertices, indices, mesh->submesh_count, source.index, source.generation,
                         mesh->header.name ? mesh->header.name : mesh->header.uuid);
        // Diagnostic control only. Eager ensure deliberately moves the whole
        // stall into one menu frame to measure the cost left on activation.
        if (preload_minimum && vertices + indices >= preload_minimum) {
            const auto [vbo, ibo] = mesh_device->ensure_tc_mesh(mesh);
            if (!vbo || !ibo) {
                std::fprintf(stderr, "Cannot prepare mesh %u/%u\n", handle.index, handle.generation);
                std::abort();
            }
        }
        release(mesh);
    }
    const bool trace_lighting = std::getenv("PROBE_LIGHTING") != nullptr;
    std::set<tgfx::TcTextureKey> used;
    const char* upload_mode = std::getenv("PROBE_UPLOADS");
    tgfx::ITcUploadQueue* uploads = nullptr;
    VmaAllocator allocator = nullptr;

    void memory(const char* label, VmaAllocator owner) {
        static auto calculate = resolve<decltype(&vmaCalculateStatistics)>("vmaCalculateStatistics");
        VmaTotalStatistics stats{};
        calculate(owner, &stats);
        const auto& total = stats.total.statistics;
        std::fprintf(stderr, "%s %u %lu %lu\n", label, total.allocationCount,
                     total.allocationBytes, total.blockBytes);
    }

    void log_image(const char* event, const tc_texture* source) {
        const auto* levels = tc_texture_get_upload(source);
        if (!levels)
            return;
        size_t bytes = 0;
        for (uint32_t m = 0; m < levels->count; ++m)
            bytes += levels->levels[m].size;
        std::fprintf(stderr, "%s %u %u %u %zu %s\n", event, source->pool_index, source->pool_generation,
                     source->version, bytes, source->name ? source->name : source->uuid);
    }
}

extern "C" VkResult vmaCreateAllocator(const VmaAllocatorCreateInfo* info, VmaAllocator* owner) {
    static auto create = resolve<decltype(&vmaCreateAllocator)>("vmaCreateAllocator");
    if (!trace_allocations)
        return create(info, owner);
    auto options = *info;
    auto functions = *info->pVulkanFunctions;
    if (const auto* mib = std::getenv("PROBE_BLOCK_MIB"))
        options.preferredLargeHeapBlockSize = std::stoul(mib) << 20;
    const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        functions.vkGetInstanceProcAddr(info->instance, "vkGetPhysicalDeviceProperties"));
    VkPhysicalDeviceProperties gpu{};
    properties(info->physicalDevice, &gpu);
    if (mesh_memory) {
        VkPhysicalDeviceMemoryProperties mem{};
        auto query = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
            functions.vkGetInstanceProcAddr(info->instance, "vkGetPhysicalDeviceMemoryProperties"));
        query(info->physicalDevice, &mem);
        for (unsigned i = 0; i < mem.memoryTypeCount; ++i) {
            const auto& type = mem.memoryTypes[i];
            std::fprintf(stderr, "MEM_TYPE %u %u %u %lu\n", i, type.heapIndex, type.propertyFlags,
                         mem.memoryHeaps[type.heapIndex].size);
        }
    }
    std::fprintf(stderr, "ALLOC_DEVICE %u %u %lu %s\n", gpu.deviceType, gpu.limits.maxMemoryAllocationCount,
                 options.preferredLargeHeapBlockSize, gpu.deviceName);
    const VmaDeviceMemoryCallbacks callbacks{nullptr, release_memory, nullptr};
    options.pDeviceMemoryCallbacks = &callbacks;
    // VMA resolves device calls dynamically. Override just the allocator's
    // dispatch entry, leaving the loader and other Vulkan users untouched.
    allocate_memory = reinterpret_cast<PFN_vkAllocateMemory>(
        functions.vkGetDeviceProcAddr(info->device, "vkAllocateMemory"));
    functions.vkAllocateMemory = measure_memory;
    options.pVulkanFunctions = &functions;
    return create(&options, owner);
}

extern "C" VkResult vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                              const VkGraphicsPipelineCreateInfo* infos,
                                              const VkAllocationCallbacks* callbacks, VkPipeline* output) {
    static auto call = resolve<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines", "libvulkan.so.1");
    ++compiling;
    const auto status = call(device, cache, count, infos, callbacks, output);
    --compiling;
    return status;
}

extern "C" VkResult vmaCreateBuffer(VmaAllocator owner, const VkBufferCreateInfo* buffer,
                                     const VmaAllocationCreateInfo* options, VkBuffer* result,
                                     VmaAllocation* allocation, VmaAllocationInfo* info) {
    static auto create = resolve<decltype(&vmaCreateBuffer)>("vmaCreateBuffer");
    if (!mesh_memory || (gettid() == getpid() && !allocating_mesh) ||
        !(buffer->usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)))
        return create(owner, buffer, options, result, allocation, info);
    static auto query = resolve<decltype(&vmaGetAllocationInfo2)>("vmaGetAllocationInfo2");
    std::fprintf(stderr, "MESH_BEGIN %d\n", gettid());
    const auto start = Clock::now();
    const auto status = create(owner, buffer, options, result, allocation, info);
    const auto elapsed = elapsed_ms(start);
    if (status != VK_SUCCESS) {
        std::fprintf(stderr, "Mesh buffer allocation failed: %d\n", status);
        return status;
    }
    VmaAllocationInfo2 detail{};
    query(owner, *allocation, &detail);
    std::fprintf(stderr, "MESH_ALLOC %p %p %d %d %lu %lu %u %u %lu %.6f\n", static_cast<void*>(*result),
                 static_cast<void*>(detail.allocationInfo.deviceMemory), gettid(), getpid() == gettid(), buffer->size,
                 detail.allocationInfo.size, detail.allocationInfo.memoryType, detail.dedicatedMemory,
                 detail.blockSize, elapsed);
    return status;
}

extern "C" VkResult vmaCreateImage(VmaAllocator owner, const VkImageCreateInfo* image,
                                    const VmaAllocationCreateInfo* options, VkImage* result,
                                    VmaAllocation* allocation, VmaAllocationInfo* info) {
    static auto create = resolve<decltype(&vmaCreateImage)>("vmaCreateImage");
    if (!trace_allocations || gettid() != getpid() || !current)
        return create(owner, image, options, result, allocation, info);
    VmaAllocationInfo local{};
    if (!info) info = &local;
    const auto start = Clock::now();
    const auto status = create(owner, image, options, result, allocation, info);
    current->vma_ms += elapsed_ms(start);
    if (status == VK_SUCCESS)
        current->image_bytes += info->size;
    return status;
}

extern "C" void vmaDestroyAllocator(VmaAllocator owner) {
    static auto destroy = resolve<decltype(&vmaDestroyAllocator)>("vmaDestroyAllocator");
    if (upload_mode && owner)
        memory("FINAL_VMA", owner);
    destroy(owner);
}

extern "C" int upload_pending() {
    return uploads && uploads->stats().in_flight &&
           (!mesh_mode || std::strcmp(mesh_mode, "cancel") || uploads->stats().mesh_bytes);
}

extern "C" void sample_memory() {
    if (allocator)
        memory("LIVE_VMA", allocator);
}

// The runtime visits already published variants when planning mesh bounds.
// Observe the same subset without rebuilding UVs or invoking a provider.
extern "C" void tc_scene_visit_lightmap_meshes(tc_scene_handle scene,
                                               void (*visit)(tc_mesh_handle, tc_mesh_handle, void*), void* user) {
    static auto call = resolve<decltype(&tc_scene_visit_lightmap_meshes)>(
        "tc_scene_visit_lightmap_meshes", "libtermin_render.so");
    if ((!trace_geometry && !preload_mib) || !visit)
        return call(scene, visit, user);
    if (preload_minimum && !mesh_device) {
        std::fprintf(stderr, "No Vulkan device at mesh preparation\n");
        std::abort();
    }
    std::fprintf(stderr, "MESH_SET %zu\n", mesh_roots.size());
    for (auto handle : mesh_roots)
        candidate(handle, handle);
    struct Context {
        decltype(visit) callback;
        void* data;
    } context{visit, user};
    call(scene, [](tc_mesh_handle source, tc_mesh_handle derived, void* data) {
        auto& ctx = *static_cast<Context*>(data);
        if (std::any_of(mesh_roots.begin(), mesh_roots.end(), [source](auto h) { return tc_handle_eq(h, source); }))
            candidate(derived, source);
        ctx.callback(source, derived, ctx.data);
    }, &context);
}

// A pass may contain expensive CPU preparation before the first device call.
namespace termin {
    bool encode_mesh_render_item_draw(tgfx::RenderContext2& ctx, const tc_render_item& item,
                                      const MeshRenderItemEncodeRequest& request) {
        static auto call = resolve<decltype(&encode_mesh_render_item_draw)>(
            "_ZN6termin28encode_mesh_render_item_drawERN4tgfx14RenderContext2ERK14tc_render_itemRKNS_27MeshRenderItemEncodeRequestE",
            "libtermin_render_core.so");
        if (!trace_geometry)
            return call(ctx, item, request);
        draw = &item;
        draw_pass = request.debug_pass_name;
        const bool ok = call(ctx, item, request);
        draw = nullptr;
        draw_pass = nullptr;
        return ok;
    }

    void publish_render_item_culling_counters(const char* target, const char* pass, int view,
                                              const RenderItemCullingCounters& counters) {
        static auto call = resolve<decltype(&publish_render_item_culling_counters)>(
            "_ZN6termin36publish_render_item_culling_countersEPKcS1_iRKNS_25RenderItemCullingCountersE",
            "libtermin_render_core.so");
        call(target, pass, view, counters);
        if (trace_bounds)
            std::fprintf(stderr, "CULL %d %lu %lu %lu %lu %lu %s %s\n", view, counters.candidates, counters.tested,
                         counters.culled, counters.without_bounds, counters.mesh_draws, target ? target : "",
                         pass ? pass : "");
    }

    std::vector<TcShader> collect_render_usages_for_pipeline(tc_scene_handle scene, const RenderPipeline& pipeline,
                                                            tgfx::PixelFormat output,
                                                            std::vector<ScenePipelineUsage>* plans,
                                                            ScenePipelineInputs inputs) {
        static auto call = resolve<decltype(&collect_render_usages_for_pipeline)>(
            "_ZN6termin34collect_render_usages_for_pipelineE15tc_scene_handleRKNS_14RenderPipelineEN4tgfx11PixelFormatE"
            "PSt6vectorINS_18ScenePipelineUsageESaIS7_EENS_19ScenePipelineInputsE", "libtermin_render.so");
        auto usages = call(scene, pipeline, output, plans, inputs);
        if (trace_shaders) {
            for (const auto& usage : usages) {
                auto shader = usage.read();
                if (shader)
                    std::fprintf(stderr, "USAGE %s %s\n", shader->uuid, shader->source_hash);
            }
        }
        return usages;
    }

    MeshUploadSelection collect_mesh_uploads(std::span<const TcMeshRead> meshes, size_t minimum) {
        static auto call = resolve<decltype(&collect_mesh_uploads)>(
            "_ZN6termin20collect_mesh_uploadsESt4spanIKNS_10TcMeshReadELm18446744073709551615EEm",
            "libtermin_render.so");
        auto selected = call(meshes, minimum);
        if (trace_geometry) {
            std::fprintf(stderr, "MESH_SELECTION %zu\n", selected.size());
            for (const auto& [key, read] : selected)
                std::fprintf(stderr, "MESH_SELECTED %u %u %u %zu %zu\n", key.index, key.generation, key.version,
                             tc_mesh_vertices_size(read.get()), tc_mesh_indices_size(read.get()));
        }
        // Keep the same traversal, bounds and texture queue in the control.
        if (preload_mib || (mesh_mode && !std::strcmp(mesh_mode, "off")))
            selected.clear();
        return selected;
    }

    TextureUploadSelection collect_texture_uploads(std::span<const tc_graphics_resource> roots) {
        static auto call = resolve<decltype(&collect_texture_uploads)>(
            "_ZN6termin23collect_texture_uploadsESt4spanIK20tc_graphics_resourceLm18446744073709551615EE",
            "libtermin_render.so");
        auto selection = call(roots);
        if (trace_geometry || preload_mib) {
            mesh_roots.clear();
            for (const auto& root : roots)
                if (root.kind == TC_GRAPHICS_MESH)
                    mesh_roots.push_back(root.handle);
        }
        if (trace_bounds) {
            for (const auto& root : roots)
                if (root.kind == TC_GRAPHICS_MESH)
                    std::fprintf(stderr, "MESH_ROOT %u %u\n", root.handle.index, root.handle.generation);
        }
        if (trace_selection) {
            std::fprintf(stderr, "SELECTION %zu %zu\n", roots.size(), selection.size());
            for (const auto& [key, read] : selection)
                log_image("SELECTED", read.get());
        }
        return selection;
    }

    bool LightmapTexture::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field,
                                  const tc_baked_lighting* version) {
        using Prepare = bool (*)(LightmapTexture*, tgfx::IRenderDevice&, const tc_sky_visibility*,
                                 const tc_baked_lighting*);
        static auto call = resolve<Prepare>(
            "_ZN6termin15LightmapTexture7prepareERN4tgfx13IRenderDeviceEPK17tc_sky_visibilityPK17tc_baked_lighting",
            "libtermin_render_passes.so");
        const tc::ProfilerScope scope("Probe lightmap");
        const auto ok = call(this, device, field, version);
        if (trace_lighting && ok && field && field->lightmap)
            std::fprintf(stderr, "FIELD lightmap %lu %u\n", field->revision, texture().id);
        return ok;
    }

    bool SkyVisibilityAtlas::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward,
                                     const tc_baked_lighting* version) {
        using Prepare = bool (*)(SkyVisibilityAtlas*, tgfx::IRenderDevice&, const tc_sky_visibility*, bool,
                                 const tc_baked_lighting*);
        static auto call = resolve<Prepare>(
            "_ZN6termin18SkyVisibilityAtlas7prepareERN4tgfx13IRenderDeviceEPK17tc_sky_visibilitybPK17tc_baked_lighting",
            "libtermin_render_passes.so");
        const tc::ProfilerScope scope("Probe sky visibility");
        const auto ok = call(this, device, field, forward, version);
        if (trace_lighting && ok && field)
            std::fprintf(stderr, "FIELD sky %lu %u\n", field->revision, texture().id);
        return ok;
    }

    ShaderMultyPhaseProgramm parse_shader_text(const std::string& text) {
        static auto call = resolve<decltype(&parse_shader_text)>(
            "_ZN6termin17parse_shader_textERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE",
            "libtermin_materials.so");
        if (gettid() != getpid())
            return call(text);
        const tc::ProfilerScope scope("Probe parse shader text");
        return call(text);
    }
}

extern "C" const tc_texture* tc_texture_read_loaded(tc_texture_handle handle) {
    static auto call = resolve<decltype(&tc_texture_read_loaded)>("tc_texture_read_loaded", "libtermin_graphics.so.0");
    if (gettid() != getpid())
        return call(handle);
    const tc::ProfilerScope scope("Probe read loaded texture");
    return call(handle);
}

extern "C" bool tc_mesh_prepare_bounds(const tc_mesh* mesh, bool (*cancelled)(void*), void* user) {
    static auto call = resolve<decltype(&tc_mesh_prepare_bounds)>("tc_mesh_prepare_bounds", "libtermin_mesh.so.0");
    if (!trace_bounds || !mesh)
        return call(mesh, cancelled, user);
    const auto start = std::chrono::steady_clock::now();
    const bool ready = call(mesh, cancelled, user);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr, "PREPARED_BOUNDS %u %u %u %.3f %d %d\n", mesh->handle.index, mesh->handle.generation,
                 mesh->header.version, us, ready, gettid() == getpid());
    return ready;
}

extern "C" bool tc_mesh_get_submesh_bounds(const tc_mesh* mesh, size_t index, tc_aabb* bounds) {
    static auto call = resolve<decltype(&tc_mesh_get_submesh_bounds)>("tc_mesh_get_submesh_bounds", "libtermin_mesh.so.0");
    if (gettid() != getpid())
        return call(mesh, index, bounds);
    const tc::ProfilerScope scope("Probe submesh bounds");
    if (!trace_bounds || !mesh)
        return call(mesh, index, bounds);
    // Older SDKs have no cache inspection API. Their calls still provide the reference boxes.
    static auto prepared = reinterpret_cast<bool (*)(const tc_mesh*)>(
        dlsym(dlopen("libtermin_mesh.so.0", RTLD_LAZY | RTLD_NOLOAD), "tc_mesh_bounds_prepared"));
    if (prepared && !prepared(mesh))
        std::fprintf(stderr, "BOUNDS_MISS %u %u %u\n", mesh->handle.index, mesh->handle.generation, mesh->header.version);
    const auto start = std::chrono::steady_clock::now();
    const bool found = call(mesh, index, bounds);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    const auto box = found ? *bounds : tc_aabb{};
    std::fprintf(stderr, "BOUNDS %u %u %u %zu %.3f %zu %d %a %a %a %a %a %a %s\n",
                 mesh->handle.index, mesh->handle.generation, mesh->header.version, index, us, mesh->index_count,
                 found, box.min_point.x, box.min_point.y, box.min_point.z, box.max_point.x, box.max_point.y,
                 box.max_point.z, mesh->header.name ? mesh->header.name : "");
    return found;
}

namespace tgfx {
    TcMeshTransfer TcMeshBufferCache::begin_upload(IRenderDevice& device, const tc_mesh* source) {
        static auto call = resolve<TcMeshTransfer (*)(TcMeshBufferCache*, IRenderDevice&, const tc_mesh*)>(
            "_ZN4tgfx17TcMeshBufferCache12begin_uploadERNS_13IRenderDeviceEPK7tc_mesh");
        if (!mesh_memory || gettid() != getpid())
            return call(this, device, source);
        allocating_mesh = source;
        auto transfer = call(this, device, source);
        allocating_mesh = nullptr;
        return transfer;
    }

    using Pair = TcMeshBufferCache::Buffers;
    extern "C" void measure_upload_buffers(VulkanRenderDevice*, const BufferDesc&, const BufferDesc&, Pair&)
        asm("_ZN4tgfx18VulkanRenderDevice21create_upload_buffersERKNS_10BufferDescES3_RSt4pairINS_12BufferHandleES5_E");
    void measure_upload_buffers(VulkanRenderDevice* device, const BufferDesc& vertices,
                                const BufferDesc& indices, Pair& out) {
        static auto call = resolve<decltype(&measure_upload_buffers)>(
            "_ZN4tgfx18VulkanRenderDevice21create_upload_buffersERKNS_10BufferDescES3_RSt4pairINS_12BufferHandleES5_E");
        if (mesh_memory && !std::strcmp(mesh_memory, "inline")) {
            // Control on the same SDK: exactly the previous synchronous path.
            auto create = [&](BufferDesc desc) {
                desc.usage = desc.usage | BufferUsage::CopySrc;
                auto handle = device->create_buffer(desc);
                if (handle) {
                    static auto query = resolve<decltype(&vmaGetAllocationInfo)>("vmaGetAllocationInfo");
                    VmaAllocationInfo info{};
                    query(device->allocator(), device->get_buffer(handle)->allocation, &info);
                    inline_bytes += info.size;
                }
                return handle;
            };
            out.first = create(vertices);
            if (out.first)
                out.second = create(indices);
        } else {
            call(device, vertices, indices, out);
        }
        if (!mesh_memory && !trace_geometry)
            return;
        buffer_device = device;
        for (auto handle : {out.first, out.second}) {
            if (!handle)
                continue;
            const auto& resource = *device->get_buffer(handle);
            const auto& desc = resource.desc;
            unresolved.push_back(handle);
            if (trace_geometry && !resource.buffer)
                std::fprintf(stderr, "MESH_BUFFER %u %u %d\n", handle.id, unsigned(desc.usage), desc.cpu_visible);
            if (mesh_memory && allocating_mesh) {
                const auto& mesh = *allocating_mesh;
                std::fprintf(stderr, "MESH_REQUEST %u %u %u %u %s %lu %s\n", handle.id, mesh.handle.index,
                             mesh.handle.generation, buffer_version(&mesh), has_flag(desc.usage, BufferUsage::Vertex)
                             ? "VBO" : "IBO", desc.size, mesh.header.name ? mesh.header.name : mesh.header.uuid);
            }
        }
    }

    TcMeshBufferCache::Buffers TcMeshBufferCache::publish(TcMeshTransfer& transfer) {
        static auto call = resolve<Buffers (*)(TcMeshBufferCache*, TcMeshTransfer&)>(
            "_ZN4tgfx17TcMeshBufferCache7publishERNS_14TcMeshTransferE");
        static bool reject = mesh_mode && !std::strcmp(mesh_mode, "reject");
        if (reject) {
            reject = false;
            std::fprintf(stderr, "REJECT first completed mesh\n");
            return {};
        }
        return call(this, transfer);
    }

    std::pair<BufferHandle, BufferHandle> TcMeshBufferCache::ensure(IRenderDevice& device, const tc_mesh* mesh) {
        using Call = std::pair<BufferHandle, BufferHandle> (*)(TcMeshBufferCache*, IRenderDevice&, const tc_mesh*);
        static auto call = resolve<Call>("_ZN4tgfx17TcMeshBufferCache6ensureERNS_13IRenderDeviceEPK7tc_mesh");
        if (!trace_geometry || !mesh)
            return call(this, device, mesh);
        const auto start = Clock::now();
        const auto pair = call(this, device, mesh);
        const auto ms = elapsed_ms(start);
        std::fprintf(stderr, "MESH_USE %u %u %u %u %zu %zu %zu %u %u %zd %u %.6f %s %s\n",
                     mesh->handle.index, mesh->handle.generation, buffer_version(mesh), mesh->header.version,
                     tc_mesh_vertices_size(mesh), tc_mesh_indices_size(mesh), mesh->submesh_count,
                     pair.first.id, pair.second.id, draw ? ssize_t(draw->payload.mesh.submesh_index) : -1,
                     draw ? draw->payload.mesh.skinning_matrix_count : 0, ms, draw_pass ? draw_pass : "-",
                     mesh->header.name ? mesh->header.name : mesh->header.uuid);
        return pair;
    }

    TcTextureTransfer TcTextureCache::begin_upload(IRenderDevice& device, const tc_texture* source) {
        static auto call = resolve<TcTextureTransfer (*)(TcTextureCache*, IRenderDevice&, const tc_texture*)>(
            "_ZN4tgfx14TcTextureCache12begin_uploadERNS_13IRenderDeviceEPK10tc_texture");
        if (!trace_allocations || gettid() != getpid())
            return call(this, device, source);
        Allocation sample;
        current = &sample;
        const auto start = Clock::now();
        auto transfer = call(this, device, source);
        const auto total = elapsed_ms(start);
        current = nullptr;
        std::fprintf(stderr, "ALLOC_IMAGE %u %u %lu %u %lu %.6f %.6f %.6f %.6f %s\n",
                     source->width, source->height, sample.image_bytes, sample.blocks, sample.block_bytes,
                     total, sample.create_ms, sample.vma_ms, sample.allocate_ms,
                     source->name ? source->name : source->uuid);
        return transfer;
    }

    // Defining the virtual key function would emit a second device vtable.
    extern "C" TextureHandle measure_upload_image(VulkanRenderDevice*, const TextureDesc&)
        asm("_ZN4tgfx18VulkanRenderDevice19create_upload_imageERKNS_11TextureDescE");
    TextureHandle measure_upload_image(VulkanRenderDevice* device, const TextureDesc& desc) {
        static auto call = resolve<TextureHandle (*)(VulkanRenderDevice*, const TextureDesc&)>(
            "_ZN4tgfx18VulkanRenderDevice19create_upload_imageERKNS_11TextureDescE");
        if (!trace_allocations || gettid() != getpid() || !current)
            return call(device, desc);
        const auto start = Clock::now();
        const auto handle = call(device, desc);
        current->create_ms += elapsed_ms(start);
        return handle;
    }

    ITcUploadQueue* VulkanRenderDevice::upload_queue() {
        static auto call = resolve<ITcUploadQueue* (*)(VulkanRenderDevice*)>(
            "_ZN4tgfx18VulkanRenderDevice12upload_queueEv");
        if (upload_mode && !std::strcmp(upload_mode, "off"))
            return nullptr; // Same CPU preparation, synchronous first draw as reference.
        auto* queue = call(this);
        if (preload_mib)
            mesh_device = this;
        if (upload_mode) {
            uploads = queue;
            ::allocator = this->allocator();
        }
        return queue;
    }

    TextureHandle TcTextureCache::publish(TcDependencyRetirements& retirements, TcTextureTransfer& transfer) {
        static auto call = resolve<TextureHandle (*)(TcTextureCache*, TcDependencyRetirements&, TcTextureTransfer&)>(
            "_ZN4tgfx14TcTextureCache7publishERNS_23TcDependencyRetirementsERNS_17TcTextureTransferE");
        static bool reject = upload_mode && !std::strcmp(upload_mode, "reject");
        if (reject) {
            reject = false;
            std::fprintf(stderr, "REJECT first completed texture\n");
            return {};
        }
        return call(this, retirements, transfer);
    }

    TextureHandle TcTextureCache::ensure(IRenderDevice& device, TcDependencyRetirements& retirements,
                                         const tc_texture* source) {
        static auto call = resolve<TextureHandle (*)(TcTextureCache*, IRenderDevice&, TcDependencyRetirements&,
                                                      const tc_texture*)>(
            "_ZN4tgfx14TcTextureCache6ensureERNS_13IRenderDeviceERNS_23TcDependencyRetirementsEPK10tc_texture");
        const auto before = frame.images;
        const auto handle = call(this, device, retirements, source);
        if (trace_selection && source && handle &&
            used.insert({source->pool_index, source->pool_generation, source->version}).second)
            log_image("USED", source);
        if (trace_selection && source && frame.images != before)
            log_image("MISS", source);
        if (source && frame.images != before)
            std::fprintf(stderr, "IMAGE %u %u %u %lu %s\n", handle.id, source->width, source->height,
                         frame.images - before, source->name ? source->name : source->uuid);
        return handle;
    }

    void VulkanRenderDevice::upload_texture(TextureHandle handle, std::span<const uint8_t> data, uint32_t mip) {
        static auto call = resolve<void (*)(VulkanRenderDevice*, TextureHandle, std::span<const uint8_t>, uint32_t)>(
            "_ZN4tgfx18VulkanRenderDevice14upload_textureENS_13TextureHandleESt4spanIKhLm18446744073709551615EEj");
        const tc::ProfilerScope scope("Probe upload texture");
        call(this, handle, data, mip);
        frame.images += data.size();
        ++frame.uploads;
        if (data.size() >= 4 * 1024 * 1024)
            std::fprintf(stderr, "LARGE %u %u %zu\n", handle.id, mip, data.size());
    }

    void VulkanRenderDevice::upload_texture_region(TextureHandle handle, uint32_t x, uint32_t y,
                                                    uint32_t w, uint32_t h,
                                                    std::span<const uint8_t> data, uint32_t mip) {
        static auto call = resolve<void (*)(VulkanRenderDevice*, TextureHandle, uint32_t, uint32_t,
                                             uint32_t, uint32_t, std::span<const uint8_t>, uint32_t)>(
            "_ZN4tgfx18VulkanRenderDevice21upload_texture_regionENS_13TextureHandleEjjjjSt4spanIKhLm18446744073709551615EEj");
        call(this, handle, x, y, w, h, data, mip);
        // Full uploads pass through this method too. Count those only in upload_texture.
        const auto desc = texture_desc(handle);
        if (mip == 0 && (w != desc.width || h != desc.height)) {
            frame.images += data.size();
            ++frame.uploads;
            std::fprintf(stderr, "REGION %u %u %u %u %u %zu\n", handle.id, x, y, w, h, data.size());
        }
    }

    void VulkanRenderDevice::upload_buffer(BufferHandle handle, std::span<const uint8_t> data, uint64_t offset) {
        static auto call = resolve<void (*)(VulkanRenderDevice*, BufferHandle, std::span<const uint8_t>, uint64_t)>(
            "_ZN4tgfx18VulkanRenderDevice13upload_bufferENS_12BufferHandleESt4spanIKhLm18446744073709551615EEm");
        const tc::ProfilerScope scope("Probe upload buffer");
        const auto before = frame.buffers;
        call(this, handle, data, offset);
        if (trace_geometry)
            std::fprintf(stderr, "MESH_WRITE %u %zu %lu\n", handle.id, data.size(), frame.buffers - before);
    }

    TextureHandle VulkanRenderDevice::create_texture(const TextureDesc& desc) {
        static auto call = resolve<TextureHandle (*)(VulkanRenderDevice*, const TextureDesc&)>(
            "_ZN4tgfx18VulkanRenderDevice14create_textureERKNS_11TextureDescE");
        const tc::ProfilerScope scope("Probe create texture");
        const auto handle = call(this, desc);
        if (desc.width >= 2048 || desc.height >= 2048)
            std::fprintf(stderr, "EXTENT %u %u %u %u %u\n", handle.id, desc.width, desc.height,
                         desc.mip_levels, unsigned(desc.format));
        return handle;
    }

    BufferHandle VulkanRenderDevice::create_buffer(const BufferDesc& desc) {
        static auto call = resolve<BufferHandle (*)(VulkanRenderDevice*, const BufferDesc&)>(
            "_ZN4tgfx18VulkanRenderDevice13create_bufferERKNS_10BufferDescE");
        const tc::ProfilerScope scope("Probe create buffer");
        const auto handle = call(this, desc);
        if (trace_geometry && handle) {
            std::fprintf(stderr, "MESH_BUFFER %u %u %d\n", handle.id, unsigned(desc.usage), desc.cpu_visible);
            const auto buffer = get_buffer(handle)->buffer;
            if (has_flag(desc.usage, BufferUsage::CopySrc) &&
                (has_flag(desc.usage, BufferUsage::Vertex) || has_flag(desc.usage, BufferUsage::Index)))
                queued_buffers[buffer] = handle.id;
            else
                queued_buffers.erase(buffer);
        }
        return handle;
    }

    PipelineHandle VulkanRenderDevice::create_pipeline(const PipelineDesc& desc) {
        static auto call = resolve<PipelineHandle (*)(VulkanRenderDevice*, const PipelineDesc&)>(
            "_ZN4tgfx18VulkanRenderDevice15create_pipelineERKNS_12PipelineDescE");
        const tc::ProfilerScope scope("Probe create pipeline");
        return call(this, desc);
    }

    void VulkanRenderDevice::drain_pending_destroy(PendingDestroyQueue& queue) {
        static auto call = resolve<void (*)(VulkanRenderDevice*, PendingDestroyQueue&)>(
            "_ZN4tgfx18VulkanRenderDevice21drain_pending_destroyERNS0_19PendingDestroyQueueE");
        const tc::ProfilerScope scope("Probe drain pending destroy");
        const auto count = queue.vma_buffers.size();
        const auto pending = completed_staging_bytes();
        call(this, queue);
        if (count >= 10)
            std::fprintf(stderr, "RETIRE %zu\n", count);
        if (pending || completed_staging_bytes())
            std::fprintf(stderr, "STAGING %zu %lu\n", completed_staging_.size(), completed_staging_bytes());
    }
}

extern "C" void vkCmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n,
                                const VkBufferCopy* regions) {
    static auto call = resolve<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer", "libvulkan.so.1");
    call(cmd, src, dst, n, regions);
    for (uint32_t i = 0; i < n; ++i)
        frame.buffers += regions[i].size;
    std::erase_if(unresolved, [](tgfx::BufferHandle handle) {
        auto* resource = buffer_device->get_buffer(handle);
        if (!resource) return true;
        if (!resource->buffer) return false;
        queued_buffers[resource->buffer] = handle.id;
        if (mesh_memory)
            std::fprintf(stderr, "MESH_BIND %u %p\n", handle.id, static_cast<void*>(resource->buffer));
        return true;
    });
    if (trace_geometry && queued_buffers.contains(dst)) {
        for (uint32_t i = 0; i < n; ++i)
            std::fprintf(stderr, "MESH_RANGE %u %lu %lu %u\n", queued_buffers.at(dst),
                         regions[i].dstOffset, regions[i].size, i);
    }
    ++frame.copies;
}

extern "C" VkResult vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    static auto present = resolve<PFN_vkQueuePresentKHR>("vkQueuePresentKHR", "libvulkan.so.1");
    static auto wait = resolve<PFN_vkQueueWaitIdle>("vkQueueWaitIdle", "libvulkan.so.1");
    static const bool drain = std::getenv("PROBE_DRAIN_QUEUE") != nullptr;
    if (drain) {
        const tc::ProfilerScope scope("Probe queue idle");
        const auto result = wait(queue);
        if (result != VK_SUCCESS) {
            std::fprintf(stderr, "vkQueueWaitIdle failed: %d\n", result);
            return result;
        }
    }
    if (uploads) {
        const auto s = uploads->stats();
        std::fprintf(stderr, "QUEUE %zu %lu %lu %lu %lu %lu %lu %lu %lu\n", s.in_flight, s.submissions, s.copies,
                     s.texture_bytes, s.staging_capacity, s.staging_allocation_bytes, s.texture_allocation_bytes,
                     s.mesh_bytes, s.mesh_allocation_bytes + inline_bytes);
    }
    std::fprintf(stderr, "TRANSFER %u %lu %u %lu\n", frame.uploads, frame.images, frame.copies, frame.buffers);
    frame = {};
    used.clear();
    const tc::ProfilerScope scope("Probe present");
    return present(queue, info);
}
