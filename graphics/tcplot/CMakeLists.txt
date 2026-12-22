cmake_minimum_required(VERSION 3.16)
project(tcplot VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(TERMIN_BUILD_PYTHON "Build Python bindings" OFF)

if(COMMAND termin_require_package)
    termin_require_package(termin_base tcbase::termin_base)
else()
    find_package(termin_base REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_mesh tmesh::termin_mesh)
else()
    find_package(termin_mesh REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_graphics tgfx::termin_graphics tgfx::termin_graphics2)
else()
    find_package(termin_graphics REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(
        termin_visual_scene
        termin_visual_scene::termin_visual_scene)
else()
    find_package(termin_visual_scene REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(
        termin_render_core
        termin_render_core::termin_render_core)
else()
    find_package(termin_render_core REQUIRED)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../cmake")
include(TerminRpath)

# --- tcplot core library ---
#
# Retained 2D and 3D charts, scene items, and rendering through tgfx2.
set(TCPLOT_SOURCES
    src/styles.cpp
    src/axes.cpp
    src/scientific_data.cpp
    src/contours.cpp
    src/polar_plot.cpp
    src/discrete_series2d.cpp
    src/field_series2d.cpp
    src/scientific_series2d.cpp
    src/orbit_camera.cpp
    src/plot_data.cpp
    src/plot_frame2d.cpp
    src/plot_projection2d.cpp
    src/plot_grid_item2d.cpp
    src/plot_series_item2d.cpp
    src/plot_heatmap_item2d.cpp
    src/plot_layout2d.cpp
    src/chart_interaction2d.cpp
    src/plot_annotations2d.cpp
    src/retained_chart2d.cpp
    src/retained_chart2d_api.cpp
    src/retained_multi_chart2d.cpp
    src/retained_scene_renderer2d.cpp
    src/retained_chart3d.cpp
    src/plot_scene3d_chart_chrome.cpp
    src/plot_scene3d_render_pipeline.cpp
    src/plot_scene3d_render_item_encoder.cpp
    src/gpu_host.cpp
)

if(EMSCRIPTEN)
    # The Wasm linker pulls only the chart and renderer objects used by the host.
    add_library(tcplot STATIC ${TCPLOT_SOURCES})
    target_compile_options(tcplot PRIVATE -fexceptions)
else()
    add_library(tcplot SHARED ${TCPLOT_SOURCES})
endif()
add_library(tcplot::tcplot ALIAS tcplot)

if(COMMAND termin_enable_pch_for)
    termin_enable_pch_for(tcplot)
endif()

target_compile_definitions(tcplot PRIVATE TCPLOT_EXPORTS)

if(MSVC)
    # Suppress STL-in-dllexport noise: harmless with same CRT across libs.
    target_compile_options(tcplot PRIVATE /wd4251 /wd4275)
endif()

target_include_directories(tcplot PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(tcplot PUBLIC
    tcbase::termin_base
    tmesh::termin_mesh
    tgfx::termin_graphics2
    termin_visual_scene::termin_visual_scene
    termin_render_core::termin_render_core
)

set_target_properties(tcplot PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 0
)
termin_set_rpath_lib(tcplot)

# --- Python bindings (optional, Phase D) ---
if(TERMIN_BUILD_PYTHON)
    add_subdirectory(python)
endif()

if(TERMIN_BUILD_TESTS)
    enable_testing()
    add_executable(tcplot_scientific_data_test tests/test_scientific_data.cpp)
    target_link_libraries(tcplot_scientific_data_test PRIVATE tcplot)
    termin_set_rpath_test(tcplot_scientific_data_test)
    add_test(NAME tcplot_scientific_data_test COMMAND tcplot_scientific_data_test)

    add_executable(tcplot_plot_frame2d_test
        tests/test_plot_frame2d.cpp)
    target_link_libraries(tcplot_plot_frame2d_test PRIVATE
        tcplot)
    termin_set_rpath_test(tcplot_plot_frame2d_test)
    add_test(NAME tcplot_plot_frame2d_test
        COMMAND tcplot_plot_frame2d_test)

    add_executable(tcplot_plot_projection2d_test
        tests/test_plot_projection2d.cpp)
    target_link_libraries(tcplot_plot_projection2d_test PRIVATE
        tcplot)
    termin_set_rpath_test(tcplot_plot_projection2d_test)
    add_test(NAME tcplot_plot_projection2d_test
        COMMAND tcplot_plot_projection2d_test)

    add_executable(tcplot_plot_grid_item2d_test
        tests/test_plot_grid_item2d.cpp)
    target_link_libraries(tcplot_plot_grid_item2d_test PRIVATE
        tcplot)
    termin_set_rpath_test(tcplot_plot_grid_item2d_test)
    add_test(NAME tcplot_plot_grid_item2d_test
        COMMAND tcplot_plot_grid_item2d_test)

    add_executable(tcplot_plot_series_item2d_test
        tests/test_plot_series_item2d.cpp)
    target_link_libraries(tcplot_plot_series_item2d_test PRIVATE
        tcplot)
    termin_set_rpath_test(tcplot_plot_series_item2d_test)
    add_test(NAME tcplot_plot_series_item2d_test
        COMMAND tcplot_plot_series_item2d_test)

    function(tcplot_add_render_test target prefix)
        add_executable(${target} ${ARGN})
        target_link_libraries(${target} PRIVATE tcplot)
        target_compile_definitions(${target} PRIVATE
            TCPLOT_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf")
        termin_set_rpath_test(${target})
        add_test(NAME ${target} COMMAND ${target})
        if(NOT TARGET termin_shaderc)
            return()
        endif()
        add_dependencies(${target} termin_shaderc)
        foreach(backend IN ITEMS d3d11 vulkan)
            if((backend STREQUAL "d3d11" AND TGFX2_ENABLE_D3D11) OR
               (backend STREQUAL "vulkan" AND TGFX2_ENABLE_VULKAN))
                set(test_name ${prefix}_${backend}_test)
                add_test(NAME ${test_name} COMMAND ${target} --${backend})
                set_tests_properties(${test_name} PROPERTIES
                    SKIP_RETURN_CODE 77 TIMEOUT 30
                    ENVIRONMENT "TERMIN_SHADERC=$<TARGET_FILE:termin_shaderc>;TERMIN_BUILTIN_SHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../termin-graphics/resources/builtin_shaders")
                termin_add_test_labels(${test_name} "termin:capability:${backend}")
                termin_set_test_build_target(${test_name} ${target})
            endif()
        endforeach()
    endfunction()

    tcplot_add_render_test(tcplot_plot_heatmap_item2d_test tcplot_plot_heatmap
        tests/c_enum_inputs.c tests/test_plot_heatmap_item2d.cpp)
    tcplot_add_render_test(tcplot_plot_segments2d_test tcplot_plot_segments2d
        tests/test_plot_segments2d.cpp)
    tcplot_add_render_test(tcplot_scientific_chart2d_test tcplot_scientific_chart2d
        tests/test_scientific_chart2d.cpp)

    add_executable(tcplot_retained_chart2d_layout_test
        tests/test_retained_chart2d_layout.cpp)
    target_link_libraries(tcplot_retained_chart2d_layout_test PRIVATE tcplot)
    target_compile_definitions(tcplot_retained_chart2d_layout_test PRIVATE
        TCPLOT_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf")
    termin_set_rpath_test(tcplot_retained_chart2d_layout_test)
    foreach(backend IN ITEMS d3d11 vulkan)
        if((backend STREQUAL "d3d11" AND TGFX2_ENABLE_D3D11) OR
           (backend STREQUAL "vulkan" AND TGFX2_ENABLE_VULKAN))
            add_test(NAME tcplot_retained_chart2d_layout_${backend}_test
                COMMAND tcplot_retained_chart2d_layout_test --${backend})
            set_tests_properties(tcplot_retained_chart2d_layout_${backend}_test PROPERTIES
                SKIP_RETURN_CODE 77 TIMEOUT 30)
            termin_add_test_labels(tcplot_retained_chart2d_layout_${backend}_test "termin:capability:${backend}")
            termin_set_test_build_target(tcplot_retained_chart2d_layout_${backend}_test tcplot_retained_chart2d_layout_test)
        endif()
    endforeach()

    add_executable(tcplot_plot_layout2d_test
        tests/test_plot_layout2d.cpp)
    target_link_libraries(tcplot_plot_layout2d_test PRIVATE
        tcplot)
    target_compile_definitions(tcplot_plot_layout2d_test PRIVATE
        TCPLOT_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf"
        TCPLOT_TEST_FONT_ALT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Contrib/imgui/misc/fonts/Roboto-Medium.ttf")
    termin_set_rpath_test(tcplot_plot_layout2d_test)
    add_test(NAME tcplot_plot_layout2d_test
        COMMAND tcplot_plot_layout2d_test)

    add_executable(tcplot_plot_annotations2d_test
        tests/test_plot_annotations2d.cpp)
    target_link_libraries(tcplot_plot_annotations2d_test PRIVATE
        tcplot)
    termin_set_rpath_test(tcplot_plot_annotations2d_test)
    add_test(NAME tcplot_plot_annotations2d_test
        COMMAND tcplot_plot_annotations2d_test)

    if(TARGET termin_shaderc)
        add_executable(tcplot_plot_series_performance_test
            tests/test_plot_series_performance.cpp)
        target_link_libraries(tcplot_plot_series_performance_test PRIVATE
            tcplot)
        target_compile_definitions(tcplot_plot_series_performance_test PRIVATE
            TCPLOT_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf")
        add_dependencies(tcplot_plot_series_performance_test termin_shaderc)
        termin_set_rpath_test(tcplot_plot_series_performance_test)
        add_test(NAME tcplot_plot_series_performance_test
            COMMAND tcplot_plot_series_performance_test)
        set_tests_properties(tcplot_plot_series_performance_test PROPERTIES
            SKIP_RETURN_CODE 77
            TIMEOUT 30
            ENVIRONMENT
                "TERMIN_SHADERC=$<TARGET_FILE:termin_shaderc>;TERMIN_BUILTIN_SHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../termin-graphics/resources/builtin_shaders")
        termin_add_test_labels(
            tcplot_plot_series_performance_test
            "termin:capability:vulkan")

        add_executable(tcplot_plot_marker_offscreen_test
            tests/test_plot_marker_offscreen.cpp)
        target_link_libraries(tcplot_plot_marker_offscreen_test PRIVATE
            tcplot)
        target_compile_definitions(tcplot_plot_marker_offscreen_test PRIVATE
            TCPLOT_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf")
        add_dependencies(tcplot_plot_marker_offscreen_test termin_shaderc)
        termin_set_rpath_test(tcplot_plot_marker_offscreen_test)
        add_test(NAME tcplot_plot_marker_offscreen_test
            COMMAND tcplot_plot_marker_offscreen_test)
        set_tests_properties(tcplot_plot_marker_offscreen_test PROPERTIES
            SKIP_RETURN_CODE 77
            TIMEOUT 20
            ENVIRONMENT
                "TERMIN_SHADERC=$<TARGET_FILE:termin_shaderc>;TERMIN_BUILTIN_SHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../termin-graphics/resources/builtin_shaders")
        termin_add_test_labels(
            tcplot_plot_marker_offscreen_test
            "termin:capability:vulkan")

        add_executable(tcplot_retained_chart3d_test
            tests/c_enum_inputs.c
            tests/test_retained_chart3d.cpp
            tests/test_spherical_chart3d.cpp
            tests/test_scientific_chart3d.cpp
            tests/test_retained_chart2d_colors.cpp)
        target_link_libraries(tcplot_retained_chart3d_test PRIVATE
            tcplot)
        if(TGFX2_ENABLE_VULKAN)
            find_package(Vulkan REQUIRED)
            target_compile_definitions(tcplot_retained_chart3d_test PRIVATE TGFX2_HAS_VULKAN)
            target_link_libraries(tcplot_retained_chart3d_test PRIVATE Vulkan::Vulkan)
        endif()
        target_compile_definitions(tcplot_retained_chart3d_test PRIVATE
            TCPLOT_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf")
        add_dependencies(tcplot_retained_chart3d_test termin_shaderc)
        termin_set_rpath_test(tcplot_retained_chart3d_test)
        add_test(NAME tcplot_retained_chart3d_cpu_test
            COMMAND tcplot_retained_chart3d_test --cpu-only)
        set_tests_properties(tcplot_retained_chart3d_cpu_test PROPERTIES
            TIMEOUT 30)
        termin_add_test_labels(
            tcplot_retained_chart3d_cpu_test
            "termin:capability:host")
        termin_set_test_build_target(
            tcplot_retained_chart3d_cpu_test
            tcplot_retained_chart3d_test)
        if(TGFX2_ENABLE_D3D11)
            add_test(NAME tcplot_spherical_chart3d_d3d11_test
                COMMAND tcplot_retained_chart3d_test --spherical-d3d11)
            set_tests_properties(tcplot_spherical_chart3d_d3d11_test PROPERTIES
                TIMEOUT 30
                ENVIRONMENT
                    "TERMIN_SHADERC=$<TARGET_FILE:termin_shaderc>;TERMIN_BUILTIN_SHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../termin-graphics/resources/builtin_shaders")
            termin_add_test_labels(
                tcplot_spherical_chart3d_d3d11_test
                "termin:capability:d3d11")
            termin_set_test_build_target(
                tcplot_spherical_chart3d_d3d11_test
                tcplot_retained_chart3d_test)
        endif()
        add_test(NAME tcplot_retained_chart3d_test
            COMMAND tcplot_retained_chart3d_test)
        set_tests_properties(tcplot_retained_chart3d_test PROPERTIES
            SKIP_RETURN_CODE 77
            TIMEOUT 30
            ENVIRONMENT
                "TERMIN_SHADERC=$<TARGET_FILE:termin_shaderc>;TERMIN_BUILTIN_SHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../termin-graphics/resources/builtin_shaders")
        termin_add_test_labels(
            tcplot_retained_chart3d_test
            "termin:capability:vulkan")
    endif()
endif()

# --- Install ---
include(GNUInstallDirs)

install(TARGETS tcplot
    EXPORT tcplotTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(DIRECTORY include/tcplot
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(EXPORT tcplotTargets
    FILE tcplotTargets.cmake
    NAMESPACE tcplot::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tcplot
)

include(CMakePackageConfigHelpers)

configure_package_config_file(
    cmake/tcplotConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/tcplotConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tcplot
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/tcplotConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/tcplotConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/tcplotConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tcplot
)

if(COMMAND termin_label_tests_in_directory)
    termin_label_tests_in_directory("tcplot")
endif()
