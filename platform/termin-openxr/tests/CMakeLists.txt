# Host tests use OpenXR declarations without a loader or a headset.
find_package(Threads REQUIRED)
add_executable(termin_openxr_startup_test test_openxr_startup.cpp)
target_include_directories(termin_openxr_startup_test PRIVATE
    ../include
    ../src
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../termin-thirdparty/openxr-sdk/include"
)
target_link_libraries(termin_openxr_startup_test PRIVATE tcbase::termin_base Threads::Threads)
termin_set_rpath_test(termin_openxr_startup_test)
add_test(NAME termin_openxr_startup_test COMMAND termin_openxr_startup_test)
set_tests_properties(termin_openxr_startup_test PROPERTIES TIMEOUT 15)

add_executable(termin_openxr_frame_submission_test test_openxr_frame_submission.cpp)
target_include_directories(termin_openxr_frame_submission_test PRIVATE
    ../src
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../termin-thirdparty/openxr-sdk/include"
)
target_link_libraries(termin_openxr_frame_submission_test PRIVATE tcbase::termin_base)
termin_set_rpath_test(termin_openxr_frame_submission_test)
add_test(NAME termin_openxr_frame_submission_test COMMAND termin_openxr_frame_submission_test)
set_tests_properties(termin_openxr_frame_submission_test PROPERTIES TIMEOUT 15)

add_executable(termin_openxr_tracking_test test_openxr_tracking.cpp ../src/openxr_math.cpp)
target_compile_definitions(termin_openxr_tracking_test PRIVATE TERMIN_OPENXR_HAS_HEADERS)
target_include_directories(termin_openxr_tracking_test PRIVATE
    ../src
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../termin-thirdparty/openxr-sdk/include"
)
target_link_libraries(termin_openxr_tracking_test PRIVATE tcbase::termin_base termin_input::termin_input)
termin_set_rpath_test(termin_openxr_tracking_test)
add_test(NAME termin_openxr_tracking_test COMMAND termin_openxr_tracking_test)

termin_label_tests_in_directory("termin-openxr")
