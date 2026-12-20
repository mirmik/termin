#pragma once

#include <tgfx2/float16.hpp>

#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace termin::color_grading_detail {

    // Tile blue slices into an RGBA16F atlas. The shader interpolates all
    // three axes with the same precision on every graphics backend.
    struct CubeAtlas {
        int edge = 0;
        int columns = 1;
        int width = 1;
        int height = 1;
        std::vector<uint16_t> pixels = {0, 0, 0, 0};

        static CubeAtlas parse(const std::string& source) {
            CubeAtlas result;
            if (source.empty())
                return result;

            std::istringstream stream(source);
            stream.imbue(std::locale::classic());
            int samples = 0;
            while (stream >> std::ws && stream.peek() != std::char_traits<char>::eof()) {
                const int first = stream.peek();
                if (first == '#') {
                    std::string comment;
                    std::getline(stream, comment);
                    continue;
                }
                if (first >= 'A' && first <= 'Z') {
                    std::string key;
                    stream >> key;
                    if (key == "TITLE") {
                        std::string title;
                        std::getline(stream, title);
                    } else if (key == "DOMAIN_MIN" || key == "DOMAIN_MAX") {
                        const float expected = key == "DOMAIN_MIN" ? 0.0f : 1.0f;
                        float value;
                        for (int i = 0; i < 3; ++i) {
                            if (!(stream >> value) || value != expected)
                                throw std::invalid_argument("only the linear [0,1] LUT domain is supported");
                        }
                    } else if (key == "LUT_3D_SIZE" && !result.edge) {
                        int n;
                        if (!(stream >> n) || n < 2 || n > 128)
                            throw std::invalid_argument("LUT_3D_SIZE must be in [2,128]");
                        result.edge = n;
                        result.columns = static_cast<int>(std::ceil(std::sqrt(n)));
                        result.width = result.columns * n;
                        result.height = ((n + result.columns - 1) / result.columns) * n;
                        result.pixels.resize(result.width * result.height * 4);
                    } else {
                        throw std::invalid_argument("unknown or repeated .cube directive: " + key);
                    }
                    continue;
                }
                const int n = result.edge;
                if (n == 0 || samples >= n * n * n)
                    throw std::invalid_argument("unexpected LUT sample");
                const int blue = samples / (n * n);
                const int x = (blue % result.columns) * n + samples % n;
                const int y = (blue / result.columns) * n + (samples / n) % n;
                const int offset = 4 * (y * result.width + x);
                for (int channel = 0; channel < 3; ++channel) {
                    float value;
                    if (!(stream >> value) || !std::isfinite(value) || std::abs(value) > 65504.0f)
                        throw std::invalid_argument("expected a finite RGB triplet representable in RGBA16F");
                    result.pixels[offset + channel] = tgfx::float_to_half(value);
                }
                ++samples;
            }
            if (!result.edge || samples != result.edge * result.edge * result.edge)
                throw std::invalid_argument("incomplete 3D LUT");
            return result;
        }
    };
} // namespace termin::color_grading_detail
