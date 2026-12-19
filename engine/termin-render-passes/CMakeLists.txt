cmake_minimum_required(VERSION 3.16)
project(termin_render_passes VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(TERMIN_RENDER_PASSES_BUILD_SHARED "Build shared library" ON)
option(TERMIN_BUILD_PYTHON "Build Python bindings for termin-render-passes" OFF)
option(TERMIN_RENDER_PASSES_CORE_ONLY
    "Build the portable color/resolve/present pass slice"
    ${TERMIN_PLATFORM_WEB})

if(COMMAND termin_require_package)
    termin_require_package(termin_base tcbase::termin_base)
else()
    find_package(termin_base REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_graphics tgfx::termin_graphics tgfx::termin_graphics2)
else()
    find_package(termin_graphics REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_inspect termin_inspect::termin_inspect)
else()
    find_package(termin_inspect REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_render termin_render::termin_render)
else()
    find_package(termin_render REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_materials termin_materials::termin_materials)
else()
    find_package(termin_materials REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_components_render termin_components_render::termin_components_render)
else()
    find_package(termin_components_render REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_components_mesh termin_components_mesh::termin_components_mesh)
else()
    find_package(termin_components_mesh REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_lighting termin_lighting::termin_lighting)
else()
    find_package(termin_lighting REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(termin_visual_scene termin_visual_scene::termin_visual_scene)
    termin_require_package(
        termin_gui_native
        termin_gui_native::document_renderer)
else()
    find_package(termin_visual_scene REQUIRED)
    find_package(termin_gui_native REQUIRED)
endif()
if(COMMAND termin_require_package)
    termin_require_package(
        termin_components_ui
        termin_components_ui::termin_components_ui)
else()
    find_package(termin_components_ui REQUIRED)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../cmake")
include(TerminRpath)

set(TERMIN_RENDER_PASSES_SOURCES
    src/annotation_pass.cpp
    src/termin_render_passes_version.c
    src/bootstrap.cpp
    src/bloom_pass.cpp
    src/color_pass.cpp
    src/debug_triangle_pass.cpp
    src/debug_geometry_pass.cpp
    src/environment_lighting.cpp
    src/gizmo_types.cpp
    src/grayscale_pass.cpp
    src/ground_grid_pass.cpp
    src/fog_composition_pass.cpp
    src/homogeneous_fog_pass.cpp
    src/atmosphere_field.cpp
    src/atmosphere_pass.cpp
    src/cloud_shadow_pass.cpp
    src/sunlit_atmosphere_pass.cpp
    src/id_pass.cpp
    src/lighting_ubo.cpp
    src/present_pass.cpp
    src/resolve_pass.cpp
    src/shadow_camera.cpp
    src/shadow_pass.cpp
    src/shadow_resource.cpp
    src/sky_visibility.cpp
    src/lightmap.cpp
    src/skybox_pass.cpp
    src/solid_primitive_renderer.cpp
    src/standard_deferred_lighting_pass.cpp
    src/standard_gbuffer_pass.cpp
    src/surface_bake_pass.cpp
    src/tc_picking.c
    src/tonemap_pass.cpp
    src/color_grading_pass.cpp
    src/color_grading_component.cpp
    src/transform_gizmo.cpp
    src/ui_widget_pass.cpp
    src/world2d_pass.cpp
)

if(TERMIN_RENDER_PASSES_CORE_ONLY)
    set(TERMIN_RENDER_PASSES_SOURCES
        src/annotation_pass.cpp
        src/termin_render_passes_version.c
        src/bootstrap_core.cpp
        src/bloom_pass.cpp
        src/color_pass.cpp
        src/environment_lighting.cpp
        src/fog_composition_pass.cpp
        src/homogeneous_fog_pass.cpp
        src/atmosphere_field.cpp
        src/atmosphere_pass.cpp
        src/cloud_shadow_pass.cpp
        src/sunlit_atmosphere_pass.cpp
        src/present_pass.cpp
        src/resolve_pass.cpp
        src/skybox_pass.cpp
        src/tonemap_pass.cpp
        src/color_grading_pass.cpp
        src/color_grading_component.cpp
        src/lighting_ubo.cpp
        src/shadow_camera.cpp
        src/shadow_pass.cpp
        src/shadow_resource.cpp
        src/sky_visibility.cpp
        src/lightmap.cpp
        src/standard_deferred_lighting_pass.cpp
        src/standard_gbuffer_pass.cpp
        src/ui_widget_pass.cpp
        src/world2d_pass.cpp
    )
endif()

set(TERMIN_RENDER_PASSES_HEADERS
    include/termin/render/annotation_pass.hpp
    include/termin/render_passes/export.h
    include/termin/render_passes/termin_render_passes.h
    include/termin/render_passes/version.h
    include/termin/render_passes/bootstrap.hpp
    include/termin/lighting/lighting_ubo.hpp
    include/termin/lighting/lighting_upload.hpp
    include/termin/lighting/environment_lighting.hpp
    include/termin/lighting/shadow.hpp
    include/termin/lighting/sky_visibility.hpp
    include/termin/render/bloom_pass.hpp
    include/termin/render/color_pass.hpp
    include/termin/render/debug_triangle_pass.hpp
    include/termin/render/debug_geometry_pass.hpp
    include/termin/render/grayscale_pass.hpp
    include/termin/render/ground_grid_pass.hpp
    include/termin/render/fog_composition_pass.hpp
    include/termin/render/homogeneous_fog_pass.hpp
    include/termin/render/atmosphere_gpu.hpp
    include/termin/render/atmosphere_pass.hpp
    include/termin/render/cloud_shadow_pass.hpp
    include/termin/render/sunlit_atmosphere_pass.hpp
    include/termin/render/id_pass.hpp
    include/termin/render/present_pass.hpp
    include/termin/render/resolve_pass.hpp
    include/termin/render/shadow_camera.hpp
    include/termin/render/shadow_pass.hpp
    include/termin/render/skybox_pass.hpp
    include/termin/render/standard_deferred_lighting_pass.hpp
    include/termin/render/standard_gbuffer_pass.hpp
    include/termin/render/surface_bake_pass.hpp
    include/termin/render/tonemap_pass.hpp
    include/termin/render/color_grading_pass.hpp
    include/termin/render/color_grading_component.hpp
    include/termin/render/color_grading_settings.hpp
    include/termin/render/ui_widget_pass.hpp
    include/termin/render/world2d_pass.hpp
    include/tc_picking.h
)

if(TERMIN_RENDER_PASSES_BUILD_SHARED)
    add_library(termin_render_passes SHARED
        ${TERMIN_RENDER_PASSES_SOURCES}
        ${TERMIN_RENDER_PASSES_HEADERS}
    )
else()
    add_library(termin_render_passes STATIC
        ${TERMIN_RENDER_PASSES_SOURCES}
        ${TERMIN_RENDER_PASSES_HEADERS}
    )
endif()

if(COMMAND termin_add_alias_if_missing)
    termin_add_alias_if_missing(termin_render_passes::termin_render_passes termin_render_passes)
else()
    add_library(termin_render_passes::termin_render_passes ALIAS termin_render_passes)
endif()

target_include_directories(termin_render_passes
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(termin_render_passes PUBLIC cxx_std_20)
target_link_libraries(termin_render_passes PUBLIC
    termin_visual_scene::termin_visual_scene
    tcbase::termin_base
    tgfx::termin_graphics
    tgfx::termin_graphics2
    termin_inspect::termin_inspect
    termin_render::termin_render
    termin_materials::termin_materials
    termin_components_render::termin_components_render
    termin_components_mesh::termin_components_mesh
    termin_lighting::termin_lighting
    termin_gui_native::document_renderer
    termin_components_ui::termin_components_ui
)
if(TERMIN_RENDER_PASSES_CORE_ONLY)
    target_compile_definitions(termin_render_passes PUBLIC TERMIN_RENDER_PASSES_CORE_ONLY)
endif()
if(EMSCRIPTEN)
    set_property(SOURCE src/ui_widget_pass.cpp APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()
target_compile_definitions(termin_render_passes PRIVATE
    TERMIN_RENDER_PASSES_EXPORTS
    TERMIN_RENDER_EXPORTS
    TC_EXPORTS
)

if(MSVC)
    target_compile_options(termin_render_passes PRIVATE /W3 /wd4251 /wd4275)
    target_compile_definitions(termin_render_passes PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(termin_render_passes PRIVATE -Wall -Wextra)
endif()

set_target_properties(termin_render_passes PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
termin_set_rpath_lib(termin_render_passes)

if(COMMAND termin_enable_unity_build_for)
    termin_enable_unity_build_for(termin_render_passes)
endif()
if(COMMAND termin_enable_pch_for)
    termin_enable_pch_for(termin_render_passes)
endif()

if(TERMIN_BUILD_PYTHON)
    find_package(Python 3.14 COMPONENTS Interpreter Development REQUIRED)
    find_package(nanobind CONFIG REQUIRED)

    nanobind_add_module(_render_passes_native NB_SHARED
        python/render_passes_bindings.cpp
        python/surface_bake_bindings.cpp
    )
    target_link_libraries(_render_passes_native PRIVATE
        termin_render_passes
        termin_inspect::termin_inspect_python
    )
    target_include_directories(_render_passes_native PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    termin_set_rpath_python(_render_passes_native)
    install(TARGETS _render_passes_native DESTINATION lib/python/termin/render_passes)
    install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/python/termin/render_passes/
        DESTINATION lib/python/termin/render_passes
        PATTERN "__pycache__" EXCLUDE
        PATTERN "*.pyc" EXCLUDE
        PATTERN "*.so" EXCLUDE
        PATTERN "lib" EXCLUDE
    )
endif()

if(TERMIN_BUILD_TESTS)
    enable_testing()

    add_executable(termin_render_passes_shadow_resource_contract_test
        tests/test_shadow_resource_contract.cpp
    )
    target_include_directories(
        termin_render_passes_shadow_resource_contract_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
        ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/support
    )
    target_link_libraries(
        termin_render_passes_shadow_resource_contract_test PRIVATE
        termin_render_passes
    )
    set_target_properties(
        termin_render_passes_shadow_resource_contract_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_shadow_resource_contract_test
        COMMAND termin_render_passes_shadow_resource_contract_test
    )

    add_executable(termin_render_passes_shadow_camera_validation_test
        tests/test_shadow_camera_validation.cpp
    )
    target_include_directories(
        termin_render_passes_shadow_camera_validation_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(
        termin_render_passes_shadow_camera_validation_test PRIVATE
        termin_render_passes
    )
    set_target_properties(
        termin_render_passes_shadow_camera_validation_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_shadow_camera_validation_test
        COMMAND termin_render_passes_shadow_camera_validation_test
    )

    add_executable(termin_render_passes_shadow_pass_culling_pixel_smoke
        tests/test_shadow_pass_culling_pixel_smoke.cpp)
    target_link_libraries(termin_render_passes_shadow_pass_culling_pixel_smoke PRIVATE
        termin_render_passes)
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_shadow_pass_culling_pixel_smoke termin_shaderc)
        target_compile_definitions(termin_render_passes_shadow_pass_culling_pixel_smoke PRIVATE
            TERMIN_SHADOW_CULLING_PIXEL_SMOKE_SHADERC="$<TARGET_FILE:termin_shaderc>")
    endif()
    set_target_properties(termin_render_passes_shadow_pass_culling_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    add_test(NAME termin_render_passes_shadow_pass_culling_pixel_smoke
        COMMAND termin_render_passes_shadow_pass_culling_pixel_smoke)
    set_tests_properties(termin_render_passes_shadow_pass_culling_pixel_smoke PROPERTIES
        TIMEOUT 30
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found")
    termin_add_test_labels(termin_render_passes_shadow_pass_culling_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_ui_widget_pass_test
        tests/test_ui_widget_pass.cpp
    )
    target_include_directories(
        termin_render_passes_ui_widget_pass_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(
        termin_render_passes_ui_widget_pass_test PRIVATE
        termin_render_passes
    )
    set_target_properties(
        termin_render_passes_ui_widget_pass_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_ui_widget_pass_test
        COMMAND termin_render_passes_ui_widget_pass_test
    )

    add_executable(termin_render_passes_ui_widget_pass_pixel_smoke
        tests/test_ui_widget_pass_pixel_smoke.cpp
    )
    target_link_libraries(
        termin_render_passes_ui_widget_pass_pixel_smoke PRIVATE
        termin_render_passes
    )
    target_compile_definitions(termin_render_passes_ui_widget_pass_pixel_smoke PRIVATE
        TERMIN_RENDER_PASSES_REPOSITORY_ROOT="${CMAKE_SOURCE_DIR}"
    )
    if(TARGET termin_shaderc)
        add_dependencies(
            termin_render_passes_ui_widget_pass_pixel_smoke
            termin_shaderc)
    endif()
    set_target_properties(
        termin_render_passes_ui_widget_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_ui_widget_pass_pixel_smoke
        COMMAND termin_render_passes_ui_widget_pass_pixel_smoke
    )
    set_tests_properties(
        termin_render_passes_ui_widget_pass_pixel_smoke PROPERTIES
        TIMEOUT 20
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(
        termin_render_passes_ui_widget_pass_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_builtin_shader_sources_test
        tests/test_builtin_shader_sources.cpp
    )
target_include_directories(termin_render_passes_builtin_shader_sources_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_render_passes_builtin_shader_sources_test PRIVATE
        termin_render_passes
    )
    target_compile_definitions(termin_render_passes_builtin_shader_sources_test PRIVATE
        TERMIN_RENDER_PASSES_REPOSITORY_ROOT="${CMAKE_SOURCE_DIR}"
    )
    set_target_properties(termin_render_passes_builtin_shader_sources_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_builtin_shader_sources_test
        COMMAND termin_render_passes_builtin_shader_sources_test
    )

    add_executable(termin_render_passes_picking_test
        tests/test_picking.c
    )
    target_include_directories(termin_render_passes_picking_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_render_passes_picking_test PRIVATE
        termin_render_passes
    )
    set_target_properties(termin_render_passes_picking_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_picking_test
        COMMAND termin_render_passes_picking_test
    )

    add_executable(termin_render_passes_debug_triangle_pixel_smoke
        tests/test_debug_triangle_pixel_smoke.cpp
    )
    target_include_directories(termin_render_passes_debug_triangle_pixel_smoke PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_render_passes_debug_triangle_pixel_smoke PRIVATE
        termin_render_passes
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_debug_triangle_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_debug_triangle_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_debug_triangle_pixel_smoke
        COMMAND termin_render_passes_debug_triangle_pixel_smoke
    )
    set_tests_properties(termin_render_passes_debug_triangle_pixel_smoke PROPERTIES
        TIMEOUT 20
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_debug_triangle_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_debug_geometry_pass_pixel_smoke
        tests/test_debug_geometry_pass_pixel_smoke.cpp
    )
    target_link_libraries(termin_render_passes_debug_geometry_pass_pixel_smoke PRIVATE
        termin_render_passes
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_debug_geometry_pass_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_debug_geometry_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_debug_geometry_pass_pixel_smoke
        COMMAND termin_render_passes_debug_geometry_pass_pixel_smoke
    )
    set_tests_properties(termin_render_passes_debug_geometry_pass_pixel_smoke PROPERTIES
        TIMEOUT 20
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_debug_geometry_pass_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_world2d_pass_pixel_smoke
        tests/test_world2d_pass_pixel_smoke.cpp
    )
    target_link_libraries(termin_render_passes_world2d_pass_pixel_smoke PRIVATE
        termin_render_passes
        termin_components_render
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_world2d_pass_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_world2d_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_world2d_pass_pixel_smoke
        COMMAND termin_render_passes_world2d_pass_pixel_smoke
    )
    set_tests_properties(termin_render_passes_world2d_pass_pixel_smoke PROPERTIES
        TIMEOUT 20
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_world2d_pass_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_color_pass_pixel_smoke
        tests/test_color_pass_pixel_smoke.cpp
    )
    target_include_directories(termin_render_passes_color_pass_pixel_smoke PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_render_passes_color_pass_pixel_smoke PRIVATE
        termin_render_passes
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_color_pass_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_color_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_color_pass_pixel_smoke
        COMMAND termin_render_passes_color_pass_pixel_smoke
    )
    set_tests_properties(termin_render_passes_color_pass_pixel_smoke PROPERTIES
        # A cold Mesa 26.2 lavapipe cache takes ~30 s to compile all
        # forward shadow and lighting variants on a two-core runner.
        TIMEOUT 90
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_color_pass_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_standard_surface_forward_test
        tests/test_standard_surface_forward.cpp
    )
    target_include_directories(
        termin_render_passes_standard_surface_forward_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(
        termin_render_passes_standard_surface_forward_test PRIVATE
        termin_render_passes
    )
    if(TARGET termin_shaderc)
        add_dependencies(
            termin_render_passes_standard_surface_forward_test
            termin_shaderc)
        target_compile_definitions(
            termin_render_passes_standard_surface_forward_test PRIVATE
            TERMIN_STANDARD_SURFACE_FORWARD_TEST_SHADERC="$<TARGET_FILE:termin_shaderc>")
    endif()
    set_target_properties(
        termin_render_passes_standard_surface_forward_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_standard_surface_forward_test
        COMMAND termin_render_passes_standard_surface_forward_test
    )

    add_executable(termin_render_passes_standard_gbuffer_pass_pixel_smoke
        tests/test_standard_gbuffer_pass_pixel_smoke.cpp
    )
    target_link_libraries(
        termin_render_passes_standard_gbuffer_pass_pixel_smoke PRIVATE
        termin_render_passes
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_standard_gbuffer_pass_pixel_smoke termin_shaderc)
        target_compile_definitions(
            termin_render_passes_standard_gbuffer_pass_pixel_smoke PRIVATE
            TERMIN_STANDARD_GBUFFER_PIXEL_SMOKE_SHADERC="$<TARGET_FILE:termin_shaderc>")
    endif()
    set_target_properties(
        termin_render_passes_standard_gbuffer_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_standard_gbuffer_pass_pixel_smoke
        COMMAND termin_render_passes_standard_gbuffer_pass_pixel_smoke
    )
    set_tests_properties(
        termin_render_passes_standard_gbuffer_pass_pixel_smoke PROPERTIES
        TIMEOUT 30
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(
        termin_render_passes_standard_gbuffer_pass_pixel_smoke
        "termin:capability:vulkan")

    if(NOT TERMIN_RENDER_PASSES_CORE_ONLY AND TARGET termin_shaderc)
        add_executable(termin_render_passes_surface_bake_pixel_smoke tests/test_surface_bake_pass_pixel_smoke.cpp)
        target_link_libraries(termin_render_passes_surface_bake_pixel_smoke PRIVATE termin_render_passes)
        add_dependencies(termin_render_passes_surface_bake_pixel_smoke termin_shaderc)
        target_compile_definitions(termin_render_passes_surface_bake_pixel_smoke PRIVATE
            TERMIN_SURFACE_BAKE_SMOKE_SHADERC="$<TARGET_FILE:termin_shaderc>")
        set_target_properties(termin_render_passes_surface_bake_pixel_smoke PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
        add_test(NAME termin_render_passes_surface_bake_pixel_smoke COMMAND termin_render_passes_surface_bake_pixel_smoke)
        set_tests_properties(termin_render_passes_surface_bake_pixel_smoke PROPERTIES
            TIMEOUT 30
            SKIP_REGULAR_EXPRESSION
                "Vulkan backend not compiled|Failed to create Vulkan instance|No Vulkan-capable GPU found|slangc not found|points to missing slangc")
        termin_add_test_labels(termin_render_passes_surface_bake_pixel_smoke "termin:capability:vulkan")
    endif()

    add_executable(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke
        tests/test_standard_deferred_lighting_pass_pixel_smoke.cpp
    )
    target_link_libraries(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PRIVATE termin_render_passes)
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke termin_shaderc)
        target_compile_definitions(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PRIVATE
            TERMIN_STANDARD_DEFERRED_LIGHTING_PIXEL_SMOKE_SHADERC="$<TARGET_FILE:termin_shaderc>")
    endif()
    set_target_properties(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    add_test(NAME termin_render_passes_standard_deferred_lighting_pass_pixel_smoke
        COMMAND termin_render_passes_standard_deferred_lighting_pass_pixel_smoke)
    set_tests_properties(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PROPERTIES
        TIMEOUT 30
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found")
    termin_add_test_labels(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke "termin:capability:vulkan")
    if(TGFX2_ENABLE_OPENGL AND TERMIN_ENABLE_SDL)
        include(TerminSDL2)
        termin_configure_sdl2()
        if(SDL2_FOUND)
            target_compile_definitions(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PRIVATE
                TERMIN_DEFERRED_SMOKE_SDL)
            target_include_directories(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PRIVATE
                ${SDL2_INCLUDE_DIRS})
            target_link_libraries(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke PRIVATE
                ${SDL2_LIBRARIES})
            termin_copy_sdl2_runtime(termin_render_passes_standard_deferred_lighting_pass_pixel_smoke)
            if(TERMIN_BUILD_WINDOW_TESTS)
                add_test(NAME termin_render_passes_standard_deferred_lighting_pass_opengl_pixel_smoke
                    COMMAND termin_render_passes_standard_deferred_lighting_pass_pixel_smoke --opengl)
                termin_set_test_build_target(termin_render_passes_standard_deferred_lighting_pass_opengl_pixel_smoke
                    termin_render_passes_standard_deferred_lighting_pass_pixel_smoke)
                set_tests_properties(termin_render_passes_standard_deferred_lighting_pass_opengl_pixel_smoke PROPERTIES
                    TIMEOUT 30 SKIP_REGULAR_EXPRESSION "Window creation failed")
                termin_add_test_labels(termin_render_passes_standard_deferred_lighting_pass_opengl_pixel_smoke
                    "termin:capability:window" "termin:capability:opengl")
            endif()
        endif()
    endif()
    if(TGFX2_ENABLE_D3D11)
        add_test(NAME termin_render_passes_standard_deferred_lighting_pass_d3d11_pixel_smoke
            COMMAND termin_render_passes_standard_deferred_lighting_pass_pixel_smoke --d3d11)
        termin_set_test_build_target(termin_render_passes_standard_deferred_lighting_pass_d3d11_pixel_smoke
            termin_render_passes_standard_deferred_lighting_pass_pixel_smoke)
        set_tests_properties(termin_render_passes_standard_deferred_lighting_pass_d3d11_pixel_smoke PROPERTIES
            TIMEOUT 30)
        termin_add_test_labels(termin_render_passes_standard_deferred_lighting_pass_d3d11_pixel_smoke
            "termin:capability:d3d11")
    endif()

    if(TARGET termin_shaderc)
        add_executable(termin_render_passes_atmosphere_pixel_smoke tests/test_atmosphere_pixel_smoke.cpp)
        target_link_libraries(termin_render_passes_atmosphere_pixel_smoke PRIVATE termin_render_passes)
        add_dependencies(termin_render_passes_atmosphere_pixel_smoke termin_shaderc)
        target_compile_definitions(termin_render_passes_atmosphere_pixel_smoke PRIVATE
            TERMIN_ATMOSPHERE_SHADERC="$<TARGET_FILE:termin_shaderc>")
        set_target_properties(termin_render_passes_atmosphere_pixel_smoke PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
        add_test(NAME termin_render_passes_atmosphere_pixel_smoke COMMAND termin_render_passes_atmosphere_pixel_smoke)
        set_tests_properties(termin_render_passes_atmosphere_pixel_smoke PROPERTIES
            TIMEOUT 30
            SKIP_REGULAR_EXPRESSION
                "Vulkan backend not compiled|Failed to create Vulkan instance|No Vulkan-capable GPU found")
        termin_add_test_labels(termin_render_passes_atmosphere_pixel_smoke "termin:capability:vulkan")

        add_executable(termin_render_passes_color_grading_pixel_smoke tests/test_color_grading_pixel_smoke.cpp)
        target_link_libraries(termin_render_passes_color_grading_pixel_smoke PRIVATE termin_render_passes)
        add_dependencies(termin_render_passes_color_grading_pixel_smoke termin_shaderc)
        target_compile_definitions(termin_render_passes_color_grading_pixel_smoke PRIVATE
            TERMIN_COLOR_GRADING_SHADERC="$<TARGET_FILE:termin_shaderc>")
        set_target_properties(termin_render_passes_color_grading_pixel_smoke PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
        add_test(NAME termin_render_passes_color_grading_pixel_smoke COMMAND termin_render_passes_color_grading_pixel_smoke)
        set_tests_properties(termin_render_passes_color_grading_pixel_smoke PROPERTIES
            TIMEOUT 30
            SKIP_REGULAR_EXPRESSION
                "Vulkan backend not compiled|Failed to create Vulkan instance|No Vulkan-capable GPU found")
        termin_add_test_labels(termin_render_passes_color_grading_pixel_smoke "termin:capability:vulkan")
    endif()

    add_executable(termin_render_passes_bloom_pass_pixel_smoke
        tests/test_bloom_pass_pixel_smoke.cpp
    )
    target_link_libraries(termin_render_passes_bloom_pass_pixel_smoke PRIVATE
        termin_render_passes
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_bloom_pass_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_bloom_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_bloom_pass_pixel_smoke
        COMMAND termin_render_passes_bloom_pass_pixel_smoke
    )
    set_tests_properties(termin_render_passes_bloom_pass_pixel_smoke PROPERTIES
        TIMEOUT 20
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_bloom_pass_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_id_pass_line_pixel_smoke
        tests/test_id_pass_line_pixel_smoke.cpp
    )
    target_include_directories(termin_render_passes_id_pass_line_pixel_smoke PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_compile_definitions(termin_render_passes_id_pass_line_pixel_smoke PRIVATE
        TERMIN_RENDER_PASSES_TEST_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/recastnavigation/RecastDemo/Bin/DroidSans.ttf"
    )
    target_link_libraries(termin_render_passes_id_pass_line_pixel_smoke PRIVATE
        termin_bootstrap::termin_bootstrap
        termin_render_passes
        termin_components_render
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_id_pass_line_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_id_pass_line_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_id_pass_line_pixel_smoke
        COMMAND termin_render_passes_id_pass_line_pixel_smoke
    )
    set_tests_properties(termin_render_passes_id_pass_line_pixel_smoke PROPERTIES
        TIMEOUT 20
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_id_pass_line_pixel_smoke
        "termin:capability:vulkan")

    add_executable(termin_render_passes_foliage_auxiliary_pass_pixel_smoke
        tests/test_foliage_auxiliary_pass_pixel_smoke.cpp
    )
    target_include_directories(termin_render_passes_foliage_auxiliary_pass_pixel_smoke PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../termin-thirdparty/guard
    )
    target_link_libraries(termin_render_passes_foliage_auxiliary_pass_pixel_smoke PRIVATE
        termin_bootstrap::termin_bootstrap
        termin_render_passes
        termin_components_render
        termin_components_foliage
    )
    if(TARGET termin_shaderc)
        add_dependencies(termin_render_passes_foliage_auxiliary_pass_pixel_smoke termin_shaderc)
    endif()
    set_target_properties(termin_render_passes_foliage_auxiliary_pass_pixel_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME termin_render_passes_foliage_auxiliary_pass_pixel_smoke
        COMMAND termin_render_passes_foliage_auxiliary_pass_pixel_smoke
    )
    set_tests_properties(termin_render_passes_foliage_auxiliary_pass_pixel_smoke PROPERTIES
        TIMEOUT 30
        SKIP_REGULAR_EXPRESSION
            "Vulkan backend not compiled|Failed to create Vulkan device: Failed to create Vulkan instance|Failed to create Vulkan device: No Vulkan-capable GPU found"
    )
    termin_add_test_labels(termin_render_passes_foliage_auxiliary_pass_pixel_smoke
        "termin:capability:vulkan")
endif()

install(TARGETS termin_render_passes
    EXPORT termin_render_passesTargets
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/ DESTINATION include)

termin_label_tests_in_directory("termin-render-passes")

install(EXPORT termin_render_passesTargets
    FILE termin_render_passesTargets.cmake
    NAMESPACE termin_render_passes::
    DESTINATION lib/cmake/termin_render_passes
)

include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/termin_render_passesConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/termin_render_passesConfig.cmake
    INSTALL_DESTINATION lib/cmake/termin_render_passes
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/termin_render_passesConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/termin_render_passesConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/termin_render_passesConfigVersion.cmake
    DESTINATION lib/cmake/termin_render_passes
)
