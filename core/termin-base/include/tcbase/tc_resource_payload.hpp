#pragma once

#include <stdexcept>
#include <type_traits>
#include <utility>

#include <tcbase/tc_resource.h>

namespace tc {
    // Both pool slots retain their identity and ownership. The temporary
    // resource takes the previous payload and releases it on last use.
    template <class Resource>
    void exchange_resource_payload(Resource* live, Resource* prepared) {
        static_assert(std::is_trivially_copyable_v<Resource>);
        if (!live || !prepared || live == prepared || !prepared->header.is_loaded) {
            tc_log_error("Invalid resource payload exchange");
            throw std::invalid_argument("Invalid resource payload exchange");
        }
        std::swap(*live, *prepared);
        std::swap(live->header, prepared->header);
        std::swap(live->header.is_loaded, prepared->header.is_loaded);
        std::swap(live->header.name, prepared->header.name);
        ++live->header.version;
        ++prepared->header.version;
    }
}
