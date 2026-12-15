#include "../src/tgfx2/vulkan/vulkan_pipeline_storage.hpp"
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/vulkan/vulkan_render_device.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

using namespace tgfx;
namespace fs = std::filesystem;

namespace {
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

    VkPhysicalDeviceProperties run_device(const fs::path& file, bool write, bool compile = false) {
        VulkanDeviceCreateInfo info;
        info.pipeline_storage = {file.string(), write};
        VulkanRenderDevice device(info);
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

    using Bytes = std::vector<uint8_t>;

    Bytes read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    void put(Bytes& bytes, size_t offset, uint32_t word) {
        for (size_t i = 0; i < 4; ++i)
            bytes.at(offset + i) = static_cast<uint8_t>(word >> (8 * i));
    }

    void run(const fs::path& directory) {
        run_device({}, true);
        auto file = directory / "cache.bin";
        run_device(file, false);
        require(!fs::exists(file), "read-only cache created a file");
        const auto props = run_device(file, true, true);
        const auto data = read(file);
        require(data.size() >= 48, "missing envelope or Vulkan header");
        const auto valid = [&](std::span<const uint8_t> bytes) {
            return pipeline_storage::valid_envelope(bytes.first(16), bytes.subspan(16), props);
        };
        require(valid(data), "driver cache should survive a round trip");
        run_device(file, false);
        require(read(file) == data, "read-only cache changed");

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
        run_device(file, true);
        require(read(file).size() >= 48, "truncated cache prevented recovery");
        // A directory cannot be atomically replaced by a file. The previous
        // destination must stay intact and the temporary file must disappear.
        fs::create_directory(directory / "blocked");
        run_device(directory / "blocked", true);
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
