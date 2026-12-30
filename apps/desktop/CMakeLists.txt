# utts-reader: the desktop application. It reads selected text, the clipboard and text files
# aloud through the local service. Qt 6 Widgets; nothing of the engine is linked here.

if(WIN32)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql)
    set(UTTS_READER_PLATFORM_SOURCES
        src/platform/native_events_win.cpp
        src/platform/selection_win.cpp
        src/platform/system_win.cpp)
    set(UTTS_READER_PLATFORM_LIBRARIES ole32 oleaut32 user32)
elseif(APPLE)
    # The shortcuts are the system's hot keys, the selected text is asked through the
    # accessibility interface, and the commands of a second copy travel over a local socket.
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql Network)
    set(UTTS_READER_PLATFORM_SOURCES
        src/platform/instance_unix.cpp
        src/platform/native_events_mac.cpp
        src/platform/selection_mac.mm
        src/platform/system_mac.mm)
    set_source_files_properties(src/platform/selection_mac.mm src/platform/system_mac.mm
                                PROPERTIES COMPILE_OPTIONS "-fobjc-arc" SKIP_AUTOMOC ON)
    set(UTTS_READER_PLATFORM_LIBRARIES Qt6::Network "-framework AppKit" "-framework ApplicationServices"
                                       "-framework Carbon" "-framework AVFAudio")
else()
    # The commands of a second copy travel over a local socket, and the shortcuts and the
    # selected text are asked of the X server.
    find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Sql Network)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(UTTS_XCB REQUIRED IMPORTED_TARGET xcb xcb-keysyms)
    set(UTTS_READER_PLATFORM_SOURCES
        src/platform/instance_unix.cpp
        src/platform/native_events_linux.cpp
        src/platform/selection_linux.cpp
        src/platform/system_linux.cpp)
    set(UTTS_READER_PLATFORM_LIBRARIES Qt6::Network PkgConfig::UTTS_XCB)
endif()
set(CMAKE_AUTOMOC ON)

# Everything but main(), as a library, so that the tests exercise the same code.
add_library(utts_reader_lib STATIC
    src/app.cpp
    src/exporter.cpp
    src/history.cpp
    src/models.cpp
    src/reader.cpp
    src/recordings.cpp
    src/sentences.cpp
    src/settings.cpp
    src/text_file.cpp
    src/voices.cpp
    src/platform/native_events.h
    ${UTTS_READER_PLATFORM_SOURCES}
    src/ui/history_dialog.cpp
    src/ui/icons.cpp
    src/ui/main_window.cpp
    src/ui/models_dialog.cpp
    src/ui/player_window.cpp
    src/ui/settings_dialog.cpp
    src/ui/voice_picker.cpp
    src/ui/voices_dialog.cpp
    src/ui/waveform_view.cpp)
target_include_directories(utts_reader_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(utts_reader_lib
    PUBLIC Qt6::Widgets Qt6::Sql utts_client_static utts_sdk_cpp utts_audio_out utts_core
    PRIVATE utts_mp3 utts_build_flags ${UTTS_READER_PLATFORM_LIBRARIES})

# The pictures: the mascot, and the icons of the menus, the toolbar and the buttons, which were
# drawn in its manner (128 pixels each; the program scales them).
set(UTTS_READER_PICTURES
    ai check clipboard consent download folder history import mascot-mic models open pause play record
    save-audio selection settings speaker stop trash voices)
list(TRANSFORM UTTS_READER_PICTURES PREPEND "assets/icons/")
list(TRANSFORM UTTS_READER_PICTURES APPEND ".png")
qt_add_resources(utts_reader_lib "utts_reader_images" PREFIX "/" BASE assets FILES assets/mascot.png ${UTTS_READER_PICTURES})

qt_add_executable(utts_reader WIN32 src/main.cpp)
if(WIN32)
    target_sources(utts_reader PRIVATE assets/utts-reader.rc)
endif()
set_target_properties(utts_reader PROPERTIES OUTPUT_NAME utts-reader)
target_link_libraries(utts_reader PRIVATE utts_reader_lib utts_build_flags)

if(APPLE)
    # The icon of the application bundle, made from the drawing the program makes for its
    # windows: scripts/package-macos.sh puts it in the bundle.
    add_executable(utts_reader_iconset tools/iconset.cpp)
    set_target_properties(utts_reader_iconset PROPERTIES OUTPUT_NAME utts-reader-iconset)
    target_link_libraries(utts_reader_iconset PRIVATE utts_reader_lib utts_build_flags)
    find_program(UTTS_ICONUTIL iconutil REQUIRED)
    set(UTTS_ICONSET "${CMAKE_CURRENT_BINARY_DIR}/utts-reader.iconset")
    add_custom_command(TARGET utts_reader_iconset POST_BUILD
        # Drawn without a screen: the pictures are the same, and nothing shows up in the Dock.
        COMMAND "${CMAKE_COMMAND}" -E env QT_QPA_PLATFORM=offscreen "$<TARGET_FILE:utts_reader_iconset>" "${UTTS_ICONSET}"
        COMMAND "${UTTS_ICONUTIL}" -c icns "${UTTS_ICONSET}" -o "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/utts-reader.icns"
        COMMENT "Making the icon of the application bundle"
        VERBATIM)
endif()
if(NOT WIN32)
    # On Linux the program uses the Qt of the system, and on macOS the one it was built with.
    return()
endif()

# Qt's libraries and plugins next to the program, so that it runs from the build tree and so
# that the same folder can be packaged.
get_target_property(UTTS_QMAKE Qt6::qmake IMPORTED_LOCATION)
get_filename_component(UTTS_QT_BIN "${UTTS_QMAKE}" DIRECTORY)
find_program(UTTS_WINDEPLOYQT windeployqt HINTS "${UTTS_QT_BIN}" REQUIRED)
add_custom_command(TARGET utts_reader POST_BUILD
    # Only what the application uses: the Windows platform plugin and the SQLite driver. Its
    # pictures are PNG, which Qt itself reads, and its style is built into Qt, so no image or style plugins.
    COMMAND "${UTTS_WINDEPLOYQT}" --no-translations --no-compiler-runtime --no-opengl-sw
            --no-system-d3d-compiler --no-system-dxc-compiler
            --skip-plugin-types iconengines,imageformats,styles,generic,networkinformation,tls
            --exclude-plugins qsqlmimer,qsqlodbc,qsqlpsql
            # Not "--verbose 0": with it, windeployqt 6.8.3 ignores the two options above.
            "$<TARGET_FILE:utts_reader>"
    COMMENT "Staging the Qt runtime next to utts-reader"
    VERBATIM)
