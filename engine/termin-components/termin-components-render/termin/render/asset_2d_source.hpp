#pragma once

#include <functional>
#include <memory>

namespace termin {
    namespace detail {
        template <class Asset, class Handle> class Asset2dRegistry;
    }

    // Keeping the source alive publishes its UUID. get() resolves this specific
    // declaration even when a second package has since published the same UUID.
    template <class Handle> struct Asset2dSource {
        virtual ~Asset2dSource() = default;
        virtual Handle get() = 0;
    };

} // namespace termin
