cmake_minimum_required(VERSION 3.16)
project(termin_physics_world_mujoco LANGUAGES CXX)

include(GNUInstallDirs)
include(GenerateExportHeader)
if(COMMAND termin_require_package)
    termin_require_package(termin_physics_world termin_physics_world::termin_physics_world)
else()
    find_package(termin_physics_world CONFIG REQUIRED)
    include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/TerminRpath.cmake)
endif()

set(TERMIN_MUJOCO_ROOT "" CACHE PATH "Directory of an existing MuJoCo installation")
if(NOT TERMIN_MUJOCO_ROOT)
    set(TERMIN_MUJOCO_ROOT "$ENV{TERMIN_MUJOCO_ROOT}")
endif()
find_package(mujoco CONFIG QUIET HINTS "${TERMIN_MUJOCO_ROOT}" NO_DEFAULT_PATH)
if(NOT TARGET mujoco::mujoco)
    find_path(mujoco_include NAMES mujoco/mujoco.h PATHS "${TERMIN_MUJOCO_ROOT}" PATH_SUFFIXES include NO_DEFAULT_PATH)
    find_library(mujoco_library NAMES mujoco PATHS "${TERMIN_MUJOCO_ROOT}" PATH_SUFFIXES lib NO_DEFAULT_PATH)
    if(UNIX AND NOT APPLE AND NOT mujoco_library)
        # Python wheels include the versioned shared object and C headers.
        file(GLOB mujoco_versioned "${TERMIN_MUJOCO_ROOT}/libmujoco.so.*" "${TERMIN_MUJOCO_ROOT}/lib/libmujoco.so.*")
        list(SORT mujoco_versioned COMPARE NATURAL ORDER DESCENDING)
        if(mujoco_versioned)
            list(GET mujoco_versioned 0 mujoco_library)
        endif()
    endif()
    if(NOT mujoco_include OR NOT mujoco_library)
        message(FATAL_ERROR "MuJoCo headers or library missing under TERMIN_MUJOCO_ROOT=${TERMIN_MUJOCO_ROOT}")
    endif()
    add_library(mujoco::mujoco UNKNOWN IMPORTED)
    set_target_properties(mujoco::mujoco PROPERTIES
        IMPORTED_LOCATION "${mujoco_library}"
        INTERFACE_INCLUDE_DIRECTORIES "${mujoco_include}")
endif()

add_library(termin_physics_world_mujoco SHARED src/backend.cpp)
add_library(termin_physics_world_mujoco::termin_physics_world_mujoco ALIAS termin_physics_world_mujoco)
target_compile_features(termin_physics_world_mujoco PRIVATE cxx_std_20)
target_link_libraries(termin_physics_world_mujoco PRIVATE termin_physics_world::termin_physics_world mujoco::mujoco)
target_include_directories(termin_physics_world_mujoco PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
generate_export_header(termin_physics_world_mujoco EXPORT_FILE_NAME include/termin/physics_world_mujoco/export.h)
termin_set_rpath_lib(termin_physics_world_mujoco)
# Keep the external installation discoverable for this opt-in SDK build.
set_property(TARGET termin_physics_world_mujoco PROPERTY INSTALL_RPATH_USE_LINK_PATH TRUE)

set(config_dir ${CMAKE_INSTALL_LIBDIR}/cmake/termin_physics_world_mujoco)
install(TARGETS termin_physics_world_mujoco EXPORT termin_physics_world_mujocoTargets)
install(DIRECTORY include/termin DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/include/termin/physics_world_mujoco/export.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/termin/physics_world_mujoco)
install(EXPORT termin_physics_world_mujocoTargets NAMESPACE termin_physics_world_mujoco:: DESTINATION ${config_dir})
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/termin_physics_world_mujocoConfig.cmake [=[
include("${CMAKE_CURRENT_LIST_DIR}/termin_physics_world_mujocoTargets.cmake")
]=])
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/termin_physics_world_mujocoConfig.cmake DESTINATION ${config_dir})
