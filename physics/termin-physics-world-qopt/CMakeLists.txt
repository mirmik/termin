cmake_minimum_required(VERSION 3.16)
project(termin_physics_world_qopt LANGUAGES CXX)

include(GNUInstallDirs)
include(GenerateExportHeader)
if(COMMAND termin_require_package)
    termin_require_package(termin_physics_qopt termin_physics_qopt::termin_physics_qopt)
    termin_require_package(termin_physics_world termin_physics_world::termin_physics_world)
else()
    find_package(termin_physics_qopt CONFIG REQUIRED)
    find_package(termin_physics_world CONFIG REQUIRED)
    include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/TerminRpath.cmake)
endif()

add_library(termin_physics_world_qopt SHARED src/backend.cpp)
add_library(termin_physics_world_qopt::termin_physics_world_qopt ALIAS termin_physics_world_qopt)
target_compile_features(termin_physics_world_qopt PRIVATE cxx_std_20)
target_link_libraries(termin_physics_world_qopt PRIVATE
    termin_physics_world::termin_physics_world termin_physics_qopt::termin_physics_qopt)
target_include_directories(termin_physics_world_qopt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
generate_export_header(termin_physics_world_qopt EXPORT_FILE_NAME include/termin/physics_world_qopt/export.h)
termin_set_rpath_lib(termin_physics_world_qopt)

set(config_dir ${CMAKE_INSTALL_LIBDIR}/cmake/termin_physics_world_qopt)
install(TARGETS termin_physics_world_qopt EXPORT termin_physics_world_qoptTargets)
install(DIRECTORY include/termin DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/include/termin/physics_world_qopt/export.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/termin/physics_world_qopt)
install(EXPORT termin_physics_world_qoptTargets NAMESPACE termin_physics_world_qopt:: DESTINATION ${config_dir})
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/termin_physics_world_qoptConfig.cmake [=[
include("${CMAKE_CURRENT_LIST_DIR}/termin_physics_world_qoptTargets.cmake")
]=])
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/termin_physics_world_qoptConfig.cmake DESTINATION ${config_dir})
