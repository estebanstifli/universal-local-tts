# Client side of the local IPC: wire protocol, transport and client. Depends on nothing but the
# error/log library, so platform adapters can link it without pulling in the engine.
add_library(utts_ipc STATIC
    src/protocol.cpp
    src/client.cpp
    src/launcher.cpp)
if(WIN32)
    target_sources(utts_ipc PRIVATE src/transport_win.cpp)
    target_link_libraries(utts_ipc PRIVATE advapi32)
else()
    target_sources(utts_ipc PRIVATE src/transport_posix.cpp)
endif()
if(APPLE)
    # Byte streams over XPC, for the voice extension, which runs in a sandbox.
    target_sources(utts_ipc PRIVATE src/transport_mach.cpp)
endif()
target_include_directories(utts_ipc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_ipc
    PUBLIC utts_common utts_json Threads::Threads
    PRIVATE utts_build_flags)

if(UTTS_SAPI_ONLY)
    return()
endif()

# Server side: needs the TTS core.
add_library(utts_ipc_server STATIC src/server.cpp)
target_link_libraries(utts_ipc_server
    PUBLIC utts_ipc utts_core utts_api
    PRIVATE utts_build_flags)
