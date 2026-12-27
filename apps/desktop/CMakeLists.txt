# utts-reader: the desktop application. It reads selected text, the clipboard and text files
# aloud through the local service. Qt 6 Widgets; nothing of the engine is linked here.

if(NOT WIN32)
    message(FATAL_ERROR
        "The desktop application is only implemented for Windows so far: the system-wide "
        "shortcuts and the capture of the selected text have no Linux or macOS code yet.")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql)
set(CMAKE_AUTOMOC ON)

# Everything but main(), as a library, so that the tests exercise the same code.
add_library(utts_reader_lib STATIC
    src/app.cpp
    src/exporter.cpp
    src/history.cpp
    src/models.cpp
    src/reader.cpp
    src/sentences.cpp
    src/settings.cpp
    src/text_file.cpp
    src/voices.cpp
    src/platform/native_events.h
    src/platform/native_events_win.cpp
    src/platform/selection_win.cpp
    src/platform/system_win.cpp
    src/ui/history_dialog.cpp
    src/ui/icons.cpp
    src/ui/main_window.cpp
    src/ui/models_dialog.cpp
    src/ui/player_window.cpp
    src/ui/settings_dialog.cpp
    src/ui/voice_picker.cpp)
target_include_directories(utts_reader_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(utts_reader_lib
    PUBLIC Qt6::Widgets Qt6::Sql utts_client_static utts_sdk_cpp utts_audio_out utts_core
    PRIVATE utts_mp3 utts_build_flags ole32 oleaut32 user32)

qt_add_executable(utts_reader WIN32 src/main.cpp)
set_target_properties(utts_reader PROPERTIES OUTPUT_NAME utts-reader)
target_link_libraries(utts_reader PRIVATE utts_reader_lib utts_build_flags)

# Qt's libraries and plugins next to the program, so that it runs from the build tree and so
# that the same folder can be packaged.
get_target_property(UTTS_QMAKE Qt6::qmake IMPORTED_LOCATION)
get_filename_component(UTTS_QT_BIN "${UTTS_QMAKE}" DIRECTORY)
find_program(UTTS_WINDEPLOYQT windeployqt HINTS "${UTTS_QT_BIN}" REQUIRED)
add_custom_command(TARGET utts_reader POST_BUILD
    # Only what the application uses: the Windows platform plugin and the SQLite driver. Its
    # icons are drawn in code and its style is built into Qt, so no image or style plugins.
    COMMAND "${UTTS_WINDEPLOYQT}" --no-translations --no-compiler-runtime --no-opengl-sw
            --no-system-d3d-compiler --no-system-dxc-compiler
            --skip-plugin-types iconengines,imageformats,styles,generic,networkinformation,tls
            --exclude-plugins qsqlmimer,qsqlodbc,qsqlpsql
            # Not "--verbose 0": with it, windeployqt 6.8.3 ignores the two options above.
            "$<TARGET_FILE:utts_reader>"
    COMMENT "Staging the Qt runtime next to utts-reader"
    VERBATIM)
