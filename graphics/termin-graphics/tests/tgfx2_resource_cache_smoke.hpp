#pragma once

#include "tgfx/tgfx_mesh_handle.hpp"
#include "tgfx/tgfx_shader_handle.hpp"
#include "tgfx2/i_render_device.hpp"
#include <string>

namespace tgfx::tests {

    inline bool verify_resource_cache_edits(IRenderDevice& device, const char* vertex_src, const char* fragment_src) {
        auto mesh = termin::TcMesh::adopt(tc_mesh_create("smoke-cache-mesh"));
        const auto layout = tc_vertex_layout_pos();
        const float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        const uint32_t indices[] = {0, 1, 2};
        if (!tc_mesh_set_data(mesh.handle, vertices, 3, &layout, indices, 3, "triangle"))
            return false;
        const auto triangle = mesh.read();
        if (!triangle)
            return false;
        const auto buffers = device.ensure_tc_mesh(triangle.get());
        if (!buffers.first || !buffers.second || !mesh.set_draw_mode(TC_DRAW_LINES) ||
            !mesh.set_submeshes({{0, 2, 0, 1, TC_DRAW_LINES, "edge"}}))
            return false;
        const auto line = mesh.read();
        if (!line || line->header.version == triangle->header.version || device.ensure_tc_mesh(line.get()) != buffers)
            return false;

        termin::TcShaderCreateInfo info;
        info.uuid = "smoke-cache-shader";
        info.language = TC_SHADER_LANGUAGE_GLSL;
        info.sources.vertex = vertex_src;
        info.sources.fragment = fragment_src;
        auto shader = termin::TcShader::from_sources(info);
        const auto original = shader.read();
        tgfx::ShaderHandle vs, fs, next_vs, next_fs;
        if (!original || !device.ensure_tc_shader(original.get(), &vs, &fs) || !vs || !fs ||
            !shader.set_features(original->features) || !shader.set_resource_layout(nullptr, 0) ||
            !shader.set_material_ubo_layout(nullptr, 0, 0))
            return false;
        const auto same = shader.read();
        if (!device.ensure_tc_shader(same.get(), &next_vs, &next_fs) || vs != next_vs || fs != next_fs)
            return false;

        if (!shader.set_sources(vertex_src, std::string(fragment_src) + "\n// reimport\n"))
            return false;
        const auto updated = shader.read();
        if (!device.ensure_tc_shader(updated.get(), &next_vs, &next_fs) || !next_vs || !next_fs || vs == next_vs ||
            fs == next_fs)
            return false;
        return device.ensure_tc_shader(original.get(), &next_vs, &next_fs) && vs == next_vs && fs == next_fs;
    }

} // namespace tgfx::tests
