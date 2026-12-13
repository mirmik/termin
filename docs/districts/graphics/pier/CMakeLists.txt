cmake_minimum_required(VERSION 3.20)
project(pier LANGUAGES CXX)

find_package(termin CONFIG REQUIRED)
find_package(Python 3.14 EXACT REQUIRED
             COMPONENTS Interpreter Development.Module Development.Embed)
find_package(termin_render_core CONFIG REQUIRED)
add_executable(pier pier.cpp)
target_compile_features(pier PRIVATE cxx_std_20)
target_link_libraries(pier PRIVATE termin_render_core::termin_render_core)
