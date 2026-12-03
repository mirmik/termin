cmake_minimum_required(VERSION 3.16)
project(termin_physics_world LANGUAGES CXX)

include(GNUInstallDirs)
include(GenerateExportHeader)
if(COMMAND termin_require_package)
    termin_require_package(termin_base tcbase::termin_base)
    termin_require_package(termin_robotics termin_robotics::termin_robotics)
else()
    find_package(termin_base CONFIG REQUIRED)
    find_package(termin_robotics CONFIG REQUIRED)
    include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/TerminRpath.cmake)
endif()

add_library(termin_physics_world SHARED src/backend.cpp)
add_library(termin_physics_world::termin_physics_world ALIAS termin_physics_world)
target_compile_features(termin_physics_world PUBLIC cxx_std_20)
target_link_libraries(termin_physics_world PUBLIC tcbase::termin_base termin_robotics::termin_robotics)
target_include_directories(termin_physics_world PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
generate_export_header(termin_physics_world EXPORT_FILE_NAME include/termin/physics_world/export.h)
termin_set_rpath_lib(termin_physics_world)

set(config_dir ${CMAKE_INSTALL_LIBDIR}/cmake/termin_physics_world)
install(TARGETS termin_physics_world EXPORT termin_physics_worldTargets)
install(DIRECTORY include/termin DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/include/termin/physics_world/export.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/termin/physics_world)
install(EXPORT termin_physics_worldTargets NAMESPACE termin_physics_world:: DESTINATION ${config_dir})
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/termin_physics_worldConfig.cmake [=[
include(CMakeFindDependencyMacro)
find_dependency(termin_base CONFIG REQUIRED)
find_dependency(termin_robotics CONFIG REQUIRED)
include("${CMAKE_CURRENT_LIST_DIR}/termin_physics_worldTargets.cmake")
]=])
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/termin_physics_worldConfig.cmake DESTINATION ${config_dir})
