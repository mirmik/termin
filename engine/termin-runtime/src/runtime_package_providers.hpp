#pragma once

#include <memory>
#include <string>
#include <tcbase/trent/trent.h>
#include <termin/runtime/runtime_package.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_shader_program_handle.hpp>
#include <unordered_map>

namespace termin::runtime::detail {

    bool
    fill_package_material(const nos::trent& spec, TcMaterialEdit& draft, const std::string& name, std::string& error);

    struct PackagePhase {
        std::string path;
        tc_shader_handle handle;
    };
    using PackagePhases = std::unordered_map<std::string, PackagePhase>;
    tc_shader_program_edit* prepare_package_program(const RuntimePackageReader& reader,
                                                    const tc_resource_load_context& context,
                                                    const nos::trent& spec,
                                                    const PackagePhases& phases);

    class PackageProviders {
        struct Impl;
        std::unique_ptr<Impl> impl_;

    public:
        explicit PackageProviders(std::shared_ptr<RuntimePackageReader> reader);
        ~PackageProviders();
        void add(const std::string& type, const std::string& uuid, const std::string& path, tc_handle handle);
        void
        add_phase(const std::string& owner, const std::string& uuid, const std::string& path, tc_shader_handle handle);
        bool has_phases(const std::string& owner) const;
        void start();
    };

} // namespace termin::runtime::detail
