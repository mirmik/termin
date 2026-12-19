#pragma once

#include <cstdint>
#include <string>

#include <tcbase/trent/trent.h>
#include <termin/runtime/runtime_package.hpp>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_texture_registry.h>

namespace termin::runtime::detail {

    // Prepare private drafts only. The caller owns publication and error reporting.
    // The empty builder is populated only after the entire spec has been validated.
    void prepare_package_mesh(const nos::trent& spec, tc_mesh_data_builder* out);

    tc_texture_draft* prepare_package_texture(const RuntimePackageReader& reader,
                                              const std::string& path,
                                              const std::string& uuid,
                                              tc_texture_handle handle,
                                              uint32_t expected);

} // namespace termin::runtime::detail
