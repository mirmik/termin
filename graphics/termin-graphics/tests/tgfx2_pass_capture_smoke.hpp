#pragma once

#include <cmath>
#include <cstdio>

#include "tgfx2/render_context.hpp"

namespace tgfx::tests {

    inline bool run_pass_capture_smoke(RenderContext2& ctx, TextureHandle target) {
        ctx.begin_frame();
        ctx.begin_gpu_pass_capture();
        auto* capture = ctx.gpu_pass_capture();
        const termin::LinearColor clear{0.0f, 0.0f, 0.0f, 1.0f};
        for (const char* label : {"first", "second"}) {
            const auto index = capture->begin(label);
            ctx.begin_pass(target, {}, &clear);
            ctx.end_pass();
            capture->end(index);
        }
        ctx.end_frame();
        const auto passes = ctx.read_gpu_pass_timings();
        if (passes.size() != 2 || passes[0].name != "first" || passes[1].name != "second") {
            fprintf(stderr, "GPU pass capture lost an interval or changed recording order\n");
            return false;
        }
        for (const auto& pass : passes) {
            if (!std::isfinite(pass.duration_ms) || pass.duration_ms < 0) {
                fprintf(stderr, "GPU pass capture returned invalid timing for %s\n", pass.name.c_str());
                return false;
            }
        }
        return true;
    }

} // namespace tgfx::tests
