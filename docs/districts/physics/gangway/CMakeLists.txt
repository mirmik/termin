cmake_minimum_required(VERSION 3.20)
project(gangway LANGUAGES CXX)

find_package(termin CONFIG REQUIRED)
find_package(Python 3.14 EXACT REQUIRED
             COMPONENTS Interpreter Development.Module Development.Embed)
find_package(termin_collision CONFIG REQUIRED)
find_package(termin_navmesh CONFIG REQUIRED)

add_executable(gangway gangway.cpp)
target_compile_features(gangway PRIVATE cxx_std_20)
target_link_libraries(gangway PRIVATE
    termin_collision::termin_collision
    termin_navmesh::termin_navmesh_components)
