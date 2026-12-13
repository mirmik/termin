cmake_minimum_required(VERSION 3.20)
project(sails LANGUAGES CXX)

find_package(termin_base CONFIG REQUIRED)
find_package(termin_graphics CONFIG REQUIRED)
find_package(termin_image CONFIG REQUIRED)
add_executable(sails sails.cpp)
target_compile_features(sails PRIVATE cxx_std_20)
target_link_libraries(sails PRIVATE
    tgfx::termin_graphics2
    termin_image::termin_image
    tcbase::termin_base)
