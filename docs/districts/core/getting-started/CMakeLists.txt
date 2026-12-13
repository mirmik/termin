cmake_minimum_required(VERSION 3.20)
project(three_lights LANGUAGES CXX)

find_package(termin_base CONFIG REQUIRED)
add_executable(lights lights.cpp)
target_compile_features(lights PRIVATE cxx_std_20)
target_link_libraries(lights PRIVATE tcbase::termin_base)
