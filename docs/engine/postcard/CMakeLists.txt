cmake_minimum_required(VERSION 3.20)
project(postcard LANGUAGES CXX)

find_package(termin_runtime CONFIG REQUIRED)
find_package(termin_image CONFIG REQUIRED)
add_executable(postcard postcard.cpp)
target_compile_features(postcard PRIVATE cxx_std_20)
target_link_libraries(postcard PRIVATE
    termin_runtime::termin_runtime
    termin_image::termin_image
)
