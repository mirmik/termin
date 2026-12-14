#pragma once

#include <memory>
#include <string>

#include <tcbase/trent/trent.h>
#include <termin/runtime/runtime_package.hpp>

namespace termin::runtime::detail {

    std::shared_ptr<RuntimePackageResourceKeepalive>
    make_resource_keepalive(const std::shared_ptr<RuntimePackageReader>& reader, bool load_builtin_textures);

    bool publish_standalone_shaders(RuntimePackageResourceKeepalive& keepalive, std::string& error);

    bool load_package_resource(const nos::trent& entry, RuntimePackageResourceKeepalive& keepalive,
                               std::string& error);

} // namespace termin::runtime::detail
