// tc_shader_bridge.hpp - TcShader ↔ tgfx2 interop.
//
// Lazily compiles a tc_shader into a pair of tgfx2 ShaderHandles
// (vertex + fragment) through IRenderDevice::ensure_tc_shader().
// Produces independent backend artifacts from the same source strings and
// respects the shader->version counter for hot reload. The tgfx2 handles are
// owned by the render device cache.
//
// Usage from a migrated pass:
//
//     tgfx::ShaderHandle vs, fs;
//     if (termin::tc_shader_ensure_tgfx2(tc_shader_ptr, &ctx.ctx2->device(),
//                                        &vs, &fs)) {
//         ctx.ctx2->bind_shader(vs, fs);
//     }
#pragma once

#include "tgfx2/enums.hpp"
#include "tgfx2/handles.hpp"
#include "tgfx2/shader_artifact_target.hpp"
#include "tgfx2/tgfx2_api.h"
#include "tgfx/tgfx_shader_handle.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
#include <tgfx/resources/tc_shader_registry.h>
}

namespace tgfx {
    struct EngineShaderStageSource;
    struct PreparedShader;
    class IRenderDevice;
} // namespace tgfx

namespace termin {

    class ShaderArtifactResolver;

    enum class ShaderArtifactLoadStatus { Success, Failure, CachedFailure };

    // Hash imported modules using exactly the search roots and transitive
    // traversal of the development compiler. Does not require a render device.
    TGFX2_API bool shader_dependency_fingerprint(tc_shader_language language, std::string_view source, std::string& out);

    // Authoritative per-device view of one registry shader. Re-resolving the
    // view is cheap on a cache hit and observes both source and artifact
    // resolver generations before exposing native handles to a renderer.
    // source pins the registry version. resolved_shader owns the device's
    // reflected layout and contract, which can outlive the native handles.
    struct Tgfx2ShaderView {
        tgfx::ShaderHandle vertex_shader;
        tgfx::ShaderHandle fragment_shader;
        uint32_t source_version = 0;
        uint64_t artifact_revision = 0;
        TcShaderRead source;
        std::shared_ptr<const tc_shader> resolved_shader;
    };

    // Ensure the tgfx2 vertex and fragment ShaderHandles for `shader` are live
    // and up to date for the given device. The device compiles on first call or
    // for a new immutable version. The caller retains the source through
    // command recording. Use the resolving API to also obtain device reflection.
    //
    // Returns true on success (out handles valid), false on any error
    // (missing sources, compile failure, NULL arguments). On failure, out
    // arguments are left in whatever state they had on entry.
    TGFX2_API bool tc_shader_ensure_tgfx2(const ::tc_shader* shader,
                                          tgfx::IRenderDevice* device,
                                          tgfx::ShaderHandle* out_vs,
                                          tgfx::ShaderHandle* out_fs);

    TGFX2_API bool tc_shader_resolve_tgfx2(const ::tc_shader* shader,
                                           tgfx::IRenderDevice* device,
                                           Tgfx2ShaderView* out_view,
                                           const tgfx::PreparedShader* prepared = nullptr);

    // Resolve a process-lifetime built-in by UUID, reacquiring a generation-
    // stale registry handle and replacing the whole view atomically on
    // success. Failure clears out_view; callers must not retain old handles.
    TGFX2_API bool builtin_shader_resolve_tgfx2(const char* uuid,
                                                tc_shader_handle* inout_registry_handle,
                                                tgfx::IRenderDevice* device,
                                                Tgfx2ShaderView* out_view);

    TGFX2_API void tgfx2_set_shader_artifact_root(const char* root);
    TGFX2_API const char* tgfx2_get_shader_artifact_root(void);
    TGFX2_API void tgfx2_set_shader_artifact_fallback_roots(std::vector<std::string> roots);
    TGFX2_API const std::vector<std::string>& tgfx2_get_shader_artifact_fallback_roots(void);
    TGFX2_API void tgfx2_set_shader_cache_root(const char* root);
    TGFX2_API const char* tgfx2_get_shader_cache_root(void);
    TGFX2_API void tgfx2_set_shader_compiler_path(const char* path);
    TGFX2_API const char* tgfx2_get_shader_compiler_path(void);
    TGFX2_API void tgfx2_set_shader_dev_compile_enabled(bool enabled);
    TGFX2_API bool tgfx2_get_shader_dev_compile_enabled(void);
    TGFX2_API bool tgfx2_shader_artifact_path(const char* shader_uuid,
                                              tgfx::BackendType backend,
                                              tgfx::ShaderStage stage,
                                              std::string& out);
    TGFX2_API bool tgfx2_shader_artifact_path(const char* shader_uuid,
                                              tgfx::ShaderArtifactTarget target,
                                              tgfx::ShaderStage stage,
                                              std::string& out);
    TGFX2_API bool tgfx2_shader_artifact_path(const ShaderArtifactResolver& resolver,
                                              const char* shader_uuid,
                                              tgfx::BackendType backend,
                                              tgfx::ShaderStage stage,
                                              std::string& out);
    TGFX2_API bool tgfx2_shader_artifact_path(const ShaderArtifactResolver& resolver,
                                              const char* shader_uuid,
                                              tgfx::ShaderArtifactTarget target,
                                              tgfx::ShaderStage stage,
                                              std::string& out);
    TGFX2_API bool tgfx2_load_shader_artifact_for_backend(const char* shader_uuid,
                                                          tgfx::BackendType backend,
                                                          tgfx::ShaderStage stage,
                                                          std::vector<uint8_t>& out);
    // The following stage loaders merge reflection into a private shader
    // builder or a detached tc_shader_clone(). Never pass a published read.
    TGFX2_API bool tgfx2_load_or_compile_shader_artifact_for_backend(::tc_shader* shader,
                                                                     tgfx::BackendType backend,
                                                                     tgfx::ShaderStage stage,
                                                                     std::vector<uint8_t>& out,
                                                                     ShaderArtifactLoadStatus* status = nullptr);
    TGFX2_API bool tgfx2_load_or_compile_shader_artifact_for_backend(const ShaderArtifactResolver& resolver,
                                                                     ::tc_shader* shader,
                                                                     tgfx::BackendType backend,
                                                                     tgfx::ShaderStage stage,
                                                                     std::vector<uint8_t>& out,
                                                                     ShaderArtifactLoadStatus* status = nullptr);
    TGFX2_API bool tgfx2_load_or_compile_shader_artifact_for_target(const ShaderArtifactResolver& resolver,
                                                                    ::tc_shader* shader,
                                                                    tgfx::ShaderArtifactTarget target,
                                                                    tgfx::ShaderStage stage,
                                                                    std::vector<uint8_t>& out,
                                                                    ShaderArtifactLoadStatus* status = nullptr,
                                                                    std::string* layout_json = nullptr);
    TGFX2_API bool tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
        const tgfx::EngineShaderStageSource& shader, tgfx::BackendType backend, std::vector<uint8_t>& out,
        ShaderArtifactLoadStatus* status = nullptr);
    TGFX2_API bool
    tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(const ShaderArtifactResolver& resolver,
                                                                   const tgfx::EngineShaderStageSource& shader,
                                                                   tgfx::BackendType backend,
                                                                   std::vector<uint8_t>& out,
                                                                   ShaderArtifactLoadStatus* status = nullptr);
    TGFX2_API bool
    tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(const ShaderArtifactResolver& resolver,
                                                                  const tgfx::EngineShaderStageSource& shader,
                                                                  tgfx::ShaderArtifactTarget target,
                                                                  std::vector<uint8_t>& out,
                                                                  ShaderArtifactLoadStatus* status = nullptr);
    TGFX2_API bool
    tgfx2_load_shader_artifact(const char* shader_uuid, tgfx::ShaderStage stage, std::vector<uint8_t>& out);

} // namespace termin
extern "C" {
TGFX2_API void tgfx2_set_shader_artifact_root(const char* root);
TGFX2_API const char* tgfx2_get_shader_artifact_root(void);
}
