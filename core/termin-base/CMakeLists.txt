cmake_minimum_required(VERSION 3.16)
project(termin_base VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
option(TERMIN_BASE_BUILD_SHARED "Build termin-base as a shared library" ON)

# termin_base library (tc_log + trent + settings + tc_value_trent)
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
set(TERMIN_BASE_SOURCES
    src/file_lock.cpp
    src/tc_log.c
    src/tc_profiler.c
    src/tc_tensor.c
    src/tc_value.c
    src/tc_pool.c
    src/tc_event.c
    src/tc_resource.c
    src/tc_resource_load.c
    src/resource_load_scope.cpp
    src/tc_resource_map.c
    src/tc_resource_store.c
    src/tc_string.c
    src/tc_uuid.c
    src/tc_version.c
    src/trent/trent.cpp
    src/trent/trent_path.cpp
    src/trent/string_ext.cpp
    src/trent/json.cpp
    src/trent/yaml.cpp
    src/settings.cpp
    src/tc_value_trent.cpp
    src/screen_ray.cpp
    src/orbit_camera.cpp
    src/color.cpp
)
if(TERMIN_BASE_BUILD_SHARED)
    add_library(termin_base SHARED ${TERMIN_BASE_SOURCES})
    target_compile_definitions(termin_base PRIVATE TCBASE_EXPORTS TC_EXPORTS)
else()
    add_library(termin_base STATIC ${TERMIN_BASE_SOURCES})
endif()
find_package(Threads REQUIRED)
target_link_libraries(termin_base PRIVATE Threads::Threads)
if(WIN32)
    target_link_libraries(termin_base PRIVATE bcrypt)
endif()
if(COMMAND termin_add_alias_if_missing)
    termin_add_alias_if_missing(tcbase::termin_base termin_base)
endif()

target_include_directories(termin_base PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/tcbase/trent>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/tcbase>
    $<INSTALL_INTERFACE:include>
    $<INSTALL_INTERFACE:include/tcbase/trent>
    $<INSTALL_INTERFACE:include/tcbase>
)

if(MSVC)
    set_source_files_properties(src/tc_log.c PROPERTIES
        COMPILE_OPTIONS "/experimental:c11atomics"
    )
endif()

# Python bindings
option(TERMIN_BUILD_PYTHON "Build Python bindings" OFF)

if(TERMIN_BUILD_PYTHON)
    add_subdirectory(python)
endif()

if(TERMIN_BUILD_TESTS)
    enable_testing()

    if(NOT EMSCRIPTEN)
        add_executable(termin_base_file_lock_test tests/test_file_lock.cpp)
        target_include_directories(termin_base_file_lock_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
        )
        target_link_libraries(termin_base_file_lock_test PRIVATE termin_base Threads::Threads)
        add_test(NAME termin_base_file_lock_test COMMAND termin_base_file_lock_test)
        set_tests_properties(termin_base_file_lock_test PROPERTIES TIMEOUT 15)
    endif()

    add_executable(termin_base_value_test tests/test_tc_value.c)
    set_target_properties(termin_base_value_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_value_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_value_test PRIVATE termin_base)
    if(UNIX AND NOT APPLE)
        target_link_libraries(termin_base_value_test PRIVATE m)
    endif()

    add_test(NAME termin_base_value_test COMMAND termin_base_value_test)

    add_executable(termin_base_trent_test tests/test_tc_trent.cpp)
    target_include_directories(termin_base_trent_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_trent_test PRIVATE termin_base)
    add_test(NAME termin_base_trent_test COMMAND termin_base_trent_test)

    add_executable(termin_base_string_test tests/test_tc_string.c)
    set_target_properties(termin_base_string_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_string_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_string_test PRIVATE termin_base)
    add_test(NAME termin_base_string_test COMMAND termin_base_string_test)

    add_executable(termin_base_event_test tests/test_tc_event.c)
    set_target_properties(termin_base_event_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_event_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_event_test PRIVATE termin_base)
    add_test(NAME termin_base_event_test COMMAND termin_base_event_test)

    add_executable(termin_base_resource_map_test tests/test_tc_resource_map.c)
    set_target_properties(termin_base_resource_map_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_resource_map_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_resource_map_test PRIVATE termin_base)
    add_test(NAME termin_base_resource_map_test COMMAND termin_base_resource_map_test)

    add_executable(termin_base_resource_test tests/test_tc_resource.c)
    set_target_properties(termin_base_resource_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_resource_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_resource_test PRIVATE termin_base)
    add_test(NAME termin_base_resource_test COMMAND termin_base_resource_test)

    add_executable(termin_base_sha256_test tests/test_sha256.cpp)
    target_link_libraries(termin_base_sha256_test PRIVATE termin_base)
    add_test(NAME termin_base_sha256_test COMMAND termin_base_sha256_test)

    add_executable(termin_base_resource_store_test tests/test_resource_store.cpp)
    target_include_directories(termin_base_resource_store_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_resource_store_test PRIVATE termin_base Threads::Threads)
    add_test(NAME termin_base_resource_store_test COMMAND termin_base_resource_store_test)

    add_executable(termin_base_resource_load_test tests/test_resource_load.cpp)
    target_include_directories(termin_base_resource_load_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_resource_load_test PRIVATE termin_base Threads::Threads)
    add_test(NAME termin_base_resource_load_test COMMAND termin_base_resource_load_test)
    set_tests_properties(termin_base_resource_test termin_base_resource_store_test termin_base_resource_load_test
        PROPERTIES TIMEOUT 30)

    add_executable(termin_base_pool_test tests/test_tc_pool.c)
    set_target_properties(termin_base_pool_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_pool_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_pool_test PRIVATE termin_base)
    add_test(NAME termin_base_pool_test COMMAND termin_base_pool_test)

    add_executable(termin_base_tensor_test tests/test_tc_tensor.c)
    set_target_properties(termin_base_tensor_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_tensor_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_tensor_test PRIVATE termin_base)
    add_test(NAME termin_base_tensor_test COMMAND termin_base_tensor_test)

    add_executable(termin_base_orbit_camera_test tests/test_orbit_camera.cpp)
    target_include_directories(termin_base_orbit_camera_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_orbit_camera_test PRIVATE termin_base)
    add_test(NAME termin_base_orbit_camera_test COMMAND termin_base_orbit_camera_test)

    add_executable(termin_base_screen_ray_test tests/test_screen_ray.cpp)
    target_include_directories(termin_base_screen_ray_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_screen_ray_test PRIVATE termin_base)
    add_test(NAME termin_base_screen_ray_test COMMAND termin_base_screen_ray_test)

    add_executable(termin_base_geometry_test tests/test_geometry.cpp)
    target_include_directories(termin_base_geometry_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_geometry_test PRIVATE termin_base)
    add_test(NAME termin_base_geometry_test COMMAND termin_base_geometry_test)

    add_executable(termin_base_color_test tests/test_color.cpp)
    target_include_directories(termin_base_color_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_color_test PRIVATE termin_base)
    add_test(NAME termin_base_color_test COMMAND termin_base_color_test)

    add_executable(termin_base_c_color_test tests/test_tc_color.c)
    set_target_properties(termin_base_c_color_test PROPERTIES LINKER_LANGUAGE CXX)
    target_link_libraries(termin_base_c_color_test PRIVATE termin_base)
    add_test(NAME termin_base_c_color_test COMMAND termin_base_c_color_test)

    add_executable(termin_base_affine2_c_test tests/test_tc_affine2.c)
    set_target_properties(termin_base_affine2_c_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_affine2_c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_affine2_c_test PRIVATE termin_base)
    add_test(NAME termin_base_affine2_c_test COMMAND termin_base_affine2_c_test)

    add_executable(termin_base_affine3_c_test tests/test_tc_affine3.c)
    set_target_properties(termin_base_affine3_c_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_affine3_c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_affine3_c_test PRIVATE termin_base)
    add_test(NAME termin_base_affine3_c_test COMMAND termin_base_affine3_c_test)

    add_executable(termin_base_vec3f_c_test tests/test_tc_vec3f.c)
    set_target_properties(termin_base_vec3f_c_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_vec3f_c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_vec3f_c_test PRIVATE termin_base)
    add_test(NAME termin_base_vec3f_c_test COMMAND termin_base_vec3f_c_test)

    add_executable(termin_base_vec4_c_test tests/test_tc_vec4.c)
    set_target_properties(termin_base_vec4_c_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_vec4_c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_vec4_c_test PRIVATE termin_base)
    add_test(NAME termin_base_vec4_c_test COMMAND termin_base_vec4_c_test)

    add_executable(termin_base_quat_c_test tests/test_tc_quat.c)
    set_target_properties(termin_base_quat_c_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_quat_c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_quat_c_test PRIVATE termin_base)
    add_test(NAME termin_base_quat_c_test COMMAND termin_base_quat_c_test)

    add_executable(termin_base_screw3_c_test tests/test_tc_screw3.c)
    set_target_properties(termin_base_screw3_c_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_screw3_c_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_screw3_c_test PRIVATE termin_base)
    add_test(NAME termin_base_screw3_c_test COMMAND termin_base_screw3_c_test)

    add_executable(termin_base_profiler_test tests/test_tc_profiler.c)
    set_target_properties(termin_base_profiler_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_profiler_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_profiler_test PRIVATE termin_base)
    add_test(NAME termin_base_profiler_test COMMAND termin_base_profiler_test)

    add_executable(termin_base_log_test tests/test_tc_log.c)
    set_target_properties(termin_base_log_test PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(termin_base_log_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_log_test PRIVATE termin_base)
    add_test(NAME termin_base_log_test COMMAND termin_base_log_test)

    add_executable(termin_base_log_wakeup_test tests/test_log_wakeup.cpp)
    target_include_directories(termin_base_log_wakeup_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_base_log_wakeup_test PRIVATE termin_base Threads::Threads)
    add_test(NAME termin_base_log_wakeup_test COMMAND termin_base_log_wakeup_test)
endif()

# Install
include(GNUInstallDirs)

install(TARGETS termin_base
    EXPORT termin_baseTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(DIRECTORY include/tcbase
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(DIRECTORY include/termin
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(DIRECTORY include/geom
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(FILES
    include/tc_profiler.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# CMake config for find_package
install(EXPORT termin_baseTargets
    FILE termin_baseTargets.cmake
    NAMESPACE tcbase::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_base
)

include(CMakePackageConfigHelpers)

configure_package_config_file(
    cmake/termin_baseConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/termin_baseConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_base
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/termin_baseConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/termin_baseConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/termin_baseConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_base
)

termin_label_tests_in_directory("termin-base")
