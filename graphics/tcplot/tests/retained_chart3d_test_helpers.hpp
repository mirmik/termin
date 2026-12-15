#pragma once

#include <stdexcept>

#include <termin/render/render_item_snapshot.hpp>
#include "tcplot/plot_scene3d_render_item_source.hpp"
#include "tcplot/retained_chart3d.h"

namespace tcplot::tests {

    inline void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    inline tc_plot_item3d_snapshot snapshot(tc_retained_chart3d* chart, tc_plot_item3d_handle item) {
        tc_plot_item3d_snapshot result{};
        require(tc_retained_chart3d_item_snapshot(chart, item, &result) != 0, "failed to snapshot retained item");
        return result;
    }

    inline bool same_snapshot(const tc_plot_item3d_snapshot& left, const tc_plot_item3d_snapshot& right) {
        return left.kind == right.kind && left.geometry_revision == right.geometry_revision &&
               left.style_revision == right.style_revision && left.gpu_revision == right.gpu_revision;
    }

    inline const tc_render_item* find_render_item(
        const termin::RenderItemSnapshot& snapshot, tc_plot_item3d_handle handle) {
        for (const tc_render_item& item : snapshot.items()) {
            if (item.source.namespace_id == handle.scene_id && item.source.object_id == handle.index &&
                item.source.generation == handle.generation) {
                return &item;
            }
        }
        return nullptr;
    }

    inline const tcplot::PlotScene3DRenderItemPayload* find_plot_payload(
        const termin::RenderItemSnapshot& snapshot, tc_plot_item3d_handle handle) {
        const tc_render_item* item = find_render_item(snapshot, handle);
        return item ? tcplot::plot_scene3d_render_item_payload(*item) : nullptr;
    }

    void test_spherical_chart_cpu();
    void test_oriented_spherical_chart_cpu();

} // namespace tcplot::tests
