#include "file_io.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace termin_shaderc::internal {
    bool read_file(const std::string& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            std::cerr << "termin_shaderc: failed to open input: " << path << "\n";
            return false;
        }
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    bool ensure_parent_directory(const std::filesystem::path& path, const char* label) {
        const std::filesystem::path parent = path.parent_path();
        if (parent.empty()) {
            return true;
        }
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            std::cerr << "termin_shaderc: failed to create " << label << " directory: " << parent.string() << ": "
                      << ec.message() << "\n";
            return false;
        }
        return true;
    }

    bool read_spirv(const std::filesystem::path& path, std::vector<uint32_t>& words, std::string& error) {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input) {
            error = "failed to open SPIR-V input: " + path.string();
            return false;
        }
        const std::streamsize bytes = input.tellg();
        if (bytes < 0) {
            error = "failed to measure SPIR-V input: " + path.string();
            return false;
        }
        if (bytes < static_cast<std::streamsize>(SPIRV_HEADER_WORDS * sizeof(uint32_t))) {
            error = "incomplete SPIR-V header: " + path.string();
            return false;
        }
        if (bytes % sizeof(uint32_t) != 0) {
            error = "incomplete SPIR-V word: " + path.string();
            return false;
        }
        input.seekg(0, std::ios::beg);
        words.resize(static_cast<size_t>(bytes) / sizeof(uint32_t));
        if (!input.read(reinterpret_cast<char*>(words.data()), bytes)) {
            error = "failed to read SPIR-V input: " + path.string();
            return false;
        }
        if (words.front() != 0x07230203u) {
            error = "invalid SPIR-V magic: " + path.string();
            return false;
        }
        return true;
    }

    bool write_spirv(const std::string& path, const std::vector<uint32_t>& words) {
        if (!ensure_parent_directory(path, "output")) {
            return false;
        }
        std::ofstream out(path, std::ios::binary);
        if (!out) {
            std::cerr << "termin_shaderc: failed to open output: " << path << "\n";
            return false;
        }
        out.write(reinterpret_cast<const char*>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(uint32_t)));
        out.close();
        if (!out) {
            std::cerr << "termin_shaderc: failed to write SPIR-V output: " << path << "\n";
            return false;
        }
        return true;
    }

} // namespace termin_shaderc::internal
