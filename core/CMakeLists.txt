# Errors and logging: no dependencies, shared by the service and by thin clients.
add_library(utts_common STATIC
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
    src/service/tts_service.cpp)

if(WIN32)
    target_sources(utts_core PRIVATE src/platform/platform_win.cpp)
    target_link_libraries(utts_core PRIVATE dxgi bcrypt psapi advapi32 shell32 ole32)
else()
    target_sources(utts_core PRIVATE src/platform/platform_posix.cpp)
endif()

target_link_libraries(utts_core
    PUBLIC utts_common Threads::Threads
    PRIVATE utts_build_flags utts_json)

# The audio.cpp adapter: the only code that links the engine library.
if(UTTS_BUILD_SERVICE)
    add_library(utts_engine_audiocpp STATIC src/inference/audiocpp_engine.cpp)
    target_link_libraries(utts_engine_audiocpp
        PUBLIC utts_core
        PRIVATE utts_build_flags utts_json audiocpp)
    add_dependencies(utts_engine_audiocpp utts_engine_runtime)
endif()
