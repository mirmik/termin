#include "discrete_series2d.hpp"
#include "field_series2d.hpp"

#include <tcbase/tc_log.hpp>

#include <cstring>

namespace tcplot {
    namespace {

        using namespace detail;
        using Model = std::variant<PolarSeries, HistogramSeries, StemSeries, ErrorbarSeries, SectionSeries, ContourSeries>;

        Model prepare(PlotProjection2D projection, const ScientificData2D& data) {
            return std::visit([projection]<class T>(const T& input) -> Model {
                if constexpr (std::is_same_v<T, tc_plot_polar_data2d>)
                    return PolarSeries{input};
                else if constexpr (std::is_same_v<T, tc_plot_histogram_data2d>)
                    return HistogramSeries{input};
                else if constexpr (std::is_same_v<T, tc_plot_stem_data2d>)
                    return StemSeries{projection, input};
                else if constexpr (std::is_same_v<T, tc_plot_errorbar_data2d>)
                    return ErrorbarSeries{projection, input};
                else if constexpr (std::is_same_v<T, tc_plot_cross_sections_data2d>)
                    return SectionSeries{projection, input};
                else
                    return ContourSeries{projection, input};
            }, data);
        }

        void apply_style(Model& model, const ScientificStyle2D& style) {
            std::visit([&]<class T>(T& plot) {
                const auto* typed = std::get_if<typename T::Style>(&style);
                if (!typed)
                    throw std::invalid_argument("series style does not match the data type");
                plot.set_style(*typed);
            }, model);
        }

        std::optional<PlotRect2D> visible_rect(const PlotFrame2D& frame) {
            const auto& area = frame.plot_area();
            const auto& clip = frame.clip_rect();
            const float x = std::max(area.x(), clip.x()), y = std::max(area.y(), clip.y());
            const float w = std::min(area.right(), clip.right()) - x;
            const float h = std::min(area.bottom(), clip.bottom()) - y;
            if (w <= 0 || h <= 0)
                return std::nullopt;
            return PlotRect2D{x, y, w, h};
        }

    } // namespace

    struct ScientificSeriesItem2D::State {
        Model model;

        State(PlotProjection2D projection, const ScientificData2D& data, const ScientificStyle2D& style)
            : model(prepare(projection, data)) {
            apply_style(model, style);
        }
    };

    ScientificSeriesItem2D::ScientificSeriesItem2D(PlotProjection2D projection, const ScientificData2D& data,
            const ScientificStyle2D& style, std::shared_ptr<const PolarScale2D> scale)
        : NativeGraphicItem2D(type_name_2d), projection_(projection), scale_(std::move(scale)) {
        if (!scale_ || !projection_.valid())
            throw std::invalid_argument("series requires a live projection and shared axes");
        state_ = std::make_unique<State>(projection_, data, style);
    }
    ScientificSeriesItem2D::~ScientificSeriesItem2D() = default;

    tc_chart_series_kind2d ScientificSeriesItem2D::kind() const {
        return std::visit([](const auto& plot) { return plot.kind; }, state_->model);
    }

    ScientificStyle2D ScientificSeriesItem2D::style() const {
        return std::visit([](const auto& plot) -> ScientificStyle2D { return plot.style; }, state_->model);
    }

    void ScientificSeriesItem2D::set_data(const ScientificData2D& data) {
        if (data.index() != state_->model.index())
            throw std::invalid_argument("cannot change the type of an existing series");
        auto next = std::make_unique<State>(projection_, data, style());
        if (auto* slices = std::get_if<SectionSeries>(&next->model))
            slices->inherit_styles(std::get<SectionSeries>(state_->model));
        state_.swap(next);
    }

    void ScientificSeriesItem2D::set_style(const ScientificStyle2D& style) {
        apply_style(state_->model, style);
    }

    std::optional<PlotRange2D> ScientificSeriesItem2D::data_bounds() const {
        return std::visit([](const auto& plot) { return plot.bounds; }, state_->model);
    }

    tc_plot_color2d ScientificSeriesItem2D::legend_color() const {
        return std::visit([](const auto& plot) { return plot.color(); }, state_->model);
    }

    std::vector<PlotLegendEntry2D> ScientificSeriesItem2D::legend_entries(const std::string& name) const {
        std::vector<PlotLegendEntry2D> entries;
        if (const auto* group = std::get_if<SectionSeries>(&state_->model)) {
            for (const auto& slice : group->slices)
                if (slice.style.visible && !slice.name.empty())
                    entries.push_back({slice.name, slice.style.color});
        } else if (!name.empty()) {
            entries.push_back({name, legend_color()});
        }
        return entries;
    }

    std::optional<tc_plot_scientific_hit2d> ScientificSeriesItem2D::nearest(float x, float y, float max_distance_px) const {
        if (!std::isfinite(max_distance_px) || max_distance_px < 0 || !std::isfinite(x) || !std::isfinite(y))
            throw std::invalid_argument("pixel coordinates and nonnegative search distance must be finite");
        const auto snapshot = projection_.snapshot();
        if (!snapshot)
            return std::nullopt;
        const auto area = visible_rect(snapshot->frame);
        if (!area || !area->contains(x, y))
            return std::nullopt;
        detail::Pick pick{x, y, max_distance_px, std::nullopt};
        std::visit([&](const auto& plot) { plot.nearest(pick, snapshot->frame, *scale_); }, state_->model);
        return pick.best;
    }

    std::span<const tc_plot_histogram_bin2d> ScientificSeriesItem2D::histogram_bins() const {
        return std::get<HistogramSeries>(state_->model).bins;
    }

    std::span<const double> ScientificSeriesItem2D::contour_levels() const {
        return std::get<ContourSeries>(state_->model).levels;
    }

    std::size_t ScientificSeriesItem2D::profile_count() const {
        return std::get<SectionSeries>(state_->model).slices.size();
    }

    PlotProfileView2D ScientificSeriesItem2D::profile(std::size_t index) const {
        const auto& group = std::get<SectionSeries>(state_->model);
        const auto& slice = group.slices.at(index);
        return {slice.profile.coordinate, group.positions, slice.profile.values, slice.name, slice.style};
    }

    void ScientificSeriesItem2D::set_profile(std::size_t index, const char* name, const tc_plot_profile_style2d* style) {
        std::get<SectionSeries>(state_->model).set_profile(index, name, style);
    }

    std::optional<termin::Bounds2f> ScientificSeriesItem2D::local_bounds() const {
        const auto snapshot = projection_.snapshot();
        if (!snapshot || (!tc_graphic_item_handle_is_invalid(handle()) && handle().scene_id != projection_.handle().scene_id))
            return std::nullopt;
        const auto area = visible_rect(snapshot->frame);
        if (!area)
            return std::nullopt;
        return termin::Bounds2f{area->x(), area->y(), area->right(), area->bottom()};
    }

    bool ScientificSeriesItem2D::paint(detail::Paint& context) const {
        const auto snapshot = projection_.snapshot();
        if (!snapshot || (!tc_graphic_item_handle_is_invalid(handle()) && handle().scene_id != projection_.handle().scene_id)) {
            tc::Log::error("ScientificSeriesItem2D rejected a stale or cross-scene projection");
            return false;
        }
        const auto area = visible_rect(snapshot->frame);
        if (!area)
            return true;
        if (!context.push_clip_rect({area->x(), area->y(), area->width(), area->height()}))
            return false;
        bool painted = false;
        bool circular_clip = false;
        try {
            if (const auto* curve = std::get_if<PolarSeries>(&state_->model)) {
                if (auto mask = curve->clip(snapshot->frame, *scale_)) {
                    if (!context.push_clip(std::move(*mask)))
                        throw std::runtime_error("failed to push polar clip");
                    circular_clip = true;
                }
            }
            painted = std::visit([&](auto& plot) { return plot.paint(context, snapshot->frame, *scale_); }, state_->model);
        } catch (const std::exception& e) {
            tc::Log::error("ScientificSeriesItem2D paint failed: %s", e.what());
        }
        const bool circular_popped = !circular_clip || context.pop_clip();
        const bool popped = context.pop_clip();
        return painted && circular_popped && popped;
    }

    bool ScientificSeriesItem2D::hit_test(termin::Vec2f point, float tolerance) const {
        return nearest(point.x, point.y, tolerance).has_value();
    }

    ScientificSeriesItem2D* resolve_scientific_series2d(termin::visual::TcVisualScene& scene, tc_graphic_item_handle handle) {
        auto* item = scene.resolve(handle);
        if (!item || !item->body || std::strcmp(tc_graphic_item_type_name(item), ScientificSeriesItem2D::type_name_2d))
            return nullptr;
        return static_cast<ScientificSeriesItem2D*>(item->body);
    }
} // namespace tcplot

namespace {
    constexpr tc_plot_color2d blue{.27f, .71f, .96f, 1};
    constexpr tc_plot_color2d gold{1, .72f, .27f, 1};
    constexpr tc_plot_color2d gray{.66f, .68f, .71f, 1};
}

extern "C" {

tc_plot_polar_style2d tc_plot_polar_default_style2d(void) {
    return {blue, blue, 2, 0, 0};
}
tc_plot_histogram_style2d tc_plot_histogram_default_style2d(void) {
    return {{.16f, .56f, .86f, .76f}, blue, 1};
}
tc_plot_stem_style2d tc_plot_stem_default_style2d(void) {
    return {0, blue, blue, gray, 1.5f, 6, 1};
}
tc_plot_errorbar_style2d tc_plot_errorbar_default_style2d(void) {
    return {blue, gold, blue, 1.5f, 6, 8, 0};
}
tc_plot_cross_sections_style2d tc_plot_cross_sections_default_style2d(void) {
    return {2};
}
tc_plot_contour_style2d tc_plot_contour_default_style2d(void) {
    return {blue, 1.5f, TC_PLOT_COLORMAP_VIRIDIS_2D, 0, 3};
}

} // extern "C"
