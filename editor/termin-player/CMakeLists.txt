cmake_minimum_required(VERSION 3.16)
project(termin_player LANGUAGES CXX)

include(GNUInstallDirs)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
include(TerminRpath)
include(TerminPython)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    set(OPTIMIZE_FLAGS /O2 /fp:precise)
else()
    set(OPTIMIZE_FLAGS -O3)
endif()

set(_termin_player_has_sdl OFF)
if(TARGET termin_display_window)
    set(_termin_player_has_sdl ON)
endif()

if(TARGET termin_modules_python AND _termin_player_has_sdl)
    termin_require_canonical_python(Interpreter Development)
    if(NOT TARGET termin_python_host::termin_python_host)
        find_package(termin_python_host REQUIRED)
    endif()
    add_library(termin_player_session STATIC src/player_session.cpp)
    target_link_libraries(termin_player_session PUBLIC
        termin_engine::termin_engine
        termin_display::window
        termin_render::termin_render
    )
    find_package(Python 3.14 COMPONENTS Interpreter Development.Module REQUIRED)
    find_package(nanobind CONFIG REQUIRED)
    nanobind_add_module(_player_native NB_SHARED src/player_bindings.cpp)
    target_link_libraries(_player_native PRIVATE termin_player_session)
    termin_set_rpath_python(_player_native)
    install(TARGETS _player_native DESTINATION lib/python/termin/player)

    add_executable(termin_player
        src/app/termin_player.cpp
        src/player_runtime_host.cpp
    )
    target_compile_features(termin_player PRIVATE cxx_std_20)
    target_include_directories(termin_player PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${Python_INCLUDE_DIRS}
    )
    target_link_libraries(termin_player PRIVATE
        termin_player_session
        Python::Python
        termin_python_host::termin_python_host
        termin_bootstrap::termin_bootstrap
        termin_profiler_remote::termin_profiler_remote
        termin_runtime::termin_runtime
        tgfx::termin_graphics2
        termin_display::termin_display
        termin_display::window
        termin_engine::termin_engine
        termin_render::termin_render
        termin_render_passes::termin_render_passes
        termin_collision::termin_collision
        termin_components_mesh::termin_components_mesh
        termin_components_collision::termin_components_collision
        termin_components_kinematic::termin_components_kinematic
        termin_components_render::termin_components_render
        termin_components_skeleton::termin_components_skeleton
        termin_modules::termin_modules
        termin_modules_python
    )
    if(NOT WIN32 AND NOT APPLE)
        target_link_options(termin_player PRIVATE
            "LINKER:--no-as-needed"
        )
    endif()
    target_compile_options(termin_player PRIVATE $<$<CONFIG:Release>:${OPTIMIZE_FLAGS}>)
    set_target_properties(termin_player PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
    )
    if(WIN32)
        set_target_properties(termin_player PROPERTIES WIN32_EXECUTABLE FALSE)
    endif()
    install(TARGETS termin_player RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    if(COMMAND termin_set_rpath_relocatable_tool)
        termin_set_rpath_relocatable_tool(termin_player)
    endif()
elseif(NOT TARGET termin_modules_python)
    message(STATUS "termin_player disabled because termin_modules_python target is unavailable")
else()
    message(STATUS "termin_player disabled because termin_display was built without SDL")
endif()

if(TERMIN_BUILD_TESTS)
    enable_testing()
    add_executable(termin_player_session_test tests/native/test_player_session.cpp)
    target_include_directories(termin_player_session_test PRIVATE
        src ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard)
    target_link_libraries(termin_player_session_test PRIVATE termin_engine::termin_engine)
    set_target_properties(termin_player_session_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    add_test(NAME termin_player_session_test COMMAND termin_player_session_test)
endif()

termin_label_tests_in_directory("termin-player")
