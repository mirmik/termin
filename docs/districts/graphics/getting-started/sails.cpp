#include "harbor.hpp"

#include <tgfx2/canvas2d_renderer.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <termin/image/image_decode.hpp>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

using namespace port;

struct NoFonts : tgfx::DrawResourceResolver2D {
    tgfx::FontAtlas* resolve_font(tgfx::FontHandle) override { return nullptr; }
};

void render(tgfx::GraphicsHost& host, tgfx::Canvas2DRenderer& canvas,
            tgfx::TextureHandle target, Builder& drawing) {
    auto list = drawing.freeze();
    check(list.has_value(), "Unbalanced drawing");
    tgfx::RenderPassDesc pass;
    auto& surface = pass.colors.emplace_back();
    surface.texture = target;
    surface.load = tgfx::LoadOp::Clear;
    surface.clear_color = {0, 0, 0, 1};
    NoFonts resources;
    auto& ctx = host.context();
    ctx.begin_frame();
    const bool opened = ctx.begin_pass(pass);
    bool drawn = false;
    if (opened) {
        canvas.begin(ctx, width, height);
        drawn = canvas.execute(*list, resources);
        canvas.end();
        ctx.end_pass();
    }
    ctx.end_frame();
    host.device().wait_idle();
    check(opened && drawn, "Drawing failed");
}

struct Sheet {
    std::vector<std::uint8_t> rgba;
    Sheet() : rgba(width * height * 4 * 9) {}

    void add(const std::vector<float>& pixels, int step) {
        for (int y = 0; y != height; ++y) {
            for (int x = 0; x != width; ++x) {
                const float* p = pixels.data() + 4 * (y * width + x);
                check(p[3] == 1.0f, "Source over an opaque harbor must stay opaque");
                const auto c = termin::linear_to_srgb({p[0], p[1], p[2], p[3]});
                const int to = ((step / 3 * height + y) * 3 * width + step % 3 * width + x) * 4;
                rgba[to] = std::lround(255 * c.r);
                rgba[to + 1] = std::lround(255 * c.g);
                rgba[to + 2] = std::lround(255 * c.b);
                rgba[to + 3] = std::lround(255 * c.a);
            }
        }
    }

    void save(const std::string& path) const {
        auto png = termin::image::encode_png_rgba8(rgba, width * 3, height * 3);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(png.data()), png.size());
        out.close();
        check(bool(out) && !png.empty(), "Saving image");
    }
};

int main(int argc, char** argv) try {
    check(argc == 2, "Usage: sails <sdk>/share/termin");
    auto host = tgfx::GraphicsHost::create_isolated(tgfx::BackendType::Vulkan);
    host->configure_shader_artifacts(termin::ShaderArtifactResolver(argv[1], "", "", false));
    auto& device = host->device();
    tgfx::Canvas2DRenderer canvas;
    tgfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = tgfx::PixelFormat::RGBA32F;
    desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::Sampled
               | tgfx::TextureUsage::CopySrc;
    const auto layer = device.create_texture(desc);
    const auto target = device.create_texture(desc);
    check(layer && target, "Creating textures");

    std::vector<float> pixels(width * height * 4);
    std::ofstream out("sails.csv");
    out << "front,combined,opacity,r,g,b,a\n" << std::setprecision(10);
    for (bool red_first : {true, false}) {
        Builder whole;
        harbor(whole);
        sails(whole, red_first);
        render(*host, canvas, layer, whole);

        const std::string front = red_first ? "blue" : "red";
        for (bool combined : {false, true}) {
            Sheet sheet;
            for (int step = 0; step <= 8; ++step) {
                const float opacity = step / 8.0f;
                Builder drawing;
                harbor(drawing);
                check(drawing.push_opacity(opacity), "Opening opacity");
                if (combined)
                    check(drawing.image(layer, {0, 0, width, height}, {0, 0, 1, 1},
                                        {1, 1, 1, 1}, tgfx::DrawTextureSampling2D::Nearest),
                          "Sampling layer");
                else
                    sails(drawing, red_first);
                check(drawing.pop_opacity(), "Closing opacity");
                render(*host, canvas, target, drawing);

                check(device.read_texture_rgba_float(target, pixels.data()), "Readback");
                const float* p = pixels.data() + (212 * width + 420) * 4;
                out << front << ',' << combined << ',' << opacity << ','
                    << p[0] << ',' << p[1] << ',' << p[2] << ',' << p[3] << '\n';
                sheet.add(pixels, step);
            }
            sheet.save(front + (combined ? "-layer.png" : "-paths.png"));
        }
    }
    device.destroy(target);
    device.destroy(layer);
    out.close();
    check(bool(out), "Saving table");
} catch (const std::exception& e) {
    std::cerr << "Sails: " << e.what() << '\n';
    return 1;
}
