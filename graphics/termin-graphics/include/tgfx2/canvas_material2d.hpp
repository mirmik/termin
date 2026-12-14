#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tgfx/tgfx_material_handle.hpp"
#include "tgfx/tgfx_texture_handle.hpp"
#include "tgfx2/handles.hpp"

namespace tgfx {
    class IRenderDevice;

    // Shader ABI for canvas_draw. A material uses color.a as the accumulated
    // opacity and returns linear, straight-alpha color.
    struct CanvasDrawUniform2D {
        float projection[16];
        float color[4];
    };
    static_assert(sizeof(CanvasDrawUniform2D) == 80);

    struct CanvasMaterialTexture2D {
        std::string name;
        TextureHandle texture;
        SamplerHandle sampler;
        termin::TcTextureRead source;
    };

    // Device-local snapshot. Asset handles and samplers are resolved by the
    // owner before submission. The device owns the GPU handles.
    struct PreparedCanvasMaterial2D {
        const IRenderDevice* device = nullptr;
        termin::TcShader shader;
        std::shared_ptr<const tc_shader> resolved_shader;
        termin::TcMaterialRead material;
        uint32_t shader_version = 0;
        uint64_t artifact_revision = 0;
        ShaderHandle vertex;
        ShaderHandle fragment;
        std::string uniform_name;
        std::vector<uint8_t> uniforms;
        std::vector<CanvasMaterialTexture2D> textures;
    };
} // namespace tgfx
