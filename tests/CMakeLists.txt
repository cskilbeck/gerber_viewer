add_executable(gerber_lib_tests
        gerber_lib_tests.cpp)

target_link_libraries(gerber_lib_tests PRIVATE gerber_lib project_options)

add_test(NAME gerber_lib_tests
        COMMAND gerber_lib_tests "${CMAKE_SOURCE_DIR}/gerber_test_files")
