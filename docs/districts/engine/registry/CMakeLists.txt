cmake_minimum_required(VERSION 3.20)
project(gate LANGUAGES CXX)

find_package(termin_bootstrap CONFIG REQUIRED)
add_executable(gate gate.cpp)
target_compile_features(gate PRIVATE cxx_std_20)
target_link_libraries(gate PRIVATE termin_bootstrap::termin_bootstrap)
