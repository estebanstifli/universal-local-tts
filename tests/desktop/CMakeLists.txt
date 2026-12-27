# Tests of the desktop application. They link the application's own library, and run it against
# the real service when the build has one and a models directory was given.
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql)

add_executable(utts_desktop_tests
    main.cpp
    model_origin.cpp
    probe.cpp
    test_app.cpp
    test_exporter.cpp
    test_files.cpp
    test_history.cpp
    test_native.cpp
    test_reader.cpp
    test_selection.cpp
    test_sentences.cpp
    test_settings.cpp)
target_link_libraries(utts_desktop_tests PRIVATE utts_reader_lib utts_httplib utts_doctest utts_build_flags ole32 oleaut32)
if(MSVC)
    target_compile_options(utts_desktop_tests PRIVATE /bigobj)
endif()
# The Qt runtime is staged next to the application, and the tests run from the same folder.
add_dependencies(utts_desktop_tests utts_reader)

add_test(NAME desktop COMMAND utts_desktop_tests)
set_tests_properties(desktop PROPERTIES TIMEOUT 1500)
if(UTTS_BUILD_SERVICE AND UTTS_TEST_MODELS_DIR)
    add_dependencies(utts_desktop_tests utts-service)
    set_tests_properties(desktop PROPERTIES ENVIRONMENT
        "UTTS_TEST_SERVICE=$<TARGET_FILE:utts-service>;UTTS_TEST_MODELS_DIR=${UTTS_TEST_MODELS_DIR}")
endif()
