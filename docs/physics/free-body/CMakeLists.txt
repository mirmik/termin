cmake_minimum_required(VERSION 3.20)
project(free_body LANGUAGES CXX)
find_package(termin_physics_world CONFIG REQUIRED)
find_package(termin_physics_world_qopt CONFIG REQUIRED)
add_executable(free_body main.cpp)
target_compile_features(free_body PRIVATE cxx_std_20)
target_link_libraries(free_body PRIVATE
    termin_physics_world::termin_physics_world
    termin_physics_world_qopt::termin_physics_world_qopt)
