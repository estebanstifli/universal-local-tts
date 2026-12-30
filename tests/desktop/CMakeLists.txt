# Tests of the desktop application. They link the application's own library, and run it against
# the real service when the build has one and a models directory was given.
if(WIN32)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql)
    # What the application asks of Windows, and a tool to look at how a selection is captured.
    set(UTTS_DESKTOP_TEST_PLATFORM_SOURCES probe.cpp test_native.cpp test_selection.cpp)
    set(UTTS_DESKTOP_TEST_PLATFORM_LIBRARIES ole32 oleaut32)
elseif(APPLE)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql Network)
    # The keys of the shortcuts and the clicks are typed as events of the keyboard and the mouse.
    set(UTTS_DESKTOP_TEST_PLATFORM_SOURCES test_native_mac.cpp test_selection_mac.cpp mac_input.mm)
    set_source_files_properties(mac_input.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set(UTTS_DESKTOP_TEST_PLATFORM_LIBRARIES Qt6::Network "-framework AppKit" "-framework ApplicationServices"
                                             "-framework Carbon")
else()
    find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Sql Network)
    find_package(PkgConfig REQUIRED)
    # XTEST types the keys of the shortcuts into the X server the tests run on.
    pkg_check_modules(UTTS_XCB_TEST REQUIRED IMPORTED_TARGET xcb xcb-keysyms xcb-xtest)
    set(UTTS_DESKTOP_TEST_PLATFORM_SOURCES test_native_linux.cpp test_selection_linux.cpp x11_input.cpp)
    set(UTTS_DESKTOP_TEST_PLATFORM_LIBRARIES Qt6::Network PkgConfig::UTTS_XCB_TEST)
endif()

add_executable(utts_desktop_tests
    main.cpp
    model_origin.cpp
    pictures.cpp
    test_app.cpp
    test_exporter.cpp
    test_files.cpp
    test_history.cpp
    test_reader.cpp
    test_sentences.cpp
    test_settings.cpp
    test_voices.cpp
    ${UTTS_DESKTOP_TEST_PLATFORM_SOURCES})
target_link_libraries(utts_desktop_tests PRIVATE utts_reader_lib utts_httplib utts_doctest utts_build_flags
                      ${UTTS_DESKTOP_TEST_PLATFORM_LIBRARIES})
if(MSVC)
    target_compile_options(utts_desktop_tests PRIVATE /bigobj)
endif()
# The Qt runtime is staged next to the application, and the tests run from the same folder.
add_dependencies(utts_desktop_tests utts_reader)

if(WIN32)
    add_test(NAME desktop COMMAND utts_desktop_tests)
elseif(APPLE)
    # A Mac has one desktop, the one of the session the tests are started in: they open their
    # windows and type their keys there. On the machines of the continuous integration nobody
    # is at work in it.
    add_test(NAME desktop COMMAND utts_desktop_tests)
else()
    # The windows are real and the keys are typed for real: the tests run in a desktop of their
    # own, an X server that draws nowhere, and never in that of the person at the keyboard.
    find_program(UTTS_XVFB Xvfb)
    find_program(UTTS_OPENBOX openbox)
    if(NOT UTTS_XVFB OR NOT UTTS_OPENBOX)
        message(WARNING "Xvfb and openbox were not found: the tests of the desktop application are "
                        "built but not run by ctest. See tests/linux/run-desktop-tests.sh.")
        return()
    endif()
    add_test(NAME desktop
             COMMAND sh "${CMAKE_SOURCE_DIR}/tests/linux/run-desktop-tests.sh" --build-dir "${CMAKE_BINARY_DIR}")
endif()
set_tests_properties(desktop PROPERTIES TIMEOUT 1500)
if(UTTS_BUILD_SERVICE AND UTTS_TEST_MODELS_DIR)
    add_dependencies(utts_desktop_tests utts-service)
    set_property(TEST desktop APPEND PROPERTY ENVIRONMENT
        "UTTS_TEST_SERVICE=$<TARGET_FILE:utts-service>;UTTS_TEST_MODELS_DIR=${UTTS_TEST_MODELS_DIR}")
endif()
