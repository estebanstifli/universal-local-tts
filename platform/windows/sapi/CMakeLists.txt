# Windows SAPI 5: the engine DLL that SAPI loads into every application that uses one of our
# voices, and the registry code it shares with the registration tool and the tests.

add_library(utts_sapi_support STATIC
    src/registry.cpp
    src/speech_plan.cpp)
target_include_directories(utts_sapi_support PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(utts_sapi_support
    PUBLIC advapi32
    PRIVATE utts_build_flags)

if(NOT UTTS_SAPI_ONLY)
    return()
endif()

# The engine. It links the client SDK and the C runtime statically: it must load into programs
# it knows nothing about, next to whatever runtime they bring. One file name per architecture,
# because both sit in the same directory, next to utts-service.exe.
add_library(utts_sapi SHARED
    src/dll.cpp
    src/engine.cpp
    src/utts-sapi.def)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set_target_properties(utts_sapi PROPERTIES OUTPUT_NAME utts-sapi64)
else()
    set_target_properties(utts_sapi PROPERTIES OUTPUT_NAME utts-sapi32)
endif()
target_link_libraries(utts_sapi PRIVATE
    utts_sapi_support utts_client_static utts_build_flags sapi ole32)
