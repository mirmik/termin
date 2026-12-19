#pragma once

#include <memory>
#include <string>

#include <tcbase/trent/trent.h>
#include <termin/runtime/runtime_package.hpp>

namespace termin::runtime::detail {

    class Package2dAssets {
        struct Catalog;
        std::unique_ptr<Catalog> catalog_;

    public:
        explicit Package2dAssets(std::shared_ptr<RuntimePackageReader> reader);
        ~Package2dAssets();
        void add_texture(const std::string& uuid);
        void declare(const nos::trent& entry);
        void load(const nos::trent& entry);
    };

} // namespace termin::runtime::detail
