#pragma once

#include <stdexcept>
#include <termin_modules/module_cpp_backend.hpp>
#include <termin_modules/module_runtime.hpp>

namespace termin::physics_fem::test {
    struct MujocoTestModule {
        static constexpr auto id = "physics_world_mujoco";
        termin_modules::ModuleRuntime runtime;

        MujocoTestModule() {
            termin_modules::ModuleEnvironment environment;
            environment.sdk_prefix = TERMIN_TEST_SDK;
            runtime.set_environment(environment);
            runtime.register_backend(std::make_shared<termin_modules::CppModuleBackend>());
            if (!runtime.discover(TERMIN_TEST_MUJOCO_PACKAGE) || !runtime.load_module(id)) {
                throw std::runtime_error(runtime.last_error());
            }
        }
    };
}
