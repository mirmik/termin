#include "retained_chart3d_test_helpers.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <memory>

namespace tcplot::tests {

    void test_oriented_spherical_chart_cpu() {
        constexpr double pi = 3.14159265358979323846;
        const tc_spherical_coordinate_frame3d frame{
            0.0, -1.0, 0.0,
            1.0, 0.0, 0.0,
        };
        using ChartOwner = std::unique_ptr<tc_retained_chart3d, decltype(&tc_retained_chart3d_destroy)>;
        ChartOwner owner(
            tc_retained_chart3d_create_spherical_with_frame(nullptr, &frame),
            tc_retained_chart3d_destroy);
        require(owner != nullptr, "failed to create oriented spherical chart");

        const double longitudes[] = {0.0, pi / 2, pi};
        const double polar[] = {0.0, pi / 2, pi};
        const double radii[] = {2, 2, 2, 3, 4, 5, 2, 2, 2};
        const auto surface = tc_retained_chart3d_add_spherical_surface(
            owner.get(), longitudes, 3, polar, 3, radii, 0, nullptr);
        require(tc_retained_chart3d_item_is_valid(owner.get(), surface),
                "oriented spherical surface creation failed");

        termin::RenderItemSnapshot snapshot;
        auto& source = tcplot::plot_scene3d_render_item_source(*owner);
        require(source.publish(snapshot, {}), "oriented spherical snapshot publication failed");
        const auto* payload = find_plot_payload(snapshot, surface);
        require(payload && payload->item, "oriented spherical payload is missing");
        const auto& data = *payload->item;
        const auto point_is = [&](size_t index, double x, double y, double z) {
            return std::abs(data.x[index] - x) < 1e-12 && std::abs(data.y[index] - y) < 1e-12 &&
                   std::abs(data.z[index] - z) < 1e-12;
        };
        require(point_is(0, 0, -2, 0) && point_is(3, 3, 0, 0) && point_is(4, 0, 0, 4) &&
                    point_is(6, 0, 2, 0),
                "oriented spherical frame must rotate cardinal directions consistently");
        require(payload->frame.spherical_polar_axis == std::array<double, 3>{0.0, -1.0, 0.0} &&
                    payload->frame.spherical_zero_longitude == std::array<double, 3>{1.0, 0.0, 0.0} &&
                    payload->frame.spherical_quarter_longitude == std::array<double, 3>{0.0, 0.0, 1.0},
                "oriented spherical frame must be published for grid and label generation");

        const tc_spherical_coordinate_frame3d parallel{
            0.0, 1.0, 0.0,
            0.0, 2.0, 0.0,
        };
        ChartOwner rejected(
            tc_retained_chart3d_create_spherical_with_frame(nullptr, &parallel),
            tc_retained_chart3d_destroy);
        require(rejected == nullptr, "parallel spherical frame directions must be rejected");
    }

    void test_spherical_chart_cpu() {
        constexpr double pi = 3.14159265358979323846;
        const double azimuths[] = {0.0, pi / 2, pi, 3 * pi / 2};
        const double polar[] = {0.0, pi / 2, pi};
        const double radii[] = {2, 2, 2, 2, 3, 4, 5, 6, 2, 2, 2, 2};
        using ChartOwner = std::unique_ptr<tc_retained_chart3d, decltype(&tc_retained_chart3d_destroy)>;
        ChartOwner owner(tc_retained_chart3d_create_spherical(nullptr), tc_retained_chart3d_destroy);
        ChartOwner cartesian(tc_retained_chart3d_create(nullptr), tc_retained_chart3d_destroy);
        auto* chart = owner.get();
        require(chart && cartesian, "failed to create detached spherical test charts");
        tc_surface_item3d_style style{};
        style.color_r = style.color_g = style.color_b = style.color_a = 1.0f;
        style.colormap = TC_PLOT_COLORMAP3D_VIRIDIS;
        style.surface_grid_row_step = style.surface_grid_col_step = 1;
        style.surface_grid_width_px = 1.0f;
        const auto surface = tc_retained_chart3d_add_spherical_surface(
            chart, azimuths, 4, polar, 3, radii, 1, &style);
        require(tc_retained_chart3d_item_is_valid(chart, surface), "spherical surface creation failed");
        const auto grid = tc_retained_chart3d_grid_part(chart);
        termin::RenderItemSnapshot first;
        auto& source = tcplot::plot_scene3d_render_item_source(*chart);
        require(source.publish(first, {}), "spherical snapshot publication failed");
        const auto* payload = find_plot_payload(first, surface);
        const auto* grid_payload = find_plot_payload(first, grid);
        require(payload && payload->item && grid_payload && grid_payload->item &&
                    payload->item->spherical_surface && payload->frame.spherical_coordinates &&
                    grid_payload->frame.spherical_coordinates,
                "spherical mode must apply to both surface and coordinate grid");
        const auto& data = *payload->item;
        require(data.rows == 3 && data.columns == 5 && data.x.size() == 15,
                "closed azimuth must add one seam column");
        for (size_t row = 0; row < data.rows; ++row) {
            const size_t start = row * data.columns;
            const size_t end = start + data.columns - 1;
            require(data.x[start] == data.x[end] && data.y[start] == data.y[end] && data.z[start] == data.z[end],
                    "closed spherical seam must exactly match its first column");
        }
        const auto point_is = [&](size_t index, double x, double y, double z) {
            return std::abs(data.x[index] - x) < 1e-12 && std::abs(data.y[index] - y) < 1e-12 &&
                   std::abs(data.z[index] - z) < 1e-12;
        };
        require(point_is(0, 0, 0, 2) && point_is(5, 3, 0, 0) && point_is(6, 0, 4, 0) &&
                    point_is(7, -5, 0, 0) && point_is(8, 0, -6, 0) && point_is(10, 0, 0, -2),
                "spherical angles must map to the documented cardinal directions");
        require(data.draw_vertex_count == 24, "pole fans must contain exactly eight nondegenerate triangles");
        for (size_t vertex = 0; vertex < data.draw_vertex_count; vertex += 3) {
            const auto* a = &data.draw_vertices[vertex * 19];
            const auto* b = a + 19;
            const auto* c = b + 19;
            const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
            const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
            const double cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
            require(cx * cx + cy * cy + cz * cz > 1e-10, "spherical draw stream contains a degenerate pole triangle");
        }
        const auto color_range = tcplot::plot_scene3d_surface_color_range(data, payload->frame);
        require(color_range[0] == 2 && color_range[1] == 6 && payload->frame.bounds_min[2] == -6 &&
                    payload->frame.bounds_max[2] == 6 && payload->frame.grid_radius == 6,
                "spherical color range must use radius while grid bounds include complete reference circles");
        bool curved_grid_segment = false;
        const auto& grid_data = *grid_payload->item;
        for (size_t vertex = 0; vertex + 1 < grid_data.draw_vertex_count; vertex += 2) {
            const auto* a = &grid_data.draw_vertices[vertex * 19];
            const auto* b = a + 19;
            int varying_axes = 0;
            for (size_t axis = 0; axis < 3; ++axis)
                varying_axes += std::abs(a[axis] - b[axis]) > 1e-6;
            curved_grid_segment |= varying_axes >= 2;
        }
        require(curved_grid_segment, "spherical grid must contain coordinate circles instead of only Cartesian lines");

        tc_orbit_camera3d_state camera{};
        tc_retained_chart3d_fit_camera(chart);
        require(tc_retained_chart3d_get_camera(chart, &camera) && camera.target_x == 0 && camera.target_y == 0 &&
                    camera.target_z == 0 && camera.distance > 6,
                "spherical camera fit must include the origin and full coordinate grid");
        camera.azimuth = 0.731;
        camera.elevation = 0.413;
        require(tc_retained_chart3d_set_camera(chart, &camera), "failed to set spherical camera");
        const auto before = snapshot(chart, surface);
        double updated[] = {4, 4, 4, 4, 6, 8, 10, 12, 4, 4, 4, 4};
        require(tc_retained_chart3d_spherical_surface_set_radii(chart, surface, updated, 12), "radius update failed");
        const auto after = snapshot(chart, surface);
        tc_orbit_camera3d_state after_camera{};
        require(tc_retained_chart3d_get_camera(chart, &after_camera) && after_camera.azimuth == camera.azimuth &&
                    after_camera.elevation == camera.elevation && after_camera.distance == camera.distance &&
                    after.geometry_revision != before.geometry_revision && after.style_revision == before.style_revision,
                "radius update must preserve handle, style and camera");
        termin::RenderItemSnapshot second;
        require(source.publish(second, {}), "updated spherical snapshot publication failed");
        const auto* updated_payload = find_plot_payload(second, surface);
        require(updated_payload && updated_payload->item != payload->item && updated_payload->item->radius_max == 12 &&
                    data.radius_max == 6 && data.x[5] == 3 && payload->frame.grid_radius == 6,
                "radius update must preserve published snapshot values");

        const auto invalid_update = [&](const double* values, size_t count) {
            require(!tc_retained_chart3d_spherical_surface_set_radii(chart, surface, values, count) &&
                        same_snapshot(after, snapshot(chart, surface)),
                    "invalid radius update must fail without mutating item revisions");
        };
        invalid_update(updated, 11);
        updated[4] = -1;
        invalid_update(updated, 12);
        updated[4] = std::numeric_limits<double>::quiet_NaN();
        invalid_update(updated, 12);
        updated[4] = std::numeric_limits<double>::infinity();
        invalid_update(updated, 12);
        updated[4] = 6;
        updated[0] = 3;
        invalid_update(updated, 12);
        const auto count = tc_retained_chart3d_item_count(chart);
        const double repeated_azimuths[] = {0, pi / 2, pi, 2 * pi};
        const double unordered_azimuths[] = {0, pi, pi / 2, 3 * pi / 2};
        const double invalid_polar[] = {-0.1, pi / 2, pi};
        for (const double* invalid_angles : {repeated_azimuths, unordered_azimuths}) {
            const auto rejected = tc_retained_chart3d_add_spherical_surface(
                chart, invalid_angles, 4, polar, 3, radii, 1, &style);
            require(!tc_retained_chart3d_item_is_valid(chart, rejected), "invalid azimuth axis was accepted");
        }
        const auto rejected_polar = tc_retained_chart3d_add_spherical_surface(
            chart, azimuths, 4, invalid_polar, 3, radii, 1, &style);
        require(!tc_retained_chart3d_item_is_valid(chart, rejected_polar) && tc_retained_chart3d_item_count(chart) == count,
                "invalid axes must not add retained items");
        const double xyz[] = {0, 1, 2, 3};
        const auto wrong_cartesian = tc_retained_chart3d_add_surface(chart, xyz, xyz, xyz, 2, 2, &style);
        const auto wrong_spherical = tc_retained_chart3d_add_spherical_surface(
            cartesian.get(), azimuths, 4, polar, 3, radii, 1, &style);
        require(!tc_retained_chart3d_item_is_valid(chart, wrong_cartesian) &&
                    !tc_retained_chart3d_item_is_valid(cartesian.get(), wrong_spherical) &&
                    !tc_retained_chart3d_surface_set_data(chart, surface, xyz, xyz, xyz, 2, 2),
                "surface APIs must not mix incompatible coordinate modes");
        const auto sector = tc_retained_chart3d_add_spherical_surface(
            chart, azimuths, 4, polar, 3, radii, 0, &style);
        termin::RenderItemSnapshot open_snapshot;
        require(source.publish(open_snapshot, {}), "open sector publication failed");
        const auto* sector_payload = find_plot_payload(open_snapshot, sector);
        require(sector_payload && sector_payload->item->columns == 4 && sector_payload->item->draw_vertex_count == 18,
                "open sectors must not gain an azimuth seam");
        // The second triangle of this cell has identical non-axis-aligned
        // edges ending at the south pole. It must not emit wireframe lines.
        const double oblique_azimuths[] = {0.37, 1.23};
        const double south_polar[] = {1.19, pi};
        const double south_radii[] = {2.1, 3.7, 1.9, 1.9};
        style.wireframe = 1;
        const auto south = tc_retained_chart3d_add_spherical_surface(
            chart, oblique_azimuths, 2, south_polar, 2, south_radii, 0, &style);
        termin::RenderItemSnapshot wire_snapshot;
        require(source.publish(wire_snapshot, {}), "wireframe pole publication failed");
        const auto* wire = find_plot_payload(wire_snapshot, south);
        require(wire && wire->item && wire->item->draw_vertex_count == 6,
                "one southern pole cell must emit exactly three wireframe edges");
        const double collapsed_radii[12]{};
        require(tc_retained_chart3d_spherical_surface_set_radii(chart, surface, collapsed_radii, 12),
                "zero radii must remain valid spherical data");
        termin::RenderItemSnapshot collapsed_snapshot;
        require(source.publish(collapsed_snapshot, {}), "collapsed spherical publication failed");
        const auto* collapsed = find_plot_payload(collapsed_snapshot, surface);
        require(collapsed && collapsed->item->draw_vertex_count == 0 &&
                    tcplot::plot_scene3d_surface_color_range(*collapsed->item, collapsed->frame) ==
                        std::array<double, 2>{0, 0},
                "collapsed spherical surfaces must omit degenerate geometry and retain a finite color range");
        tc_retained_chart3d_clear_data(chart);
        require(tc_retained_chart3d_item_count(chart) == 1 && tc_retained_chart3d_item_is_valid(chart, grid),
                "clearing spherical data must preserve coordinate grid");
        owner.reset();
        require(data.x[5] == 3 && payload->frame.spherical_coordinates,
                "spherical snapshot must remain readable after chart destruction");
    }

} // namespace tcplot::tests
