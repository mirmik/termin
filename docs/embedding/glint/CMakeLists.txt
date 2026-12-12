cmake_minimum_required(VERSION 3.20)
project(Port LANGUAGES C)
include(CTest)

# Install the consumer in bin/ next to a copy of the complete SDK in sdk/.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../sdk/lib")
endif()

find_package(termin_base CONFIG REQUIRED)
add_library(reflection STATIC glint.c)
set_target_properties(reflection PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(reflection PUBLIC c_std_11)
target_link_libraries(reflection PUBLIC tcbase::termin_base)

add_executable(port main.c)
target_link_libraries(port PRIVATE reflection)
install(TARGETS port RUNTIME DESTINATION bin)
add_test(NAME port_c COMMAND port)

option(PORT_PYTHON "Build the extension and embedded host" ON)
if(NOT PORT_PYTHON)
    return()
endif()

enable_language(CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Python 3.14 EXACT REQUIRED COMPONENTS Interpreter Development.Module Development.Embed)
find_package(nanobind CONFIG REQUIRED)
find_package(termin_python_host CONFIG REQUIRED)

nanobind_add_module(harbor NB_SHARED module.cpp)
target_link_libraries(harbor PRIVATE reflection)
add_executable(port_host host.cpp)
target_link_libraries(port_host PRIVATE termin_python_host::termin_python_host Python::Python)
add_dependencies(port_host harbor)
install(TARGETS port_host harbor RUNTIME DESTINATION bin LIBRARY DESTINATION bin)

get_filename_component(sdk_bin "${Python_EXECUTABLE}" DIRECTORY)
get_filename_component(sdk "${sdk_bin}" DIRECTORY)
add_test(NAME port_extension
    COMMAND "${Python_EXECUTABLE}" --termin-site "$<TARGET_FILE_DIR:harbor>" -I
            "${CMAKE_CURRENT_SOURCE_DIR}/check.py")
add_test(NAME port_host COMMAND port_host "${sdk}" "$<TARGET_FILE_DIR:harbor>")
set_tests_properties(port_host PROPERTIES ENVIRONMENT "TERMIN_SDK=${sdk}")
