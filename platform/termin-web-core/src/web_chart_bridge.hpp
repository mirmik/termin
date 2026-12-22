#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

#include <tcbase/tc_trent_json.hpp>

namespace termin::web {

    class WebChart2D;
    class WebChart3D;

    WebChart2D* web_chart2d();
    WebChart3D* web_chart3d();
    int report_chart_error(const char* message);

    template <class Operation> int chart_operation(const char* error, Operation operation) {
        try {
            return operation() ? 1 : report_chart_error(error);
        } catch (const std::exception& exception) {
            return report_chart_error(exception.what());
        }
    }

    // Chart options contain scalar settings, labels and RGBA tuples. Large data
    // arrays are always passed separately as typed, borrowed Wasm buffers.
    struct ChartOptions {
        tc::trent_view values;

        explicit ChartOptions(tc::trent_view input)
            : values(input) {
            if (input && !input.is_dict())
                throw std::invalid_argument("expected a chart options object");
        }

        template <class T> void number(const char* key, T& field) const {
            const auto arg = values[key];
            if (!arg)
                return;
            const auto value = arg.as_numer();
            if (!arg.is_numer() || !std::isfinite(value) || std::abs(value) > std::numeric_limits<T>::max())
                throw std::invalid_argument(std::string(key) + " must be a finite number");
            field = static_cast<T>(value);
        }

        void positive_integer(const char* key, uint32_t& field) const {
            const auto arg = values[key];
            if (!arg)
                return;
            if (!arg.is_integer() || arg.as_integer() < 1 || arg.as_integer() > UINT32_MAX)
                throw std::invalid_argument(std::string(key) + " must be a positive integer");
            field = static_cast<uint32_t>(arg.as_integer());
        }

        void flag(const char* key, uint32_t& field) const {
            const auto arg = values[key];
            if (!arg)
                return;
            if (!arg.is_bool())
                throw std::invalid_argument(std::string(key) + " must be a boolean");
            field = arg.as_bool();
        }

        template <class SrgbRgba> void color(const char* key, SrgbRgba& field) const {
            const auto arg = values[key];
            if (!arg)
                return;
            if (!arg.is_list() || (arg.size() != 3 && arg.size() != 4))
                throw std::invalid_argument(std::string(key) + " requires an RGB or RGBA array");
            float rgba[4]{0, 0, 0, 1};
            for (size_t i = 0; i < arg.size(); ++i) {
                const double channel = arg[i].as_numer();
                if (!arg[i].is_numer() || !(channel >= 0 && channel <= 1))
                    throw std::invalid_argument(std::string(key) + " components must be in [0, 1]");
                rgba[i] = static_cast<float>(channel);
            }
            field = {rgba[0], rgba[1], rgba[2], rgba[3]};
        }
    };

} // namespace termin::web
