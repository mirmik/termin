cmake_minimum_required(VERSION 3.16)
project(parity_native LANGUAGES CXX)

find_package(termin_modules CONFIG REQUIRED)
add_library(parity_native SHARED module.cpp)
target_link_libraries(parity_native PRIVATE termin_modules::reloadable)
