# Errors, logging and the mark that says a sound file was made by a machine: no dependencies,
# shared by the service and by thin clients.
add_library(utts_common STATIC
    src/audio/provenance.cpp
    src/error.cpp
    src/log.cpp)
target_include_directories(utts_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_common PRIVATE utts_build_flags)

if(UTTS_SAPI_ONLY)
    return()
endif()

# The TTS core: text, audio, catalog and the scheduling service. It reaches the inference engine
# only through the IEngine interface, so it builds and is tested without audio.cpp.
add_library(utts_core STATIC
    src/config.cpp
    src/text/text.cpp
    src/audio/pcm.cpp
    src/models/catalog.cpp
    src/models/downloader.cpp
    src/models/voice_store.cpp
    src/models/sha256.cpp
    src/inference/target.cpp
    src/inference/system_voices.cpp
    src/service/check.cpp
    src/service/tts_service.cpp)

# Model downloads use what the system brings: WinHTTP, or libcurl loaded when first needed.
if(WIN32)
    target_sources(utts_core PRIVATE src/platform/platform_win.cpp src/platform/http_win.cpp
        src/inference/system_voices_win.cpp)
    target_link_libraries(utts_core PRIVATE dxgi bcrypt psapi advapi32 shell32 ole32 shlwapi winhttp)
else()
    target_sources(utts_core PRIVATE src/platform/platform_posix.cpp src/platform/http_posix.cpp)
    target_link_libraries(utts_core PRIVATE ${CMAKE_DL_LIBS})
endif()

target_link_libraries(utts_core
    PUBLIC utts_common Threads::Threads
    PRIVATE utts_build_flags utts_json)

# MP3 output, encoded by LAME. A library of its own: LAME is LGPL, and only the programs that
# write MP3 are to contain it.
add_library(utts_mp3 STATIC src/audio/mp3.cpp)
target_link_libraries(utts_mp3
    PUBLIC utts_common
    PRIVATE utts_lame utts_build_flags)

# The audio.cpp adapter: the only code that links the engine library.
if(UTTS_BUILD_SERVICE)
    add_library(utts_engine_audiocpp STATIC src/inference/audiocpp_engine.cpp)
    target_link_libraries(utts_engine_audiocpp
        PUBLIC utts_core
        PRIVATE utts_build_flags utts_json audiocpp ${CMAKE_DL_LIBS})
    # ${CMAKE_DL_LIBS}: the devices of the engine are asked of the ggml the engine brings, by name.
    add_dependencies(utts_engine_audiocpp utts_engine_runtime)
    # audio.cpp reads the paths it is given in the code page of the process. Every program that
    # embeds the engine gets a manifest that makes that UTF-8, so that a model kept in a folder
    # named in any script loads; platform::path_for_narrow_api sees to the Windows versions
    # that ignore the manifest.
    if(MSVC)
        target_sources(utts_engine_audiocpp INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/resources/utf8-code-page.manifest)
    endif()
endif()
