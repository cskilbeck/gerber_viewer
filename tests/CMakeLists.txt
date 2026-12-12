add_executable(gerber_lib_tests
        gerber_lib_tests.cpp)

target_link_libraries(gerber_lib_tests PRIVATE gerber_lib project_options)

add_test(NAME gerber_lib_tests
        COMMAND gerber_lib_tests "${CMAKE_SOURCE_DIR}/gerber_test_files")

add_executable(i18n_tests
        i18n_tests.cpp)

target_link_libraries(i18n_tests PRIVATE nlohmann_json::nlohmann_json project_options)

add_test(NAME i18n_tests
        COMMAND i18n_tests "${CMAKE_SOURCE_DIR}/gerber_viewer/assets/i18n")
