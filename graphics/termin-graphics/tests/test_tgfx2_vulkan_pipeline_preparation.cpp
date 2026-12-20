#include "../src/tgfx2/vulkan/vulkan_pipeline_storage.hpp"
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/vulkan/vulkan_render_device.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

using namespace tgfx;
namespace fs = std::filesystem;

namespace {
    using Bytes = std::vector<uint8_t>;

    void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    PipelineCacheLookupKey make_key(VulkanRenderDevice& device) {
        ShaderDesc shader;
        shader.stage = ShaderStage::Vertex;
        shader.source = "#version 450\nvoid main(){ gl_Position=vec4(0,0,0,1); }";
        PipelineCacheLookupKey key;
        key.vertex_shader = device.create_shader(shader);
        shader.stage = ShaderStage::Fragment;
        shader.source = "#version 450\nlayout(location=0) out vec4 c; void main(){ c=vec4(1); }";
        key.fragment_shader = device.create_shader(shader);
        return key;
    }

    VkPhysicalDeviceProperties run_device(const fs::path& file, bool write,
                                          const vulkan_detail::DeviceOps& ops = {}, bool compile = false) {
        VulkanDeviceCreateInfo info;
        info.pipeline_storage = {file.string(), write};
        VulkanRenderDevice device(info, ops);
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device.physical_device(), &properties);
        if (!compile)
            return properties;
        PipelineCache cache(device);
        auto key = make_key(device);
        auto batch = cache.prepare({PipelineCacheKey(key)});
        require(cache.advance(batch) == PipelineProgress::Pending, "synchronous preparation");
        require(!fs::exists(file), "unexpected file access during compilation");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (cache.advance(batch) == PipelineProgress::Pending) {
            require(std::chrono::steady_clock::now() < deadline, "pipeline worker stalled");
            std::this_thread::yield();
        }
        require(cache.size() == 1 && cache.get(key) && cache.stats().miss_count == 0, "missing async result");
        require(!fs::exists(file), "cache saved in a frame");
        cache.clear();
        batch = cache.prepare({PipelineCacheKey(key)});
        require(cache.advance(batch) == PipelineProgress::Pending, "cannot resubmit");
        // The worker is allowed to be inside vkCreateGraphicsPipelines here.
        // Destroying the ticket, both shaders and the device must remain safe.
        device.destroy(key.vertex_shader);
        device.destroy(key.fragment_shader);
        return properties;
    }

    Bytes read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    void put(Bytes& bytes, size_t offset, uint32_t word) {
        for (size_t i = 0; i < 4; ++i)
            bytes.at(offset + i) = static_cast<uint8_t>(word >> (8 * i));
    }

    Bytes driver_data;

    VKAPI_ATTR VkResult VKAPI_CALL
    observe_driver_data(VkDevice device, VkPipelineCache cache, size_t* size, void* output) {
        const auto capacity = *size;
        const auto result = vkGetPipelineCacheData(device, cache, size, output);
        if (output && result == VK_SUCCESS && *size <= capacity) {
            const auto* bytes = static_cast<const uint8_t*>(output);
            driver_data.assign(bytes, bytes + *size);
        }
        return result;
    }

    bool finish_rejection_capture() {
        bool rejected = false;
        tc_log_record record{};
        while (tc_log_capture_drain(&record, 1, nullptr)) {
            if (record.level == TC_LOG_WARN && std::strstr(record.message, "driver returned unsupported cache data"))
                rejected = true;
        }
        tc_log_capture_stop();
        return rejected;
    }

    VkPhysicalDeviceProperties check_driver(const fs::path& file) {
        // A driver can report success with fewer bytes than its own header
        // size. Only the returned byte count belongs to the caller.
        require(tc_log_capture_start(64), "cannot capture Vulkan diagnostics");
        const auto props = run_device(file, true, {.get_pipeline_cache_data = observe_driver_data}, true);
        const bool rejected = finish_rejection_capture();
        require(!driver_data.empty(), "driver did not return pipeline cache data");
        if (!pipeline_storage::compatible(driver_data, props)) {
            require(rejected && !fs::exists(file), "incompatible driver cache must be diagnosed and discarded");
            return props;
        }
        const auto data = read(file);
        require(!rejected && data.size() == 16 + driver_data.size(), "wrong driver cache size");
        require(pipeline_storage::valid_envelope({data.data(), 16}, {data.data() + 16, driver_data.size()}, props) &&
                    std::memcmp(data.data() + 16, driver_data.data(), driver_data.size()) == 0,
                "driver cache should survive a round trip");
        run_device(file, false);
        require(read(file) == data, "read-only driver cache changed");
        return props;
    }

    // Test the storage contract on every driver, even those with no usable
    // export. Never pass synthetic cache bytes into a real Vulkan driver.
    Bytes exported, imported;
    size_t written = 0;
    VKAPI_ATTR VkResult VKAPI_CALL
    export_cache(VkDevice, VkPipelineCache, size_t* size, void* output) {
        if (output) {
            if (*size < exported.size())
                return VK_INCOMPLETE;
            std::memcpy(output, exported.data(), exported.size());
        }
        *size = output ? written : exported.size();
        return VK_SUCCESS;
    }

    VKAPI_ATTR VkResult VKAPI_CALL import_cache(VkDevice device, const VkPipelineCacheCreateInfo* info,
                                                const VkAllocationCallbacks* allocator, VkPipelineCache* cache) {
        imported.clear();
        if (info->initialDataSize) {
            const auto* data = static_cast<const uint8_t*>(info->pInitialData);
            imported.assign(data, data + info->initialDataSize);
        }
        auto empty = *info;
        empty.initialDataSize = 0;
        empty.pInitialData = nullptr;
        return vkCreatePipelineCache(device, &empty, allocator, cache);
    }

    void run(const fs::path& directory) {
        run_device({}, true);
        auto file = directory / "cache.bin";
        run_device(file, false);
        require(!fs::exists(file), "read-only cache created a file");
        const auto props = check_driver(directory / "native.bin");
        vulkan_detail::DeviceOps ops;
        ops.create_pipeline_cache = import_cache;
        ops.get_pipeline_cache_data = export_cache;
        pipeline_storage::append_word(exported, 16 + VK_UUID_SIZE);
        pipeline_storage::append_word(exported, VK_PIPELINE_CACHE_HEADER_VERSION_ONE);
        pipeline_storage::append_word(exported, props.vendorID);
        pipeline_storage::append_word(exported, props.deviceID);
        exported.insert(exported.end(), props.pipelineCacheUUID, props.pipelineCacheUUID + VK_UUID_SIZE);
        written = exported.size();
        run_device(file, true, ops);
        const auto data = read(file);
        require(data.size() >= 48, "missing envelope or Vulkan header");
        const auto valid = [&](std::span<const uint8_t> bytes) {
            return pipeline_storage::valid_envelope(bytes.first(16), bytes.subspan(16), props);
        };
        require(valid(data), "valid cache should survive a round trip");
        run_device(file, false, ops);
        require(imported == exported, "storage did not return the full cache");
        require(read(file) == data, "read-only cache changed");

        // Even when the entire buffer looks valid, the driver can report
        // that only the first 20 bytes are available for application use.
        written = 20;
        run_device(file, true, ops);
        require(read(file) == data, "truncated driver export replaced a valid cache");
        const auto missing = directory / "rejected.bin";
        require(tc_log_capture_start(64), "cannot capture Vulkan diagnostics");
        run_device(missing, true, ops);
        require(finish_rejection_capture(), "missing diagnostic for truncated driver export");
        require(!fs::exists(missing), "truncated driver export created a new cache");
        written = exported.size();

        // Test actual loading. Repair the checksum after mutating a Vulkan
        // header field so each independent compatibility check is exercised.
        for (size_t offset : {0, 4, 8, 12, 16, 20, 24, 28, 32}) {
            auto broken = data;
            broken[offset] ^= 1;
            if (offset >= 16) {
                uint32_t hash = 2166136261u;
                for (size_t i = 16; i < broken.size(); ++i)
                    hash = (hash ^ broken[i]) * 16777619u;
                put(broken, 12, hash);
            }
            require(!valid(broken), "bad cache would reach the driver");
        }
        std::ofstream(file, std::ios::binary) << "short";
        run_device(file, true, ops);
        require(imported.empty() && read(file) == data, "truncated cache prevented recovery");
        // A directory cannot be atomically replaced by a file. The previous
        // destination must stay intact and the temporary file must disappear.
        fs::create_directory(directory / "blocked");
        run_device(directory / "blocked", true, ops);
        require(fs::is_directory(directory / "blocked"), "clobbered existing directory");
        for (const auto& entry : fs::directory_iterator(directory))
            require(entry.path().extension() == ".bin" || entry.is_directory(), "leaked temporary file");
    }
} // namespace

int main() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    auto directory = fs::temp_directory_path() / ("termin-vulkan-preparation-" + std::to_string(nonce));
    if (!fs::create_directory(directory))
        return 1;
    try {
        run(directory);
        fs::remove_all(directory);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Vulkan pipeline preparation: %s\n", e.what());
        fs::remove_all(directory);
        return 1;
    }
}
