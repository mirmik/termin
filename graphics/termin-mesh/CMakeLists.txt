cmake_minimum_required(VERSION 3.16)
project(termin_mesh VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
option(TERMIN_BUILD_PYTHON "Build Python bindings" OFF)
option(TERMIN_MESH_BUILD_SHARED "Build termin-mesh as a shared library" ON)

if(COMMAND termin_require_package)
    termin_require_package(termin_base tcbase::termin_base)
else()
    find_package(termin_base REQUIRED)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../cmake")
include(TerminRpath)

set(TERMIN_MESH_C_SOURCES
    src/tgfx_types.c
    src/resources/tc_mesh.c
    src/resources/tc_mesh_registry.c
    src/resources/tc_primitive_mesh.c
)

set(TERMIN_MESH_CXX_SOURCES
    src/tgfx_mesh_handle.cpp
)

if(TERMIN_MESH_BUILD_SHARED)
    add_library(termin_mesh SHARED ${TERMIN_MESH_C_SOURCES} ${TERMIN_MESH_CXX_SOURCES})
    target_compile_definitions(termin_mesh PRIVATE TGFX_EXPORTS TC_EXPORTS)
else()
    add_library(termin_mesh STATIC ${TERMIN_MESH_C_SOURCES} ${TERMIN_MESH_CXX_SOURCES})
endif()
add_library(tmesh::termin_mesh ALIAS termin_mesh)

if(MSVC)
    target_compile_options(termin_mesh PRIVATE /wd4251 /wd4275)
    set_source_files_properties(
        src/resources/tc_mesh.c
        src/resources/tc_mesh_registry.c
        src/resources/tc_primitive_mesh.c
        PROPERTIES COMPILE_OPTIONS "/experimental:c11atomics"
    )
endif()

target_include_directories(termin_mesh PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(termin_mesh PUBLIC
    tcbase::termin_base
)

set_target_properties(termin_mesh PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 0
)
termin_set_rpath_lib(termin_mesh)

if(TERMIN_BUILD_PYTHON)
    add_subdirectory(python)
endif()

if(TERMIN_BUILD_TESTS)
    enable_testing()

    find_package(Threads REQUIRED)
    add_executable(termin_mesh_versions_test tests/test_mesh_versions.cpp)
    set_target_properties(termin_mesh_versions_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    target_include_directories(termin_mesh_versions_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard)
    target_link_libraries(termin_mesh_versions_test PRIVATE termin_mesh Threads::Threads)
    termin_set_rpath_test(termin_mesh_versions_test)
    add_test(NAME termin_mesh_versions_test COMMAND termin_mesh_versions_test)

    add_executable(termin_mesh_raycast_test
        tests/test_tc_mesh_raycast.c
    )
    set_target_properties(termin_mesh_raycast_test PROPERTIES
        LINKER_LANGUAGE CXX
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_include_directories(termin_mesh_raycast_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_mesh_raycast_test PRIVATE termin_mesh)
    termin_set_rpath_test(termin_mesh_raycast_test)
    add_test(NAME termin_mesh_raycast_test COMMAND termin_mesh_raycast_test)

    add_executable(termin_mesh_surface_edge_test
        tests/test_tc_mesh_surface_edge.c
    )
    set_target_properties(termin_mesh_surface_edge_test PROPERTIES
        LINKER_LANGUAGE CXX
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_include_directories(termin_mesh_surface_edge_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_mesh_surface_edge_test PRIVATE termin_mesh)
    termin_set_rpath_test(termin_mesh_surface_edge_test)
    add_test(NAME termin_mesh_surface_edge_test COMMAND termin_mesh_surface_edge_test)

    add_executable(termin_mesh_bounds_test tests/test_tc_mesh_bounds.c)
    set_target_properties(termin_mesh_bounds_test PROPERTIES
        LINKER_LANGUAGE CXX
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_include_directories(termin_mesh_bounds_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_mesh_bounds_test PRIVATE termin_mesh)
    termin_set_rpath_test(termin_mesh_bounds_test)
    add_test(NAME termin_mesh_bounds_test COMMAND termin_mesh_bounds_test)
endif()

include(GNUInstallDirs)

install(TARGETS termin_mesh
    EXPORT termin_meshTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(DIRECTORY include/tgfx
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(EXPORT termin_meshTargets
    FILE termin_meshTargets.cmake
    NAMESPACE tmesh::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_mesh
)

include(CMakePackageConfigHelpers)

configure_package_config_file(
    cmake/termin_meshConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/termin_meshConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_mesh
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/termin_meshConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/termin_meshConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/termin_meshConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_mesh
)

if(COMMAND termin_label_tests_in_directory)
    termin_label_tests_in_directory("termin-mesh")
endif()
