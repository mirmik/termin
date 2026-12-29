#pragma once

#include <tgfx2/tc_shader_bridge.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {

    class ScopedShaderArtifacts {
        std::filesystem::path root;
        const std::string previous_compiler = termin::tgfx2_get_shader_compiler_path();
        const std::string previous_root = termin::tgfx2_get_shader_artifact_root();
        const std::string previous_cache = termin::tgfx2_get_shader_cache_root();
        const bool previous_dev_compile = termin::tgfx2_get_shader_dev_compile_enabled();

        static void configure_compiler(const char* argv0) {
            namespace fs = std::filesystem;
            std::vector<fs::path> candidates;
            const auto search = [&](const fs::path& directory) {
                candidates.push_back(directory / "termin_shaderc");
#ifdef _WIN32
                candidates.push_back(directory / "termin_shaderc.exe");
#endif
            };
            if (const char* configured = std::getenv("TERMIN_SHADERC"); configured && *configured)
                candidates.emplace_back(configured);
            std::error_code error;
            if (argv0 && *argv0) {
                const auto directory = fs::absolute(argv0, error).parent_path();
                if (!error && !directory.empty())
                    search(directory);
            }
            if (const char* sdk = std::getenv("TERMIN_SDK"); sdk && *sdk)
                search(fs::path(sdk) / "bin");
            search(fs::current_path() / "sdk" / "bin");
            for (const auto& candidate : candidates) {
                if (fs::is_regular_file(candidate, error)) {
                    termin::tgfx2_set_shader_compiler_path(candidate.string().c_str());
                    break;
                }
            }
        }

    public:
        ScopedShaderArtifacts(const char* argv0, const std::string& name) {
            const auto temp = std::filesystem::temp_directory_path();
            do {
                const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
                root = temp / ("termin-" + name + "-pixel-smoke-" + std::to_string(unique));
            } while (!std::filesystem::create_directory(root));

            configure_compiler(argv0);
            termin::tgfx2_set_shader_artifact_root(root.string().c_str());
            termin::tgfx2_set_shader_cache_root((root / ".cache").string().c_str());
            termin::tgfx2_set_shader_dev_compile_enabled(true);
        }

        ScopedShaderArtifacts(const ScopedShaderArtifacts&) = delete;
        ScopedShaderArtifacts& operator=(const ScopedShaderArtifacts&) = delete;

        ~ScopedShaderArtifacts() {
            termin::tgfx2_set_shader_dev_compile_enabled(previous_dev_compile);
            termin::tgfx2_set_shader_compiler_path(previous_compiler.c_str());
            termin::tgfx2_set_shader_artifact_root(previous_root.c_str());
            termin::tgfx2_set_shader_cache_root(previous_cache.c_str());
            std::error_code error;
            std::filesystem::remove_all(root, error);
            if (error)
                std::fprintf(stderr, "Cannot remove %s: %s\n", root.string().c_str(), error.message().c_str());
        }
    };

} // namespace
