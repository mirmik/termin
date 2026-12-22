#include "tcplot/gpu_host.hpp"
#include "tcplot/plot_segments2d.hpp"
#include "tcplot/plot_series_item2d.hpp"
#include "tcplot/retained_scene_renderer2d.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <variant>
#include <vector>

#include <termin_visual_scene/scene_render2d.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

namespace {

    void require(bool ok, const char* message) {
        if (!ok)
            throw std::runtime_error(message);
    }

    tcplot::PlotFrame2D frame(double span = 96, float dpi = 1, float size = 96) {
        return {{0, 0, 128, 128}, {16, 16, size, size}, {0, span, 0, span}, {0, 0, 128, 128}, dpi};
    }

    struct Scene {
        tc_visual_scene_handle handle = tc_visual_scene_create();
        termin::visual::TcVisualScene scene{handle};
        tcplot::PlotProjection2D projection = tcplot::create_plot_projection2d(scene, frame()).value();
        ~Scene() {
            tcplot::destroy_plot_projection2d(projection);
            tc_visual_scene_destroy(handle);
        }
    };

    class SegmentsItem final : public termin::visual::NativeGraphicItem2D {
    public:
        explicit SegmentsItem(tcplot::PlotProjection2D projection)
            : NativeGraphicItem2D("tcplot.SegmentsTestItem"),
              segments(projection) {}

        std::optional<termin::Bounds2f> local_bounds() const override {
            return termin::Bounds2f{0, 0, 128, 128};
        }
        bool paint(termin::visual::GraphicItemPaintContext2D& context) const override {
            return segments.paint(context);
        }
        bool hit_test(termin::Vec2f, float) const override {
            return false;
        }
        tcplot::PlotSegments2D segments;
    };

    class Resolver final : public termin::visual::SceneRenderResourceResolver2D {
        std::optional<tgfx::FontHandle> resolve_font(std::string_view) override {
            return std::nullopt;
        }
        std::optional<tgfx::TextureHandle> resolve_image(std::string_view) override {
            return std::nullopt;
        }
        std::optional<termin::visual::ResolvedCustomBatch2D> resolve_custom_batch(std::string_view,
                                                                                  termin::Bounds2f) override {
            return std::nullopt;
        }
    };

    void command_test() {
        Scene fixture, other;
        auto item = std::make_unique<SegmentsItem>(fixture.projection);
        auto& segments = item->segments;
        require(fixture.scene.adopt(std::move(item)).has_value(), "cannot adopt segment item");
        auto commands = [&](int expected_batches) {
            Resolver resolver;
            tgfx::DrawList2DBuilder builder;
            require(fixture.scene.paint(builder, resolver), "cannot paint segments");
            auto list = builder.freeze();
            require(list.has_value(), "cannot freeze segments");
            const auto batches = std::count_if(list->commands().begin(), list->commands().end(), [](const auto& c) {
                return std::holds_alternative<tgfx::DrawRetainedBatch2D>(c);
            });
            require(batches == expected_batches, "incorrect number of retained batches");
            require(tc_visual_scene_item_count(fixture.handle) == 1, "segments created extra items");
            return list->size();
        };
        const tcplot::PlotSegment2D point[]{{1, 1, 1, 1}};
        require(segments.set_data(point), "degenerate data rejected");
        commands(0);
        std::vector<tcplot::PlotSegment2D> data(10, {1, 2, 1, 5});
        require(segments.set_data(data), "10 segments failed");
        const auto count = commands(1);
        data.resize(10000, {2, 4, 2, 4, -6, 0, 6, 0});
        require(segments.set_data(data), "10000 segments failed");
        require(commands(1) == count, "command count grew with segment count");
        std::printf("10 and 10000 segments each use 1 scene item, 1 retained batch, %zu commands\n", count);
        data.back().dx1_px = std::numeric_limits<float>::quiet_NaN();
        require(!segments.set_data(data), "non-finite cap accepted");
        data.back() = {0, 0, std::numeric_limits<double>::max(), 1};
        require(!segments.set_data(data), "out-of-range position accepted");
        require(!segments.set_style({1, 0, 0, 1}, -1), "negative width accepted");
        require(!segments.set_projection(other.projection), "cross-scene projection accepted");
        require(commands(1) == count, "rejected update discarded existing data");
        require(segments.set_data({}), "cannot clear segments");
        commands(0);

        tcplot::PlotLineSeriesItem2D line(fixture.projection, {1, 2}, {3, 4}, {5, 6}, {});
        require(line.append(line.y(), line.x(), line.scalar()), "self-append");
        require(line.x()[3] == 4 && line.y()[3] == 2 && line.scalar()[3] == 6, "append clobbered borrowed data");
        require(!line.append(line.x(), line.y()) && line.x().size() == 4, "inconsistent scalar append committed");
    }

    struct Render {
        tcplot::GpuHost& host;
        std::unique_ptr<tc_retained_scene_renderer2d, decltype(&tc_retained_scene_renderer2d_destroy)> renderer;
        std::vector<float> pixels;

        Render(tcplot::GpuHost& host, const Scene& scene)
            : host(host),
              renderer(tc_retained_scene_renderer2d_create(&host, scene.handle), tc_retained_scene_renderer2d_destroy),
              pixels(128 * 128 * 4) {
            require(renderer && tc_retained_scene_renderer2d_set_msaa_samples(renderer.get(), 1), "renderer setup");
            tc_retained_scene_renderer2d_set_clear_srgb_color(renderer.get(), {0, 0, 0, 1});
        }
        void draw() {
            const auto id = tc_retained_scene_renderer2d_render(renderer.get(), 128, 128);
            require(id != 0, "renderer failed");
            host.device().wait_idle();
            require(host.device().read_texture_rgba_float(tgfx::TextureHandle{id}, pixels.data()), "readback failed");
        }
        float at(int x, int y, int channel = 0) const {
            return pixels[(128 * y + x) * 4 + channel];
        }
        int rows(int x, int start, int end) const {
            int count = 0;
            for (int y = start; y < end; ++y)
                count += at(x, y) > 0.1f;
            return count;
        }
        int columns(int y, int start, int end) const {
            int count = 0;
            for (int x = start; x < end; ++x)
                count += at(x, y) > 0.1f;
            return count;
        }
    };

    constexpr tcplot::SrgbColor red{1, 0, 0, 1};

    void segment_pixels(tcplot::GpuHost& host) {
        Scene fixture;
        auto item = std::make_unique<SegmentsItem>(fixture.projection);
        auto& owner = *item;
        auto& segments = item->segments;
        require(fixture.scene.adopt(std::move(item)).has_value(), "cannot adopt segment item");
        Render r(host, fixture);
        const tcplot::PlotSegment2D data[]{
            {-20, 76.75, 26, 76.75},
            {65, 76.75, 110, 76.75},
            {82.25, -20, 82.25, 110},
            {30, 32, 30, 32, -6, 0, 6, 0},
            {16, 50, 16, 50, 0, -5, 0, 5},
            {32, 32, 32, 32},
        };
        require(segments.set_data(data) && segments.set_style(red, 1), "initial segments");
        r.draw();
        require(r.rows(24, 20, 48) == 1 && r.rows(88, 20, 48) == 1, "1 px segments");
        require(r.columns(35, 42, 81) == 0, "spurious line between independent segments");
        require(r.at(24, 35) > 0.98f && r.at(24, 35, 1) < 0.02f && r.at(24, 35, 2) < 0.02f, "segment color");
        const auto bytes = segments.uploaded_bytes();
        require(bytes > 0, "no initial GPU upload");
        require(segments.set_style(red, 4), "4 px style");
        r.draw();
        require(r.rows(24, 20, 48) == 4 && r.rows(88, 20, 48) == 4, "4 px segments");
        require(r.at(15, 35) < 0.02f && r.at(16, 35) > 0.98f && r.at(111, 35) > 0.98f && r.at(112, 35) < 0.02f,
                "segments escape horizontal plot clip");
        require(r.at(98, 15) < 0.02f && r.at(98, 16) > 0.98f && r.at(98, 111) > 0.98f && r.at(98, 112) < 0.02f,
                "segments escape vertical plot clip");
        require(r.columns(80, 20, 80) == 12 && r.rows(32, 45, 80) == 10, "cap size before zoom");
        require(fixture.projection.update(frame(64)), "zoom failed");
        r.draw();
        require(r.columns(64, 45, 80) == 12 && r.rows(40, 20, 55) == 10 && r.at(46, 80) < 0.02f,
                "zoom must move caps without scaling them");
        const auto hidpi = tcplot::create_plot_projection2d(fixture.scene, frame(64, 2));
        require(hidpi && segments.set_projection(*hidpi), "switch to high-DPI projection");
        r.draw();
        require(r.columns(64, 40, 90) == 24 && r.rows(61, 50, 80) == 8, "cap length or width ignored DPI");
        require(segments.set_projection(fixture.projection) && tcplot::destroy_plot_projection2d(*hidpi),
                "restore original projection");
        require(!segments.set_projection(*hidpi), "stale projection accepted");
        require(fixture.projection.update(frame(64, 1, 64)), "resize");
        r.draw();
        require(r.columns(48, 36, 76) == 12, "cap length changed with plot size");
        require(segments.set_data(data), "same geometry");
        require(segments.set_style({1, 0.5f, 0, 0.5f}, 4), "translucent style");
        owner.set_opacity(0.5f);
        auto translated = owner.local_transform();
        translated.tx = 5;
        translated.ty = 8;
        owner.set_local_transform(translated);
        r.draw();
        require(std::abs(r.at(51, 56) - 0.25f) < 0.01f && std::abs(r.at(51, 56, 1) - 0.0535f) < 0.01f,
                "retained transform, opacity, or sRGB decoding");
        require(segments.uploaded_bytes() == bytes, "style, projection, or transform reuploaded geometry");
        const tcplot::PlotSegment2D bad[]{{1, 2, 1, 3}, {1, 2, 1, std::numeric_limits<double>::quiet_NaN()}};
        const auto last_frame = r.pixels;
        require(!segments.set_data(bad) && !segments.set_style(red, 0), "invalid change accepted");
        r.draw();
        require(r.pixels == last_frame && segments.uploaded_bytes() == bytes, "failed update changed frame or VBO");
    }

    void line_pixels(tcplot::GpuHost& host) {
        Scene fixture;
        tcplot::PlotLineSeriesStyle2D style{red, 4};
        const auto id = tcplot::adopt_plot_line_series_item2d(
            fixture.scene, fixture.projection, {8, 24, 40}, {48.75, 48.75, 48.75}, {}, style);
        require(id.has_value(), "cannot create line item");
        auto* line = tcplot::resolve_plot_line_series_item2d(fixture.scene, *id);
        require(line != nullptr, "cannot resolve line item");
        Render r(host, fixture);
        r.draw();
        require(r.rows(40, 40, 80) == 4, "initial solid width");
        const auto initial_bytes = line->uploaded_bytes();
        style.thickness_px = 9;
        require(line->set_style(style), "9 px line");
        r.draw();
        require(r.rows(40, 40, 80) == 9 && line->uploaded_bytes() == initial_bytes, "9 px width without upload");
        require(line->append(std::array{56.0}, std::array{48.75}), "wide append");
        r.draw();
        require(r.rows(64, 40, 80) == 9, "wide append lost width");
        for (const int width : {1, 4, 9, 1}) {
            style.thickness_px = static_cast<float>(width);
            require(line->set_style(style), "solid width change");
            r.draw();
            require(r.rows(40, 40, 80) == width && r.rows(64, 40, 80) == width, "solid width after switch");
        }
        const auto thin_bytes = line->uploaded_bytes();
        require(line->append(std::array{72.0}, std::array{48.75}), "thin append");
        r.draw();
        require(r.rows(80, 40, 80) == 1 && line->uploaded_bytes() - thin_bytes == 2 * sizeof(float),
                "thin append must only upload new position");
        style.line_style = tcplot::LineStyle::Dash;
        style.thickness_px = 4;
        style.dash_px = 8;
        style.gap_px = 8;
        require(line->set_style(style), "dash style");
        r.draw();
        require(r.rows(28, 40, 80) == 4 && r.rows(36, 40, 80) == 0, "missing dash or gap");
        const auto dashed_bytes = line->uploaded_bytes();
        require(line->append(std::array{88.0}, std::array{48.75}), "dashed append");
        r.draw();
        require(r.rows(92, 40, 80) == 4 && r.rows(100, 40, 80) == 0 && line->uploaded_bytes() - dashed_bytes <= 2 * 80,
                "dashed append broke pattern or reuploaded old points");
        style.line_style = tcplot::LineStyle::Solid;
        style.colormap = tcplot::SurfaceColorMap::Grayscale;
        require(line->set_style(style) && line->set_data({8, 48, 88}, {48.75, 48.75, 48.75}, {0, 0.5, 1}),
                "scalar data");
        r.draw();
        require(r.at(28, 63) < 0.02f && r.at(100, 63, 1) > 0.85f && r.rows(100, 40, 80) == 4, "scalar palette");
        style.colormap_reversed = true;
        require(line->set_style(style), "reverse scalar palette");
        r.draw();
        require(r.at(100, 63) < 0.02f && r.at(28, 63, 1) > 0.85f, "scalar reversal");

        constexpr std::size_t count = 100000;
        std::vector<double> x(count), y(count, 48.9);
        for (std::size_t i = 0; i < count; ++i)
            x[i] = 8 + 64.0 * i / (count - 1);
        style = {};
        style.color = red;
        require(line->set_data(std::move(x), std::move(y)) && line->set_style(style), "long solid series");
        const auto before = line->uploaded_bytes();
        r.draw();
        require(r.rows(64, 40, 80) == 2, "default 1.5 px solid line missing");
        const auto after = line->uploaded_bytes();
        require(after > before && after - before <= count * 32, "excessive default-width upload");
        r.draw();
        require(line->uploaded_bytes() == after, "steady frame reuploaded long series");
        require(line->append(std::array{80.0}, std::array{48.9}) && line->append(std::array{88.0}, std::array{48.9}),
                "two appends before redraw");
        r.draw();
        const auto tail = line->uploaded_bytes() - after;
        require(tail > 0 && tail <= 3 * 32 && r.rows(100, 40, 80) == 2, "append must upload just tail and join");
        std::printf("100000 points at default width, %llu bytes uploaded, 0 on redraw, %llu for two appends\n",
                    static_cast<unsigned long long>(after - before),
                    static_cast<unsigned long long>(tail));
    }

    void large_coordinate_pixels(tcplot::GpuHost& host) {
        Scene fixture;
        Render r(host, fixture);
        constexpr double x0 = 1'700'000'000.0;
        constexpr double y0 = -2'200'000'000.0;
        const auto view = [](double x, double y, double span) {
            return tcplot::PlotFrame2D{
                {0, 0, 128, 128}, {16, 16, 96, 96}, {x, x + span, y, y + span}, {0, 0, 128, 128}, 1};
        };
        auto item = std::make_unique<SegmentsItem>(fixture.projection);
        auto& segments = item->segments;
        const auto id = fixture.scene.adopt(std::move(item));
        require(id && segments.set_style(red, 4), "large-coordinate segment item");
        const auto stems = [](double x, double y) {
            return std::array<tcplot::PlotSegment2D, 4>{{
                {x + 1, y, x + 1, y + 1},
                {x + 2, y, x + 2, y + 2},
                {x + 3, y, x + 3, y + 3},
                {x + 2, y + 2, x + 2, y + 2, -6, 0, 6, 0},
            }};
        };
        require(fixture.projection.update(view(0, 0, 4)) && segments.set_data(stems(0, 0)), "reference stems");
        r.draw();
        const auto reference = r.pixels;
        const auto bytes = segments.uploaded_bytes();
        require(fixture.projection.update(view(x0, y0, 4)) && segments.set_data(stems(x0, y0)), "translated stems");
        r.draw();
        require(r.pixels == reference && r.columns(96, 16, 112) == 12 && r.columns(64, 48, 80) == 12,
                "timestamps collapsed stems or misplaced cap");
        require(fixture.projection.update(view(x0 + 1, y0 + 1, 2)), "zoom around timestamp");
        r.draw();
        require(r.columns(64, 48, 80) == 12 && segments.uploaded_bytes() == bytes,
                "translation or zoom changed cap or reuploaded identical vertices");
        require(fixture.scene.destroy(*id) && fixture.projection.update(view(x0, y0, 4)), "reset timestamp view");

        const auto scatter_id = tcplot::adopt_plot_scatter_series_item2d(
            fixture.scene, fixture.projection, {x0 + 1, x0 + 2, x0 + 3}, {y0 + 1, y0 + 2, y0 + 3}, {red, 7});
        require(scatter_id.has_value(), "large-coordinate scatter item");
        auto* scatter = tcplot::resolve_plot_scatter_series_item2d(fixture.scene, *scatter_id);
        r.draw();
        require(scatter && r.at(40, 88) > 0.9f && r.at(64, 64) > 0.9f && r.at(88, 40) > 0.9f,
                "timestamps collapsed scatter points");
        const auto marker = scatter->nearest({64, 64}, 0.1f);
        require(marker && marker->index == 1 && marker->data_x == x0 + 2 && marker->data_y == y0 + 2,
                "scatter hit lost original coordinates");
        require(fixture.scene.destroy(*scatter_id), "remove scatter");

        const double ordinate = y0 + 1.3125; // screen y = 80.5
        tcplot::PlotLineSeriesStyle2D style{red, 4};
        const auto line_id = tcplot::adopt_plot_line_series_item2d(
            fixture.scene, fixture.projection, {x0 + 1, x0 + 2}, {ordinate, ordinate}, {}, style);
        require(line_id.has_value(), "large-coordinate line item");
        auto* line = tcplot::resolve_plot_line_series_item2d(fixture.scene, *line_id);
        r.draw();
        require(line && r.rows(52, 70, 90) == 4 && r.at(76, 80) < 0.1f, "translated wide line");
        const auto initial = line->uploaded_bytes();
        require(line->append(std::array{x0 + 3}, std::array{ordinate}), "translated append");
        r.draw();
        require(r.rows(76, 70, 90) == 4 && line->uploaded_bytes() - initial == 64, "append shifted the VBO origin");
        const auto end = line->nearest({88, 80.5f}, 0.1f);
        require(end && end->index == 2 && end->data_x == x0 + 3 && end->data_y == ordinate, "line hit lost data");
        style.thickness_px = 1;
        require(line->set_style(style), "translated thin style");
        r.draw();
        require(r.rows(76, 70, 90) == 1, "translated native line strip");
        style.line_style = tcplot::LineStyle::Dash;
        style.thickness_px = 4;
        style.dash_px = style.gap_px = 8;
        require(line->set_style(style), "translated dash style");
        r.draw();
        require(r.rows(44, 70, 90) == 4 && r.rows(52, 70, 90) == 0, "translated dash phase");
    }

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            command_test();
            return 0;
        }
        const std::string_view flag = argv[1];
        require(argc == 2 && (flag == "--vulkan" || flag == "--d3d11"), "expected --vulkan or --d3d11");
        const auto backend = flag == "--vulkan" ? tgfx::BackendType::Vulkan : tgfx::BackendType::D3D11;
        if (!tgfx::backend_is_compiled(backend))
            return 77;
        termin::tgfx2_set_shader_dev_compile_enabled(true);
        tcplot::GpuHost host(TCPLOT_TEST_FONT, backend);
        segment_pixels(host);
        line_pixels(host);
        large_coordinate_pixels(host);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "2D segment test failed: %s\n", e.what());
        return 1;
    }
}
