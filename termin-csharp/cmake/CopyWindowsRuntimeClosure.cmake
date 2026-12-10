if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()

foreach(_required IN ITEMS ROOT_BINARY RUNTIME_DIR SDK_BIN_DIR)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "CopyWindowsRuntimeClosure.cmake requires ${_required}")
    endif()
endforeach()

# A non-list separator survives COMMAND_EXPAND_LISTS in the build rule.
string(REPLACE "|" ";" _additional_root_binaries "${ADDITIONAL_ROOT_BINARIES}")
set(_runtime_root_binaries)
foreach(_root IN LISTS _additional_root_binaries)
    cmake_path(GET _root FILENAME _root_name)
    # Scan the copied roots beside termin.dll. Mixing SDK and destination roots
    # makes CMake report two paths for otherwise identical dependency DLLs.
    list(APPEND _runtime_root_binaries "${RUNTIME_DIR}/${_root_name}")
endforeach()
file(GET_RUNTIME_DEPENDENCIES
    LIBRARIES "${ROOT_BINARY}" ${_runtime_root_binaries}
    DIRECTORIES "${RUNTIME_DIR}" "${SDK_BIN_DIR}"
    RESOLVED_DEPENDENCIES_VAR _resolved_dependencies
    UNRESOLVED_DEPENDENCIES_VAR _unresolved_dependencies
    CONFLICTING_DEPENDENCIES_PREFIX _conflicts
    PRE_EXCLUDE_REGEXES
        "^api-ms-"
        "^ext-ms-"
        "^AzureAttestManager\\.dll$"
        "^AzureAttestNormal\\.dll$"
        "^HvsiFileTrust\\.dll$"
        "^PdmUtilities\\.dll$"
        "^WTDSENSOR\\.dll$"
        "^wtdccm\\.dll$"
        "^wpaxholder\\.dll$"
    POST_EXCLUDE_REGEXES
        "[/\\\\]Windows[/\\\\]System32[/\\\\]"
        "[/\\\\]Windows[/\\\\]SysWOW64[/\\\\]"
)

set(_allowed_unresolved_windows_components
    azureattestmanager.dll
    azureattestnormal.dll
    hvsifiletrust.dll
    pdmutilities.dll
    wtdsensor.dll
    wtdccm.dll
    wpaxholder.dll
)
set(_unexpected_unresolved_dependencies)
foreach(_dependency IN LISTS _unresolved_dependencies)
    string(TOLOWER "${_dependency}" _dependency_lower)
    list(
        FIND
        _allowed_unresolved_windows_components
        "${_dependency_lower}"
        _allowed_unresolved_index
    )
    if(_allowed_unresolved_index EQUAL -1)
        list(APPEND _unexpected_unresolved_dependencies "${_dependency}")
    endif()
endforeach()
if(_unexpected_unresolved_dependencies)
    list(JOIN _unexpected_unresolved_dependencies ", " _unresolved_text)
    message(FATAL_ERROR
        "Unresolved non-system dependencies for ${ROOT_BINARY}: ${_unresolved_text}")
endif()

cmake_path(NORMAL_PATH RUNTIME_DIR OUTPUT_VARIABLE _runtime_dir_normalized)
cmake_path(NORMAL_PATH SDK_BIN_DIR OUTPUT_VARIABLE _sdk_bin_dir_normalized)

# A dependency found only in the SDK can import a DLL already copied beside
# termin.dll. CMake resolves each import beside its importer and reports both
# paths. Keep the staged copy only when it is identical to the SDK copy.
foreach(_name IN LISTS _conflicts_FILENAMES)
    set(_paths "${_conflicts_${_name}}")
    set(_sdk_copy "")
    set(_runtime_copy "")
    foreach(_path IN LISTS _paths)
        cmake_path(GET _path PARENT_PATH _parent)
        cmake_path(NORMAL_PATH _parent)
        if(_parent STREQUAL _sdk_bin_dir_normalized)
            set(_sdk_copy "${_path}")
        elseif(_parent STREQUAL _runtime_dir_normalized)
            set(_runtime_copy "${_path}")
        endif()
    endforeach()
    list(LENGTH _paths _path_count)
    if(NOT _path_count EQUAL 2 OR NOT _sdk_copy OR NOT _runtime_copy)
        message(FATAL_ERROR "Conflicting runtime dependency ${_name}: ${_paths}")
    endif()
    file(SHA256 "${_sdk_copy}" _sdk_hash)
    file(SHA256 "${_runtime_copy}" _runtime_hash)
    if(NOT _sdk_hash STREQUAL _runtime_hash)
        message(FATAL_ERROR "Conflicting runtime dependency ${_name}: ${_paths} have different contents")
    endif()
endforeach()

foreach(_dependency IN LISTS _resolved_dependencies)
    cmake_path(GET _dependency PARENT_PATH _dependency_dir)
    cmake_path(NORMAL_PATH _dependency_dir OUTPUT_VARIABLE _dependency_dir_normalized)
    cmake_path(IS_PREFIX _sdk_bin_dir_normalized "${_dependency}" NORMALIZE _from_sdk)
    if(_from_sdk AND NOT _dependency_dir_normalized STREQUAL _runtime_dir_normalized)
        file(COPY "${_dependency}" DESTINATION "${RUNTIME_DIR}")
    endif()
endforeach()
