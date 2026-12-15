#include "vulkan_pipeline_storage.hpp"
#include "tgfx2/vulkan/vulkan_render_device.hpp"
#include <tcbase/tc_log.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace tgfx {
    namespace {
        namespace fs = std::filesystem;
        using namespace pipeline_storage;

        Bytes load(const fs::path& path, const VkPhysicalDeviceProperties& props) {
            if (!fs::exists(path))
                return {};
            const auto size = fs::file_size(path);
            if (size < envelope || size > limit + envelope)
                throw std::runtime_error("invalid file size");
            std::ifstream file(path, std::ios::binary);
            uint8_t header[envelope];
            Bytes bytes(size - envelope);
            if (!file.read(reinterpret_cast<char*>(header), envelope) ||
                !file.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) ||
                file.peek() != std::char_traits<char>::eof() || !valid_envelope(header, bytes, props))
                throw std::runtime_error("corrupt or incompatible Vulkan cache");
            return bytes;
        }

        void save(const fs::path& path, const Bytes& data, const VkPhysicalDeviceProperties& props) {
            if (!compatible(data, props))
                throw std::runtime_error("driver returned unsupported cache data");
            Bytes header;
            append_word(header, magic);
            append_word(header, props.driverVersion);
            append_word(header, static_cast<uint32_t>(data.size()));
            append_word(header, checksum(data));

            if (path.has_parent_path())
                fs::create_directories(path.parent_path());
            auto temp = path;
            temp += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
#ifdef _WIN32
            auto* file = _wfopen(temp.c_str(), L"wbx");
#else
            auto* file = std::fopen(temp.c_str(), "wbx");
#endif
            if (!file)
                throw std::runtime_error("cannot create temporary file");
            const bool written = std::fwrite(header.data(), 1, header.size(), file) == header.size() &&
                                 std::fwrite(data.data(), 1, data.size(), file) == data.size();
            const bool closed = std::fclose(file) == 0;
            std::error_code error;
            if (written && closed) {
                fs::rename(temp, path, error);
                if (!error)
                    return;
            }
            std::error_code ignored;
            fs::remove(temp, ignored);
            throw std::runtime_error(error ? error.message() : "short write");
        }
    } // namespace

    VulkanPipelineStorage vulkan_pipeline_storage_from_environment() {
        const auto* path = std::getenv("TERMIN_VULKAN_PIPELINE_CACHE");
        const auto* write = std::getenv("TERMIN_VULKAN_PIPELINE_CACHE_WRITE");
        return {path ? path : "", write && std::strcmp(write, "1") == 0};
    }

    void VulkanRenderDevice::init_pipeline_cache(const VkPhysicalDeviceProperties& props) {
        if (pipeline_storage_.path.empty())
            return;
        Bytes data;
        try {
            data = load(pipeline_storage_.path, props);
        } catch (const std::exception& e) {
            tc_log_warn("[Vulkan] ignoring pipeline cache '%s': %s", pipeline_storage_.path.c_str(), e.what());
        }

        // Without EXTERNALLY_SYNCHRONIZED the driver synchronizes simultaneous
        // pipeline creations. Data is only exported after joining the worker.
        VkPipelineCacheCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        info.initialDataSize = data.size();
        info.pInitialData = data.data();
        auto result = device_ops_.create_pipeline_cache(device_, &info, nullptr, &pipeline_cache_);
        if (result != VK_SUCCESS && !data.empty()) {
            tc_log_warn("[Vulkan] driver rejected pipeline cache (%d), retrying empty", int(result));
            info.initialDataSize = 0;
            info.pInitialData = nullptr;
            result = device_ops_.create_pipeline_cache(device_, &info, nullptr, &pipeline_cache_);
        }
        if (result != VK_SUCCESS) {
            pipeline_cache_ = VK_NULL_HANDLE;
            tc_log_warn("[Vulkan] cannot create pipeline cache (%d)", int(result));
        }
    }

    void VulkanRenderDevice::finish_pipeline_cache() {
        if (!pipeline_cache_)
            return;
        if (pipeline_storage_.writable) {
            try {
                size_t size = 0;
                if (device_ops_.get_pipeline_cache_data(device_, pipeline_cache_, &size, nullptr) != VK_SUCCESS ||
                    size == 0 || size > limit)
                    throw std::runtime_error("invalid cache size");
                Bytes data(size);
                if (device_ops_.get_pipeline_cache_data(device_, pipeline_cache_, &size, data.data()) != VK_SUCCESS ||
                    size > data.size())
                    throw std::runtime_error("cannot read cache data");
                data.resize(size);
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(physical_device_, &props);
                save(pipeline_storage_.path, data, props);
            } catch (const std::exception& e) {
                tc_log_warn("[Vulkan] cannot save pipeline cache '%s': %s", pipeline_storage_.path.c_str(), e.what());
            }
        }
        vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        pipeline_cache_ = VK_NULL_HANDLE;
    }
} // namespace tgfx
