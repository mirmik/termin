#pragma once

#include <memory>
#include <span>

#include <termin_visual_scene/graphic_item_paint_context2d.hpp>

#include "tcplot/plot_projection2d.hpp"
#include "tcplot/styles.hpp"

namespace tcplot {

    // Endpoints are in data space. The optional offsets are measured in
    // logical plot pixels (+Y points down), independently of the data range.
    // Equal data endpoints with different offsets form a screen-sized cap.
    struct PlotSegment2D {
        double x0, y0, x1, y1;
        float dx0_px = 0, dy0_px = 0, dx1_px = 0, dy1_px = 0;
    };

    // A component of a native plot item. The draw list retains a single
    // shared batch, regardless of the number of segments in the component.
    class TCPLOT_API PlotSegments2D final {
    public:
        explicit PlotSegments2D(PlotProjection2D projection);
        PlotSegments2D(const PlotSegments2D&) = delete;
        PlotSegments2D& operator=(const PlotSegments2D&) = delete;
        PlotSegments2D(PlotSegments2D&&) noexcept = default;
        PlotSegments2D& operator=(PlotSegments2D&&) noexcept = default;

        bool set_data(std::span<const PlotSegment2D> segments);
        bool set_style(SrgbColor color, float thickness_px);
        bool set_projection(PlotProjection2D projection);
        bool paint(termin::visual::GraphicItemPaintContext2D& context) const;
        // Cumulative vertex data submitted to the device, excluding uniforms.
        std::uint64_t uploaded_bytes() const;

    private:
        class Batch;
        std::shared_ptr<Batch> batch_;
    };

} // namespace tcplot
