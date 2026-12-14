#pragma once

#include "tgfx2/handles.hpp"
#include "tgfx2/tgfx2_api.h"

#include <compare>
#include <cstdint>
#include <memory>

struct tc_shader;

namespace tgfx {
    class IRenderDevice;
    class TcDependencyRetirements;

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
