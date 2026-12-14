#pragma once

#include "tgfx2/tgfx2_api.h"
#include <memory>

struct tc_shader;
struct tc_texture;

namespace tgfx {
    class IRenderDevice;

    // Registry callbacks can run on any executor. Only device operations touch
    // the GPU. Observe each dependency before lookup, then drain on submit.
    class TGFX2_API TcDependencyRetirements {
    public:
        TcDependencyRetirements();
        ~TcDependencyRetirements();

        void observe(IRenderDevice& device, const tc_shader& shader);
        void observe(IRenderDevice& device, const tc_texture& texture);
        void collect(IRenderDevice& device);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace tgfx
