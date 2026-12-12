cmake_minimum_required(VERSION 3.20)
project(harbor LANGUAGES CXX)

find_package(termin_runtime CONFIG REQUIRED)
add_executable(harbor main.cpp)
target_compile_features(harbor PRIVATE cxx_std_20)
target_link_libraries(harbor PRIVATE termin_runtime::termin_runtime)
