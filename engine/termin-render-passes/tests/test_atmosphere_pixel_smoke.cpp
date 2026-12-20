#include <termin/camera/screen_ray.hpp>
#include <termin/render/builtin_passes.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/homogeneous_fog_pass.hpp>
#include <termin/render/render_camera.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace {
    using namespace termin;

    constexpr char PROBE[] = R"slang(
import termin_prelude;
import termin_view_ray;

struct Params {
    column_major float4x4 inverse_projection;
    column_major float4x4 inverse_view;
    float2 near_far;
    float max_distance;
    float use_clip;
};
[[TerminScope("pass")]] ConstantBuffer<Params> params;
[[TerminScope("transient")]] Sampler2D scene_depth;

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0, float4 pixel : SV_Position) : SV_Target0 {
    float d = scene_depth.Load(int3(int2(pixel.xy), 0)).r;
    TerminViewRay ray = make_termin_view_ray(uv, params.inverse_projection, params.inverse_view);
    float t = params.use_clip > 0.5
        ? termin_ray_distance_clip(ray, uv, d, params.inverse_projection, params.max_distance)
        : termin_ray_distance_linear_inverse(ray, d, params.near_far, params.max_distance);
    return float4(ray.origin + ray.direction * t, t);
}
)slang";

    void require(bool ok, const char* message) {
        if (!ok)
            throw std::runtime_error(message);
    }

    struct Scene {
        RenderCamera camera;
        int width, height;
        Mat44 inverse_view, inverse_projection;

        Scene(bool orthographic, int w, int h, double near_clip, double far_clip)
            : width(w),
              height(h) {
            camera.position = orthographic ? Vec3{-12, 4, 17} : Vec3{13, -9, 6};
            camera.view = Mat44::look_at(camera.position, {2, 1, -3});
            camera.near_clip = near_clip;
            camera.far_clip = far_clip;
            camera.projection = orthographic ? Mat44::orthographic(-7, 5, -3, 5, near_clip, far_clip)
                                             : Mat44::perspective(1.0, double(w) / h, near_clip, far_clip);
            require(camera.view.try_inverse(inverse_view) && camera.projection.try_inverse(inverse_projection),
                    "Invalid camera matrices");
        }

        tgfx::TextureHandle
        texture(tgfx::IRenderDevice& device, tgfx::PixelFormat format, tgfx::TextureUsage usage) const {
            tgfx::TextureDesc desc;
            desc.width = width;
            desc.height = height;
            desc.format = format;
            desc.usage = usage;
            auto result = device.create_texture(desc);
            require(bool(result), "Failed to create a test texture");
            return result;
        }

        // Two pieces of opaque geometry and an uncovered vertical strip. Use
        // the production depth shader to write R32F and D32F in the same draw.
        void draw_depth(tgfx::RenderContext2& render, tgfx::TextureHandle linear, tgfx::TextureHandle clip) const {
            const char* uuid = "termin-engine-depth";
            auto handle = tgfx::register_builtin_shader_from_catalog(uuid);
            Tgfx2ShaderView shader;
            require(builtin_shader_resolve_tgfx2(uuid, &handle, &render.device(), &shader), "Depth shader unavailable");
            const LinearColor clear{0, 0, 0, 1};
            render.begin_pass(linear, clip, &clear);
            render.set_viewport(0, 0, width, height);
            render.set_depth_test(true);
            render.set_depth_write(true);
            render.set_depth_func(tgfx::CompareOp::Less);
            render.set_blend(false);
            render.set_cull(tgfx::CullMode::None);
            render.bind_shader(shader.vertex_shader, shader.fragment_shader);
            render.use_shader_resource_layout(shader.resolved_shader);
            const struct {
                Mat44f view, projection;
                float near_clip, far_clip, encoding, pad;
            } frame{camera.view.to_float(),
                    camera.projection.to_float(),
                    float(camera.near_clip),
                    float(camera.far_clip),
                    1.0f,
                    0.0f};
            const auto model = inverse_view.to_float();
            render.bind_uniform_data("per_frame", &frame, sizeof(frame));
            render.bind_uniform_data("depth_draw", &model, sizeof(model));
            tgfx::VertexLayoutDesc layout;
            layout.stride = 3 * sizeof(float);
            layout.attribute_count = 1;
            layout.attributes[0] = {0, tgfx::VertexFormat::Float3, 0, tgfx::intern_vertex_semantic("position")};
            const auto plane = [&](int x, int w, float y, float dx, float dz) {
                const auto vertex = [&](float u, float v) {
                    return std::array{u, y + dx * u + dz * v, v};
                };
                const std::array vertices{vertex(-16, -16),
                                          vertex(16, -16),
                                          vertex(16, 16),
                                          vertex(-16, -16),
                                          vertex(16, 16),
                                          vertex(-16, 16)};
                render.set_scissor(x, 0, w, height);
                render.draw_transient_arrays(
                    vertices.data(), sizeof(vertices), 6, layout, tgfx::PrimitiveTopology::TriangleList);
            };
            plane(0, width / 4, 12, 0, 0);
            plane(width / 3, width - width / 3, 8, 0.125f, 0.1875f);
            render.end_pass();
        }

        // The CPU screen ray starts at the near plane. Intersect the line
        // with the camera plane and the actual world plane in double precision.
        std::array<double, 4> expected(int x, int y, double limit) const {
            Ray3 ray;
            const Rect2 viewport{0, 0, double(width), double(height)};
            require(try_unproject_screen_ray(camera.projection, camera.view, {x + 0.5, y + 0.5}, viewport, ray),
                    "Cannot unproject pixel");
            Vec3 origin;
            const Vec3 forward = inverse_view.transform_direction({0, 1, 0});
            require(try_intersect_ray_plane(ray, camera.position, forward, origin, false), "Missing camera plane");
            if (x < width / 4 || x >= width / 3) {
                const bool flat = x < width / 4;
                const auto point = inverse_view.transform_point({0, flat ? 12.0 : 8.0, 0});
                const auto normal = flat ? forward : inverse_view.transform_direction({-0.125, 1, -0.1875});
                Vec3 hit;
                require(try_intersect_ray_plane(ray, point, normal, hit, true), "Missing reference surface");
                limit = std::min(limit, (hit - origin).dot(ray.direction));
            }
            const auto end = origin + ray.direction * limit;
            return {end.x, end.y, end.z, limit};
        }
    };

    Tgfx2ShaderView make_probe(tgfx::IRenderDevice& device) {
        TcShaderCreateInfo info{};
        info.sources.fragment = PROBE;
        info.sources.name = "AtmosphereRayProbe";
        info.sources.fragment_entry = "fs_main";
        info.uuid = "termin-test-atmosphere-ray-probe";
        info.language = TC_SHADER_LANGUAGE_SLANG;
        info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        auto source = TcShader::from_sources(info);
        const auto read = source.read();
        Tgfx2ShaderView probe;
        require(read && tc_shader_resolve_tgfx2(read.get(), &device, &probe), "Ray probe unavailable");
        return probe;
    }

    void check_rays(tgfx::RenderContext2& render, const Tgfx2ShaderView& probe, const Scene& scene) {
        auto& device = render.device();
        using enum tgfx::TextureUsage;
        auto linear = scene.texture(device, tgfx::PixelFormat::R32F, ColorAttachment | Sampled);
        auto clip = scene.texture(device, tgfx::PixelFormat::D32F, DepthStencilAttachment | Sampled);
        auto output = scene.texture(device, tgfx::PixelFormat::RGBA32F, ColorAttachment | CopySrc);
        render.begin_frame();
        scene.draw_depth(render, linear, clip);
        render.end_frame();
        std::vector<float> pixels(scene.width * scene.height * 4);
        for (bool use_clip : {false, true}) {
            double worst = 0;
            for (float limit : {5.0f, 2048.0f}) {
                const struct {
                    Mat44f inverse_projection, inverse_view;
                    float near_clip, far_clip, max_distance, use_clip;
                } params{scene.inverse_projection.to_float(),
                         scene.inverse_view.to_float(),
                         float(scene.camera.near_clip),
                         float(scene.camera.far_clip),
                         limit,
                         float(use_clip)};
                render.begin_frame();
                render.begin_pass(output);
                render.set_viewport(0, 0, scene.width, scene.height);
                render.set_depth_test(false);
                render.set_depth_write(false);
                render.set_blend(false);
                render.set_cull(tgfx::CullMode::None);
                render.bind_shader(render.fsq_vertex_shader(), probe.fragment_shader);
                render.use_shader_resource_layout(probe.resolved_shader);
                render.bind_uniform_data("params", &params, sizeof(params));
                render.bind_texture("scene_depth", use_clip ? clip : linear);
                render.draw_fullscreen_quad();
                render.end_pass();
                render.end_frame();
                device.wait_idle();
                require(device.read_texture_rgba_float(output, pixels.data()), "Cannot read ray endpoints");
                for (int y = 0; y < scene.height; ++y) {
                    for (int x = 0; x < scene.width; ++x) {
                        const auto expected = scene.expected(x, y, limit);
                        for (int i = 0; i < 4; ++i) {
                            const float actual = pixels[(y * scene.width + x) * 4 + i];
                            const double error = std::abs(actual - expected[i]);
                            worst = std::max(worst, error);
                            if (!std::isfinite(actual) || error > 0.0005 + 0.000001 * expected[3]) {
                                std::fprintf(stderr,
                                             "clip=%d limit=%g pixel (%d,%d) channel %d: %g expected %.9g\n",
                                             use_clip,
                                             limit,
                                             x,
                                             y,
                                             i,
                                             actual,
                                             expected[i]);
                                throw std::runtime_error("Incorrect reconstructed world endpoint or ray length");
                            }
                        }
                    }
                }
            }
            std::printf("%dx%d near=%g far=%g %s: maximum error %.8g m\n",
                        scene.width,
                        scene.height,
                        scene.camera.near_clip,
                        scene.camera.far_clip,
                        use_clip ? "clip" : "linear_inverse",
                        worst);
        }
        device.destroy(output);
        device.destroy(clip);
        device.destroy(linear);
    }

    struct FogView {
        Scene scene;
        ExecuteContext context;
        tgfx::TextureHandle clip, depth, color, result;
        LinearColor background;

        FogView(tgfx::RenderContext2& render,
                const HomogeneousFogPass& pass,
                Scene view,
                tgfx::PixelFormat format,
                LinearColor input)
            : scene(view),
              background(input) {
            using enum tgfx::TextureUsage;
            auto& device = render.device();
            color = scene.texture(device, format, ColorAttachment | Sampled);
            result = scene.texture(device, format, ColorAttachment | CopySrc);
            depth = scene.texture(device, tgfx::PixelFormat::R32F, ColorAttachment | Sampled);
            clip = scene.texture(device, tgfx::PixelFormat::D32F, DepthStencilAttachment);
            context.ctx2 = &render;
            context.view.primary = scene.camera;
            context.render_rect = {0, 0, scene.width, scene.height};
            context.tex2_reads.emplace(pass.input_res, color);
            context.tex2_reads.emplace(pass.linear_depth_res, depth);
            context.tex2_writes.emplace(pass.output_res, result);
            render.begin_frame();
            scene.draw_depth(render, depth, clip);
            render.begin_pass(color, {}, &background);
            render.end_pass();
            render.end_frame();
        }

        ~FogView() {
            auto& device = context.ctx2->device();
            device.destroy(clip);
            device.destroy(depth);
            device.destroy(color);
            device.destroy(result);
        }

        void verify(const HomogeneousFogPass& pass) const {
            auto& device = context.ctx2->device();
            std::vector<float> pixels(scene.width * scene.height * 4);
            require(device.read_texture_rgba_float(result, pixels.data()), "Cannot read fog output");
            const bool half = device.texture_desc(result).format == tgfx::PixelFormat::RGBA16F;
            const bool bypass = !pass.fog_enabled || pass.extinction == 0 || pass.max_distance == 0;
            const std::array input{background.r, background.g, background.b, background.a};
            double worst = 0;
            for (int y = 0; y < scene.height; ++y) {
                for (int x = 0; x < scene.width; ++x) {
                    const double path = scene.expected(x, y, pass.max_distance)[3];
                    const double transmission = bypass ? 1.0 : std::exp(-pass.extinction * path);
                    for (int c = 0; c < 4; ++c) {
                        const double expected =
                            c == 3 ? input[3]
                                   : input[c] * transmission + pass.scattering_color[c] * (1.0 - transmission);
                        const double actual = pixels[(y * scene.width + x) * 4 + c];
                        // Bypass and alpha are exact. Otherwise allow one half-float
                        // rounding step and the depth reconstruction error.
                        const double tolerance = bypass || c == 3 ? 0.0 : 0.00006 + (half ? 0.001 * expected : 0);
                        const double error = std::abs(actual - expected);
                        worst = std::max(worst, error);
                        if (!std::isfinite(actual) || error > tolerance) {
                            std::fprintf(stderr,
                                         "Fog %dx%d pixel (%d,%d) channel %d at %.6g m: %.9g expected %.9g\n",
                                         scene.width,
                                         scene.height,
                                         x,
                                         y,
                                         c,
                                         path,
                                         actual,
                                         expected);
                            throw std::runtime_error("Incorrect fog composition");
                        }
                    }
                }
            }
            std::printf(
                "Fog %dx%d %s: maximum error %.8g\n", scene.width, scene.height, bypass ? "bypass" : "active", worst);
        }
    };

    void check_fog(tgfx::RenderContext2& render) {
        HomogeneousFogPass pass;
        pass.linear_depth_res = "linear_depth";
        FogView wide(
            render, pass, Scene(false, 63, 35, 0.1, 80), tgfx::PixelFormat::RGBA32F, {4.0f, 0.25f, 0.125f, 0.375f});
        FogView ortho(
            render, pass, Scene(true, 41, 27, 1.25, 1000), tgfx::PixelFormat::RGBA16F, {0.0625f, 0.5f, 2.0f, 0.625f});
        for (int step = 0; step < 5; ++step) {
            pass.fog_enabled = step != 1;
            pass.extinction = step == 2 ? 0.0f : 0.0375f;
            pass.max_distance = step == 3 ? 5.0f : 150.0f;
            pass.scattering_color = step == 4 ? Vec3{1.25, 0.25, 0.125} : Vec3{0.25, 0.375, 1.5};
            // Same pass instance, two cameras and extents in one command
            // buffer. A mutable shared UBO would overwrite the first view.
            render.begin_frame();
            pass.execute(wide.context);
            pass.execute(ortho.context);
            render.end_frame();
            render.device().wait_idle();
            wide.verify(pass);
            ortho.verify(pass);
        }
    }

    void run() {
        auto device = tgfx::create_device(tgfx::BackendType::Vulkan);
        tgfx::PipelineCache cache(*device);
        tgfx::RenderContext2 render(*device, cache);
        const auto probe = make_probe(*device);
        for (bool ortho : {false, true}) {
            check_rays(render, probe, Scene(ortho, 41, 27, 0.1, 80));
            check_rays(render, probe, Scene(ortho, 63, 35, 1.25, 1000));
        }
        check_fog(render);
    }
} // namespace

int main() {
    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::puts("Vulkan backend not compiled");
        return 0;
    }
    tc_shader_init();
    termin::register_builtin_render_pass_types();
    termin::HomogeneousFogPass::register_type();
    const auto cache =
        std::filesystem::temp_directory_path() /
        ("termin-atmosphere-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    termin::tgfx2_set_shader_compiler_path(TERMIN_ATMOSPHERE_SHADERC);
    termin::tgfx2_set_shader_cache_root(cache.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(true);
    int status = 0;
    try {
        run();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Atmosphere pixel smoke failed: %s\n", e.what());
        status = 1;
    }
    tc_shader_shutdown();
    std::filesystem::remove_all(cache);
    return status;
}
