#pragma once

#include "tgfx2/handles.hpp"
#include "tgfx2/tgfx2_api.h"

#include <compare>
#include <cstdint>
#include <memory>

struct tc_texture;

namespace tgfx {
    class IRenderDevice;
    class TcDependencyRetirements;
    class TcTextureTransfer;

    struct TcTextureKey {
        uint32_t index = 0;
        uint32_t generation = 0;
        uint32_t version = 0; // Image version. Sampler-only publications reuse the image.

        auto operator<=>(const TcTextureKey&) const = default;
    };

    TGFX2_API TcTextureKey texture_image_key(const tc_texture& source);

    // The device owns the GPU handles. Callers hold the corresponding
    // published texture reads through recording. The cache never holds a read
    // itself, so the last CPU reader can signal retirement on any executor.
    class TGFX2_API TcTextureCache {
    public:
        TcTextureCache();
        ~TcTextureCache();

        TextureHandle ensure(IRenderDevice& device, TcDependencyRetirements& retirements, const tc_texture* source);
        // See tc_texture_transfer.hpp. The transfer pins the CPU publication.
        // Only publish after all its batches have completed on this device.
        [[nodiscard]] TcTextureTransfer begin_upload(IRenderDevice& device, const tc_texture* source);
        TextureHandle publish(TcDependencyRetirements& retirements, TcTextureTransfer& transfer);
        void invalidate(IRenderDevice& device, TcTextureKey key);
        void clear(IRenderDevice& device);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace tgfx
