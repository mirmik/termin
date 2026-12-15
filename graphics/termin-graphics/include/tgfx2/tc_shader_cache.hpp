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

    // Capture on the device owner. Worker threads only use the value fields
    // and a private resolver. The token never prolongs the device's lifetime.
    struct ShaderPreparationTarget {
        BackendType backend;
        ShaderArtifactTarget target;
        uint64_t revision = 0;
        std::weak_ptr<const void> device;
        static TGFX2_API ShaderPreparationTarget capture(const IRenderDevice& device);
    };

    // Detached stages and reflection. Dropping this result leaves the file
    // cache populated. Only ensure() may create and publish native handles.
    struct PreparedShader;
    TGFX2_API std::shared_ptr<const PreparedShader> prepare_shader_artifacts(
        const termin::ShaderArtifactResolver& resolver, const ShaderPreparationTarget& target,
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
                    std::shared_ptr<const tc_shader>* resolved,
                    const PreparedShader* prepared = nullptr);
        void invalidate(IRenderDevice& device, TcShaderKey key);
        void clear(IRenderDevice& device);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace tgfx
