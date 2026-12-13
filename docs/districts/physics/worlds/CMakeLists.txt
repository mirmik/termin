cmake_minimum_required(VERSION 3.20)
project(two_worlds LANGUAGES CXX)

find_package(termin_physics_world CONFIG REQUIRED)
find_package(termin_physics_world_qopt CONFIG REQUIRED)

add_executable(two_worlds main.cpp)
target_compile_features(two_worlds PRIVATE cxx_std_20)
target_link_libraries(two_worlds PRIVATE
    termin_physics_world::termin_physics_world
    termin_physics_world_qopt::termin_physics_world_qopt)
