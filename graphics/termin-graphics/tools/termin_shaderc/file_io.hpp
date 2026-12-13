#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace termin_shaderc::internal {
    inline constexpr std::size_t SPIRV_HEADER_WORDS = 5;

    bool read_file(const std::string& path, std::string& out);
    bool ensure_parent_directory(const std::filesystem::path& path, const char* label);
    bool read_spirv(const std::filesystem::path& path, std::vector<uint32_t>& words, std::string& error);
    bool write_spirv(const std::string& path, const std::vector<uint32_t>& words);

} // namespace termin_shaderc::internal
