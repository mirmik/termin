#include <termin/materials/surface_contract_registry.h>
#include <termin/render/surface_bake_pass.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx2/device_factory.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace {

    constexpr const char* EVALUATOR = R"slang(
struct FragmentInput {
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 tangent_world : TEXCOORD3;
    float3 bitangent_world : TEXCOORD4;
    float tbn_valid : TEXCOORD5;
};
TerminStandardSurfaceV1 evaluate_standard_surface(FragmentInput input) {
    TerminStandardSurfaceV1 surface;
    surface.base_color = float3(input.uv, input.tbn_valid);
    surface.occlusion = 0.75;
    surface.normal_world = input.normal_world;
    surface.perceptual_roughness = 0.35;
    surface.metallic = 0.25;
    surface.emission = float3(input.world_pos.xy, input.bitangent_world.y);
    surface.opacity = 1.0;
    return surface;
}
)slang";

    termin::TcMaterial make_material() {
        const tc_shader_surface_producer_desc producer = {
            TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION,
            TC_STANDARD_PBR_SURFACE_CONTRACT_ID,
            TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION,
            "TerminStandardSurfaceV1",
            "evaluate_standard_surface",
            EVALUATOR,
            "termin.surface.standard-pbr@1:bake-pixel-smoke:v1",
            nullptr,
            0u,
            nullptr,
            0u,
        };
        termin::TcShaderCreateInfo info{};
        info.sources.fragment = EVALUATOR;
        info.sources.name = "SurfaceBakePixelSmokeProducer";
        info.sources.fragment_entry = "evaluate_standard_surface";
        info.uuid = "termin-surface-bake-pixel-smoke-producer";
        info.language = TC_SHADER_LANGUAGE_SLANG;
        info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        info.surface_producer = &producer;
        auto shader = termin::TcShader::from_sources(info);
        auto material = termin::TcMaterial::create("SurfaceBakeSmoke", "termin-surface-bake-pixel-smoke-material");
        auto draft = material.edit();
        if (!shader.is_valid() || !draft || !draft.add_phase(shader.handle, "shadow", 0) ||
            !draft.add_phase(shader.handle, "opaque", 0) || !draft.commit()) {
            throw std::runtime_error("Cannot create bake smoke material");
        }
        return material;
    }

    bool run_smoke(const std::filesystem::path& root) {
        auto material = make_material();
        termin::SurfaceBakePass baker;
        baker.configure_shader_artifacts(root.string(), "", TERMIN_SURFACE_BAKE_SMOKE_SHADERC, true);
        // More than one row at R=32. Negative X reverses the world winding.
        constexpr size_t count = 65;
        std::vector<float> vertices(count * 3 * 12);
        for (size_t t = 0; t < count; ++t) {
            for (size_t corner = 0; corner < 3; ++corner) {
                float* v = vertices.data() + (t * 3 + corner) * 12;
                v[0] = corner == 1 ? (t % 2 ? -2.f : 2.f) : 0.f;
                v[1] = corner == 2 ? 3.f : 0.f;
                v[5] = 1.f;
                v[6] = corner == 1 ? 1.f : 0.f;
                v[7] = corner == 2 ? 1.f : 0.f;
                v[8] = 1.f;
                v[11] = float(t % 3) - 1.f;
            }
        }
        for (const uint32_t r : {1u, 3u, 4u, 32u}) {
            std::vector<float> output(count * r * r * 12);
            baker.bake(material, vertices, r, output);
            for (size_t t = 0; t < count; ++t) {
                const float sign = float(t % 3) - 1.f;
                for (uint32_t y = 0; y < r; ++y) {
                    for (uint32_t x = 0; x < r; ++x) {
                        const bool mirror = x + y >= r;
                        const float u = (float(mirror ? r - 1 - y : x) + .5f) / r;
                        const float v = (float(mirror ? r - 1 - x : y) + .5f) / r;
                        const std::array<float, 12> expected = {u,
                                                                v,
                                                                std::abs(sign),
                                                                .75f,
                                                                0.f,
                                                                0.f,
                                                                1.f,
                                                                .35f,
                                                                .25f,
                                                                (t % 2 ? -2.f : 2.f) * u,
                                                                3.f * v,
                                                                sign};
                        const float* p = output.data() + ((t * r + y) * r + x) * 12;
                        for (size_t i = 0; i < expected.size(); ++i) {
                            if (std::abs(p[i] - expected[i]) > 1e-4f) {
                                std::fprintf(stderr,
                                             "R=%u triangle=%zu x=%u y=%u channel=%zu got %g expected %g\n",
                                             r,
                                             t,
                                             x,
                                             y,
                                             i,
                                             p[i],
                                             expected[i]);
                                return false;
                            }
                        }
                    }
                }
            }
        }
        return true;
    }

} // namespace

int main() {
    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::puts("Vulkan backend not compiled");
        return 0;
    }
    tc_shader_init();
    tc_material_init();
    if (!tc_surface_contract_registry_register_builtins()) {
        std::fprintf(stderr, "Cannot register builtin surface contracts\n");
        return 1;
    }
    const auto root =
        std::filesystem::temp_directory_path() /
        ("termin-surface-bake-smoke-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    bool ok = false;
    try {
        ok = run_smoke(root);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "SurfaceBakePass Vulkan smoke failed: %s\n", e.what());
    }
    std::filesystem::remove_all(root);
    tc_surface_contract_registry_clear();
    tc_material_shutdown();
    tc_shader_shutdown();
    return ok ? 0 : 1;
}
