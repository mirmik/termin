#pragma once

#include <bit>
#include <cstdint>

namespace tgfx {

    inline float half_to_float(uint16_t half) {
        const uint32_t sign = static_cast<uint32_t>(half & 0x8000u) << 16u;
        uint32_t exponent = (half >> 10u) & 0x1fu;
        uint32_t mantissa = half & 0x03ffu;
        uint32_t bits = 0;

        if (exponent == 0) {
            if (mantissa == 0) {
                bits = sign;
            } else {
                int shift = 0;
                while ((mantissa & 0x0400u) == 0) {
                    mantissa <<= 1u;
                    ++shift;
                }
                mantissa &= 0x03ffu;
                const uint32_t float_exponent = static_cast<uint32_t>(127 - 14 - shift);
                bits = sign | (float_exponent << 23u) | (mantissa << 13u);
            }
        } else if (exponent == 0x1fu) {
            bits = sign | 0x7f800000u | (mantissa << 13u);
        } else {
            exponent += 127u - 15u;
            bits = sign | (exponent << 23u) | (mantissa << 13u);
        }
        return std::bit_cast<float>(bits);
    }

    inline uint16_t float_to_half(float value) {
        const uint32_t bits = std::bit_cast<uint32_t>(value);
        const uint32_t sign = (bits >> 16u) & 0x8000u;
        const uint32_t exponent = (bits >> 23u) & 0xffu;
        uint32_t mantissa = bits & 0x007fffffu;

        if (exponent == 0xffu) {
            return static_cast<uint16_t>(sign | (mantissa ? 0x7e00u : 0x7c00u));
        }

        const int half_exponent = static_cast<int>(exponent) - 127 + 15;
        if (half_exponent >= 0x1f) {
            return static_cast<uint16_t>(sign | 0x7c00u);
        }
        if (half_exponent <= 0) {
            if (half_exponent < -10) {
                return static_cast<uint16_t>(sign);
            }
            mantissa |= 0x00800000u;
            const uint32_t shift = static_cast<uint32_t>(14 - half_exponent);
            uint32_t rounded = mantissa >> shift;
            const uint32_t remainder = mantissa & ((1u << shift) - 1u);
            const uint32_t halfway = 1u << (shift - 1u);
            if (remainder > halfway || (remainder == halfway && (rounded & 1u))) {
                ++rounded;
            }
            return static_cast<uint16_t>(sign | rounded);
        }

        uint32_t rounded_mantissa = mantissa >> 13u;
        const uint32_t remainder = mantissa & 0x1fffu;
        if (remainder > 0x1000u || (remainder == 0x1000u && (rounded_mantissa & 1u))) {
            ++rounded_mantissa;
            if (rounded_mantissa == 0x0400u) {
                rounded_mantissa = 0;
                if (half_exponent + 1 >= 0x1f) {
                    return static_cast<uint16_t>(sign | 0x7c00u);
                }
                return static_cast<uint16_t>(sign | (static_cast<uint32_t>(half_exponent + 1) << 10u));
            }
        }
        return static_cast<uint16_t>(sign | (static_cast<uint32_t>(half_exponent) << 10u) | rounded_mantissa);
    }

} // namespace tgfx
