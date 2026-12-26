cmake_minimum_required(VERSION 3.16)
project(termin_components_animation VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(TERMIN_BUILD_PYTHON "Build Python binding for AnimationPlayer" OFF)

if(COMMAND termin_require_package)
    termin_require_package(termin_base tcbase::termin_base)
else()
    find_package(termin_base REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_scene termin_scene::termin_scene)
else()
    find_package(termin_scene REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_inspect termin_inspect::termin_inspect)
else()
    find_package(termin_inspect REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_skeleton termin_skeleton::termin_skeleton)
else()
    find_package(termin_skeleton REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_animation termin_animation::termin_animation)
else()
    find_package(termin_animation REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_components_skeleton termin_components_skeleton::termin_components_skeleton)
else()
    find_package(termin_components_skeleton REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_components_mesh termin_components_mesh::termin_components_mesh)
else()
    find_package(termin_components_mesh REQUIRED)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../cmake")
include(TerminRpath)

add_library(termin_components_animation SHARED
    src/components_bootstrap.cpp
    src/animation_player.cpp
)
add_library(termin_components_animation::termin_components_animation ALIAS termin_components_animation)
target_compile_definitions(termin_components_animation PRIVATE TERMIN_COMPONENTS_ANIMATION_EXPORTS)
termin_set_rpath_lib(termin_components_animation)

set_target_properties(termin_components_animation PROPERTIES
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

if(MSVC)
    target_compile_options(termin_components_animation PRIVATE /wd4251 /wd4275)
endif()

target_include_directories(termin_components_animation PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(termin_components_animation PUBLIC
    tcbase::termin_base
    termin_scene::termin_scene
    termin_inspect::termin_inspect
    termin_skeleton::termin_skeleton
    termin_animation::termin_animation
    termin_components_skeleton::termin_components_skeleton
    PRIVATE termin_components_mesh::termin_components_mesh
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS termin_components_animation
    EXPORT termin_components_animationTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(DIRECTORY include/termin
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(TERMIN_BUILD_PYTHON)
    if(NOT Python_EXECUTABLE)
        if(WIN32)
            set(Python_EXECUTABLE "python")
        else()
            set(Python_EXECUTABLE "python3")
        endif()
    endif()

    find_package(Python 3.14 COMPONENTS Interpreter Development REQUIRED)
    find_package(nanobind CONFIG REQUIRED)

    nanobind_add_module(_components_animation_native NB_SHARED
        cpp/bindings/animation_component_module.cpp
    )
    target_include_directories(_components_animation_native PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_LIST_DIR}/../../termin-components/termin-components-skeleton/include
        ${CMAKE_CURRENT_LIST_DIR}/../../termin-scene/include
    )
    target_link_libraries(_components_animation_native PRIVATE
        termin_components_animation
        termin_inspect::termin_inspect_python
    )
    termin_set_rpath_python(_components_animation_native)

    set(_py_dest lib/python/termin/animation_components)
    if(TERMIN_COMPONENTS_ANIMATION_PYTHON_PREFIX)
        set(_py_dest ${TERMIN_COMPONENTS_ANIMATION_PYTHON_PREFIX}/animation_components)
    endif()
    install(TARGETS _components_animation_native DESTINATION ${_py_dest})
endif()

install(EXPORT termin_components_animationTargets
    FILE termin_components_animationTargets.cmake
    NAMESPACE termin_components_animation::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_components_animation
)

configure_package_config_file(
    cmake/termin_components_animationConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/termin_components_animationConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_components_animation
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/termin_components_animationConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/termin_components_animationConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/termin_components_animationConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/termin_components_animation
)
