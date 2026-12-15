// Linux diagnostic DSO. One Player device. Key snapshots stay on the owner,
// worker calls log elapsed time without using the window's profiler stack.
// Load instead of cold_relay_vulkan.cpp, alongside cold_relay_frames.c.
#include <tgfx2/vulkan/vulkan_render_device.hpp>
#include <tgfx2/tc_shader_cache.hpp>
#include <tgfx2/tc_shader_bridge.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <termin/render/shader_usage_collector.hpp>
#include <algorithm>
#include <chrono>
#include <tgfx/resources/tc_shader.h>
#include <tcbase/profiler_scope.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unistd.h>

namespace {
    [[noreturn]] void fail(const char* operation) {
        std::fprintf(stderr, "[pipeline probe] failed: %s\n", operation);
        std::abort();
    }

    template<class T>
    T resolve(const char* symbol, const char* library = "libvulkan.so.1") {
        auto* handle = dlopen(library, RTLD_LAZY | RTLD_NOLOAD);
        auto* address = handle ? dlsym(handle, symbol) : nullptr;
        if (!address) fail(symbol);
        return reinterpret_cast<T>(address);
    }

    const char* seed = std::getenv("PROBE_CACHE_IN");
    const char* save = std::getenv("PROBE_CACHE_OUT");
    VkPipelineCache cache = VK_NULL_HANDLE;
    VkDevice owner = VK_NULL_HANDLE;
    std::unordered_map<VkShaderModule, uint64_t> modules;
    std::unordered_map<uint32_t, std::string> versions;
    using Clock = std::chrono::steady_clock;
    struct Resolution {
        double ensure = 0, stages = 0;
        unsigned loads = 0;
    };
    // Only the Player owner enters ScenePipelineUsage::resolve.
    Resolution* current = nullptr;
    double elapsed(Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    std::string identity(const tc_shader& shader) {
        return std::string(shader.uuid) + "/" + shader.source_hash + "/" + std::to_string(shader.version);
    }

    // Experiment only: accept our own blob from a previous run on this adapter.
    void make_cache(VkPhysicalDevice physical, VkDevice device) {
        VkPhysicalDeviceProperties props{};
        resolve<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(physical, &props);
        std::vector<char> bytes;
        if (seed) {
            std::ifstream input(seed, std::ios::binary | std::ios::ate);
            auto length = input.tellg();
            VkPipelineCacheHeaderVersionOne h{};
            if (length < std::streamoff(sizeof(h)) || length > (256 << 20)) fail("cache length");
            bytes.resize(size_t(length));
            if (!input.seekg(0).read(bytes.data(), length)) fail("read cache");
            std::memcpy(&h, bytes.data(), sizeof(h));
            if (h.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || h.headerSize != sizeof(h) ||
                h.vendorID != props.vendorID || h.deviceID != props.deviceID ||
                std::memcmp(h.pipelineCacheUUID, props.pipelineCacheUUID, VK_UUID_SIZE))
                fail("incompatible cache");
        }
        VkPipelineCacheCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        info.initialDataSize = bytes.size();
        info.pInitialData = bytes.data();
        if (resolve<PFN_vkCreatePipelineCache>("vkCreatePipelineCache")(device, &info, nullptr, &cache) != VK_SUCCESS)
            fail("create cache");
        owner = device;
        std::fprintf(stderr, "CACHE_IN %zu %s driver=%u\n", bytes.size(), props.deviceName, props.driverVersion);
    }

    // Use shader content instead of process-local handles. Keep the actual
    // vertex input and fixed-function state, including inactive fields.
    std::string describe(tgfx::VulkanRenderDevice& device, const tgfx::PipelineDesc& d) {
        std::ostringstream s;
        for (auto handle : {d.vertex_shader, d.fragment_shader, d.geometry_shader}) {
            if (auto* shader = handle ? device.get_shader(handle) : nullptr) {
                auto it = modules.find(shader->module);
                if (it == modules.end()) fail("missing shader module");
                s << shader->debug_name << ':' << shader->entry_point << '@' << std::hex << it->second << std::dec;
            }
            s << '\t';
        }
        for (const auto& layout : d.vertex_layouts) {
            s << layout.stride << '/' << layout.per_instance << '/' << layout.use_shader_input_locations << '[';
            for (uint32_t i = 0; i < layout.attribute_count; ++i) {
                const auto& a = layout.attributes[i];
                s << a.location << ':' << int(a.format) << ':' << a.offset << ':'
                  << (a.semantic ? a.semantic : "") << ',';
            }
            s << ']';
        }
        const auto& r = d.raster;
        const auto& z = d.depth_stencil;
        const auto& b = d.blend;
        const auto& m = d.color_mask;
        s << '\t' << int(d.topology) << '/' << int(d.strip_index_format)
          << '\t' << int(r.cull) << '/' << int(r.front_face) << '/' << int(r.polygon_mode) << '/'
          << r.depth_bias_enabled << '/' << std::hexfloat << r.depth_bias_constant << '/' << r.depth_bias_slope
          << '/' << r.depth_bias_clamp << '\t' << z.depth_test << '/' << z.depth_write << '/' << int(z.depth_compare)
          << '\t' << b.enabled << '/' << int(b.src_color) << '/' << int(b.dst_color) << '/' << int(b.color_op)
          << '/' << int(b.src_alpha) << '/' << int(b.dst_alpha) << '/' << int(b.alpha_op)
          << '\t' << m.r << m.g << m.b << m.a << '\t';
        for (auto format : d.color_formats) s << int(format) << ',';
        s << '/' << int(d.depth_format) << '/' << d.sample_count << '/' << d.view_count << '/' << d.color_resolve_mask;
        auto it = versions.find(d.vertex_shader.id);
        s << '\t' << (it == versions.end() ? "-" : it->second);
        return s.str();
    }
}

// Keep shader selection and scene loading identical in the paired runs.
// Drop only the new pipeline requests, before device-side resolution.
namespace termin {
    tgfx::PipelineCacheKey ScenePipelineUsage::resolve(tgfx::RenderContext2& context,
                                                       const tgfx::PreparedShader* prepared) const {
        static auto call = ::resolve<tgfx::PipelineCacheKey (*)(const ScenePipelineUsage*, tgfx::RenderContext2&,
                                                                const tgfx::PreparedShader*)>(
            "_ZNK6termin18ScenePipelineUsage7resolveERN4tgfx14RenderContext2EPKNS1_14PreparedShaderE",
            "libtermin_render.so");
        static const bool reload = std::getenv("PROBE_RELOAD_STAGES") != nullptr;
        Resolution item;
        current = &item;
        const auto start = Clock::now();
        auto key = call(this, context, reload ? nullptr : prepared);
        const auto total = elapsed(start);
        current = nullptr;
        const auto source = shader.read();
        std::fprintf(stderr, "RESOLVE\t%d\t%.6f\t%.6f\t%.6f\t%u\t%s\t%s\n", int(input),
                     total, item.ensure, item.stages, item.loads, identity(*source.get()).c_str(),
                     source->name ? source->name : "");
        return key;
    }

    bool tgfx2_load_or_compile_shader_artifact_for_target(const ShaderArtifactResolver& settings, tc_shader* shader,
                                                         tgfx::ShaderArtifactTarget target, tgfx::ShaderStage stage,
                                                         std::vector<uint8_t>& out, ShaderArtifactLoadStatus* status,
                                                         std::string* layout) {
        static auto call = resolve<decltype(&tgfx2_load_or_compile_shader_artifact_for_target)>(
            "_ZN6termin48tgfx2_load_or_compile_shader_artifact_for_targetERKNS_22ShaderArtifactResolverEP9tc_shader"
            "N4tgfx20ShaderArtifactTargetENS5_11ShaderStageERSt6vectorIhSaIhEEPNS_24ShaderArtifactLoadStatusE"
            "PNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE", "libtermin_graphics2.so.0");
        if (gettid() != getpid() || !current)
            return call(settings, shader, target, stage, out, status, layout);
        const auto start = Clock::now();
        auto ok = call(settings, shader, target, stage, out, status, layout);
        current->stages += elapsed(start);
        ++current->loads;
        return ok;
    }

    std::vector<TcShader> collect_render_usages_for_pipeline(tc_scene_handle scene, const RenderPipeline& pipeline,
                                                            tgfx::PixelFormat output,
                                                            std::vector<ScenePipelineUsage>* plans,
                                                            ScenePipelineInputs inputs) {
        static auto call = resolve<decltype(&collect_render_usages_for_pipeline)>(
            "_ZN6termin34collect_render_usages_for_pipelineE15tc_scene_handleRKNS_14RenderPipelineEN4tgfx11PixelFormatE"
            "PSt6vectorINS_18ScenePipelineUsageESaIS7_EENS_19ScenePipelineInputsE", "libtermin_render.so");
        auto shaders = call(scene, pipeline, output, plans, inputs);
        if (plans && std::getenv("PROBE_COLOR_ONLY"))
            std::erase_if(*plans, [](const auto& usage) { return usage.input != ScenePipelineUsage::Input::MaterialMesh; });
        return shaders;
    }
}

extern "C" VkResult vkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                                     const VkAllocationCallbacks* alloc, VkDevice* device) {
    static auto call = resolve<PFN_vkCreateDevice>("vkCreateDevice");
    auto result = call(physical, info, alloc, device);
    if (result == VK_SUCCESS && (seed || save)) {
        if (owner) fail("multiple devices");
        make_cache(physical, *device);
    }
    return result;
}

extern "C" void vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc) {
    if (device && device == owner) {
        if (save) {
            auto get = resolve<PFN_vkGetPipelineCacheData>("vkGetPipelineCacheData");
            size_t length = 0;
            if (get(device, cache, &length, nullptr) != VK_SUCCESS) fail("measure cache");
            std::vector<char> bytes(length);
            if (get(device, cache, &length, bytes.data()) != VK_SUCCESS) fail("read device cache");
            std::ofstream out(save, std::ios::binary);
            out.write(bytes.data(), length);
            out.close();
            if (!out) fail("save cache");
            std::fprintf(stderr, "CACHE_OUT %zu\n", length);
        }
        resolve<PFN_vkDestroyPipelineCache>("vkDestroyPipelineCache")(device, cache, nullptr);
        cache = VK_NULL_HANDLE;
        owner = VK_NULL_HANDLE;
    }
    resolve<PFN_vkDestroyDevice>("vkDestroyDevice")(device, alloc);
}

extern "C" VkResult vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* info,
                                           const VkAllocationCallbacks* alloc, VkShaderModule* module) {
    static auto call = resolve<PFN_vkCreateShaderModule>("vkCreateShaderModule");
    auto result = call(device, info, alloc, module);
    if (result == VK_SUCCESS) {
        uint64_t hash = 14695981039346656037ull;
        const auto* data = reinterpret_cast<const unsigned char*>(info->pCode);
        for (size_t i = 0; i < info->codeSize; ++i) hash = (hash ^ data[i]) * 1099511628211ull;
        modules[*module] = hash;
    }
    return result;
}

namespace tgfx {
    std::shared_ptr<const PreparedShader> prepare_shader_artifacts(
        const termin::ShaderArtifactResolver& resolver, const ShaderPreparationTarget& target,
        const tc_shader* source, std::stop_token stop) {
        static auto call = resolve<decltype(&prepare_shader_artifacts)>(
            "_ZN4tgfx24prepare_shader_artifactsERKN6termin22ShaderArtifactResolverERKNS_23ShaderPreparationTargetEPK9tc_shaderSt10stop_token",
            "libtermin_graphics2.so.0");
        const auto ok = call(resolver, target, source, stop);
        if (ok && source && gettid() != getpid()) std::fprintf(stderr, "PREPARED\t%s\n", identity(*source).c_str());
        return ok;
    }

    bool TcShaderCache::ensure(IRenderDevice& device, TcDependencyRetirements& retirements, const tc_shader* source,
                               ShaderHandle* vs, ShaderHandle* fs, std::shared_ptr<const tc_shader>* resolved,
                               const PreparedShader* prepared) {
        static auto call = resolve<bool (*)(TcShaderCache*, IRenderDevice&, TcDependencyRetirements&,
            const tc_shader*, ShaderHandle*, ShaderHandle*, std::shared_ptr<const tc_shader>*, const PreparedShader*)>(
            "_ZN4tgfx13TcShaderCache6ensureERNS_13IRenderDeviceERNS_23TcDependencyRetirementsEPK9tc_shaderPNS_12ShaderHandleES9_PSt10shared_ptrIS6_EPKNS_14PreparedShaderE",
            "libtermin_graphics2.so.0");
        const auto start = Clock::now();
        const auto ok = call(this, device, retirements, source, vs, fs, resolved, prepared);
        if (current) current->ensure += elapsed(start);
        if (ok && vs && *vs && source && !versions.contains(vs->id))
            versions.emplace(vs->id, identity(*source));
        return ok;
    }

    // Erase on first use to avoid timing/logging the same key on every draw.
    static std::unordered_map<PipelineCacheKey, size_t, PipelineCacheKeyHash, PipelineCacheKeyEqual> planned;

    bool PipelineCache::supports_preparation() const {
        static auto call = resolve<bool (*)(const PipelineCache*)>(
            "_ZNK4tgfx13PipelineCache20supports_preparationEv", "libtermin_graphics2.so.0");
        return !std::getenv("PROBE_SKIP_PIPELINE_PREPARATION") && call(this);
    }

    PipelineBatch PipelineCache::prepare(std::vector<PipelineCacheKey> keys) {
        static auto call = resolve<PipelineBatch (*)(PipelineCache*, std::vector<PipelineCacheKey>)>(
            "_ZN4tgfx13PipelineCache7prepareESt6vectorINS_16PipelineCacheKeyESaIS2_EE", "libtermin_graphics2.so.0");
        static size_t serial = 0;
        for (const auto& key : keys) {
            // Explicit preload and transition may submit the same pending
            // lookup twice. Only the first registration can produce a USED.
            if (planned.emplace(key, ++serial).second)
                std::fprintf(stderr, "PLAN\t%zu\t%zu\n", serial, PipelineCacheKeyHash{}(key));
        }
        const auto start = Clock::now();
        auto batch = call(this, std::move(keys));
        std::fprintf(stderr, "CACHE_PREPARE\t%.6f\n", elapsed(start));
        return batch;
    }

    PipelineHandle PipelineCache::get(const PipelineCacheLookupKey& key) {
        static auto call = resolve<PipelineHandle (*)(PipelineCache*, const PipelineCacheLookupKey&)>(
            "_ZN4tgfx13PipelineCache3getERKNS_22PipelineCacheLookupKeyE", "libtermin_graphics2.so.0");
        if (!planned.empty()) {
            auto it = planned.find(key);
            if (it != planned.end()) {
                std::fprintf(stderr, "USED\t%zu\t%zu\n", it->second, PipelineCacheKeyHash{}(key));
                planned.erase(it);
            }
        }
        return call(this, key);
    }

    static bool drawing = false;
    bool VulkanRenderDevice::prepare_pipeline(const PipelineDesc& desc, PreparedPipeline& work) {
        static auto call = resolve<bool (*)(VulkanRenderDevice*, const PipelineDesc&, PreparedPipeline&)>(
            "_ZN4tgfx18VulkanRenderDevice16prepare_pipelineERKNS_12PipelineDescERNS0_16PreparedPipelineE",
            "libtermin_graphics2.so.0");
        if (!drawing) std::fprintf(stderr, "ASYNC\t%s\n", describe(*this, desc).c_str());
        return call(this, desc, work);
    }

    PipelineHandle VulkanRenderDevice::create_pipeline(const PipelineDesc& desc) {
        static auto call = resolve<PipelineHandle (*)(VulkanRenderDevice*, const PipelineDesc&)>(
            "_ZN4tgfx18VulkanRenderDevice15create_pipelineERKNS_12PipelineDescE", "libtermin_graphics2.so.0");
        static int serial = 0;
        const auto label = "PSO " + std::to_string(++serial);
        std::fprintf(stderr, "PIPELINE\t%d\t%d\t%d\t%s\n", serial, getpid(), gettid(), describe(*this, desc).c_str());
        const tc::ProfilerScope scope(label.c_str());
        drawing = true;
        auto handle = call(this, desc);
        drawing = false;
        return handle;
    }
}

extern "C" VkResult vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache application_cache, uint32_t count,
                                                const VkGraphicsPipelineCreateInfo* infos,
                                                const VkAllocationCallbacks* alloc, VkPipeline* output) {
    static auto call = resolve<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines");
    if (count != 1 || ((seed || save) && (application_cache || device != owner))) fail("unexpected pipeline call");
    const auto active = application_cache ? application_cache : cache;
    if (gettid() != getpid()) {
        const auto start = std::chrono::steady_clock::now();
        auto result = call(device, active, count, infos, alloc, output);
        const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
        std::fprintf(stderr, "WORKER\t%d\t%.6f\t%d\n", gettid(), elapsed.count(), int(result));
        return result;
    }
    const tc::ProfilerScope scope("vkCreateGraphicsPipelines");
    return call(device, active, count, infos, alloc, output);
}

extern "C" VkResult vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* info,
                                                const VkAllocationCallbacks* alloc, VkDescriptorSetLayout* layout) {
    static auto call = resolve<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout");
    const tc::ProfilerScope scope("vkCreateDescriptorSetLayout");
    return call(device, info, alloc, layout);
}

extern "C" VkResult vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                           const VkAllocationCallbacks* alloc, VkPipelineLayout* layout) {
    static auto call = resolve<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout");
    const tc::ProfilerScope scope("vkCreatePipelineLayout");
    return call(device, info, alloc, layout);
}

extern "C" VkResult vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* info,
                                       const VkAllocationCallbacks* alloc, VkRenderPass* pass) {
    static auto call = resolve<PFN_vkCreateRenderPass>("vkCreateRenderPass");
    const tc::ProfilerScope scope("vkCreateRenderPass");
    return call(device, info, alloc, pass);
}
