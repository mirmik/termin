cmake_minimum_required(VERSION 3.19)
project(termin_physics_world_mujoco LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    message(FATAL_ERROR "The MuJoCo project module package supports Linux x86-64")
endif()

find_package(termin_physics_world CONFIG REQUIRED)
find_package(termin_modules CONFIG REQUIRED)

set(TERMIN_MUJOCO_ROOT "$ENV{TERMIN_MUJOCO_ROOT}" CACHE PATH "MuJoCo release directory or extracted wheel package")
if(NOT EXISTS "${TERMIN_MUJOCO_ROOT}/include/mujoco/mujoco.h")
    message(FATAL_ERROR "Set TERMIN_MUJOCO_ROOT to a MuJoCo installation containing include/mujoco/mujoco.h")
endif()

# Upstream Linux releases and wheels contain the versioned shared object.
file(GLOB candidates "${TERMIN_MUJOCO_ROOT}/lib/libmujoco.so.*" "${TERMIN_MUJOCO_ROOT}/libmujoco.so.*")
set(mujoco_libraries "")
foreach(candidate IN LISTS candidates)
    get_filename_component(real_path "${candidate}" REALPATH)
    list(APPEND mujoco_libraries "${real_path}")
endforeach()
list(REMOVE_DUPLICATES mujoco_libraries)
list(LENGTH mujoco_libraries library_count)
if(NOT library_count EQUAL 1)
    message(FATAL_ERROR "Expected one versioned MuJoCo shared library under ${TERMIN_MUJOCO_ROOT}")
endif()
list(GET mujoco_libraries 0 mujoco_library)
execute_process(COMMAND "${CMAKE_OBJDUMP}" -p "${mujoco_library}"
                OUTPUT_VARIABLE mujoco_elf COMMAND_ERROR_IS_FATAL ANY)
if(NOT mujoco_elf MATCHES "SONAME[ \t]+(libmujoco\\.so(\\.[0-9]+)*)[\r\n]")
    message(FATAL_ERROR "No MuJoCo SONAME in ${mujoco_library}")
endif()
set(mujoco_soname "${CMAKE_MATCH_1}")

add_library(physics_world_mujoco MODULE src/backend.cpp)
target_compile_features(physics_world_mujoco PRIVATE cxx_std_20)
target_include_directories(physics_world_mujoco PRIVATE "${TERMIN_MUJOCO_ROOT}/include")
target_link_libraries(physics_world_mujoco PRIVATE
    termin_physics_world::termin_physics_world termin_modules::termin_modules "${mujoco_library}")
set_target_properties(physics_world_mujoco PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN TRUE
    INSTALL_RPATH "$ORIGIN"
    INSTALL_RPATH_USE_LINK_PATH FALSE)

# Include the upstream distribution notices alongside the redistributable binary.
set(TERMIN_MUJOCO_LICENSE_DIR "" CACHE PATH "Directory of license notices accompanying libmujoco")
if(TERMIN_MUJOCO_LICENSE_DIR)
    set(mujoco_license_dir "${TERMIN_MUJOCO_LICENSE_DIR}")
elseif(EXISTS "${TERMIN_MUJOCO_ROOT}/LICENSE")
    set(mujoco_license_dir "${TERMIN_MUJOCO_ROOT}")
else()
    string(REPLACE "libmujoco.so." "" mujoco_version "${mujoco_soname}")
    set(mujoco_license_dir "${TERMIN_MUJOCO_ROOT}/../mujoco-${mujoco_version}.dist-info/licenses")
endif()
if(NOT EXISTS "${mujoco_license_dir}/LICENSE")
    message(FATAL_ERROR "Set TERMIN_MUJOCO_LICENSE_DIR to the license directory for the supplied MuJoCo binary")
endif()
get_filename_component(mujoco_license "${mujoco_license_dir}/LICENSE" REALPATH)
install(FILES "${mujoco_license}" DESTINATION lib RENAME LICENSE-mujoco.txt)
set(mujoco_runtime_files "\"${mujoco_soname}\", \"LICENSE-mujoco.txt\"")
if(EXISTS "${mujoco_license_dir}/LICENSES_THIRD_PARTY.md")
    get_filename_component(mujoco_third_party "${mujoco_license_dir}/LICENSES_THIRD_PARTY.md" REALPATH)
    install(FILES "${mujoco_third_party}" DESTINATION lib RENAME LICENSES_THIRD_PARTY-mujoco.md)
    string(APPEND mujoco_runtime_files ", \"LICENSES_THIRD_PARTY-mujoco.md\"")
endif()

configure_file(physics_world_mujoco.module.in physics_world_mujoco.module @ONLY)
install(TARGETS physics_world_mujoco LIBRARY DESTINATION lib)
install(FILES "${mujoco_library}" DESTINATION lib RENAME "${mujoco_soname}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/physics_world_mujoco.module" DESTINATION .)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
