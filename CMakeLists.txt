cmake_minimum_required(VERSION 3.21)

# Name each static library once on a link line where the linker allows it: Apple's linker warns
# about the repeats that CMake otherwise writes for libraries reached through two paths.
if(POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
endif()

# The oldest macOS the programs are built for. audio.cpp's own releases are built for 13.3 (the
# first with the Accelerate interface that ggml uses), so nothing older can run the engine.
# Set before the project is declared, which is when CMake reads it; -DCMAKE_OSX_DEPLOYMENT_TARGET
# or the MACOSX_DEPLOYMENT_TARGET variable of the environment choose another.
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET 13.3 CACHE STRING "The oldest macOS the programs run on")
endif()

project(universal_local_tts
    VERSION 0.1.2
    DESCRIPTION "Local-first universal text-to-speech service built on audio.cpp"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The macOS code that talks to the system is Objective-C++, where the reader is built.
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
if(APPLE)
    enable_language(OBJCXX)
endif()
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Shared libraries export only what is marked for export (the SDK's C API).
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(UTTS_BUILD_SERVICE "Build utts-service and the engine adapter (needs the audio.cpp C library)" ON)
option(UTTS_BUILD_TESTS "Build unit and integration tests" ON)
option(UTTS_BUILD_DESKTOP "Build the Qt 6 desktop application" OFF)
# The SAPI 5 engine is a DLL that other programs load, 64-bit and 32-bit ones alike, so it is
# built in trees of its own: one per architecture, with the C runtime linked in. Such a tree
# holds only the engine, the client code it needs and its tests. See scripts/build-sapi.ps1.
option(UTTS_SAPI_ONLY "Build only the Windows SAPI 5 engine DLL and its tests" OFF)
set(UTTS_SAPI_TEST_SERVICE "" CACHE FILEPATH
    "utts-service.exe that the SAPI engine tests start; they skip the spoken tests when empty")
if(UTTS_SAPI_ONLY)
    if(NOT WIN32)
        message(FATAL_ERROR "UTTS_SAPI_ONLY builds the Windows SAPI 5 engine; it needs Windows.")
    endif()
    set(UTTS_BUILD_SERVICE OFF CACHE BOOL "" FORCE)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
option(UTTS_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
set(UTTS_AUDIOCPP_ROOT "" CACHE PATH
    "Prefix that contains include/audiocpp.h and bin/ or lib/ with the audio.cpp C library")
set(UTTS_TEST_MODELS_DIR "" CACHE PATH
    "Models root used by integration tests (audio.cpp layout). Tests skip when empty or missing.")
# Both end up in generated files and in a C string; backslashes from a Windows path must not.
foreach(path_option UTTS_AUDIOCPP_ROOT UTTS_TEST_MODELS_DIR UTTS_SAPI_TEST_SERVICE)
    if(${path_option})
        file(TO_CMAKE_PATH "${${path_option}}" ${path_option})
    endif()
endforeach()

# ---------------------------------------------------------------------------
# Common compile settings
# ---------------------------------------------------------------------------
add_library(utts_build_flags INTERFACE)
if(MSVC)
    target_compile_options(utts_build_flags INTERFACE /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus)
    target_compile_definitions(utts_build_flags INTERFACE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00
        _CRT_SECURE_NO_WARNINGS)
    if(UTTS_WARNINGS_AS_ERRORS)
        target_compile_options(utts_build_flags INTERFACE /WX)
    endif()
else()
    target_compile_options(utts_build_flags INTERFACE -Wall -Wextra -Wpedantic)
    if(UTTS_WARNINGS_AS_ERRORS)
        target_compile_options(utts_build_flags INTERFACE -Werror)
    endif()
endif()
target_compile_definitions(utts_build_flags INTERFACE
    UTTS_VERSION_STRING="${PROJECT_VERSION}")

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Vendored single-header dependencies
# ---------------------------------------------------------------------------
add_library(utts_json INTERFACE)
target_include_directories(utts_json SYSTEM INTERFACE "${CMAKE_SOURCE_DIR}/third_party/nlohmann-json")

add_library(utts_httplib INTERFACE)
target_include_directories(utts_httplib SYSTEM INTERFACE "${CMAKE_SOURCE_DIR}/third_party/cpp-httplib")
target_link_libraries(utts_httplib INTERFACE Threads::Threads)
if(WIN32)
    target_link_libraries(utts_httplib INTERFACE ws2_32)
endif()

add_library(utts_miniaudio INTERFACE)
target_include_directories(utts_miniaudio SYSTEM INTERFACE "${CMAKE_SOURCE_DIR}/third_party/miniaudio")
if(UNIX AND NOT APPLE)
    target_link_libraries(utts_miniaudio INTERFACE ${CMAKE_DL_LIBS} m Threads::Threads)
elseif(APPLE)
    target_link_libraries(utts_miniaudio INTERFACE
        "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
endif()

add_library(utts_doctest INTERFACE)
target_include_directories(utts_doctest SYSTEM INTERFACE "${CMAKE_SOURCE_DIR}/third_party/doctest")

# LAME's encoder library, for MP3 output. LGPL-2.0-or-later: linked only into the programs that
# write MP3 (through utts_mp3), never into the client library or the SAPI engine. See
# third_party/lame/UTTS-README.txt for what is there and where it came from.
if(NOT UTTS_SAPI_ONLY)
    set(UTTS_LAME_DIR "${CMAKE_SOURCE_DIR}/third_party/lame")
    add_library(utts_lame STATIC
        "${UTTS_LAME_DIR}/libmp3lame/VbrTag.c"
        "${UTTS_LAME_DIR}/libmp3lame/bitstream.c"
        "${UTTS_LAME_DIR}/libmp3lame/encoder.c"
        "${UTTS_LAME_DIR}/libmp3lame/fft.c"
        "${UTTS_LAME_DIR}/libmp3lame/gain_analysis.c"
        "${UTTS_LAME_DIR}/libmp3lame/id3tag.c"
        "${UTTS_LAME_DIR}/libmp3lame/lame.c"
        "${UTTS_LAME_DIR}/libmp3lame/mpglib_interface.c"
        "${UTTS_LAME_DIR}/libmp3lame/newmdct.c"
        "${UTTS_LAME_DIR}/libmp3lame/presets.c"
        "${UTTS_LAME_DIR}/libmp3lame/psymodel.c"
        "${UTTS_LAME_DIR}/libmp3lame/quantize.c"
        "${UTTS_LAME_DIR}/libmp3lame/quantize_pvt.c"
        "${UTTS_LAME_DIR}/libmp3lame/reservoir.c"
        "${UTTS_LAME_DIR}/libmp3lame/set_get.c"
        "${UTTS_LAME_DIR}/libmp3lame/tables.c"
        "${UTTS_LAME_DIR}/libmp3lame/takehiro.c"
        "${UTTS_LAME_DIR}/libmp3lame/util.c"
        "${UTTS_LAME_DIR}/libmp3lame/vbrquantize.c"
        "${UTTS_LAME_DIR}/libmp3lame/version.c")
    target_include_directories(utts_lame
        PRIVATE "${UTTS_LAME_DIR}" "${UTTS_LAME_DIR}/libmp3lame"
        SYSTEM PUBLIC "${UTTS_LAME_DIR}/include")
    target_compile_definitions(utts_lame PRIVATE HAVE_CONFIG_H)
    # Somebody else's code, built as it is: its warnings are not ours to fix.
    if(MSVC)
        target_compile_options(utts_lame PRIVATE /W0)
        target_compile_definitions(utts_lame PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(utts_lame PRIVATE -w)
        target_link_libraries(utts_lame PUBLIC m)
    endif()
endif()

# ---------------------------------------------------------------------------
# audio.cpp C library (imported)
# ---------------------------------------------------------------------------
if(UTTS_BUILD_SERVICE)
    if(NOT UTTS_AUDIOCPP_ROOT)
        # Where scripts/build-audiocpp.sh and .ps1 stage the library by default.
        string(TOLOWER "${CMAKE_SYSTEM_NAME}" utts_system)
        foreach(candidate "${CMAKE_SOURCE_DIR}/build/audiocpp-cpu-${utts_system}"
                          "${CMAKE_SOURCE_DIR}/build/audiocpp-cpu" "$ENV{UTTS_AUDIOCPP_ROOT}")
            if(candidate AND EXISTS "${candidate}/include/audiocpp.h")
                set(UTTS_AUDIOCPP_ROOT "${candidate}" CACHE PATH "" FORCE)
                break()
            endif()
        endforeach()
    endif()
    if(NOT UTTS_AUDIOCPP_ROOT OR NOT EXISTS "${UTTS_AUDIOCPP_ROOT}/include/audiocpp.h")
        message(FATAL_ERROR
            "audio.cpp C library not found.\n"
            "Build it with scripts/build-audiocpp.ps1 (Windows) or scripts/build-audiocpp.sh, "
            "or pass -DUTTS_AUDIOCPP_ROOT=<prefix containing include/audiocpp.h>.\n"
            "To build everything except the service executable, which needs no engine, pass "
            "-DUTTS_BUILD_SERVICE=OFF.")
    endif()

    # What was found in one engine folder is not what is in another: a build folder that is
    # given another engine looks for the library again, and does not go on linking and staging
    # the first one.
    if(NOT "${UTTS_AUDIOCPP_ROOT}" STREQUAL "${UTTS_AUDIOCPP_FOUND_IN}")
        unset(UTTS_AUDIOCPP_DLL CACHE)
        unset(UTTS_AUDIOCPP_IMPLIB CACHE)
        unset(UTTS_AUDIOCPP_LIB CACHE)
        set(UTTS_AUDIOCPP_FOUND_IN "${UTTS_AUDIOCPP_ROOT}" CACHE INTERNAL "The engine folder the library was found in")
    endif()
    add_library(audiocpp SHARED IMPORTED GLOBAL)
    target_include_directories(audiocpp INTERFACE "${UTTS_AUDIOCPP_ROOT}/include")
    if(WIN32)
        find_file(UTTS_AUDIOCPP_DLL audiocpp.dll PATHS "${UTTS_AUDIOCPP_ROOT}/bin" "${UTTS_AUDIOCPP_ROOT}/libs"
            NO_DEFAULT_PATH REQUIRED)
        find_file(UTTS_AUDIOCPP_IMPLIB audiocpp.lib PATHS "${UTTS_AUDIOCPP_ROOT}/bin" "${UTTS_AUDIOCPP_ROOT}/libs"
            "${UTTS_AUDIOCPP_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        set_target_properties(audiocpp PROPERTIES
            IMPORTED_LOCATION "${UTTS_AUDIOCPP_DLL}"
            IMPORTED_IMPLIB "${UTTS_AUDIOCPP_IMPLIB}")
        target_compile_definitions(audiocpp INTERFACE AUDIOCPP_USE_DLL)
        get_filename_component(UTTS_AUDIOCPP_RUNTIME_DIR "${UTTS_AUDIOCPP_DLL}" DIRECTORY)
    else()
        find_library(UTTS_AUDIOCPP_LIB NAMES audiocpp PATHS "${UTTS_AUDIOCPP_ROOT}/bin"
            "${UTTS_AUDIOCPP_ROOT}/libs" "${UTTS_AUDIOCPP_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        set_target_properties(audiocpp PROPERTIES IMPORTED_LOCATION "${UTTS_AUDIOCPP_LIB}")
        get_filename_component(UTTS_AUDIOCPP_RUNTIME_DIR "${UTTS_AUDIOCPP_LIB}" DIRECTORY)
    endif()
    message(STATUS "audio.cpp C library: ${UTTS_AUDIOCPP_ROOT}")

    # The engine library, its backend plugins and the eSpeak-ng data package must sit next to the
    # executables: audio.cpp resolves espeak-ng-data.bin relative to the executable.
    file(GLOB UTTS_AUDIOCPP_RUNTIME_FILES
        "${UTTS_AUDIOCPP_RUNTIME_DIR}/*.dll" "${UTTS_AUDIOCPP_RUNTIME_DIR}/*.so*"
        "${UTTS_AUDIOCPP_RUNTIME_DIR}/*.dylib" "${UTTS_AUDIOCPP_RUNTIME_DIR}/*.bin"
        "${UTTS_AUDIOCPP_RUNTIME_DIR}/audiocpp-build.json")
    add_custom_target(utts_engine_runtime ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${UTTS_AUDIOCPP_RUNTIME_FILES}
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        COMMENT "Staging audio.cpp runtime files")
    if(EXISTS "${UTTS_AUDIOCPP_RUNTIME_DIR}/licenses")
        add_custom_command(TARGET utts_engine_runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${UTTS_AUDIOCPP_RUNTIME_DIR}/licenses"
                    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses")
    endif()
endif()

# ---------------------------------------------------------------------------
# Components
# ---------------------------------------------------------------------------
if(UTTS_SAPI_ONLY)
    add_subdirectory(core)      # errors and logging only
    add_subdirectory(api/ipc)   # the client only
    add_subdirectory(sdk)       # the static library only
    add_subdirectory(platform/windows/sapi)
    if(UTTS_BUILD_TESTS)
        enable_testing()
        add_subdirectory(tests/sapi)
    endif()
    return()
endif()

# Only apps/service, the integration tests and the benchmark need the engine library. Everything
# else, including the unit and transport tests, builds with -DUTTS_BUILD_SERVICE=OFF.
add_subdirectory(core)
add_subdirectory(api/common)
add_subdirectory(api/ipc)
add_subdirectory(api/rest)
add_subdirectory(sdk)
add_subdirectory(platform/audio-out)
add_subdirectory(platform/linux/speechd)
add_subdirectory(platform/macos/voices)
add_subdirectory(apps/cli)
if(APPLE)
    add_subdirectory(apps/voices-relay)
endif()
if(WIN32)
    # The registration tool for the SAPI 5 voices. The engine DLLs themselves come from their
    # own trees (UTTS_SAPI_ONLY).
    add_subdirectory(platform/windows/sapi)
    add_subdirectory(apps/sapi-tool)
endif()

# The C++ REST example is built so that it cannot rot.
add_executable(utts_example_rest docs/api/examples/rest_client.cpp)
target_link_libraries(utts_example_rest PRIVATE utts_httplib utts_json utts_build_flags)

if(UTTS_BUILD_SERVICE)
    add_subdirectory(apps/service)

    # Ship the model catalog and the API description next to the binaries; the service serves
    # the latter at /api/openapi.yaml.
    add_custom_target(utts_catalog ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/catalog"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/docs"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/catalog/models.json"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/catalog/models.json"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/docs/api/openapi.yaml"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/docs/openapi.yaml"
        # The recordings that the models which clone a voice speak with until the user has
        # their own (scripts/make-reference-voices.py makes them).
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/voices"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/voices"
        COMMENT "Staging model catalog, API description and voice recordings")
endif()

if(UTTS_BUILD_DESKTOP)
    add_subdirectory(apps/desktop)
endif()

# The license texts of what the programs contain, next to them.
add_custom_target(utts_licenses ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/universal-local-tts"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/lame"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/cpp-httplib"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/nlohmann-json"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/miniaudio"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/NOTICE"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/universal-local-tts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/lame/COPYING"
            "${CMAKE_SOURCE_DIR}/third_party/lame/LICENSE" "${CMAKE_SOURCE_DIR}/third_party/lame/UTTS-README.txt"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/lame"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/cpp-httplib/LICENSE"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/cpp-httplib"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/nlohmann-json/LICENSE.MIT"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/nlohmann-json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/miniaudio/LICENSE"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/licenses/miniaudio"
    COMMENT "Staging license texts")

if(UTTS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
