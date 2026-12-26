# Errors and logging: no dependencies, shared by the service and by thin clients.
add_library(utts_common STATIC
    src/error.cpp
    src/log.cpp)
target_include_directories(utts_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_common PRIVATE utts_build_flags)

if(NOT UTTS_BUILD_SERVICE)
    return()
endif()

add_library(utts_core STATIC
    src/config.cpp
    src/text/text.cpp
    src/audio/pcm.cpp
    src/models/catalog.cpp
    src/inference/audiocpp_engine.cpp
    src/service/tts_service.cpp)

if(WIN32)
    target_sources(utts_core PRIVATE src/platform/platform_win.cpp)
    target_link_libraries(utts_core PRIVATE dxgi bcrypt psapi advapi32 shell32 ole32)
else()
    target_sources(utts_core PRIVATE src/platform/platform_posix.cpp)
endif()

target_link_libraries(utts_core
    PUBLIC utts_common Threads::Threads
    PRIVATE utts_build_flags utts_json audiocpp)
add_dependencies(utts_core utts_engine_runtime)
