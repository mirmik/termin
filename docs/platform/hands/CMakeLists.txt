cmake_minimum_required(VERSION 3.20)
project(trigger LANGUAGES CXX)

find_package(termin_runtime CONFIG REQUIRED)
find_package(termin_components_render CONFIG REQUIRED)
find_package(termin_components_ui CONFIG REQUIRED)
find_package(termin_gui_native CONFIG REQUIRED)
add_executable(trigger trigger.cpp)
target_compile_features(trigger PRIVATE cxx_std_20)
target_link_libraries(trigger PRIVATE
    termin_runtime::termin_runtime
    termin_components_ui::termin_components_ui
    termin_gui_native::termin_gui_native
    termin_gui_native::document_renderer
    termin_components_render::termin_components_render
)
