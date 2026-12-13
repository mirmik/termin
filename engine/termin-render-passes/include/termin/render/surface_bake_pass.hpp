#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <termin/render_passes/export.h>

namespace termin {

    class TcMaterial;

    // Headless, synchronous evaluator. A bake session owns its Vulkan device
    // and reuses pipelines and textures across material batches.
    class TERMIN_RENDER_PASSES_API SurfaceBakePass final {
        struct Impl;
        std::unique_ptr<Impl> impl_;

    public:
        SurfaceBakePass();
        ~SurfaceBakePass();
        SurfaceBakePass(const SurfaceBakePass&) = delete;
        SurfaceBakePass& operator=(const SurfaceBakePass&) = delete;

        void configure_shader_artifacts(const std::string& artifact_root,
                                        const std::string& cache_root,
                                        const std::string& compiler_path,
                                        bool dev_compile_enabled);

        // [N, 3, 12] world position, world normal, UV0 and world tangent.
        // [N, R, R, 12] float32 in StandardGBufferPass attachment order.
        // The opposite half of each square mirrors across the BC diagonal.
        void
        bake(const TcMaterial& material, std::span<const float> vertices, uint32_t resolution, std::span<float> output);
    };

} // namespace termin
