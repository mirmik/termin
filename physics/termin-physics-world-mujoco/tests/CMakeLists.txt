find_package(termin_components_physics_fem CONFIG REQUIRED)
find_package(termin_components_collision CONFIG REQUIRED)
find_program(module_validator termin_module_native_validator REQUIRED)
get_filename_component(sdk_bin "${module_validator}" DIRECTORY)
get_filename_component(test_sdk "${sdk_bin}" DIRECTORY)

set(fem_tests "${CMAKE_CURRENT_SOURCE_DIR}/../../../engine/termin-components/termin-components-physics-fem/tests")
add_executable(mujoco_module_test
    "${fem_tests}/test_components.cpp"
    "${fem_tests}/test_floating_robot.cpp"
    "${fem_tests}/fem_test_support.cpp")
target_compile_features(mujoco_module_test PRIVATE cxx_std_20)
target_compile_definitions(mujoco_module_test PRIVATE
    TERMIN_TEST_SDK="${test_sdk}"
    TERMIN_TEST_MUJOCO_PACKAGE="${CMAKE_CURRENT_BINARY_DIR}/project")
target_include_directories(mujoco_module_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../termin-thirdparty/guard")
target_link_libraries(mujoco_module_test PRIVATE
    termin_modules::termin_modules
    termin_components_physics_fem::termin_components_physics_fem
    termin_components_collision::termin_components_collision)
find_program(python_for_install python3 REQUIRED)
add_test(NAME stage_mujoco_module
    COMMAND "${python_for_install}" "${CMAKE_CURRENT_SOURCE_DIR}/../install_package.py"
            "${CMAKE_BINARY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/project")
set_tests_properties(stage_mujoco_module PROPERTIES FIXTURES_SETUP mujoco_project)
add_test(NAME mujoco_package_replacement
    COMMAND "${python_for_install}" "${CMAKE_CURRENT_SOURCE_DIR}/check_install.py" "${CMAKE_BINARY_DIR}")
set_tests_properties(mujoco_package_replacement PROPERTIES FIXTURES_REQUIRED mujoco_project)
add_test(NAME mujoco_module_lifecycle COMMAND mujoco_module_test --test-case "FEM MuJoCo")
set_tests_properties(mujoco_module_lifecycle PROPERTIES FIXTURES_REQUIRED mujoco_project)
