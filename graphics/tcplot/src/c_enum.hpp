#pragma once

#include <cstring>
#include <type_traits>

namespace tcplot::detail {
    // C callers can supply numbers outside an unfixed C++ enum's range.
    // Inspect the representation before any lvalue-to-rvalue conversion.
    template <class Enum>
    auto c_enum_value(const Enum& field) noexcept {
        std::underlying_type_t<Enum> value;
        std::memcpy(&value, &field, sizeof(value));
        return value;
    }
} // namespace tcplot::detail
