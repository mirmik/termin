#pragma once

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>

#include <tcbase/tc_uuid.h>
#include <trent/json.h>

namespace termin::prefab::detail {

    inline std::string stable_uuid(std::initializer_list<std::string_view> parts) {
        nos::trent fields;
        fields.init(nos::trent::type::list);
        for (std::string_view part : parts) {
            fields.push_back(std::string(part));
        }
        // This encoding and both hash directions define the persisted v1
        // identity. Preserve them so existing placements keep their IDs.
        std::string bytes = nos::json::dump(fields);
        uint64_t high = tc_compute_runtime_id(bytes.c_str());
        std::reverse(bytes.begin(), bytes.end());
        uint64_t low = tc_compute_runtime_id(bytes.c_str());
        high = (high & UINT64_C(0xffffffffffff0fff)) | UINT64_C(0x8000);
        low = (low & UINT64_C(0x3fffffffffffffff)) | UINT64_C(0x8000000000000000);

        char hex[33];
        std::snprintf(hex, sizeof(hex), "%016" PRIx64 "%016" PRIx64, high, low);
        std::string uuid(hex);
        for (size_t split : {20, 16, 12, 8}) {
            uuid.insert(split, 1, '-');
        }
        return uuid;
    }

    inline std::string child_uuid(std::string_view root, std::string_view asset, std::string_view source) {
        return stable_uuid({"termin.prefab.entity.v1", root, asset, source});
    }

} // namespace termin::prefab::detail
