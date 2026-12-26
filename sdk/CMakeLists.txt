# Client SDK: a C ABI over the local IPC, a header-only C++ wrapper, and examples.
# It contains no engine code; it links only the IPC client.

set(UTTS_SDK_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/c/src/utts.cpp")

# Static variant, for programs that prefer a single file and for the adapters that other
# programs load, such as the SAPI 5 engine.
add_library(utts_client_static STATIC ${UTTS_SDK_SOURCES})
target_compile_definitions(utts_client_static PUBLIC UTTS_STATIC)
target_include_directories(utts_client_static PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/c/include")
target_link_libraries(utts_client_static PRIVATE utts_ipc utts_build_flags ${CMAKE_DL_LIBS})

if(UTTS_SAPI_ONLY)
    return()
endif()

# Shared library, for applications.
add_library(utts_client SHARED ${UTTS_SDK_SOURCES})
target_compile_definitions(utts_client PRIVATE UTTS_BUILDING_LIBRARY)
target_include_directories(utts_client PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/c/include")
target_link_libraries(utts_client PRIVATE utts_ipc utts_build_flags ${CMAKE_DL_LIBS})
set_target_properties(utts_client PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 1)

# C++ wrapper: one header. Link it together with one of the two libraries above.
add_library(utts_sdk_cpp INTERFACE)
target_include_directories(utts_sdk_cpp INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/cpp/include")

# Examples. The C one is compiled as C against the shared library, which is the proof that the
# header is valid C and that nothing but the C ABI is needed.
add_executable(utts_example_c examples/speak_to_wav.c)
target_link_libraries(utts_example_c PRIVATE utts_client)
if(MSVC)
    target_compile_options(utts_example_c PRIVATE /W4 /utf-8)
else()
    target_compile_options(utts_example_c PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(utts_example_cpp examples/list_and_speak.cpp)
target_link_libraries(utts_example_cpp PRIVATE utts_client_static utts_sdk_cpp utts_build_flags)
