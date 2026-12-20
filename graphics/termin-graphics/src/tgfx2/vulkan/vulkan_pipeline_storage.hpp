#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vulkan/vulkan.h>

namespace tgfx::pipeline_storage {
    using Bytes = std::vector<uint8_t>;
    constexpr size_t limit = 128u << 20;
    // Do not share driver blobs between processes with a different pointer ABI.
    constexpr uint32_t magic = sizeof(void*) == 8 ? 0x31435054 : 0x31637054; // TPC1 / Tpc1
    constexpr size_t envelope = 16;

    inline uint32_t read_word(const uint8_t* p) {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    inline void append_word(Bytes& bytes, uint32_t value) {
        for (int i = 0; i < 4; ++i)
            bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }

    inline uint32_t checksum(std::span<const uint8_t> data) {
        uint32_t hash = 2166136261u;
        for (auto byte : data)
            hash = (hash ^ byte) * 16777619u;
        return hash;
    }

    // Vulkan specifies a little-endian v1 header, independently of host ABI.
    inline bool compatible(std::span<const uint8_t> data, const VkPhysicalDeviceProperties& props) {
        constexpr size_t size = 16 + VK_UUID_SIZE;
        return data.size() >= size && data.size() <= limit && read_word(data.data()) == size &&
               read_word(data.data() + 4) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
               read_word(data.data() + 8) == props.vendorID && read_word(data.data() + 12) == props.deviceID &&
               std::memcmp(data.data() + 16, props.pipelineCacheUUID, VK_UUID_SIZE) == 0;
    }

    inline bool valid_envelope(std::span<const uint8_t> header,
                               std::span<const uint8_t> payload,
                               const VkPhysicalDeviceProperties& props) {
        return header.size() == envelope && read_word(header.data()) == magic &&
               read_word(header.data() + 4) == props.driverVersion && read_word(header.data() + 8) == payload.size() &&
               compatible(payload, props) && read_word(header.data() + 12) == checksum(payload);
    }
} // namespace tgfx::pipeline_storage
