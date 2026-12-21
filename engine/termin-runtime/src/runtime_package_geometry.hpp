#pragma once

#include <cstdint>
#include <string>

#include <termin/runtime/runtime_package.hpp>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_texture_registry.h>

namespace termin::runtime::detail {

    // Prepare private drafts only. The caller owns publication and error reporting.
    // The empty builder is populated only after the entire spec has been validated.
    // Returns the mesh name from the payload (older manifests can omit it).
    std::string prepare_package_mesh(const RuntimePackageReader& reader,
                                     const std::string& path,
                                     const std::string& uuid,
                                     tc_mesh_data_builder* out);

    tc_texture_draft* prepare_package_texture(const RuntimePackageReader& reader,
                                              const std::string& path,
                                              const std::string& uuid,
                                              tc_texture_handle handle,
                                              uint32_t expected);

} // namespace termin::runtime::detail
