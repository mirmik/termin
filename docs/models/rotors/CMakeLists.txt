cmake_minimum_required(VERSION 3.20)
project(CoaxialDrives LANGUAGES CXX)

find_package(termin_robotics CONFIG REQUIRED)
add_executable(coaxial main.cpp)
target_compile_features(coaxial PRIVATE cxx_std_20)
target_link_libraries(coaxial PRIVATE termin_robotics::termin_robotics)
