# TerminRpath.cmake — unified RPATH helpers for termin-env projects.
#
# Usage:
#   list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../cmake")
#   include(TerminRpath)
#
#   termin_set_rpath_lib(my_shared_lib)
#   termin_set_rpath_python(my_nanobind_module)
#   termin_set_rpath_tool(my_sdk_executable)
#   termin_set_rpath_relocatable_tool(my_dual_layout_executable)

# Standalone Python wheels carry their native dependency closure inside each
# package.  In that product mode no installed ELF may retain the private CMake
# install prefix. The SDK may also contain tools with prefix-aware lookup.
# The root graph finalizes installed Linux extension paths after all packages.
function(_termin_select_rpath output_variable sdk_rpath wheel_rpath)
    if(TERMIN_RELOCATABLE_PYTHON_WHEELS)
        set(${output_variable} "${wheel_rpath}" PARENT_SCOPE)
    else()
        set(${output_variable} "${sdk_rpath}" PARENT_SCOPE)
    endif()
endfunction()

# For native shared libraries (.so) installed into lib/
function(termin_set_rpath_lib target)
    if(NOT WIN32)
        _termin_select_rpath(_termin_rpath
            "$ORIGIN;${CMAKE_INSTALL_PREFIX}/lib"
            "$ORIGIN")
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "${_termin_rpath}"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
    endif()
endfunction()

# For native executables installed into bin/.
function(termin_set_rpath_tool target)
    if(NOT WIN32)
        _termin_select_rpath(_termin_rpath
            "$ORIGIN;$ORIGIN/../lib;${CMAKE_INSTALL_PREFIX}/lib"
            "$ORIGIN;$ORIGIN/../lib")
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "${_termin_rpath}"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
    endif()
endfunction()

# For executables installed into SDK bin/ and also copied to a bundle root.
# The two relative lib locations keep both layouts relocatable; unlike the
# generic SDK tool policy, this contract intentionally has no absolute prefix.
function(termin_set_rpath_relocatable_tool target)
    if(NOT WIN32)
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "$ORIGIN;$ORIGIN/lib;$ORIGIN/../lib"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
    endif()
endfunction()

# For nanobind Python modules installed into lib/python/termin/<pkg>/
# Includes $ORIGIN/lib for pip layout (native .so next to lib/ dir)
function(termin_set_rpath_python target)
    if(NOT WIN32)
        _termin_select_rpath(_termin_rpath
            "$ORIGIN/lib;$ORIGIN;$ORIGIN/..;$ORIGIN/../..;$ORIGIN/../../..;${CMAKE_INSTALL_PREFIX}/lib"
            "$ORIGIN/lib")
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "${_termin_rpath}"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
    endif()
endfunction()

# For pip-installed Python modules (.so next to package's lib/ dir)
function(termin_set_rpath_pip target)
    if(NOT WIN32)
        _termin_select_rpath(_termin_rpath
            "$ORIGIN/lib;${CMAKE_INSTALL_PREFIX}/lib"
            "$ORIGIN/lib")
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "${_termin_rpath}"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
    endif()
endfunction()

# For build-tree test executables. Keep the current build's shared libraries
# ahead of any SDK prefix libraries so tests do not accidentally validate a
# previously installed SDK.
function(termin_set_rpath_test target)
    if(NOT WIN32)
        set_target_properties(${target} PROPERTIES
            BUILD_WITH_INSTALL_RPATH FALSE
            BUILD_RPATH "${CMAKE_BINARY_DIR}/bin"
        )
    endif()
endfunction()

# SDK wheels move modules from lib/python/<package> to
# lib/pythonX.Y[t]/site-packages/<package>.  Only the product graph knows
# the final import names and which modules belong to the SDK.  Resolve both
# layouts here, after the package targets have been defined.  Keep the build
# tree's bin/ siblings reachable for BUILD_WITH_INSTALL_RPATH modules.
function(termin_finalize_python_rpaths manifest group)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
    file(READ "${manifest}" spec)
    string(JSON count LENGTH "${spec}" "${group}")
    math(EXPR last "${count} - 1")
    if(last LESS 0)
        return()
    endif()
    foreach(i RANGE 0 ${last})
        string(JSON package GET "${spec}" "${group}" ${i})
        string(JSON size ERROR_VARIABLE error LENGTH "${package}" native_extensions)
        if(error OR size EQUAL 0)
            continue()
        endif()
        math(EXPR end "${size} - 1")
        foreach(j RANGE 0 ${end})
            string(JSON target GET "${package}" native_extensions ${j} target)
            if(NOT TARGET "${target}")
                continue()  # Optional feature or different SDK profile.
            endif()
            string(JSON name GET "${package}" native_extensions ${j} extension)
            # Each dot in the import name contributes one package directory.
            string(REGEX MATCHALL "[.]" dots "${name}")
            list(LENGTH dots depth)
            string(REPEAT "/.." ${depth} parents)
            set_target_properties("${target}" PROPERTIES
                INSTALL_RPATH "$ORIGIN;$ORIGIN${parents}/../..;$ORIGIN${parents}/.."
            )
        endforeach()
    endforeach()
endfunction()
