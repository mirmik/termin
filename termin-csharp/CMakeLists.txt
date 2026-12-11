cmake_minimum_required(VERSION 3.16)
project(termin_csharp LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(GNUInstallDirs)

option(TERMIN_CSHARP_BUILD_NATIVE "Build native SWIG bridge for C# bindings" ON)
option(TERMIN_CSHARP_BUILD_MANAGED "Build managed C# projects with dotnet" OFF)
option(TERMIN_CSHARP_BUILD_TESTS "Build Termin.Test project with dotnet" OFF)
if(WIN32)
    set(_termin_csharp_build_wpf_default ON)
else()
    set(_termin_csharp_build_wpf_default OFF)
endif()
option(TERMIN_CSHARP_BUILD_WPF "Build Windows-only Termin.Wpf managed project with dotnet" ${_termin_csharp_build_wpf_default})
set(TERMIN_CSHARP_PROFILE "full" CACHE STRING "C# SDK profile: full or plot-d3d11")
set_property(CACHE TERMIN_CSHARP_PROFILE PROPERTY STRINGS full plot-d3d11)

if(NOT TERMIN_CSHARP_PROFILE STREQUAL "full" AND NOT TERMIN_CSHARP_PROFILE STREQUAL "plot-d3d11")
    message(FATAL_ERROR "Unsupported TERMIN_CSHARP_PROFILE='${TERMIN_CSHARP_PROFILE}'. Expected 'full' or 'plot-d3d11'.")
endif()
if(TERMIN_CSHARP_BUILD_WPF AND NOT WIN32)
    message(FATAL_ERROR "TERMIN_CSHARP_BUILD_WPF requires Windows/.NET WindowsDesktop SDK. Disable it on non-Windows hosts.")
endif()
if(WIN32)
    set(TERMIN_CSHARP_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Termin.Native/runtimes/win-x64/native")
else()
    set(TERMIN_CSHARP_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Termin.Native/runtimes/linux-x64/native")
endif()

file(MAKE_DIRECTORY "${TERMIN_CSHARP_RUNTIME_DIR}")
set(_termin_csharp_generated_dir "${CMAKE_CURRENT_SOURCE_DIR}/Termin.Native/Generated")
set(_termin_csharp_generated_profile_file
    "${_termin_csharp_generated_dir}/TerminCsharpGeneratedProfile.props")
file(MAKE_DIRECTORY "${_termin_csharp_generated_dir}")

# Migrate the former flat SWIG output so the managed project sees one wrapper set.
if(TERMIN_CSHARP_BUILD_NATIVE AND EXISTS "${_termin_csharp_generated_dir}/terminPINVOKE.cs")
    file(GLOB _legacy_swig_files
        "${_termin_csharp_generated_dir}/*.cs"
        "${_termin_csharp_generated_dir}/*CSHARP_wrap.cxx"
        "${_termin_csharp_generated_dir}/*CSHARP_wrap.h")
    file(REMOVE ${_legacy_swig_files})
endif()
if(TERMIN_CSHARP_BUILD_NATIVE)
    find_package(SWIG REQUIRED COMPONENTS csharp)
    set(UseSWIG_MODULE_VERSION 2)
    include(UseSWIG)

    function(termin_csharp_require_package package_name)
        if(COMMAND termin_require_package)
            termin_require_package(${ARGV})
        else()
            find_package(${package_name} REQUIRED)
        endif()
    endfunction()

    message(STATUS "termin-csharp: profile=${TERMIN_CSHARP_PROFILE}")

    termin_csharp_require_package(termin_mesh tmesh::termin_mesh)
    termin_csharp_require_package(termin_graphics tgfx::termin_graphics tgfx::termin_graphics2)
    termin_csharp_require_package(termin_visual_scene termin_visual_scene::termin_visual_scene)
    termin_csharp_require_package(tcplot tcplot::tcplot)
    termin_csharp_require_package(termin_gui_native termin_gui_native::termin_gui_native termin_gui_native::document_renderer)
    if(NOT TARGET termin_nodegraph::ui)
        find_package(termin_nodegraph CONFIG REQUIRED COMPONENTS ui)
    endif()

    if(TERMIN_CSHARP_PROFILE STREQUAL "full")
        termin_csharp_require_package(termin_bootstrap termin_bootstrap::termin_bootstrap)
        termin_csharp_require_package(termin_materials termin_materials::termin_materials)
        termin_csharp_require_package(termin_scene termin_scene::termin_scene)
        termin_csharp_require_package(termin_collision termin_collision::termin_collision)
        termin_csharp_require_package(termin_components_collision termin_components_collision::termin_components_collision)
        termin_csharp_require_package(termin_components_mesh termin_components_mesh::termin_components_mesh)
        termin_csharp_require_package(termin_components_kinematic termin_components_kinematic::termin_components_kinematic)

        # These component DLLs are pulled in transitively by the engine/render stack
        # and can appear in termin.dll's import table, so they must be copied next to it.
        termin_csharp_require_package(termin_components_render termin_components_render::termin_components_render)
        termin_csharp_require_package(termin_components_skeleton termin_components_skeleton::termin_components_skeleton)
        termin_csharp_require_package(termin_components_foliage termin_components_foliage::termin_components_foliage)

        termin_csharp_require_package(termin_engine termin_engine::termin_engine)
        termin_csharp_require_package(termin_display termin_display::termin_display)
        termin_csharp_require_package(termin_animation termin_animation::termin_animation)
        termin_csharp_require_package(termin_skeleton termin_skeleton::termin_skeleton)
        termin_csharp_require_package(termin_render termin_render::termin_render)
        termin_csharp_require_package(termin_render_core termin_render_core::termin_render_core)
        termin_csharp_require_package(termin_render_passes termin_render_passes::termin_render_passes)
    endif()

    function(termin_csharp_native_library_name managed_name name target)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # NuGet/MSBuild materializes ELF symlinks as distinct files. Use
            # the imported SONAME to share native registries with the engine.
            set(name "$<TARGET_SONAME_FILE_NAME:${target}>")
        endif()
        string(APPEND _termin_csharp_native_library_names
            "    internal const string ${managed_name} = \"${name}\";\n")
        set(_termin_csharp_native_library_names "${_termin_csharp_native_library_names}" PARENT_SCOPE)
    endfunction()

    set(_termin_csharp_native_library_names "")
    termin_csharp_native_library_name(Graphics termin_graphics tgfx::termin_graphics)
    termin_csharp_native_library_name(Graphics2 termin_graphics2 tgfx::termin_graphics2)
    termin_csharp_native_library_name(Mesh termin_mesh tmesh::termin_mesh)
    termin_csharp_native_library_name(Plot tcplot tcplot::tcplot)
    if(TERMIN_CSHARP_PROFILE STREQUAL "full")
        termin_csharp_native_library_name(Collision termin_collision termin_collision::termin_collision)
    endif()
    file(GENERATE OUTPUT "${_termin_csharp_generated_dir}/NativeLibraryNames.cs"
        CONTENT "namespace Termin.Native;\ninternal static class NativeLibraryNames\n{\n${_termin_csharp_native_library_names}}\n")

    if(NOT DEFINED TERMIN_CSHARP_ENABLE_OPENGL)
        if(DEFINED _termin_graphics_enable_opengl)
            set(TERMIN_CSHARP_ENABLE_OPENGL ${_termin_graphics_enable_opengl} CACHE BOOL "Expose OpenGL APIs in C# bindings")
        elseif(DEFINED TGFX2_ENABLE_OPENGL)
            set(TERMIN_CSHARP_ENABLE_OPENGL ${TGFX2_ENABLE_OPENGL} CACHE BOOL "Expose OpenGL APIs in C# bindings")
        else()
            set(TERMIN_CSHARP_ENABLE_OPENGL ON CACHE BOOL "Expose OpenGL APIs in C# bindings")
        endif()
    endif()
    if(TERMIN_CSHARP_ENABLE_OPENGL)
        message(STATUS "termin-csharp: OpenGL APIs enabled")
    else()
        message(STATUS "termin-csharp: OpenGL APIs disabled")
    endif()

    # Keep wrapper and managed outputs in the same per-profile build graph.
    # UseSWIG refreshes managed files only when the interface is regenerated.
    set(CMAKE_SWIG_OUTDIR "${CMAKE_CURRENT_BINARY_DIR}/swig/${TERMIN_CSHARP_PROFILE}/managed")
    set(SWIG_OUTFILE_DIR "${CMAKE_CURRENT_BINARY_DIR}/swig/${TERMIN_CSHARP_PROFILE}/native")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerminCsharpGeneratedProfile.props.in"
        "${_termin_csharp_generated_profile_file}"
        @ONLY
    )

    set(_termin_csharp_swig_flags "-namespace;Termin.Native")
    if(TERMIN_CSHARP_ENABLE_OPENGL)
        list(APPEND _termin_csharp_swig_flags "-DTERMIN_CSHARP_ENABLE_OPENGL")
    endif()

    if(TERMIN_CSHARP_PROFILE STREQUAL "plot-d3d11")
        set(_termin_csharp_swig_interface "${CMAKE_CURRENT_SOURCE_DIR}/termin_plot.i")
        list(APPEND _termin_csharp_swig_flags "-DTERMIN_CSHARP_PLOT_ONLY")
        set(_termin_csharp_bridge_sources)
    else()
        set(_termin_csharp_swig_interface "${CMAKE_CURRENT_SOURCE_DIR}/termin.i")
        set(_termin_csharp_bridge_sources
            ${CMAKE_CURRENT_SOURCE_DIR}/src/tc_component_csharp.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/src/tc_inspect_csharp.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/src/transform_gizmo_binding.cpp
        )
    endif()

    set_source_files_properties(
        ${_termin_csharp_swig_interface}
        PROPERTIES
        CPLUSPLUS ON
        SWIG_USE_TARGET_INCLUDE_DIRECTORIES ON
        SWIG_FLAGS "${_termin_csharp_swig_flags}"
        SWIG_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/termin_plot_retained.i;${CMAKE_CURRENT_SOURCE_DIR}/termin_document_host.i"
    )

    swig_add_library(termin_csharp_native
        TYPE SHARED
        LANGUAGE csharp
        SOURCES
            ${_termin_csharp_swig_interface}
            ${_termin_csharp_bridge_sources}
    )
    set_target_properties(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PROPERTIES
        OUTPUT_NAME "termin"
        # Per-config overrides bypass Visual Studio's default
        # "$(Configuration)" subfolder append. Without these the DLL
        # lands in runtimes/win-x64/native/Release/termin.dll — and
        # .NET's RID resolver expects it at runtimes/win-x64/native/,
        # so the process fails to load termin.dll at startup with
        # DllNotFoundException. Flatten the output path explicitly.
        LIBRARY_OUTPUT_DIRECTORY         "${TERMIN_CSHARP_RUNTIME_DIR}"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG   "${TERMIN_CSHARP_RUNTIME_DIR}"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${TERMIN_CSHARP_RUNTIME_DIR}"
        RUNTIME_OUTPUT_DIRECTORY         "${TERMIN_CSHARP_RUNTIME_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${TERMIN_CSHARP_RUNTIME_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${TERMIN_CSHARP_RUNTIME_DIR}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib"
    )
    if(NOT WIN32)
        set_target_properties(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PROPERTIES
            INSTALL_RPATH "$ORIGIN"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
    endif()

    target_include_directories(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_compile_definitions(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PRIVATE TCBASE_EXPORTS TC_EXPORTS)
    if(TERMIN_CSHARP_ENABLE_OPENGL)
        target_compile_definitions(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PRIVATE TERMIN_CSHARP_ENABLE_OPENGL)
    endif()

    if(TERMIN_CSHARP_PROFILE STREQUAL "plot-d3d11")
        target_link_libraries(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PRIVATE
            tcbase::termin_base
            tmesh::termin_mesh
            tgfx::termin_graphics
            tgfx::termin_graphics_binding_policy
            tgfx::termin_graphics2
            termin_visual_scene::termin_visual_scene
            tcplot::tcplot
        )
    else()
        target_link_libraries(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PRIVATE
            tcbase::termin_base
            tgfx::termin_graphics
            termin_bootstrap::termin_bootstrap
            termin_engine::termin_engine
            termin_scene::termin_scene
            termin_collision::termin_collision
            termin_components_collision::termin_components_collision
            termin_components_kinematic::termin_components_kinematic
            termin_render::termin_render
            termin_render_passes::termin_render_passes
            termin_visual_scene::termin_visual_scene
            tcplot::tcplot
        )
    endif()
    # Keep the profile roots explicit, then let CMake copy their complete
    # Windows runtime closure below. The closure is important: imported DLLs
    # added behind an existing target must not silently disappear from the
    # managed runtime payload.
    if(TERMIN_CSHARP_PROFILE STREQUAL "plot-d3d11")
        set(_termin_csharp_runtime_targets
            tcbase::termin_base
            tmesh::termin_mesh
            tgfx::termin_graphics
            tgfx::termin_graphics2
            termin_visual_scene::termin_visual_scene
            tcplot::tcplot
        )
    else()
        set(_termin_csharp_runtime_targets
            tcbase::termin_base
            termin_bootstrap::termin_bootstrap
            termin_inspect::termin_inspect
            termin_scene::termin_scene
            termin_input::termin_input
            termin_collision::termin_collision
            termin_components_collision::termin_components_collision
            termin_components_mesh::termin_components_mesh
            termin_components_kinematic::termin_components_kinematic
            termin_components_skeleton::termin_components_skeleton
            termin_components_render::termin_components_render
            termin_components_foliage::termin_components_foliage
            termin_engine::termin_engine
            termin_display::termin_display
            termin_animation::termin_animation
            termin_skeleton::termin_skeleton
            termin_render::termin_render
            termin_render_passes::termin_render_passes
            termin_render_core::termin_render_core
            tgfx::termin_graphics
            tgfx::termin_graphics_binding_policy
            tgfx::termin_graphics2
            termin_visual_scene::termin_visual_scene
            termin_materials::termin_materials
            termin_modules::termin_modules
            tmesh::termin_mesh
            tcplot::tcplot
        )
    endif()
    # P/Invoke-only entry points do not appear in termin.dll's import table.
    # Keep these roots explicit so their full transitive closure is shipped.
    list(APPEND _termin_csharp_runtime_targets
        termin_nodegraph::core termin_nodegraph::ui
        termin_gui_native::termin_gui_native termin_gui_native::document_renderer)
    target_link_libraries(${SWIG_MODULE_termin_csharp_native_REAL_NAME} PRIVATE
        termin_nodegraph::core termin_nodegraph::ui
        termin_gui_native::termin_gui_native termin_gui_native::document_renderer)
    foreach(_dep IN LISTS _termin_csharp_runtime_targets)
        if(WIN32)
            add_custom_command(TARGET ${SWIG_MODULE_termin_csharp_native_REAL_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:${_dep}>
                    "${TERMIN_CSHARP_RUNTIME_DIR}/"
                VERBATIM
            )
        else()
            add_custom_command(TARGET ${SWIG_MODULE_termin_csharp_native_REAL_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND}
                    "-DSOURCE_FILE=$<TARGET_FILE:${_dep}>"
                    "-DSONAME_FILE=$<TARGET_SONAME_FILE:${_dep}>"
                    "-DLINKER_FILE=$<TARGET_LINKER_FILE:${_dep}>"
                    "-DDESTINATION_DIR=${TERMIN_CSHARP_RUNTIME_DIR}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyUnixRuntimeLibrary.cmake"
                VERBATIM
            )
        endif()
    endforeach()
    if(WIN32)
        add_custom_command(TARGET ${SWIG_MODULE_termin_csharp_native_REAL_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_RUNTIME_DLLS:${SWIG_MODULE_termin_csharp_native_REAL_NAME}>
                "${TERMIN_CSHARP_RUNTIME_DIR}/"
            COMMAND ${CMAKE_COMMAND}
                "-DROOT_BINARY=$<TARGET_FILE:${SWIG_MODULE_termin_csharp_native_REAL_NAME}>"
                "-DADDITIONAL_ROOT_BINARIES=$<TARGET_FILE:termin_nodegraph::core>|$<TARGET_FILE:termin_nodegraph::ui>|$<TARGET_FILE:termin_gui_native::document_renderer>"
                "-DRUNTIME_DIR=${TERMIN_CSHARP_RUNTIME_DIR}"
                "-DSDK_BIN_DIR=$<TARGET_FILE_DIR:tgfx::termin_graphics>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyWindowsRuntimeClosure.cmake"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
    endif()

    set(_termin_csharp_share_dir "${CMAKE_CURRENT_SOURCE_DIR}/Termin.Native/share/termin")
    set(TERMIN_CSHARP_SDK_SHARE_DIR "" CACHE PATH
        "Installed SDK share/termin directory copied into Termin.Native")
    if(NOT TERMIN_CSHARP_SDK_SHARE_DIR)
        foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
            if(EXISTS "${_prefix}/share/termin")
                set(TERMIN_CSHARP_SDK_SHARE_DIR "${_prefix}/share/termin")
                break()
            endif()
        endforeach()
    endif()
    if(NOT TERMIN_CSHARP_SDK_SHARE_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/share/termin")
        set(TERMIN_CSHARP_SDK_SHARE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/share/termin")
    endif()
    if(NOT TERMIN_CSHARP_SDK_SHARE_DIR OR NOT EXISTS "${TERMIN_CSHARP_SDK_SHARE_DIR}/builtin_shaders/engine-shader-catalog.json")
        message(FATAL_ERROR
            "termin-csharp: SDK share/termin resources were not found. "
            "Build/install the C++ SDK first, or set TERMIN_CSHARP_SDK_SHARE_DIR.")
    endif()

    add_custom_command(TARGET ${SWIG_MODULE_termin_csharp_native_REAL_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_termin_csharp_share_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${TERMIN_CSHARP_SDK_SHARE_DIR}"
            "${_termin_csharp_share_dir}"
        VERBATIM
    )
endif()

if(TERMIN_CSHARP_BUILD_MANAGED)
    find_program(DOTNET_EXECUTABLE dotnet REQUIRED)

    # `dotnet build` без `-c` собирает csproj в Debug по умолчанию,
    # даже если cmake запущен с --config Release. AppsUIMonorepo-овский
    # update-sdk.ps1 ищет managed DLLs в bin/Release/ — если мы
    # не пробросим конфигурацию сюда, он молча находит старый Release-
    # билд или не находит вообще. Пробрасываем через $<CONFIG>.
    add_custom_target(termin_csharp_managed ALL
        COMMAND ${DOTNET_EXECUTABLE} build ${CMAKE_CURRENT_SOURCE_DIR}/Termin.Native/Termin.Native.csproj -c $<CONFIG> -p:TerminCsharpProfile=${TERMIN_CSHARP_PROFILE}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        VERBATIM
    )

    if(TERMIN_CSHARP_BUILD_WPF)
        add_custom_target(termin_csharp_wpf ALL
            COMMAND ${DOTNET_EXECUTABLE} build ${CMAKE_CURRENT_SOURCE_DIR}/Termin.Wpf/Termin.Wpf.csproj -c $<CONFIG> -p:TerminCsharpProfile=${TERMIN_CSHARP_PROFILE}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )
        add_dependencies(termin_csharp_wpf termin_csharp_managed)
    else()
        message(STATUS "termin-csharp: Termin.Wpf build is disabled")
    endif()

    if(TERMIN_CSHARP_BUILD_NATIVE)
        add_dependencies(termin_csharp_managed ${SWIG_MODULE_termin_csharp_native_REAL_NAME})
    endif()

    if(TERMIN_CSHARP_BUILD_TESTS AND TERMIN_CSHARP_PROFILE STREQUAL "plot-d3d11")
        add_custom_target(termin_csharp_tests ALL
            COMMAND ${CMAKE_COMMAND} -E env
                "TERMIN_CSHARP_SDK_SHARE_DIR=${TERMIN_CSHARP_SDK_SHARE_DIR}"
                "TERMIN_BUILTIN_SHADER_ROOT=${TERMIN_CSHARP_SDK_SHARE_DIR}/builtin_shaders"
                ${DOTNET_EXECUTABLE} run
                    --project ${CMAKE_CURRENT_SOURCE_DIR}/Termin.PlotBindings.Test/Termin.PlotBindings.Test.csproj
                    -c $<CONFIG>
                    -p:TerminCsharpProfile=${TERMIN_CSHARP_PROFILE}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )
        add_dependencies(termin_csharp_tests termin_csharp_managed)
    elseif(TERMIN_CSHARP_BUILD_TESTS)
        add_custom_target(termin_csharp_tests ALL
            COMMAND ${DOTNET_EXECUTABLE} build ${CMAKE_CURRENT_SOURCE_DIR}/Termin.Test/Termin.Test.csproj -c $<CONFIG>
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )
        add_dependencies(termin_csharp_tests termin_csharp_managed)
    endif()
endif()
