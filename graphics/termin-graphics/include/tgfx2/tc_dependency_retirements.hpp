#pragma once

#include "tgfx2/tgfx2_api.h"
#include <memory>

struct tc_shader;
struct tc_texture;

namespace tgfx {
    class IRenderDevice;

    // Registry callbacks can run on any executor. Only device operations touch
    // the GPU. Observe each retained dependency before publishing
    // a cache entry, then drain the matching version keys on submit.
    class TGFX2_API TcDependencyRetirements {
    public:
        TcDependencyRetirements();
        ~TcDependencyRetirements();

        void observe(const tc_shader& shader);
        void observe(const tc_texture& texture);
        void collect(IRenderDevice& device);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace tgfx
