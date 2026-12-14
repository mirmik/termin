#pragma once

#include "tgfx2/handles.hpp"
#include "tgfx2/shader_artifact_target.hpp"
#include "tgfx2/tgfx2_api.h"

#include <compare>
#include <cstdint>
#include <memory>
#include <stop_token>

struct tc_shader;
namespace termin {
    class ShaderArtifactResolver;
}

namespace tgfx {
    class IRenderDevice;
    class TcDependencyRetirements;

    // Populate the file cache from a retained version without accessing a
    // device. Reflection is applied only to a private copy, just as in ensure().
    TGFX2_API bool prepare_shader_artifacts(const termin::ShaderArtifactResolver& resolver,
                                           BackendType backend, ShaderArtifactTarget target,
                                           const tc_shader* source, std::stop_token stop = {});

    struct TcShaderKey {
        uint32_t index = 0;
        uint32_t generation = 0;
        uint32_t version = 0;

        auto operator<=>(const TcShaderKey&) const = default;
    };

    // One instance per device. The caller pins a published shader version.
    // The device owns the native handles and a detached copy with reflection.
    // Keeping that copy alive must never prevent registry retirement.
    class TGFX2_API TcShaderCache {
    public:
        TcShaderCache();
        ~TcShaderCache();

        bool ensure(IRenderDevice& device,
                    TcDependencyRetirements& retirements,
                    const tc_shader* source,
                    ShaderHandle* out_vs,
                    ShaderHandle* out_fs,
                    std::shared_ptr<const tc_shader>* resolved);
        void invalidate(IRenderDevice& device, TcShaderKey key);
        void clear(IRenderDevice& device);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace tgfx
