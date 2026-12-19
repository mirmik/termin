#include <termin/render/builtin_passes.hpp>
#include <termin/render/color_grading_pass.hpp>
#include <termin/render/execute_context.hpp>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
    // The first sample has an HDR highlight. The second lies strictly inside
    // the LUT cube, with all coordinates distinct. Alpha is never graded.
    constexpr std::array<float, 8> source{0.125f, 0.5f, 4.f, 0.625f, 0.25f, 0.625f, 0.375f, 0.25f};
    using RGBPair = std::array<double, 6>;
    constexpr RGBPair neutral{0.125, 0.5, 4, 0.25, 0.625, 0.375};

    tgfx::TextureHandle texture(tgfx::IRenderDevice& device, tgfx::TextureUsage usage) {
        tgfx::TextureDesc desc;
        desc.width = 2;
        desc.height = 1;
        desc.format = tgfx::PixelFormat::RGBA32F;
        desc.usage = usage;
        auto result = device.create_texture(desc);
        if (!result)
            throw std::runtime_error("Cannot allocate color grading texture");
        return result;
    }

    void verify(tgfx::IRenderDevice& device, tgfx::TextureHandle output, const char* label, const RGBPair& expected) {
        std::array<float, 8> pixels{};
        if (!device.read_texture_rgba_float(output, pixels.data()))
            throw std::runtime_error("Cannot read color grading output");
        for (int p = 0; p < 2; ++p) {
            for (int c = 0; c < 4; ++c) {
                const double actual = pixels[p * 4 + c];
                const double reference = c == 3 ? source[p * 4 + c] : expected[p * 3 + c];
                const double tolerance = c == 3 ? 0.0 : 0.00005 * (1.0 + std::abs(reference));
                if (!std::isfinite(actual) || std::abs(actual - reference) > tolerance) {
                    std::fprintf(
                        stderr, "%s pixel %d channel %d: %.9g expected %.9g\n", label, p, c, actual, reference);
                    throw std::runtime_error("Incorrect color grading result");
                }
            }
        }
    }

    void run() {
        auto device = tgfx::create_device(tgfx::BackendType::Vulkan);
        tgfx::PipelineCache cache(*device);
        tgfx::RenderContext2 render(*device, cache);
        using enum tgfx::TextureUsage;
        const auto input = texture(*device, Sampled | CopyDst);
        const auto output = texture(*device, ColorAttachment | CopySrc);
        const auto next = texture(*device, ColorAttachment | CopySrc);
        device->upload_texture(input, {reinterpret_cast<const uint8_t*>(source.data()), sizeof(source)});

        termin::ColorGradingPass pass;
        termin::ExecuteContext context;
        context.ctx2 = &render;
        context.render_rect = {0, 0, 2, 1};
        context.tex2_reads.emplace(pass.input_res, input);
        const auto draw = [&](tgfx::TextureHandle target) {
            context.tex2_writes[pass.output_res] = target;
            pass.execute(context);
        };
        const auto check = [&](const char* label, const RGBPair& expected) {
            render.begin_frame();
            draw(output);
            render.end_frame();
            device->wait_idle();
            verify(*device, output, label, expected);
        };

        // Record two draws in one command buffer. The second parameter update
        // must not change the first view's exposure. Both results stay linear.
        pass.method = 2;
        render.begin_frame();
        draw(output);
        pass.exposure_ev = 1.f;
        draw(next);
        render.end_frame();
        device->wait_idle();
        verify(*device, output, "neutral HDR", neutral);
        verify(*device, next, "+1 EV", {0.25, 1, 8, 0.5, 1.25, 0.75});

        pass.exposure_ev = 0.f;
        pass.method = 0;
        check("ACES", {0.1707014, 0.6163070, 0.9734171, 0.3741110, 0.6853499, 0.5181151});
        pass.method = 1;
        check("Reinhard", {1. / 9, 1. / 3, 0.8, 0.2, 5. / 13, 3. / 11});
        pass.method = 2;
        pass.saturation = 0.f;
        check("Rec.709 luminance", {0.672975, 0.672975, 0.672975, 0.527225, 0.527225, 0.527225});
        pass.saturation = 1.f;
        pass.contrast = 0.5f;
        check("contrast around 18% grey", {0.1525, 0.34, 2.09, 0.215, 0.4025, 0.2775});
        pass.contrast = 1.f;
        pass.temperature = 1.f;
        check("temperature", {0.25, 0.5, 2, 0.5, 0.625, 0.1875});
        pass.tint = 1.f;
        check("temperature and tint", {0.3535534, 0.3535534, 2.8284271, 0.7071068, 0.4419417, 0.265165});
        pass.temperature = pass.tint = 0.f;
        pass.lift = {0.125, 0, -0.5};
        check("lift", {0.25, 0.5, 3.5, 0.375, 0.625, -0.125});
        pass.lift = {0, 0, 0};
        pass.gamma = {2, 1, 0.5};
        check("gamma", {0.3535534, 0.5, 16, 0.5, 0.625, 0.140625});
        pass.gamma = {1, 1, 1};
        pass.gain = {3, 1, 0.125};
        check("gain", {0.375, 0.5, 0.5, 0.75, 0.625, 0.046875});
        pass.gain = {1, 1, 1};

        pass.lut_weight = 1.f;
        pass.set_lut("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
        check("identity LUT, including HDR", neutral);
        // Red varies fastest. Map RGB to BRG to exercise all three axes and
        // a replacement of the LUT with another of exactly the same size.
        pass.set_lut("LUT_3D_SIZE 2\n0 0 0\n0 1 0\n0 0 1\n0 1 1\n1 0 0\n1 1 0\n1 0 1\n1 1 1\n");
        pass.lut_weight = 0.25f;
        check("quarter-strength BRG LUT", {0.34375, 0.40625, 3.875, 0.28125, 0.53125, 0.4375});
        pass.lut_weight = 1.f;
        pass.method = 1;
        check("LUT after Reinhard", {0.8, 1. / 9, 1. / 3, 3. / 11, 0.2, 5. / 13});
        pass.method = 2;
        pass.lut_weight = 0.f;
        check("zero LUT weight", neutral);
        pass.set_lut("");
        pass.lut_weight = 1.f;
        check("removed LUT", neutral);

        pass.destroy();
        device->destroy(next);
        device->destroy(output);
        device->destroy(input);
    }
} // namespace

int main() {
    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::puts("Vulkan backend not compiled");
        return 0;
    }
    tc_shader_init();
    termin::register_builtin_render_pass_types();
    termin::ColorGradingPass::register_type();
    const auto cache =
        std::filesystem::temp_directory_path() /
        ("termin-grading-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    termin::tgfx2_set_shader_compiler_path(TERMIN_COLOR_GRADING_SHADERC);
    termin::tgfx2_set_shader_cache_root(cache.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(true);
    int status = 0;
    try {
        run();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Color grading pixel smoke failed: %s\n", e.what());
        status = 1;
    }
    tc_shader_shutdown();
    std::filesystem::remove_all(cache);
    return status;
}
