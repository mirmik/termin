# Public C++ layouts can change between builds of the same TC_VERSION. Only
# relative paths and contents participate, so moving/reinstalling an SDK is safe.
set(_root "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/include")
set(_id_header "termin_modules/sdk_header_id.h")
file(GLOB_RECURSE _headers LIST_DIRECTORIES false RELATIVE "${_root}"
    "${_root}/*.h" "${_root}/*.hpp" "${_root}/*.hh" "${_root}/*.hxx"
    "${_root}/*.inc" "${_root}/*.inl" "${_root}/*.ipp")
list(REMOVE_ITEM _headers "${_id_header}")
set(_contents "")
foreach(_header IN LISTS _headers)
    file(SHA256 "${_root}/${_header}" _hash)
    string(APPEND _contents "${_hash} ${_header}\n")
endforeach()
string(SHA256 _sdk_id "${_contents}")
set(_definition "#define TERMIN_SDK_HEADER_ID \"${_sdk_id}\"\n")
file(CONFIGURE OUTPUT "${_root}/${_id_header}" CONTENT "${_definition}" @ONLY)
list(APPEND CMAKE_INSTALL_MANIFEST_FILES "${CMAKE_INSTALL_PREFIX}/include/${_id_header}")
file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/.termin-module-sdk-installing")
