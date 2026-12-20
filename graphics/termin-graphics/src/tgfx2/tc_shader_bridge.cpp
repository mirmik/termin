// tc_shader_bridge.cpp - TcShader ↔ tgfx2 interop.
#include "tgfx2/tc_shader_bridge.hpp"

#include "tgfx2/builtin_shader_sources.hpp"
#include "tgfx2/descriptors.hpp"
#include "tgfx2/engine_shader_catalog.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/internal/process_runner.hpp"
#include "tgfx2/internal/shader_logging.hpp"
#include "tgfx2/shader_artifact_resolver.hpp"
#include <tcbase/file_lock.hpp>
#include <tcbase/tc_string.h>
#include <tcbase/trent/json.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

extern "C" {
#include "tgfx/resources/tc_shader.h"
#include <tcbase/tc_log.h>
}

namespace termin {
    // Bump when termin_shaderc reflected resource placement or sidecar semantics
    // change in a way that requires recompiling cached shader artifacts.
    static constexpr uint32_t kShaderArtifactLayoutSchemaVersion = 5;
    static constexpr uint32_t kShaderArtifactMetadataSchemaVersion = 2;
    static constexpr const char* kShaderArtifactMetadataSuffix = ".artifact";
    static constexpr const char* kLegacyShaderArtifactMetadataSuffix = ".meta";

    void tgfx2_set_shader_artifact_root(const char* root) {
        tgfx2_legacy_shader_artifact_resolver().set_artifact_root(root ? root : "");
    }

    const char* tgfx2_get_shader_artifact_root(void) {
        return tc_intern_string(tgfx2_legacy_shader_artifact_resolver().artifact_root().c_str());
    }

    void tgfx2_set_shader_artifact_fallback_roots(std::vector<std::string> roots) {
        tgfx2_legacy_shader_artifact_resolver().set_fallback_artifact_roots(std::move(roots));
    }

    const std::vector<std::string>& tgfx2_get_shader_artifact_fallback_roots(void) {
        return tgfx2_legacy_shader_artifact_resolver().fallback_artifact_roots();
    }

    void tgfx2_set_shader_cache_root(const char* root) {
        tgfx2_legacy_shader_artifact_resolver().set_cache_root(root ? root : "");
    }

    const char* tgfx2_get_shader_cache_root(void) {
        return tc_intern_string(tgfx2_legacy_shader_artifact_resolver().cache_root().c_str());
    }

    void tgfx2_set_shader_compiler_path(const char* path) {
        tgfx2_legacy_shader_artifact_resolver().set_compiler_path(path ? path : "");
    }

    const char* tgfx2_get_shader_compiler_path(void) {
        return tc_intern_string(tgfx2_legacy_shader_artifact_resolver().compiler_path().c_str());
    }

    void tgfx2_set_shader_dev_compile_enabled(bool enabled) {
        tgfx2_legacy_shader_artifact_resolver().set_dev_compile_enabled(enabled);
    }

    bool tgfx2_get_shader_dev_compile_enabled(void) {
        return tgfx2_legacy_shader_artifact_resolver().dev_compile_enabled();
    }

    static const char* stage_extension(tgfx::ShaderStage stage) {
        switch (stage) {
        case tgfx::ShaderStage::Vertex:
            return "vert";
        case tgfx::ShaderStage::Fragment:
            return "frag";
        case tgfx::ShaderStage::Geometry:
            return "geom";
        case tgfx::ShaderStage::Compute:
            return "comp";
        }
        return "spv";
    }

    static const char* backend_directory(tgfx::BackendType backend) {
        return tgfx::shader_artifact_target_directory(tgfx::shader_artifact_target_for_backend(backend));
    }

    static const char* shader_artifact_target_stage_suffix(tgfx::ShaderArtifactTarget target,
                                                           tgfx::ShaderStage stage) {
        if (target == tgfx::ShaderArtifactTarget::D3D11) {
            switch (stage) {
            case tgfx::ShaderStage::Vertex:
                return "vs";
            case tgfx::ShaderStage::Fragment:
                return "ps";
            case tgfx::ShaderStage::Geometry:
                return "gs";
            case tgfx::ShaderStage::Compute:
                return "cs";
            }
        }
        return target == tgfx::ShaderArtifactTarget::None ? "" : stage_extension(stage);
    }

    static const char* shader_artifact_target_extension(tgfx::ShaderArtifactTarget target) {
        switch (target) {
        case tgfx::ShaderArtifactTarget::OpenGL450:
        case tgfx::ShaderArtifactTarget::OpenGL330:
        case tgfx::ShaderArtifactTarget::WebGL2:
            return "glsl";
        case tgfx::ShaderArtifactTarget::Vulkan:
            return "spv";
        case tgfx::ShaderArtifactTarget::D3D11:
            return "cso";
        case tgfx::ShaderArtifactTarget::WebGPU:
            return "wgsl";
        case tgfx::ShaderArtifactTarget::None:
            return "";
        }
        return "";
    }

    static tgfx::BackendType backend_for_shader_artifact_target(tgfx::ShaderArtifactTarget target) {
        switch (target) {
        case tgfx::ShaderArtifactTarget::OpenGL450:
        case tgfx::ShaderArtifactTarget::OpenGL330:
        case tgfx::ShaderArtifactTarget::WebGL2:
            return tgfx::BackendType::OpenGL;
        case tgfx::ShaderArtifactTarget::Vulkan:
            return tgfx::BackendType::Vulkan;
        case tgfx::ShaderArtifactTarget::D3D11:
            return tgfx::BackendType::D3D11;
        case tgfx::ShaderArtifactTarget::WebGPU:
            return tgfx::BackendType::WebGPU;
        case tgfx::ShaderArtifactTarget::None:
            return tgfx::BackendType::Null;
        }
        return tgfx::BackendType::Null;
    }

    static const char* backend_stage_suffix(tgfx::BackendType backend, tgfx::ShaderStage stage) {
        return shader_artifact_target_stage_suffix(tgfx::shader_artifact_target_for_backend(backend), stage);
    }

    static const char* backend_artifact_extension(tgfx::BackendType backend) {
        return shader_artifact_target_extension(tgfx::shader_artifact_target_for_backend(backend));
    }

    static const char* stage_name(tgfx::ShaderStage stage) {
        switch (stage) {
        case tgfx::ShaderStage::Vertex:
            return "vertex";
        case tgfx::ShaderStage::Fragment:
            return "fragment";
        case tgfx::ShaderStage::Geometry:
            return "geometry";
        case tgfx::ShaderStage::Compute:
            return "compute";
        }
        return "";
    }

    static const char* backend_name(tgfx::BackendType backend) {
        switch (backend) {
        case tgfx::BackendType::OpenGL:
            return "opengl";
        case tgfx::BackendType::Vulkan:
            return "vulkan";
        case tgfx::BackendType::D3D11:
            return "d3d11";
        case tgfx::BackendType::WebGPU:
            return "webgpu";
        case tgfx::BackendType::Metal:
            return "metal";
        case tgfx::BackendType::Null:
            return "null";
        }
        return "";
    }

    static const char* shader_language_name(tc_shader_language language) {
        switch (language) {
        case TC_SHADER_LANGUAGE_GLSL:
            return "glsl";
        case TC_SHADER_LANGUAGE_SLANG:
            return "slang";
        case TC_SHADER_LANGUAGE_HLSL:
            return "hlsl";
        case TC_SHADER_LANGUAGE_UNSPECIFIED:
            return "unspecified";
        }
        return "";
    }

    static bool shader_language_from_name(const char* language_name, tc_shader_language& out) {
        if (!language_name || language_name[0] == '\0') {
            return false;
        }
        if (std::string(language_name) == "glsl") {
            out = TC_SHADER_LANGUAGE_GLSL;
            return true;
        }
        if (std::string(language_name) == "slang") {
            out = TC_SHADER_LANGUAGE_SLANG;
            return true;
        }
        if (std::string(language_name) == "hlsl") {
            out = TC_SHADER_LANGUAGE_HLSL;
            return true;
        }
        return false;
    }

    static const char* shader_source_extension(tc_shader_language language) {
        switch (language) {
        case TC_SHADER_LANGUAGE_SLANG:
            return "slang";
        case TC_SHADER_LANGUAGE_HLSL:
            return "hlsl";
        case TC_SHADER_LANGUAGE_GLSL:
            return "glsl";
        case TC_SHADER_LANGUAGE_UNSPECIFIED:
            return "";
        }
        return "glsl";
    }

    static const char* shader_stage_source(const tc_shader* shader, tgfx::ShaderStage stage) {
        if (!shader)
            return nullptr;
        switch (stage) {
        case tgfx::ShaderStage::Vertex:
            return shader->vertex_source;
        case tgfx::ShaderStage::Fragment:
            return shader->fragment_source;
        case tgfx::ShaderStage::Geometry:
            return shader->geometry_source;
        case tgfx::ShaderStage::Compute:
            return nullptr;
        }
        return nullptr;
    }

    static bool shader_language_target_supported(tc_shader_language language, tgfx::BackendType backend) {
        if (language == TC_SHADER_LANGUAGE_GLSL) {
            return backend == tgfx::BackendType::Vulkan;
        }
        if (language == TC_SHADER_LANGUAGE_SLANG) {
            return backend == tgfx::BackendType::Vulkan || backend == tgfx::BackendType::OpenGL ||
                   backend == tgfx::BackendType::D3D11 || backend == tgfx::BackendType::WebGPU;
        }
        if (language == TC_SHADER_LANGUAGE_HLSL) {
            return backend == tgfx::BackendType::D3D11;
        }
        return false;
    }

    static bool read_binary_file(const std::filesystem::path& path, std::vector<uint8_t>& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            return false;
        }
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return !out.empty();
    }

    struct ShaderCompileDiagnostics {
        std::vector<tc_log_record> records;

        void log(tc_log_level level, const char* format, ...) {
            tc_log_record record{};
            record.level = level;
            va_list args;
            va_start(args, format);
            std::vsnprintf(record.message, sizeof(record.message), format, args);
            va_end(args);
            records.push_back(record);
        }

        void emit() const {
            for (const auto& record : records)
                tc_log(record.level, "%s", record.message);
        }
    };

    static bool write_compile_text_file(const std::filesystem::path& path,
                                        const std::string& text,
                                        ShaderCompileDiagnostics& diagnostics) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            diagnostics.log(TC_LOG_ERROR, "tgfx2 shader dev compile: failed to create directory '%s': %s",
                            path.parent_path().string().c_str(), ec.message().c_str());
            return false;
        }
        std::ofstream out(path, std::ios::binary);
        if (!out) {
            diagnostics.log(TC_LOG_ERROR, "tgfx2 shader dev compile: failed to open output '%s'",
                            path.string().c_str());
            return false;
        }
        out << text;
        if (!out) {
            diagnostics.log(TC_LOG_ERROR, "tgfx2 shader dev compile: failed to write output '%s'",
                            path.string().c_str());
            return false;
        }
        return true;
    }
    static std::string fnv1a_hash_text(const char* text) {
        uint64_t hash = 1469598103934665603ULL;
        if (text) {
            for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
                hash ^= static_cast<uint64_t>(*p);
                hash *= 1099511628211ULL;
            }
        }
        char out[17];
        std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(hash));
        return std::string(out);
    }
    static void fnv1a_update(uint64_t& hash, std::string_view text) {
        for (const unsigned char value : text) {
            hash ^= static_cast<uint64_t>(value);
            hash *= 1099511628211ULL;
        }
    }

    static bool collect_slang_dependency_hash(std::string_view source,
                                              const std::vector<std::filesystem::path>& include_roots,
                                              std::unordered_set<std::string>& visited,
                                              uint64_t& hash,
                                              std::string& error,
                                              const std::filesystem::path& directory = {}) {
        // Scan literal dependencies, including inactive platform branches. A
        // change to an included file may introduce further imports or includes.
        static const std::regex directive(
            R"slang(//|/\*|#[ \t]*include[ \t]*(?:"([^"\r\n]+)"|<([^>\r\n]+)>)|\bimport\s+([A-Za-z_][A-Za-z0-9_\.]*)\s*;|")slang");
        const std::string text(source);
        size_t skip_until = 0;
        for (std::sregex_iterator it(text.begin(), text.end(), directive), end; it != end; ++it) {
            const size_t pos = size_t(it->position());
            if (pos < skip_until)
                continue;
            const auto token = it->str();
            if (token == "//" || token == "/*") {
                skip_until = text.find(token == "//" ? "\n" : "*/", pos + 2);
                continue;
            }
            if (token == "\"") {
                skip_until = pos + 1;
                while (skip_until < text.size()) {
                    const char c = text[skip_until++];
                    if (c == '"' || c == '\n')
                        break;
                    if (c == '\\')
                        ++skip_until;
                }
                continue;
            }
            const bool quoted = (*it)[1].matched;
            const bool module = (*it)[3].matched;
            const std::string name = (*it)[module ? 3 : quoted ? 1 : 2].str();
            const auto literal = module ? name + ".slang" : name;
            std::string module_path = name;
            if (module) {
                std::replace(module_path.begin(), module_path.end(), '.', '/');
                module_path += ".slang";
            }

            std::filesystem::path resolved;
            auto try_file = [&](const std::filesystem::path& candidate) {
                std::error_code ec;
                if (std::filesystem::is_regular_file(candidate, ec))
                    resolved = candidate;
            };
            // Quoted includes first search relative to the including file.
            if (quoted && !directory.empty())
                try_file(directory / literal);
            for (const auto& root : include_roots) {
                if (!resolved.empty())
                    break;
                try_file(root / literal);
                if (resolved.empty() && module && module_path != literal)
                    try_file(root / module_path);
            }
            if (resolved.empty()) {
                error = "unresolved Slang " + token;
                return false;
            }

            std::error_code ec;
            const auto canonical = std::filesystem::weakly_canonical(resolved, ec);
            const std::string key = (ec ? resolved.lexically_normal() : canonical).string();
            if (!visited.insert(key).second)
                continue;

            std::ifstream in(resolved, std::ios::binary);
            if (!in) {
                error = "failed to read Slang dependency '" + name + "' at '" + resolved.string() + "'";
                return false;
            }
            const std::string dependency{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            fnv1a_update(hash, name);
            fnv1a_update(hash, std::string_view("\0", 1));
            fnv1a_update(hash, dependency);
            fnv1a_update(hash, std::string_view("\0", 1));
            if (!collect_slang_dependency_hash(dependency, include_roots, visited, hash, error, resolved.parent_path()))
                return false;
        }
        return true;
    }

    bool shader_dependency_fingerprint(tc_shader_language language, std::string_view source, std::string& out) {
        if (language != TC_SHADER_LANGUAGE_SLANG) {
            out = "none";
            return true;
        }
        const auto roots = tgfx::builtin_shader_roots();
        std::unordered_set<std::string> visited;
        uint64_t hash = 1469598103934665603ULL;
        std::string error;
        if (!collect_slang_dependency_hash(source, roots, visited, hash, error)) {
            tc_log(TC_LOG_ERROR, "tgfx2 shader dependency scan: %s; include roots=%zu", error.c_str(), roots.size());
            return false;
        }
        char encoded[17];
        std::snprintf(encoded, sizeof(encoded), "%016llx", static_cast<unsigned long long>(hash));
        out = encoded;
        return true;
    }

    static bool requires_program_sources(tc_shader_language language, tgfx::BackendType backend) {
        return language == TC_SHADER_LANGUAGE_SLANG &&
               (backend == tgfx::BackendType::D3D11 || backend == tgfx::BackendType::OpenGL);
    }

    static bool shader_program_dependency_fingerprint(const tc_shader* shader,
                                                      tgfx::BackendType backend,
                                                      tgfx::ShaderStage stage,
                                                      std::string& out) {
        const tc_shader_language language = (tc_shader_language)shader->language;
        if (!requires_program_sources(language, backend)) {
            const char* source = shader_stage_source(shader, stage);
            return shader_dependency_fingerprint(language, source ? std::string_view(source) : std::string_view(), out);
        }

        std::string program_dependencies;
        for (const tgfx::ShaderStage program_stage :
             {tgfx::ShaderStage::Vertex, tgfx::ShaderStage::Fragment, tgfx::ShaderStage::Geometry}) {
            const char* source = shader_stage_source(shader, program_stage);
            if (!source || source[0] == '\0') {
                continue;
            }
            std::string stage_fingerprint;
            if (!shader_dependency_fingerprint(language, source, stage_fingerprint)) {
                return false;
            }
            program_dependencies += stage_name(program_stage);
            program_dependencies += '=';
            program_dependencies += stage_fingerprint;
            program_dependencies += ';';
        }
        out = fnv1a_hash_text(program_dependencies.c_str());
        return true;
    }

    static std::filesystem::path shader_cache_root(const ShaderArtifactResolver& resolver) {
        const auto cache = resolver.cache_root();
        return cache.empty() ? std::filesystem::path(resolver.artifact_root()) / ".build" / "shaders"
                             : std::filesystem::path(cache);
    }

    static std::filesystem::path
    shader_cache_source_path(const ShaderArtifactResolver& resolver, const tc_shader* shader, tgfx::ShaderStage stage) {
        return shader_cache_root(resolver) / "source" /
               (std::string(shader->uuid) + "." + stage_extension(stage) + "." +
                shader_source_extension((tc_shader_language)shader->language));
    }

    static std::string artifact_metadata_text(const tc_shader* shader,
                                              tgfx::ShaderArtifactTarget target,
                                              tgfx::ShaderStage stage,
                                              const std::string& compiler_fingerprint,
                                              const std::string& dependency_fingerprint) {
        const char* entry = "main";
        if (stage == tgfx::ShaderStage::Vertex && shader->vertex_entry && shader->vertex_entry[0]) {
            entry = shader->vertex_entry;
        } else if (stage == tgfx::ShaderStage::Fragment && shader->fragment_entry && shader->fragment_entry[0]) {
            entry = shader->fragment_entry;
        } else if (stage == tgfx::ShaderStage::Geometry && shader->geometry_entry && shader->geometry_entry[0]) {
            entry = shader->geometry_entry;
        }

        std::ostringstream out;
        out << "artifact_metadata_schema=" << kShaderArtifactMetadataSchemaVersion << "\n";
        out << "layout_schema=" << kShaderArtifactLayoutSchemaVersion << "\n";
        out << "shader_compiler=" << compiler_fingerprint << "\n";
        out << "dependency_hash=" << dependency_fingerprint << "\n";
        out << "source_hash=" << shader->source_hash << "\n";
        out << "language=" << shader_language_name((tc_shader_language)shader->language) << "\n";
        out << "target=" << tgfx::shader_artifact_target_name(target) << "\n";
        out << "stage=" << stage_name(stage) << "\n";
        out << "entry=" << entry << "\n";
        out << "shader_uuid=" << shader->uuid << "\n";
        out << "shader_version=" << shader->version << "\n";
        return out.str();
    }

    static std::string engine_shader_artifact_metadata_text(const tgfx::EngineShaderStageSource& shader,
                                                            const std::string& source_hash,
                                                            tgfx::BackendType backend,
                                                            const std::string& compiler_fingerprint,
                                                            const std::string& dependency_fingerprint) {
        std::ostringstream out;
        out << "artifact_metadata_schema=" << kShaderArtifactMetadataSchemaVersion << "\n";
        out << "layout_schema=" << kShaderArtifactLayoutSchemaVersion << "\n";
        out << "shader_compiler=" << compiler_fingerprint << "\n";
        out << "dependency_hash=" << dependency_fingerprint << "\n";
        out << "source_hash=" << source_hash << "\n";
        out << "language=" << (shader.language ? shader.language : "") << "\n";
        out << "target=" << backend_name(backend) << "\n";
        out << "stage=" << stage_name(shader.stage) << "\n";
        out << "entry=" << (shader.entry_point ? shader.entry_point : "main") << "\n";
        out << "shader_uuid=" << (shader.uuid ? shader.uuid : "") << "\n";
        out << "shader_name=" << (shader.name ? shader.name : "") << "\n";
        return out.str();
    }

    static std::filesystem::path shader_artifact_metadata_path(const std::filesystem::path& artifact_path) {
        return std::filesystem::path(artifact_path.string() + kShaderArtifactMetadataSuffix);
    }

    static std::filesystem::path legacy_shader_artifact_metadata_path(const std::filesystem::path& artifact_path) {
        return std::filesystem::path(artifact_path.string() + kLegacyShaderArtifactMetadataSuffix);
    }

    static std::string shader_compiler_fingerprint(const std::filesystem::path& compiler_path) {
        std::error_code ec;
        const std::filesystem::path canonical_path = std::filesystem::weakly_canonical(compiler_path, ec);
        const std::filesystem::path stable_path = ec ? compiler_path : canonical_path;

        ec.clear();
        const auto mtime = std::filesystem::last_write_time(stable_path, ec);
        const int64_t mtime_ticks =
            ec ? 0 : std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count();

        ec.clear();
        const uintmax_t size = std::filesystem::file_size(stable_path, ec);

        std::ostringstream out;
        out << stable_path.string() << "|mtime=" << mtime_ticks << "|size=" << (ec ? 0 : size);
        return out.str();
    }

    // Device resolvers may share both the writable artifact directory and the
    // compiler input files. Stages of a program can read each other's inputs.
    // Serialize by program UUID across resolvers, without invoking callbacks.
    static std::mutex& shader_file_mutex(std::string_view uuid) {
        static std::array<std::mutex, 64> locks;
        return locks[std::hash<std::string_view>{}(uuid) % locks.size()];
    }

    static bool engine_shader_artifact_metadata_current(const std::filesystem::path& artifact_path,
                                                        const tgfx::EngineShaderStageSource& shader,
                                                        const std::string& source_hash,
                                                        tgfx::BackendType backend,
                                                        const std::string& compiler_fingerprint,
                                                        const std::string& dependency_fingerprint) {
        std::ifstream in(shader_artifact_metadata_path(artifact_path), std::ios::binary);
        if (!in) {
            return false;
        }
        std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        return text == engine_shader_artifact_metadata_text(
                           shader, source_hash, backend, compiler_fingerprint, dependency_fingerprint);
    }


    static std::filesystem::path shader_resource_layout_sidecar_path(const std::filesystem::path& artifact_path) {
        return std::filesystem::path(artifact_path.string() + ".layout.json");
    }

    static bool read_text_file(const std::filesystem::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            return false;
        }
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    // Snapshot sidecar bytes together with the compiler output. Parsing,
    // reflection and all diagnostics stay outside file and resolver locks.
    struct ShaderLayoutSnapshot {
        std::optional<std::string> text;
        bool readable = true;

        void capture(const std::filesystem::path& artifact_path) {
            const auto path = shader_resource_layout_sidecar_path(artifact_path);
            std::error_code ec;
            if (std::filesystem::exists(path, ec) && !std::filesystem::is_directory(path, ec))
                readable = read_text_file(path, text.emplace());
            else
                readable = !ec;
        }
    };

    static uint32_t shader_resource_kind_from_name(const std::string& name) {
        if (name == "constant_buffer")
            return TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        if (name == "texture")
            return TC_SHADER_RESOURCE_TEXTURE;
        if (name == "sampler")
            return TC_SHADER_RESOURCE_SAMPLER;
        if (name == "storage_buffer")
            return TC_SHADER_RESOURCE_STORAGE_BUFFER;
        if (name == "storage_texture")
            return TC_SHADER_RESOURCE_STORAGE_TEXTURE;
        return TC_SHADER_RESOURCE_NONE;
    }

    static uint32_t shader_resource_scope_from_name(const std::string& name) {
        if (name == "frame")
            return TC_SHADER_RESOURCE_SCOPE_FRAME;
        if (name == "pass")
            return TC_SHADER_RESOURCE_SCOPE_PASS;
        if (name == "material")
            return TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        if (name == "draw")
            return TC_SHADER_RESOURCE_SCOPE_DRAW;
        if (name == "transient")
            return TC_SHADER_RESOURCE_SCOPE_TRANSIENT;
        if (name == "unscoped")
            return TC_SHADER_RESOURCE_SCOPE_UNSCOPED;
        if (name == "unknown")
            return TC_SHADER_RESOURCE_SCOPE_UNKNOWN;
        return TC_SHADER_RESOURCE_SCOPE_UNKNOWN;
    }

    static uint32_t shader_d3d11_register_class_from_name(const std::string& name) {
        if (name == "b")
            return TC_SHADER_D3D11_REGISTER_B;
        if (name == "t")
            return TC_SHADER_D3D11_REGISTER_T;
        if (name == "s")
            return TC_SHADER_D3D11_REGISTER_S;
        if (name == "u")
            return TC_SHADER_D3D11_REGISTER_U;
        return TC_SHADER_D3D11_REGISTER_NONE;
    }

    static const nos::trent* trent_dict_get(const nos::trent& value, const char* key) {
        if (!value.is_dict()) {
            return nullptr;
        }
        return value._get(key);
    }

    static bool trent_string_field(const nos::trent& value, const char* key, std::string& out) {
        const nos::trent* field = trent_dict_get(value, key);
        if (!field || !field->is_string()) {
            return false;
        }
        out = field->as_string();
        return true;
    }

    static bool trent_uint_field(const nos::trent& value, const char* key, uint32_t& out) {
        const nos::trent* field = trent_dict_get(value, key);
        if (!field || !field->is_numer()) {
            return false;
        }
        const int64_t number = field->as_integer();
        if (number < 0 || number > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
            return false;
        }
        out = static_cast<uint32_t>(number);
        return true;
    }

    static bool trent_bool_field(const nos::trent& value, const char* key, bool& out) {
        const nos::trent* field = trent_dict_get(value, key);
        if (!field || !field->is_bool()) {
            return false;
        }
        out = field->as_bool();
        return true;
    }

    static bool parse_shader_resource_layout_sidecar(const std::string& text,
                                                     std::vector<tc_shader_resource_binding>& out_bindings) {
        nos::trent root;
        try {
            root = nos::json::parse(text);
        } catch (const std::exception&) {
            return false;
        }
        const nos::trent* resources = trent_dict_get(root, "resources");
        if (!resources || !resources->is_list()) {
            return false;
        }
        std::string target;
        const bool has_target = trent_string_field(root, "target", target);
        const bool require_d3d11_placement = has_target && target == "d3d11";
        const bool require_webgpu_placement = has_target && target == "webgpu";
        if (require_webgpu_placement) {
            uint32_t version = 0;
            if (!trent_uint_field(root, "version", version) || version != 3) {
                return false;
            }
        }

        for (const nos::trent& object : resources->as_list()) {
            if (!object.is_dict()) {
                return false;
            }
            std::string name;
            std::string kind_name;
            std::string scope_name;
            uint32_t set = 0;
            uint32_t binding = 0;
            uint32_t stage_mask = TC_SHADER_STAGE_NONE;
            uint32_t size = 0;
            if (!trent_string_field(object, "name", name) || !trent_string_field(object, "kind", kind_name) ||
                !trent_uint_field(object, "set", set) || !trent_uint_field(object, "binding", binding) ||
                !trent_uint_field(object, "stage_mask", stage_mask)) {
                return false;
            }
            trent_uint_field(object, "size", size);

            const uint32_t kind = shader_resource_kind_from_name(kind_name);
            if (kind == TC_SHADER_RESOURCE_NONE || name.empty()) {
                return false;
            }
            if (stage_mask == TC_SHADER_STAGE_NONE) {
                return false;
            }
            uint32_t scope = TC_SHADER_RESOURCE_SCOPE_UNSCOPED;
            if (trent_string_field(object, "scope", scope_name)) {
                scope = shader_resource_scope_from_name(scope_name);
            }

            tc_shader_resource_binding resource{};
            std::snprintf(resource.name, sizeof(resource.name), "%s", name.c_str());
            resource.kind = kind;
            resource.scope = scope;
            resource.set = set;
            resource.binding = binding;
            resource.stage_mask = stage_mask;
            resource.size = size;

            const nos::trent* d3d11 = trent_dict_get(object, "d3d11");
            if (d3d11) {
                std::string register_class_name;
                uint32_t register_index = 0;
                if (!d3d11->is_dict() || !trent_string_field(*d3d11, "register_class", register_class_name) ||
                    !trent_uint_field(*d3d11, "register_index", register_index)) {
                    return false;
                }
                const uint32_t register_class = shader_d3d11_register_class_from_name(register_class_name);
                if (register_class == TC_SHADER_D3D11_REGISTER_NONE) {
                    return false;
                }
                resource.has_d3d11_placement = 1;
                resource.d3d11.register_class = register_class;
                resource.d3d11.register_index = register_index;
                if (const nos::trent* sampler = trent_dict_get(*d3d11, "sampler_register_index")) {
                    if (kind != TC_SHADER_RESOURCE_TEXTURE) {
                        return false;
                    }
                    if (sampler->is_nil()) {
                        resource.d3d11_sampler_mode = TC_SHADER_D3D11_SAMPLER_NONE;
                    } else if (trent_uint_field(*d3d11,
                                                "sampler_register_index",
                                                resource.d3d11_sampler_register_index)) {
                        resource.d3d11_sampler_mode = TC_SHADER_D3D11_SAMPLER_EXPLICIT;
                    } else {
                        return false;
                    }
                }
                bool scalar_sampler_for_texture_array = false;
                if (trent_bool_field(*d3d11, "scalar_sampler_for_texture_array", scalar_sampler_for_texture_array)) {
                    resource.d3d11_scalar_sampler_for_texture_array = scalar_sampler_for_texture_array ? 1 : 0;
                }
            } else if (require_d3d11_placement) {
                return false;
            }

            const nos::trent* webgpu = trent_dict_get(object, "webgpu");
            if (webgpu) {
                uint32_t group = 0;
                uint32_t webgpu_binding = 0;
                if (!webgpu->is_dict() || !trent_uint_field(*webgpu, "group", group) ||
                    !trent_uint_field(*webgpu, "binding", webgpu_binding) || group != 0) {
                    return false;
                }
                resource.has_webgpu_placement = 1;
                resource.webgpu.group = group;
                resource.webgpu.binding = webgpu_binding;
                uint32_t sampler_binding = 0;
                if (trent_uint_field(*webgpu, "sampler_binding", sampler_binding)) {
                    if (kind != TC_SHADER_RESOURCE_TEXTURE || sampler_binding == webgpu_binding) {
                        return false;
                    }
                    resource.webgpu.has_sampler_binding = 1;
                    resource.webgpu.sampler_binding = sampler_binding;
                }
            } else if (require_webgpu_placement) {
                return false;
            }

            // Parse per-field layout for constant buffers.
            const nos::trent* fields_list = trent_dict_get(object, "fields");
            if (fields_list && fields_list->is_list()) {
                const auto& fl = fields_list->as_list();
                resource.field_count = static_cast<uint32_t>(fl.size());
                resource.fields = static_cast<tc_shader_resource_field*>(
                    std::malloc(resource.field_count * sizeof(tc_shader_resource_field)));
                if (resource.fields) {
                    size_t fi = 0;
                    for (const nos::trent& field_obj : fl) {
                        if (!field_obj.is_dict())
                            continue;
                        tc_shader_resource_field& f = resource.fields[fi];
                        std::string fname;
                        std::string ftype;
                        trent_string_field(field_obj, "name", fname);
                        trent_string_field(field_obj, "type", ftype);
                        std::snprintf(f.name, sizeof(f.name), "%s", fname.c_str());
                        std::snprintf(f.type, sizeof(f.type), "%s", ftype.c_str());
                        trent_uint_field(field_obj, "offset", f.offset);
                        trent_uint_field(field_obj, "size", f.size);
                        ++fi;
                    }
                    resource.field_count = static_cast<uint32_t>(fi);
                }
            }

            out_bindings.push_back(resource);
        }
        return true;
    }

    static int64_t d3d11_texture_sampler_base(const tc_shader_resource_binding& binding) {
        if (binding.kind != TC_SHADER_RESOURCE_TEXTURE || binding.d3d11_sampler_mode == TC_SHADER_D3D11_SAMPLER_NONE)
            return -1;
        return binding.d3d11_sampler_mode == TC_SHADER_D3D11_SAMPLER_EXPLICIT
                   ? binding.d3d11_sampler_register_index
                   : binding.d3d11.register_index;
    }

    static void merge_shader_resource_binding(std::vector<tc_shader_resource_binding>& bindings,
                                              const tc_shader_resource_binding& incoming) {
        auto clone_binding = [](const tc_shader_resource_binding& src) {
            tc_shader_resource_binding dst = src;
            dst.fields = nullptr;
            if (src.field_count > 0 && src.fields) {
                dst.fields = static_cast<tc_shader_resource_field*>(
                    std::malloc(src.field_count * sizeof(tc_shader_resource_field)));
                if (dst.fields) {
                    std::memcpy(dst.fields, src.fields, src.field_count * sizeof(tc_shader_resource_field));
                } else {
                    dst.field_count = 0;
                }
            }
            return dst;
        };

        for (tc_shader_resource_binding& existing : bindings) {
            if (std::strcmp(existing.name, incoming.name) == 0) {
                // Detect binding/set conflicts between shader stages.
                // When vertex and fragment stages declare the same resource with
                // different binding numbers, the merged layout becomes ambiguous.
                if (existing.binding != incoming.binding || existing.set != incoming.set) {
                    tc_log(TC_LOG_WARN,
                           "merge_shader_resource_binding: '%s' has conflicting "
                           "placements — existing set=%u binding=%u vs incoming "
                           "set=%u binding=%u (stages 0x%x | 0x%x); using incoming",
                           incoming.name,
                           existing.set,
                           existing.binding,
                           incoming.set,
                           incoming.binding,
                           existing.stage_mask,
                           incoming.stage_mask);
                }
                if (existing.kind != incoming.kind) {
                    tc_log(TC_LOG_WARN,
                           "merge_shader_resource_binding: '%s' kind mismatch — "
                           "existing=%u vs incoming=%u",
                           incoming.name,
                           existing.kind,
                           incoming.kind);
                }
                const uint32_t previous_size = existing.size;
                const uint32_t previous_stage_mask = existing.stage_mask;
                const uint32_t previous_scope = existing.scope;
                const uint32_t previous_field_count = existing.field_count;
                tc_shader_resource_field* previous_fields = existing.fields;
                const uint8_t previous_has_d3d11_placement = existing.has_d3d11_placement;
                const uint8_t previous_d3d11_scalar_sampler_for_texture_array =
                    existing.d3d11_scalar_sampler_for_texture_array;
                const tc_shader_d3d11_placement previous_d3d11 = existing.d3d11;
                const uint8_t previous_sampler_mode = existing.d3d11_sampler_mode;
                const uint32_t previous_sampler_index = existing.d3d11_sampler_register_index;
                const auto previous_sampler_base = d3d11_texture_sampler_base(existing);
                const auto incoming_sampler_base = d3d11_texture_sampler_base(incoming);
                const uint8_t previous_has_webgpu_placement = existing.has_webgpu_placement;
                const tc_shader_webgpu_placement previous_webgpu = existing.webgpu;
                if (previous_has_d3d11_placement && incoming.has_d3d11_placement &&
                    (previous_d3d11.register_class != incoming.d3d11.register_class ||
                     previous_d3d11.register_index != incoming.d3d11.register_index ||
                     previous_sampler_base != incoming_sampler_base)) {
                    tc_log(TC_LOG_WARN,
                           "merge_shader_resource_binding: '%s' has conflicting "
                           "D3D11 placements — existing class=%u register=%u sampler=%lld vs "
                           "incoming class=%u register=%u sampler=%lld (stages 0x%x | 0x%x); keeping incoming",
                           incoming.name,
                           previous_d3d11.register_class,
                           previous_d3d11.register_index,
                           static_cast<long long>(previous_sampler_base),
                           incoming.d3d11.register_class,
                           incoming.d3d11.register_index,
                           static_cast<long long>(incoming_sampler_base),
                           existing.stage_mask,
                           incoming.stage_mask);
                }
                existing.fields = nullptr;
                existing.field_count = 0;
                existing = clone_binding(incoming);
                existing.name[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
                existing.stage_mask |= previous_stage_mask;
                if (!incoming.has_d3d11_placement && previous_has_d3d11_placement) {
                    existing.has_d3d11_placement = 1;
                    existing.d3d11 = previous_d3d11;
                    existing.d3d11_sampler_mode = previous_sampler_mode;
                    existing.d3d11_sampler_register_index = previous_sampler_index;
                }
                if (previous_d3d11_scalar_sampler_for_texture_array) {
                    existing.d3d11_scalar_sampler_for_texture_array = 1;
                }
                if (previous_has_webgpu_placement && incoming.has_webgpu_placement &&
                    (previous_webgpu.group != incoming.webgpu.group ||
                     previous_webgpu.binding != incoming.webgpu.binding ||
                     previous_webgpu.has_sampler_binding != incoming.webgpu.has_sampler_binding ||
                     (previous_webgpu.has_sampler_binding &&
                      previous_webgpu.sampler_binding != incoming.webgpu.sampler_binding))) {
                    tc_log(TC_LOG_ERROR,
                           "merge_shader_resource_binding: '%s' has conflicting "
                           "WebGPU placements across stages",
                           incoming.name);
                }
                if (!incoming.has_webgpu_placement && previous_has_webgpu_placement) {
                    existing.has_webgpu_placement = 1;
                    existing.webgpu = previous_webgpu;
                }
                if ((incoming.scope == TC_SHADER_RESOURCE_SCOPE_UNKNOWN ||
                     incoming.scope == TC_SHADER_RESOURCE_SCOPE_UNSCOPED) &&
                    previous_scope != TC_SHADER_RESOURCE_SCOPE_UNKNOWN &&
                    previous_scope != TC_SHADER_RESOURCE_SCOPE_UNSCOPED) {
                    existing.scope = previous_scope;
                }
                if (incoming.size == 0 && previous_size != 0) {
                    existing.size = previous_size;
                }
                if (incoming.field_count == 0 && previous_field_count != 0 && previous_fields) {
                    existing.fields = previous_fields;
                    existing.field_count = previous_field_count;
                    previous_fields = nullptr;
                }
                if (previous_fields) {
                    std::free(previous_fields);
                }
                return;
            }
        }
        bindings.push_back(clone_binding(incoming));
        bindings.back().name[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
    }

    static void free_shader_resource_binding_fields(std::vector<tc_shader_resource_binding>& bindings) {
        for (tc_shader_resource_binding& binding : bindings) {
            if (binding.fields) {
                std::free(binding.fields);
                binding.fields = nullptr;
            }
            binding.field_count = 0;
        }
    }

    static bool attach_shader_contract_from_resource_layout(tc_shader* shader, const char* source_debug_name) {
        if (!shader || tc_shader_has_contract(shader)) {
            return true;
        }
        if (!tc_shader_has_resource_layout(shader)) {
            return true;
        }

        const uint32_t binding_count = tc_shader_resource_binding_count(shader);
        const tc_shader_resource_binding* bindings = tc_shader_resource_bindings(shader);

        std::vector<tc_shader_resource_requirement> requirements;
        requirements.reserve(binding_count);
        for (uint32_t i = 0; i < binding_count; ++i) {
            const tc_shader_resource_binding& binding = bindings[i];
            if (binding.name[0] == '\0' || binding.kind == TC_SHADER_RESOURCE_NONE ||
                binding.stage_mask == TC_SHADER_STAGE_NONE) {
                continue;
            }

            tc_shader_resource_requirement requirement{};
            std::snprintf(requirement.name, sizeof(requirement.name), "%s", binding.name);
            requirement.kind = binding.kind;
            requirement.scope = binding.scope;
            requirement.stage_mask = binding.stage_mask;
            requirement.size = binding.size;
            requirement.fields = binding.fields;
            requirement.field_count = binding.field_count;
            requirements.push_back(requirement);
        }

        tc_shader_contract_desc desc{};
        desc.schema_version = TC_SHADER_CONTRACT_SCHEMA_VERSION;
        desc.source_kind = TC_SHADER_CONTRACT_SOURCE_REFLECTION;
        desc.resources = requirements.empty() ? nullptr : requirements.data();
        desc.resource_count = static_cast<uint32_t>(requirements.size());
        desc.debug_name = shader->name ? shader->name : shader->uuid;
        desc.source_debug_name = source_debug_name;

        if (!tc_shader_set_contract(shader, &desc)) {
            tc_log(TC_LOG_ERROR, "tgfx2 shader contract: failed to attach reflected contract for '%s'", shader->uuid);
            return false;
        }
        return true;
    }

    static bool apply_shader_resource_layout_sidecar(const ShaderArtifactResolver& resolver,
                                                     tc_shader* shader,
                                                     const std::filesystem::path& artifact_path,
                                                     std::string* layout_json,
                                                     const ShaderLayoutSnapshot* snapshot = nullptr,
                                                     const std::string* expected_metadata = nullptr) {
        if (!shader) {
            return true;
        }

        const std::filesystem::path sidecar = shader_resource_layout_sidecar_path(artifact_path);
        ShaderLayoutSnapshot loaded;
        if (!snapshot) {
            if (resolver.has_read_callback()) {
                std::vector<std::uint8_t> bytes;
                if (resolver.read_artifact(sidecar.generic_string(), bytes))
                    loaded.text.emplace(bytes.begin(), bytes.end());
                if (expected_metadata) {
                    // A callback can reenter compilation for another version.
                    // Never attach its new layout to our original bytecode.
                    std::string stamp;
                    {
                        std::lock_guard lock(shader_file_mutex(shader->uuid));
                        loaded.readable = read_text_file(shader_artifact_metadata_path(artifact_path), stamp) &&
                                          stamp == *expected_metadata;
                    }
                }
            } else {
                loaded.capture(artifact_path);
            }
            snapshot = &loaded;
        }
        if (!snapshot->readable) {
            tc_log(TC_LOG_ERROR, "tgfx2 shader resource layout: failed to read '%s'", sidecar.string().c_str());
            return false;
        }
        if (!snapshot->text)
            return true;
        const auto& text = *snapshot->text;

        std::vector<tc_shader_resource_binding> incoming;
        if (!parse_shader_resource_layout_sidecar(text, incoming)) {
            free_shader_resource_binding_fields(incoming);
            tc_log(TC_LOG_ERROR, "tgfx2 shader resource layout: malformed sidecar '%s'", sidecar.string().c_str());
            return false;
        }
        if (layout_json)
            *layout_json = text;
        if (incoming.empty()) {
            tc_shader_mark_resource_layout_known(shader);
            return attach_shader_contract_from_resource_layout(shader, "shader resource layout sidecar");
        }

        std::vector<tc_shader_resource_binding> merged;
        const uint32_t existing_count = tc_shader_resource_binding_count(shader);
        const tc_shader_resource_binding* existing = tc_shader_resource_bindings(shader);
        if (existing && existing_count > 0) {
            for (uint32_t i = 0; i < existing_count; ++i) {
                merge_shader_resource_binding(merged, existing[i]);
            }
        }
        for (const tc_shader_resource_binding& binding : incoming) {
            merge_shader_resource_binding(merged, binding);
        }
        const bool contract_attached =
            tc_shader_set_resource_layout(shader, merged.data(), static_cast<uint32_t>(merged.size())) &&
            attach_shader_contract_from_resource_layout(shader, "shader resource layout sidecar");
        free_shader_resource_binding_fields(merged);
        free_shader_resource_binding_fields(incoming);
        if (tgfx::internal::shader_verbose_logging_enabled()) {
            tc_log(TC_LOG_DEBUG,
                   "tgfx2 shader resource layout: loaded %zu resource(s) from '%s'",
                   incoming.size(),
                   sidecar.string().c_str());
        }
        return contract_attached;
    }

    static std::vector<std::string> split_paths(const char* value) {
        std::vector<std::string> paths;
        if (!value || value[0] == '\0')
            return paths;
        std::string text(value);
#ifdef _WIN32
        const char separator = ';';
#else
        const char separator = ':';
#endif
        size_t start = 0;
        while (start <= text.size()) {
            size_t end = text.find(separator, start);
            std::string part = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!part.empty())
                paths.push_back(part);
            if (end == std::string::npos)
                break;
            start = end + 1;
        }
        return paths;
    }

    static bool is_existing_file(const std::filesystem::path& path) {
        std::error_code ec;
        return std::filesystem::exists(path, ec) && !std::filesystem::is_directory(path, ec);
    }

    // A build/SDK tree is an offline product, even when a legacy dev host
    // points its writable resolver at it. Keep the whole dev triplet together.
    static std::string primary_shader_artifact_root(const ShaderArtifactResolver& resolver) {
        const auto root = resolver.artifact_root();
        if (root.empty() || !resolver.dev_compile_enabled())
            return root;
        if (is_existing_file(std::filesystem::path(root) / "builtin-shader-artifacts.json"))
            return (shader_cache_root(resolver) / "artifacts").string();
        return root;
    }

    static std::optional<std::filesystem::path> resolve_shader_compiler(const ShaderArtifactResolver& resolver) {
        const std::string& configured = resolver.compiler_path();
        if (!configured.empty()) {
            std::filesystem::path path(configured);
            if (is_existing_file(path)) {
                return path;
            }
            tc_log(TC_LOG_ERROR,
                   "tgfx2 shader dev compile: configured termin_shaderc does not exist: %s",
                   configured.c_str());
            return std::nullopt;
        }

        for (const std::string& dir : split_paths(std::getenv("PATH"))) {
#ifdef _WIN32
            std::filesystem::path exe_candidate = std::filesystem::path(dir) / "termin_shaderc.exe";
            if (is_existing_file(exe_candidate))
                return exe_candidate;
#endif
            std::filesystem::path candidate = std::filesystem::path(dir) / "termin_shaderc";
            if (is_existing_file(candidate))
                return candidate;
        }
        tc_log(TC_LOG_ERROR, "tgfx2 shader dev compile: termin_shaderc not found; set TERMIN_SHADERC or PATH");
        return std::nullopt;
    }

    // Every value used by the serialized compiler operation is owned and
    // prepared before locking. No registry access, resolver callback or logging
    // occurs while the compile-cache mutex is held.
    struct ShaderCompileRequest {
        std::filesystem::path artifact_path;
        std::string metadata;
        std::vector<std::pair<std::filesystem::path, std::string>> source_files;
        std::vector<std::string> args;
        std::string log_prefix;
        std::string debug_name;
        std::string stage;
        std::string target;
        bool verbose = false;
    };

    static bool compile_shader_artifact(const ShaderCompileRequest& request,
                                        ShaderCompileDiagnostics& diagnostics) {
        for (const auto& file : request.source_files) {
            if (!write_compile_text_file(file.first, file.second, diagnostics))
                return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(request.artifact_path.parent_path(), ec);
        if (ec) {
            diagnostics.log(TC_LOG_ERROR, "%s: failed to create artifact directory '%s': %s",
                            request.log_prefix.c_str(), request.artifact_path.parent_path().string().c_str(),
                            ec.message().c_str());
            return false;
        }
        if (request.verbose)
            diagnostics.log(TC_LOG_DEBUG, "%s: %s stage=%s output='%s'", request.log_prefix.c_str(),
                            request.debug_name.c_str(), request.stage.c_str(), request.artifact_path.string().c_str());

        // A failed compiler may leave partial output. Never certify an old
        // binary or layout if the next compiler omits either output.
        for (const auto& stale : {shader_artifact_metadata_path(request.artifact_path),
                                  shader_resource_layout_sidecar_path(request.artifact_path),
                                  request.artifact_path}) {
            std::filesystem::remove(stale, ec);
            if (ec) {
                diagnostics.log(TC_LOG_ERROR, "%s: failed to remove stale file '%s': %s",
                                request.log_prefix.c_str(), stale.string().c_str(), ec.message().c_str());
                return false;
            }
        }

#ifdef __EMSCRIPTEN__
        diagnostics.log(TC_LOG_ERROR,
                        "%s: runtime shader compilation is unavailable in WebAssembly; package a prebuilt artifact",
                        request.log_prefix.c_str());
        return false;
#else
        // A crash or failed compiler can leave nonempty output. Read-only
        // consumers must distinguish this from an unstamped packaged shader.
        if (!write_compile_text_file(shader_artifact_metadata_path(request.artifact_path),
                                     "incomplete\n", diagnostics))
            return false;
        const auto result = tgfx::internal::run_process(request.args);
        if (!result.start_error.empty())
            diagnostics.log(TC_LOG_ERROR, "%s: failed to run '%s': %s", request.log_prefix.c_str(),
                            request.args.front().c_str(), result.start_error.c_str());
        if (result.exit_code != 0) {
            diagnostics.log(TC_LOG_ERROR, "%s: termin_shaderc failed for '%s' stage=%s target=%s rc=%d",
                            request.log_prefix.c_str(), request.debug_name.c_str(), request.stage.c_str(),
                            request.target.c_str(), result.exit_code);
            return false;
        }
        if (!is_existing_file(request.artifact_path)) {
            diagnostics.log(TC_LOG_ERROR, "%s: compiler did not produce '%s'", request.log_prefix.c_str(),
                            request.artifact_path.string().c_str());
            return false;
        }
        if (!write_compile_text_file(shader_artifact_metadata_path(request.artifact_path), request.metadata, diagnostics))
            return false;
        std::filesystem::remove(legacy_shader_artifact_metadata_path(request.artifact_path), ec);
        return true;
#endif
    }

    static void prepare_compile_args(ShaderCompileRequest& request,
                                     const std::filesystem::path& compiler,
                                     tc_shader_language language,
                                     tgfx::ShaderArtifactTarget target,
                                     tgfx::ShaderStage stage,
                                     const char* entry,
                                     const std::filesystem::path& source_path) {
        request.stage = stage_name(stage);
        request.target = tgfx::shader_artifact_target_name(target);
        request.verbose = tgfx::internal::shader_verbose_logging_enabled();
        request.args = {compiler.string(), "compile", "--language", shader_language_name(language),
                        "--target", tgfx::shader_artifact_compiler_target_name(target),
                        "--stage", request.stage, "--entry", entry, "--input", source_path.string(),
                        "--output", request.artifact_path.string(), "--debug-name", request.debug_name + ":" + request.stage};
        if (language == TC_SHADER_LANGUAGE_SLANG) {
            for (const auto& root : tgfx::builtin_shader_roots())
                request.args.insert(request.args.end(), {"-I", root.string()});
        }
    }

    static std::string compile_failure_fingerprint(const ShaderArtifactResolver& resolver,
                                                   const ShaderCompileRequest& request) {
        std::ostringstream text;
        text << resolver.revision() << '\n' << request.metadata;
        for (const auto& arg : request.args)
            text << arg.size() << ':' << arg;
        return text.str();
    }

    struct ShaderArtifactResolverAccess {
        static ShaderArtifactResolver::FailureSlot slot(bool engine, const char* uuid,
                                                         tgfx::ShaderArtifactTarget target, tgfx::ShaderStage stage,
                                                         tgfx::TcShaderKey source = {}) {
            return {engine, uuid, static_cast<uint8_t>(target), static_cast<uint8_t>(stage), source};
        }

        static void forget(const ShaderArtifactResolver& resolver,
                           const ShaderArtifactResolver::FailureSlot& key) {
            std::lock_guard<std::mutex> lock(resolver.compile_mutex_);
            resolver.failed_compilations_.erase(key);
        }

        static ShaderArtifactLoadStatus compile(const ShaderArtifactResolver& resolver,
                                                  const ShaderArtifactResolver::FailureSlot& key,
                                                  const std::string& fingerprint,
                                                  const ShaderCompileRequest& request,
                                                  std::vector<uint8_t>& out,
                                                  ShaderCompileDiagnostics& diagnostics,
                                                  ShaderLayoutSnapshot* layout = nullptr) {
            const auto& uuid = std::get<1>(key);
#ifndef __EMSCRIPTEN__
            // Separate players can share both the writable artifacts and the
            // source of every stage in a program. Wait before the recheck and
            // hold through compiler scratch files, layout and stamp publication.
            const auto lock_path = std::filesystem::path(primary_shader_artifact_root(resolver)) /
                                   ".locks" / (uuid + ".lock");
            tc::FileLock writer;
            if (const auto ec = writer.acquire(lock_path, tc::FileLock::Mode::Wait)) {
                diagnostics.log(TC_LOG_ERROR, "%s: cannot lock shader '%s': %s", request.log_prefix.c_str(),
                                lock_path.string().c_str(), ec.message().c_str());
                out.clear();
                return ShaderArtifactLoadStatus::Failure;
            }
#endif
            std::scoped_lock lock(resolver.compile_mutex_, shader_file_mutex(uuid));
            // A concurrent caller may have published an artifact since the
            // ordinary resolution check. Recheck only physical compiler output;
            // never invoke ReadCallback or layout processing under this lock.
            if (read_binary_file(request.artifact_path, out)) {
                std::ifstream metadata(shader_artifact_metadata_path(request.artifact_path), std::ios::binary);
                const std::string text{std::istreambuf_iterator<char>(metadata), std::istreambuf_iterator<char>()};
                if (metadata && text == request.metadata) {
                    if (layout)
                        layout->capture(request.artifact_path);
                    resolver.failed_compilations_.erase(key);
                    return ShaderArtifactLoadStatus::Success;
                }
            }
            out.clear();
            const auto failed = resolver.failed_compilations_.find(key);
            if (failed != resolver.failed_compilations_.end() && failed->second.fingerprint == fingerprint)
                return ShaderArtifactLoadStatus::CachedFailure;
            if (compile_shader_artifact(request, diagnostics)) {
                if (read_binary_file(request.artifact_path, out)) {
                    if (layout)
                        layout->capture(request.artifact_path);
                    resolver.failed_compilations_.erase(key);
                    return ShaderArtifactLoadStatus::Success;
                }
                diagnostics.log(TC_LOG_ERROR, "%s: failed to read compiler output '%s'", request.log_prefix.c_str(),
                                request.artifact_path.string().c_str());
            }
            out.clear();
            resolver.failed_compilations_[key] = {fingerprint};
            return ShaderArtifactLoadStatus::Failure;
        }
    };

    static std::string builtin_source_filename(const char* source_resource_path) {
        if (!source_resource_path || source_resource_path[0] == '\0') {
            return {};
        }
        std::string path(source_resource_path);
        constexpr const char* kPrefix = "builtin_shaders/";
        if (path.rfind(kPrefix, 0) == 0) {
            path.erase(0, std::strlen(kPrefix));
        }
        return path;
    }

    static std::filesystem::path engine_shader_cache_source_path(const ShaderArtifactResolver& resolver,
                                                                 const tgfx::EngineShaderStageSource& shader,
                                                                 tc_shader_language language) {
        return shader_cache_root(resolver) / "source" /
               (std::string(shader.uuid) + "." + stage_extension(shader.stage) + "." +
                shader_source_extension(language));
    }

    static bool shader_artifact_relative_path(const char* shader_uuid,
                                              tgfx::ShaderArtifactTarget target,
                                              tgfx::ShaderStage stage,
                                              std::string& out) {
        if (!shader_uuid || shader_uuid[0] == '\0') {
            tc_log(TC_LOG_ERROR,
                   "tgfx2_shader_artifact_path: missing shader_uuid='%s'",
                   shader_uuid ? shader_uuid : "<null>");
            return false;
        }

        const char* backend_dir = tgfx::shader_artifact_target_directory(target);
        const char* stage_suffix = shader_artifact_target_stage_suffix(target, stage);
        const char* artifact_ext = shader_artifact_target_extension(target);
        if (!backend_dir[0] || !stage_suffix[0] || !artifact_ext[0]) {
            tc_log(TC_LOG_ERROR,
                   "tgfx2_shader_artifact_path: unsupported target='%s' stage for shader '%s'",
                   tgfx::shader_artifact_target_name(target),
                   shader_uuid);
            return false;
        }

        out = "shaders/" + std::string(backend_dir) + "/" + shader_uuid + "." + stage_suffix + "." + artifact_ext;
        return true;
    }

    bool tgfx2_shader_artifact_path(const ShaderArtifactResolver& resolver,
                                    const char* shader_uuid,
                                    tgfx::ShaderArtifactTarget target,
                                    tgfx::ShaderStage stage,
                                    std::string& out) {
        std::string relative_path;
        if (!shader_artifact_relative_path(shader_uuid, target, stage, relative_path)) {
            return false;
        }

        const auto root = primary_shader_artifact_root(resolver);
        if (root.empty() && !resolver.has_read_callback()) {
            return false;
        }
        out = root.empty() ? std::move(relative_path) : root + "/" + relative_path;
        return true;
    }

    bool tgfx2_shader_artifact_path(const ShaderArtifactResolver& resolver,
                                    const char* shader_uuid,
                                    tgfx::BackendType backend,
                                    tgfx::ShaderStage stage,
                                    std::string& out) {
        return tgfx2_shader_artifact_path(
            resolver, shader_uuid, tgfx::shader_artifact_target_for_backend(backend), stage, out);
    }

    bool tgfx2_shader_artifact_path(const char* shader_uuid,
                                    tgfx::ShaderArtifactTarget target,
                                    tgfx::ShaderStage stage,
                                    std::string& out) {
        return tgfx2_shader_artifact_path(tgfx2_legacy_shader_artifact_resolver(), shader_uuid, target, stage, out);
    }

    bool tgfx2_shader_artifact_path(const char* shader_uuid,
                                    tgfx::BackendType backend,
                                    tgfx::ShaderStage stage,
                                    std::string& out) {
        return tgfx2_shader_artifact_path(tgfx2_legacy_shader_artifact_resolver(), shader_uuid, backend, stage, out);
    }

    static std::vector<std::filesystem::path>
    shader_artifact_candidate_paths(const ShaderArtifactResolver& resolver,
                                    const char* shader_uuid,
                                    tgfx::ShaderArtifactTarget target,
                                    tgfx::ShaderStage stage) {
        std::string relative_path;
        if (!shader_artifact_relative_path(shader_uuid, target, stage, relative_path)) {
            return {};
        }

        std::vector<std::filesystem::path> candidates;
        const auto append_unique = [&candidates](std::filesystem::path candidate) {
            const auto duplicate = std::find(candidates.begin(), candidates.end(), candidate);
            if (duplicate == candidates.end()) {
                candidates.push_back(std::move(candidate));
            }
        };
        if (const auto root = primary_shader_artifact_root(resolver); !root.empty()) {
            append_unique(std::filesystem::path(root) / relative_path);
        } else if (resolver.has_read_callback()) {
            append_unique(relative_path);
        }
        for (const std::string& root : resolver.fallback_artifact_roots()) {
            if (!root.empty()) {
                append_unique(std::filesystem::path(root) / relative_path);
            }
        }
        return candidates;
    }

    // Packaged shaderc output has no .artifact file. A runtime cache can
    // also be opened read-only, in which case its stamp must still describe
    // the requested immutable source and exact target, even without shaderc.
    static bool read_shader_candidate(const ShaderArtifactResolver& resolver,
                                      const std::filesystem::path& path,
                                      const tc_shader* source,
                                      tgfx::ShaderArtifactTarget target,
                                      tgfx::ShaderStage stage,
                                      std::vector<uint8_t>& out,
                                      ShaderLayoutSnapshot* layout) {
        if (!source)
            return resolver.read_artifact(path.string(), out);

        std::unique_lock lock(shader_file_mutex(source->uuid), std::defer_lock);
        if (!resolver.has_read_callback())
            lock.lock();
        if (!resolver.read_artifact(path.string(), out))
            return false;
        const auto metadata_path = shader_artifact_metadata_path(path);
        std::vector<uint8_t> bytes;
        if (resolver.read_artifact(metadata_path.string(), bytes)) {
            const std::string_view stamp(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const std::string expected = artifact_metadata_text(source, target, stage, {}, {});
            const auto identity = std::string_view(expected).substr(expected.find("source_hash="));
            if (!stamp.ends_with(identity)) {
                out.clear();
                return false;
            }
        }
        if (layout)
            layout->capture(path);
        return true;
    }

    static bool load_shader_artifact_for_target(const ShaderArtifactResolver& resolver,
                                                const char* shader_uuid,
                                                tgfx::ShaderArtifactTarget target,
                                                tgfx::ShaderStage stage,
                                                std::vector<uint8_t>& out,
                                                std::filesystem::path* loaded_path = nullptr,
                                                const std::filesystem::path* skip_primary = nullptr,
                                                const tc_shader* source = nullptr,
                                                ShaderLayoutSnapshot* layout = nullptr) {
        const auto candidates = shader_artifact_candidate_paths(resolver, shader_uuid, target, stage);
        for (const auto& path : candidates) {
            if (skip_primary && path == *skip_primary)
                continue;
            if (!read_shader_candidate(resolver, path, source, target, stage, out, layout))
                continue;
            if (out.empty()) {
                tc_log_error("tgfx2_load_shader_artifact: empty shader artifact '%s'", path.string().c_str());
                return false;
            }
            if (loaded_path)
                *loaded_path = path;
            return true;
        }

        const bool optional_glsl = source && !tc_shader_requires_artifacts(source) &&
                                   source->language == TC_SHADER_LANGUAGE_GLSL;
        if (!skip_primary && !candidates.empty() && !optional_glsl) {
            std::ostringstream roots;
            for (size_t index = 0; index < candidates.size(); ++index) {
                if (index != 0)
                    roots << ", ";
                roots << '\'' << candidates[index].string() << '\'';
            }
            tc_log_error("tgfx2_load_shader_artifact: no matching shader artifact in [%s]", roots.str().c_str());
        }
        return false;
    }

    bool tgfx2_load_shader_artifact_for_backend(const char* shader_uuid,
                                                tgfx::BackendType backend,
                                                tgfx::ShaderStage stage,
                                                std::vector<uint8_t>& out) {
        return load_shader_artifact_for_target(tgfx2_legacy_shader_artifact_resolver(),
                                               shader_uuid,
                                               tgfx::shader_artifact_target_for_backend(backend),
                                               stage,
                                               out);
    }

    static bool finish_artifact_load(bool success, ShaderArtifactLoadStatus* status) {
        if (status)
            *status = success ? ShaderArtifactLoadStatus::Success : ShaderArtifactLoadStatus::Failure;
        return success;
    }

    bool tgfx2_load_or_compile_shader_artifact_for_target(const ShaderArtifactResolver& resolver,
                                                          ::tc_shader* shader,
                                                          tgfx::ShaderArtifactTarget target,
                                                          tgfx::ShaderStage stage,
                                                          std::vector<uint8_t>& out,
                                                          ShaderArtifactLoadStatus* status,
                                                          std::string* layout_json) {
        out.clear();
        if (layout_json)
            layout_json->clear();
        finish_artifact_load(false, status);
        if (!shader) {
            tc_log(TC_LOG_ERROR, "tgfx2_load_or_compile_shader_artifact_for_target: shader is NULL");
            return false;
        }
        std::string path_text;
        if (!tgfx2_shader_artifact_path(resolver, shader->uuid, target, stage, path_text))
            return false;
        const std::filesystem::path artifact_path(path_text);
        const auto key = ShaderArtifactResolverAccess::slot(
            false, shader->uuid, target, stage, {shader->pool_index, shader->pool_generation, shader->version});
        const tgfx::BackendType backend = backend_for_shader_artifact_target(target);
        ShaderLayoutSnapshot snapshot;
        auto* physical_layout = resolver.has_read_callback() ? nullptr : &snapshot;
        const auto loaded = [&](const std::filesystem::path& path) {
            ShaderArtifactResolverAccess::forget(resolver, key);
            return finish_artifact_load(
                apply_shader_resource_layout_sidecar(resolver, shader, path, layout_json, physical_layout), status);
        };
        const tc_shader_language language = (tc_shader_language)shader->language;
        const bool supported = shader_language_target_supported(language, backend);
        // A writable root may still hold partial output from a previous
        // language under this UUID. If we cannot rebuild this target, apply
        // the same identity checks as a read-only resolver, even in dev mode.
        if (!resolver.dev_compile_enabled() || !supported) {
            std::filesystem::path loaded_path;
            if (load_shader_artifact_for_target(
                    resolver, shader->uuid, target, stage, out, &loaded_path, nullptr, shader, physical_layout))
                return loaded(loaded_path);
            if (resolver.dev_compile_enabled() && !supported && tc_shader_requires_artifacts(shader))
                tc_log_error("tgfx2 shader dev compile: missing artifact and unsupported language/target for "
                             "shader '%s': %s -> %s", shader->name ? shader->name : shader->uuid,
                             shader_language_name(language), backend_name(backend));
            return false;
        }

        std::string dependency_fingerprint;
        if (!shader_program_dependency_fingerprint(shader, backend, stage, dependency_fingerprint))
            return false;
        const auto compiler = resolve_shader_compiler(resolver);
        const auto compiler_fingerprint = compiler ? shader_compiler_fingerprint(*compiler) : std::string{};
        const auto metadata = artifact_metadata_text(shader, target, stage, compiler_fingerprint, dependency_fingerprint);
        bool current = false;
        {
            std::lock_guard lock(shader_file_mutex(shader->uuid));
            std::string stamp;
            current = compiler && read_text_file(shader_artifact_metadata_path(artifact_path), stamp) &&
                      stamp == metadata && read_binary_file(artifact_path, out);
            if (current && physical_layout)
                physical_layout->capture(artifact_path);
        }
        if (current) {
            ShaderArtifactResolverAccess::forget(resolver, key);
            return finish_artifact_load(apply_shader_resource_layout_sidecar(
                resolver, shader, artifact_path, layout_json, physical_layout, &metadata), status);
        }
        // Failed compilers can leave nonempty partial output. Such output must
        // not hide an immutable installed artifact or an already fixed shader.
        out.clear();
        std::filesystem::path fallback_path;
        if (load_shader_artifact_for_target(resolver, shader->uuid, target, stage, out, &fallback_path,
                                            &artifact_path, shader, physical_layout))
            return loaded(fallback_path);
        out.clear();
        if (!compiler)
            return false;
        const char* source = shader_stage_source(shader, stage);
        if (!source || !source[0]) {
            tc_log(TC_LOG_ERROR, "tgfx2 shader dev compile: missing %s source for shader '%s'",
                   stage_name(stage), shader->name ? shader->name : shader->uuid);
            return false;
        }

        ShaderCompileRequest request;
        request.artifact_path = artifact_path;
        request.metadata = metadata;
        request.log_prefix = "tgfx2 shader dev compile";
        request.debug_name = shader->name ? shader->name : shader->uuid;
        const auto source_path = shader_cache_source_path(resolver, shader, stage);
        request.source_files.emplace_back(source_path, source);
        const char* entry = "main";
        if (stage == tgfx::ShaderStage::Vertex && shader->vertex_entry && shader->vertex_entry[0])
            entry = shader->vertex_entry;
        else if (stage == tgfx::ShaderStage::Fragment && shader->fragment_entry && shader->fragment_entry[0])
            entry = shader->fragment_entry;
        else if (stage == tgfx::ShaderStage::Geometry && shader->geometry_entry && shader->geometry_entry[0])
            entry = shader->geometry_entry;
        prepare_compile_args(request, *compiler, language, target, stage, entry, source_path);
        if (requires_program_sources(language, backend)) {
            for (const auto program_stage : {tgfx::ShaderStage::Vertex, tgfx::ShaderStage::Fragment,
                                             tgfx::ShaderStage::Geometry}) {
                const char* program_source = shader_stage_source(shader, program_stage);
                if (!program_source || !program_source[0])
                    continue;
                const auto program_path = shader_cache_source_path(resolver, shader, program_stage);
                if (program_path != source_path)
                    request.source_files.emplace_back(program_path, program_source);
                request.args.insert(request.args.end(), {"--program-source", program_path.string()});
            }
        }
        const auto fingerprint = compile_failure_fingerprint(resolver, request);
        ShaderCompileDiagnostics diagnostics;
        const auto result = ShaderArtifactResolverAccess::compile(
            resolver, key, fingerprint, request, out, diagnostics, physical_layout);
        if (status)
            *status = result;
        diagnostics.emit();
        if (result != ShaderArtifactLoadStatus::Success)
            return false;
        return finish_artifact_load(apply_shader_resource_layout_sidecar(
            resolver, shader, artifact_path, layout_json, physical_layout, &metadata), status);
    }

    bool tgfx2_load_or_compile_shader_artifact_for_backend(const ShaderArtifactResolver& resolver,
                                                           ::tc_shader* shader, tgfx::BackendType backend,
                                                           tgfx::ShaderStage stage, std::vector<uint8_t>& out,
                                                           ShaderArtifactLoadStatus* status) {
        return tgfx2_load_or_compile_shader_artifact_for_target(
            resolver, shader, tgfx::shader_artifact_target_for_backend(backend), stage, out, status);
    }

    bool tgfx2_load_or_compile_shader_artifact_for_backend(::tc_shader* shader, tgfx::BackendType backend,
                                                           tgfx::ShaderStage stage, std::vector<uint8_t>& out,
                                                           ShaderArtifactLoadStatus* status) {
        return tgfx2_load_or_compile_shader_artifact_for_backend(
            tgfx2_legacy_shader_artifact_resolver(), shader, backend, stage, out, status);
    }

    bool tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        const ShaderArtifactResolver& resolver, const tgfx::EngineShaderStageSource& shader,
        tgfx::ShaderArtifactTarget target, std::vector<uint8_t>& out, ShaderArtifactLoadStatus* status) {
        out.clear();
        finish_artifact_load(false, status);
        std::string path_text;
        if (!tgfx2_shader_artifact_path(resolver, shader.uuid, target, shader.stage, path_text))
            return false;
        const std::filesystem::path artifact_path(path_text);
        const auto key = ShaderArtifactResolverAccess::slot(true, shader.uuid, target, shader.stage);
        const tgfx::BackendType backend = backend_for_shader_artifact_target(target);
        const auto loaded = [&]() {
            ShaderArtifactResolverAccess::forget(resolver, key);
            return finish_artifact_load(true, status);
        };
        tc_shader_language language = TC_SHADER_LANGUAGE_UNSPECIFIED;
        if (!shader_language_from_name(shader.language, language)) {
            tc_log(TC_LOG_ERROR, "tgfx2 engine shader dev compile: unsupported source language '%s' for shader '%s'",
                   shader.language ? shader.language : "<null>", shader.name ? shader.name : shader.uuid);
            return false;
        }
        if (!resolver.dev_compile_enabled()) {
            if (!load_shader_artifact_for_target(resolver, shader.uuid, target, shader.stage, out))
                return false;
            return loaded();
        }

        const std::string source_filename = builtin_source_filename(shader.source_resource_path);
        const std::string source =
            tgfx::load_builtin_shader_source(source_filename.c_str(), shader.name ? shader.name : shader.uuid);
        if (source.empty())
            return false;
        const std::string source_hash = fnv1a_hash_text(source.c_str());
        std::string dependency_fingerprint;
        if (!shader_dependency_fingerprint(language, source, dependency_fingerprint))
            return false;
        const bool supported = shader_language_target_supported(language, backend);
        std::optional<std::filesystem::path> compiler;
        std::string compiler_fingerprint;
        if (supported) {
            compiler = resolve_shader_compiler(resolver);
            if (compiler)
                compiler_fingerprint = shader_compiler_fingerprint(*compiler);
        }
        bool current = false;
        {
            std::lock_guard lock(shader_file_mutex(shader.uuid));
            current = read_binary_file(artifact_path, out) &&
                      (!supported || (compiler && engine_shader_artifact_metadata_current(
                          artifact_path, shader, source_hash, backend, compiler_fingerprint, dependency_fingerprint)));
        }
        if (current)
            return loaded();
        out.clear();
        std::filesystem::path fallback_path;
        if (load_shader_artifact_for_target(resolver, shader.uuid, target, shader.stage, out,
                                            &fallback_path, &artifact_path))
            return loaded();
        out.clear();
        if (!supported) {
            tc_log(TC_LOG_ERROR, "tgfx2 engine shader dev compile: missing artifact and unsupported language/target "
                   "for shader '%s': %s -> %s", shader.name ? shader.name : shader.uuid,
                   shader_language_name(language), backend_name(backend));
            return false;
        }
        if (!compiler)
            return false;

        ShaderCompileRequest request;
        request.artifact_path = artifact_path;
        request.metadata = engine_shader_artifact_metadata_text(
            shader, source_hash, backend, compiler_fingerprint, dependency_fingerprint);
        request.log_prefix = "tgfx2 engine shader dev compile";
        request.debug_name = shader.name ? shader.name : shader.uuid;
        const auto source_path = engine_shader_cache_source_path(resolver, shader, language);
        request.source_files.emplace_back(source_path, source);
        prepare_compile_args(request, *compiler, language, target, shader.stage,
                             shader.entry_point && shader.entry_point[0] ? shader.entry_point : "main", source_path);
        const auto fingerprint = compile_failure_fingerprint(resolver, request);
        ShaderCompileDiagnostics diagnostics;
        const auto result = ShaderArtifactResolverAccess::compile(resolver, key, fingerprint, request, out, diagnostics);
        if (status)
            *status = result;
        diagnostics.emit();
        return result == ShaderArtifactLoadStatus::Success;
    }

    bool tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
        const ShaderArtifactResolver& resolver, const tgfx::EngineShaderStageSource& shader,
        tgfx::BackendType backend, std::vector<uint8_t>& out, ShaderArtifactLoadStatus* status) {
        return tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
            resolver, shader, tgfx::shader_artifact_target_for_backend(backend), out, status);
    }

    bool tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
        const tgfx::EngineShaderStageSource& shader, tgfx::BackendType backend,
        std::vector<uint8_t>& out, ShaderArtifactLoadStatus* status) {
        return tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
            tgfx2_legacy_shader_artifact_resolver(), shader, backend, out, status);
    }

    bool tgfx2_load_shader_artifact(const char* shader_uuid, tgfx::ShaderStage stage, std::vector<uint8_t>& out) {
        return tgfx2_load_shader_artifact_for_backend(shader_uuid, tgfx::BackendType::Vulkan, stage, out);
    }

    bool tc_shader_ensure_tgfx2(const ::tc_shader* shader,
                                tgfx::IRenderDevice* device,
                                tgfx::ShaderHandle* out_vs,
                                tgfx::ShaderHandle* out_fs) {
        if (!shader) {
            tc_log(TC_LOG_ERROR, "tc_shader_ensure_tgfx2: shader is NULL");
            return false;
        }
        if (!tc_shader_require_executable(shader, "tc_shader_ensure_tgfx2")) {
            return false;
        }
        if (!device) {
            tc_log(TC_LOG_ERROR, "tc_shader_ensure_tgfx2: device is NULL");
            return false;
        }
        if (!out_fs) {
            tc_log(TC_LOG_ERROR, "tc_shader_ensure_tgfx2: out_fs is NULL");
            return false;
        }
        return device->ensure_tc_shader(shader, out_vs, out_fs);
    }

    bool tc_shader_resolve_tgfx2(const ::tc_shader* shader,
                                 tgfx::IRenderDevice* device,
                                 Tgfx2ShaderView* out_view,
                                 const tgfx::PreparedShader* prepared) {
        if (!out_view) {
            tc_log(TC_LOG_ERROR, "tc_shader_resolve_tgfx2: out_view is NULL");
            return false;
        }
        auto source = TcShaderRead::retain(shader);
        *out_view = {};
        if (!shader || !device) {
            tc_log(TC_LOG_ERROR, "tc_shader_resolve_tgfx2: shader and device are required");
            return false;
        }

        Tgfx2ShaderView resolved;
        if (!source) {
            tc_log_error("tc_shader_resolve_tgfx2: a published shader version is required");
            return false;
        }
        if (!tc_shader_require_executable(shader, "tc_shader_resolve_tgfx2") ||
            !device->ensure_tc_shader(shader, &resolved.vertex_shader, &resolved.fragment_shader,
                                      &resolved.resolved_shader, prepared)) {
            return false;
        }
        if (!resolved.resolved_shader) {
            tc_log_error("tc_shader_resolve_tgfx2: device returned no reflection for '%s'", shader->uuid);
            return false;
        }
        resolved.source = std::move(source);
        resolved.source_version = shader->version;
        resolved.artifact_revision = device->shader_artifact_revision();
        *out_view = std::move(resolved);
        return true;
    }

    bool builtin_shader_resolve_tgfx2(const char* uuid,
                                      tc_shader_handle* inout_registry_handle,
                                      tgfx::IRenderDevice* device,
                                      Tgfx2ShaderView* out_view) {
        if (!inout_registry_handle || !out_view) {
            tc_log(TC_LOG_ERROR, "builtin_shader_resolve_tgfx2: handle and out_view are required");
            return false;
        }
        *out_view = {};
        if (!uuid || uuid[0] == '\0' || !device) {
            tc_log(TC_LOG_ERROR, "builtin_shader_resolve_tgfx2: uuid and device are required");
            return false;
        }

        if (!tc_shader_is_valid(*inout_registry_handle)) {
            *inout_registry_handle = tgfx::register_builtin_shader_from_catalog(uuid);
        }
        if (!tc_shader_is_valid(*inout_registry_handle)) {
            tc_log(TC_LOG_ERROR, "builtin_shader_resolve_tgfx2: failed to register '%s'", uuid);
            return false;
        }
        auto shader = TcShaderRead::read(*inout_registry_handle);
        if (!shader) {
            tc_log(TC_LOG_ERROR, "builtin_shader_resolve_tgfx2: registry view for '%s' is unavailable", uuid);
            return false;
        }
        return tc_shader_resolve_tgfx2(shader.get(), device, out_view);
    }

} // namespace termin
extern "C" TGFX2_API void tgfx2_set_shader_artifact_root(const char* root) {
    termin::tgfx2_set_shader_artifact_root(root);
}

extern "C" TGFX2_API const char* tgfx2_get_shader_artifact_root(void) {
    return termin::tgfx2_get_shader_artifact_root();
}
