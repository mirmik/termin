#include "retained_chart3d_test_helpers.hpp"

#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <set>

#include <tgfx2/i_render_device.hpp>
#include "tcplot/gpu_host.hpp"

namespace tcplot::tests {
    namespace {
        using Chart = std::unique_ptr<tc_retained_chart3d, decltype(&tc_retained_chart3d_destroy)>;

        PlotScene3DRenderItemPayload publish(tc_retained_chart3d* chart, tc_plot_item3d_handle handle) {
            termin::RenderItemSnapshot items;
            require(plot_scene3d_render_item_source(*chart).publish(items, {}), "3D publication failed");
            const auto* payload = find_plot_payload(items, handle);
            require(payload && payload->item, "scientific series missing from snapshot");
            return *payload;
        }

        void test_mesh() {
            Chart owner(tc_retained_chart3d_create(nullptr), tc_retained_chart3d_destroy);
            auto* chart = owner.get();
            const double x[] = {-4, -1, 0, 3}, y[] = {1, 2, 4};
            double z[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
            tc_plot_grid_view grid{x, 4, y, 3, z, 12};
            const auto mesh = tc_retained_chart3d_add_mesh(chart, &grid, nullptr);
            require(tc_retained_chart3d_item_is_valid(chart, mesh) &&
                        tc_retained_chart3d_set_colorbar(chart, mesh, "z", nullptr),
                    "mesh should support the surface colorbar");
            z[0] = 100;
            const auto original = publish(chart, mesh);
            require(original.item->kind == TC_PLOT_ITEM3D_SURFACE && original.item->z.front() == 1 &&
                        original.item->draw_vertex_count == 34 && original.item->triangle_vertices.size() == 36 * 19,
                    "mesh requires copied data, 17 edges and 12 depth triangles");
            std::set<std::array<float, 4>> unique;
            for (size_t i = 0; i < original.item->draw_vertex_count; i += 2) {
                const float* p = original.item->draw_vertices.data() + i * 19;
                const float* q = p + 19;
                require(((p[0] == q[0] && p[1] < q[1]) || (p[1] == q[1] && p[0] < q[0])) &&
                            unique.insert({p[0], p[1], q[0], q[1]}).second,
                        "mesh contains a diagonal or duplicate edge");
            }
            const auto before = snapshot(chart, mesh);
            auto style = original.item->surface_style;
            style.wireframe = TC_PLOT_SURFACE3D_MESH;
            style.surface_grid_row_step = 5;
            style.surface_grid_col_step = 2;
            require(tc_retained_chart3d_surface_set_style(chart, mesh, &style), "mesh thinning failed");
            const auto thin = publish(chart, mesh);
            require(thin.item->draw_vertex_count == 24 && thin.item->triangle_vertices.empty() &&
                        thin.geometry_revision == before.geometry_revision && thin.style_revision > before.style_revision,
                    "mesh strides must retain boundary edges and only change style");
            style.wireframe = TC_PLOT_SURFACE3D_WIREFRAME;
            require(tc_retained_chart3d_surface_set_style(chart, mesh, &style) &&
                        publish(chart, mesh).item->draw_vertex_count == 72, "legacy triangle wireframe changed");
            style.wireframe = TC_PLOT_SURFACE3D_FILLED;
            require(tc_retained_chart3d_surface_set_style(chart, mesh, &style) &&
                        publish(chart, mesh).item->draw_vertex_count == 36, "mesh to filled transition failed");
            require(tc_retained_chart3d_surface_set_grid_data(chart, mesh, &grid) &&
                        publish(chart, mesh).item->z.front() == 100 && original.item->z.front() == 1,
                    "surface update should preserve historical snapshots");
            const auto stable = snapshot(chart, mesh);
            style.surface_grid_col_step = 0;
            grid.count = 11;
            require(!tc_retained_chart3d_surface_set_style(chart, mesh, &style) &&
                        !tc_retained_chart3d_surface_set_grid_data(chart, mesh, &grid),
                    "invalid mesh style or dimensions accepted");
            require(!tc_retained_chart3d_surface_set_data(chart, mesh, x, y, z, 5000, 5000),
                    "unrepresentable transient upload should fail before reading input");
            grid.count = 12;
            z[0] = std::numeric_limits<double>::quiet_NaN();
            require(!tc_retained_chart3d_surface_set_grid_data(chart, mesh, &grid) &&
                        same_snapshot(stable, snapshot(chart, mesh)),
                    "failed mesh update should preserve data and revisions");
            Chart spherical(tc_retained_chart3d_create_spherical(nullptr), tc_retained_chart3d_destroy);
            z[0] = 1;
            require(!tc_retained_chart3d_add_mesh(spherical.get(), &grid, nullptr).scene_id &&
                        !tc_retained_chart3d_add_waterfall(spherical.get(), &grid, nullptr, nullptr).scene_id,
                    "rectangular plots are not valid on a spherical chart");
        }

        void test_waterfall() {
            Chart owner(tc_retained_chart3d_create(nullptr), tc_retained_chart3d_destroy);
            auto* chart = owner.get();
            const double x[] = {0, 2, 5, 7}, y[] = {-1, 1, 3};
            const auto gap = std::numeric_limits<double>::quiet_NaN();
            double z[] = {-1, 1, gap, 4, 11, 12, 13, 14, 21, 22, 23, 24};
            tc_plot_grid_view grid{x, 4, y, 3, z, 12};
            tc_plot_profile_selection selection{0, 2};
            const auto item = tc_retained_chart3d_add_waterfall(chart, &grid, &selection, nullptr);
            require(tc_retained_chart3d_item_is_valid(chart, item), "cannot create waterfall");
            const auto original = publish(chart, item);
            require(original.item->kind == TC_PLOT_ITEM3D_WATERFALL && original.item->draw_vertex_count == 8 &&
                        original.item->waterfall->profiles[1].coordinate == 3 && original.frame.bounds_max[2] == 24 &&
                        original.item->triangle_vertices.empty(),
                    "profiles should follow the selected rows, never crossing gaps or switching rows");
            auto style = tc_plot_waterfall_default_style3d();
            style.filled = 1;
            const tc_visual_color4f colors[] = {{1, 0, 0, 1}, {0, 1, 0, 1}};
            require(tc_retained_chart3d_waterfall_set_style(chart, item, &style) &&
                        tc_retained_chart3d_waterfall_set_colors(chart, item, colors, 2), "waterfall styling failed");
            const auto filled = publish(chart, item);
            require(filled.item->waterfall == original.item->waterfall &&
                        filled.item->draw_vertices[3] == 1 && filled.item->draw_vertices[2 * 19 + 4] == 1 &&
                        filled.item->triangle_vertices.size() == 24 * 19 &&
                        filled.item->triangle_vertices[2 * 19] == 1 && filled.item->triangle_vertices[3 * 19] == 1,
                    "curtains must split at baseline crossings, reuse selection and honor profile colors");
            const auto stable = snapshot(chart, item);
            style.baseline = std::numeric_limits<double>::infinity();
            selection.step = 0;
            const tc_plot_grid_view one_sample{x, 1, y, 3, z, 3};
            require(!tc_retained_chart3d_waterfall_set_colors(chart, item, colors, 1) &&
                        !tc_retained_chart3d_waterfall_set_style(chart, item, &style) &&
                        !tc_retained_chart3d_waterfall_set_selection(chart, item, &selection) &&
                        !tc_retained_chart3d_waterfall_set_data(chart, item, &one_sample, nullptr) &&
                        same_snapshot(stable, snapshot(chart, item)), "wrong color count or selection changed the chart");
            // A small 2-row input can still generate an impossible curtain
            // stream. Reject using the dimensions before sampling any profile.
            std::vector<double> long_axis(3200), table(6400, 1), requests(3000, 0.25);
            for (size_t i = 0; i < long_axis.size(); ++i)
                long_axis[i] = static_cast<double>(i);
            const tc_plot_grid_view small_grid{long_axis.data(), long_axis.size(), y, 2, table.data(), table.size()};
            const tc_plot_profile_selection many{0, 1, nullptr, 0, requests.data(), requests.size()};
            require(!tc_retained_chart3d_waterfall_set_data(chart, item, &small_grid, &many) &&
                        same_snapshot(stable, snapshot(chart, item)),
                    "impossible curtain upload must fail atomically");
            double coordinate = 1;
            selection = {1, 1, nullptr, 0, &coordinate, 1};
            z[0] = 9;
            require(tc_retained_chart3d_waterfall_set_selection(chart, item, &selection), "column selection failed");
            const auto column = publish(chart, item);
            require(column.item->profile_colors.empty() && column.item->waterfall->profiles[0].values[0] == 0 &&
                        column.item->draw_vertices[0] == 1 && column.item->draw_vertices[1] == -1 &&
                        column.item->draw_vertex_count == 4 && column.frame.bounds_max[2] == 21.5,
                    "interpolation must use owned inputs and respect axis orientation and selection");
            coordinate = 6;
            require(tc_retained_chart3d_waterfall_set_data(chart, item, &grid, nullptr) &&
                        publish(chart, item).item->waterfall->profiles[0].values[0] == 5,
                    "data replacement should keep the owned coordinate selection");
            style.baseline = -50;
            require(tc_retained_chart3d_waterfall_set_style(chart, item, &style) &&
                        publish(chart, item).frame.bounds_min[2] == -50, "filled baseline missing from bounds");
            const uint32_t bad_index = 999;
            selection = {0, 1, &bad_index, 1};
            const auto updated = snapshot(chart, item);
            require(!tc_retained_chart3d_waterfall_set_data(chart, item, &grid, &selection) &&
                        same_snapshot(updated, snapshot(chart, item)), "failed data/selection update must be atomic");
            std::fill_n(z, 12, gap);
            require(tc_retained_chart3d_waterfall_set_data(chart, item, &grid, nullptr) &&
                        publish(chart, item).item->draw_vertex_count == 0, "all gaps must publish an empty stream");
            tc_retained_chart3d_clear_data(chart);
            require(!tc_retained_chart3d_waterfall_set_style(chart, item, &style) &&
                        original.item->waterfall->profiles[0].values[0] == -1,
                    "clear should invalidate the handle and preserve published data");
        }

        void test_waterfall_profiles() {
            Chart owner(tc_retained_chart3d_create(nullptr), tc_retained_chart3d_destroy);
            auto* chart = owner.get();
            std::array<double, 201> x;
            std::array<double, 121> y;
            std::vector<double> z;
            // Keep the highlighted half-unit rows exact even with fused multiply-add.
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = (static_cast<double>(i) - 100) / 20;
            for (size_t i = 0; i < y.size(); ++i)
                y[i] = (static_cast<double>(i) - 60) / 20;
            const auto square = [](double n) { return n * n; };
            for (double v : y)
                for (double u : x)
                    z.push_back(1.10 * std::exp(-square((u + 1.6 - 0.42 * v) / 1.52) - square((v + 0.65) / 1.37)) +
                                0.87 * std::exp(-square((u - 1.6 + 0.36 * v) / 1.28) - square((v - 0.85) / 1.54)));
            const tc_plot_grid_view grid{x.data(), x.size(), y.data(), y.size(), z.data(), z.size()};
            tc_plot_profile_selection selection{0, 10};
            const auto item = tc_retained_chart3d_add_waterfall(chart, &grid, &selection, nullptr);
            const auto all = publish(chart, item);
            require(all.item->waterfall->profiles.size() == 13 && all.item->draw_vertex_count == 13 * 200 * 2,
                    "expected 13 continuous waterfall profiles");
            for (size_t i = 0; i < 13; ++i) {
                const auto& p = all.item->waterfall->profiles[i];
                require(p.coordinate == y[10 * i] && p.values.size() == x.size() &&
                            std::equal(p.values.begin(), p.values.end(), z.begin() + 10 * i * x.size()),
                        "waterfall should reproduce the selected table rows at their real Y coordinates");
            }
            const double highlighted[] = {-1, 0, 1};
            selection = {0, 1, nullptr, 0, highlighted, 3};
            require(tc_retained_chart3d_waterfall_set_selection(chart, item, &selection), "row selection failed");
            const auto subset = publish(chart, item);
            require(subset.item->waterfall->profiles.size() == 3 && subset.frame.bounds_min[1] == -1 &&
                        subset.frame.bounds_max[1] == 1, "bounds should use only the selected profiles");
            for (size_t i = 0; i < 3; ++i)
                require(subset.item->waterfall->profiles[i].values == all.item->waterfall->profiles[4 + 2 * i].values,
                        "waterfall coordinate selection differs from the corresponding indexed profile");
        }
    } // namespace

    void test_scientific_chart3d_cpu() {
        test_mesh();
        test_waterfall();
        test_waterfall_profiles();
    }

    void test_scientific_chart3d_gpu(GpuHost& host) {
        Chart owner(tc_retained_chart3d_create(&host), tc_retained_chart3d_destroy);
        auto* chart = owner.get();
        const auto configure = [&] {
            require(chart && tc_retained_chart3d_set_grid_part(chart, {}) &&
                        tc_retained_chart3d_set_background_color(chart, {0, 0, 0, 1}) &&
                        tc_retained_chart3d_set_msaa_samples(chart, 1), "failed to set up 3D readback");
        };
        configure();
        constexpr int size = 240;
        const auto view = [&](double azimuth, double elevation, double target_z) {
            tc_orbit_camera3d_state camera{};
            require(tc_retained_chart3d_get_camera(chart, &camera), "cannot read 3D camera");
            camera.projection_type = TC_CAMERA_PROJECTION3D_ORTHOGRAPHIC;
            camera.target_x = camera.target_y = 0;
            camera.target_z = target_z;
            camera.azimuth = azimuth;
            camera.elevation = elevation;
            camera.distance = 6;
            camera.ortho_size = 1.5;
            require(tc_retained_chart3d_set_camera(chart, &camera), "3D camera assignment failed");
        };
        const auto frame = [&] {
            tgfx::TextureHandle texture{};
            texture.id = tc_retained_chart3d_render(chart, size, size);
            std::vector<float> pixels(size * size * 4);
            require(texture.id && host.device().read_texture_rgba_float(texture, pixels.data()),
                    "failed to read the scientific chart");
            return pixels;
        };
        const auto count = [&](int channel, int margin = 0) {
            const auto pixels = frame();
            int hit = 0;
            for (int i = margin; i < size - margin; ++i)
                for (int j = margin; j < size - margin; ++j)
                    hit += pixels[4 * (i * size + j) + channel] > 0.7f;
            return hit;
        };
        const auto sum = [&](int channel) {
            const auto pixels = frame();
            double total = 0;
            for (int i = 0; i < size; ++i)
                for (int j = size / 4; j < 3 * size / 4; ++j)
                    total += pixels[4 * (i * size + j) + channel];
            return total;
        };
        const double axis[] = {-1, 1}, flat[] = {0, 0, 0, 0};
        const tc_plot_grid_view grid{axis, 2, axis, 2, flat, 4};
        const auto mesh = tc_retained_chart3d_add_mesh(chart, &grid, nullptr);
        tc_surface_item3d_style style{};
        require(tc_retained_chart3d_surface_get_style(chart, mesh, &style), "missing mesh style");
        style.colormap = TC_PLOT_COLORMAP3D_SOLID;
        view(0, 1.5, 0);
        require(tc_retained_chart3d_surface_set_style(chart, mesh, &style) &&
                    count(0) > 400 && count(0, 65) == 0, "mesh must show only the four border edges");
        style.wireframe = TC_PLOT_SURFACE3D_WIREFRAME;
        require(tc_retained_chart3d_surface_set_style(chart, mesh, &style) && count(0, 65) > 60,
                "wireframe must retain its diagonal");
        const auto wireframe = frame();
        style.colormap = TC_PLOT_COLORMAP3D_VIRIDIS;
        require(tc_retained_chart3d_surface_set_style(chart, mesh, &style) &&
                    tc_retained_chart3d_set_colorbar(chart, mesh, "z", nullptr) && frame() == wireframe,
                "wireframe should temporarily hide the unused colorbar");
        style.wireframe = TC_PLOT_SURFACE3D_MESH;
        require(tc_retained_chart3d_surface_set_style(chart, mesh, &style), "failed to restore mesh");
        const auto with_colorbar = frame();
        tc_retained_chart3d_clear_colorbar(chart);
        require(frame() != with_colorbar, "mesh must restore the bound colorbar");
        style.colormap = TC_PLOT_COLORMAP3D_SOLID;
        const double rows[] = {-1, 0, 1}, ridge[] = {0, 0, 2, 2, 1, 1};
        const tc_plot_grid_view fold{axis, 2, rows, 3, ridge, 6};
        require(tc_retained_chart3d_surface_set_grid_data(chart, mesh, &fold), "failed to update folded grid");
        view(0, 0, 1);
        style.wireframe = TC_PLOT_SURFACE3D_MESH;
        require(tc_retained_chart3d_surface_set_style(chart, mesh, &style), "failed to select mesh");
        const int through = count(0, 65);
        style.wireframe = TC_PLOT_SURFACE3D_MESH_HIDDEN;
        require(through > 60 && tc_retained_chart3d_surface_set_style(chart, mesh, &style) && count(0, 65) == 0,
                "hidden-line mesh must suppress a rear ridge without adding face color");
        tc_retained_chart3d_clear_data(chart);
        const double heights[] = {2, 2, 1, 1};
        const tc_plot_grid_view profiles{axis, 2, axis, 2, heights, 4};
        auto wf = tc_plot_waterfall_default_style3d();
        wf.fill_color = {0, 0, 1, 1};
        const auto item = tc_retained_chart3d_add_waterfall(chart, &profiles, nullptr, &wf);
        const tc_visual_color4f colors[] = {{0, 1, 0, 1}, {1, 0, 0, 1}};
        view(0, 0, 1);
        require(tc_retained_chart3d_waterfall_set_colors(chart, item, colors, 2) &&
                    count(0) > 100 && count(1) > 100 && count(2) == 0, "both open profiles should be visible");
        const double open_red = sum(0);
        wf.filled = 1;
        wf.fill_color.a = 0;
        require(tc_retained_chart3d_waterfall_set_style(chart, item, &wf) && sum(0) == open_red && count(2) == 0,
                "a fully transparent front curtain must not hide a rear profile");
        wf.fill_color.a = 0.3f;
        require(tc_retained_chart3d_waterfall_set_style(chart, item, &wf) &&
                    std::abs(sum(0) / open_red - 0.7) < 0.03,
                "a translucent front curtain must blend with the rear profile");
        wf.fill_color.a = 1;
        require(tc_retained_chart3d_waterfall_set_style(chart, item, &wf) &&
                    count(2) > 16000 && count(0) == 0 && count(1) > 100, "front curtain must hide the rear profile");
        view(std::numbers::pi, 0, 1);
        require(count(0) > 100 && count(1) > 100, "orbiting must reveal the shorter profile without reselection");

        tc_retained_chart3d_clear_data(chart);
        wf.fill_color = {1, 0, 0, 0.5f};
        const double top[] = {2, 2};
        const tc_plot_grid_view near_plane{axis, 2, axis, 1, top, 2}, far_plane{axis, 2, axis + 1, 1, top, 2};
        require(tc_retained_chart3d_add_waterfall(chart, &near_plane, nullptr, &wf).scene_id,
                "failed to add a translucent front curtain");
        wf.fill_color = {0, 0, 1, 0.5f};
        require(tc_retained_chart3d_add_waterfall(chart, &far_plane, nullptr, &wf).scene_id,
                "failed to add a translucent rear curtain");
        view(0, 0, 1);
        require(std::abs(sum(0) / sum(2) - 2.0) < 0.1, "nearest translucent curtain should contribute most color");
        view(std::numbers::pi, 0, 1);
        require(std::abs(sum(2) / sum(0) - 2.0) < 0.1, "orbiting must reverse translucent curtain order");

        std::array<double, 11> fine;
        for (size_t i = 0; i < fine.size(); ++i)
            fine[i] = -1 + i * 0.2;
        const std::array<double, 121> zero{};
        const double raised[] = {1, 1, 1, 1};
        const tc_plot_grid_view rear{fine.data(), 11, fine.data(), 11, zero.data(), zero.size()};
        const tc_plot_grid_view front{axis, 2, axis, 2, raised, 4};
        for (bool front_first : {false, true}) {
            // Fresh slots give both possible scene traversal orders.
            owner.reset(tc_retained_chart3d_create(&host));
            chart = owner.get();
            configure();
            for (bool near : {front_first, !front_first}) {
                style.color_r = near ? 0 : 1;
                style.color_g = 0;
                style.color_b = near ? 1 : 0;
                require(tc_retained_chart3d_add_mesh(chart, near ? &front : &rear, &style).scene_id,
                        "failed to add overlapping mesh");
            }
            view(0, 1.53, 0.5);
            require(count(2) > 400 && count(0, 60) == 0,
                    "the front mesh must hide the rear mesh regardless of insertion order");
        }
    }
} // namespace tcplot::tests
