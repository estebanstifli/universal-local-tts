# Local HTTP API: OpenAI-compatible speech endpoint plus management extensions.
add_library(utts_rest STATIC
    src/security.cpp
    src/server.cpp)
target_include_directories(utts_rest PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_rest
    PUBLIC utts_api
    PRIVATE utts_mp3 utts_httplib utts_build_flags)
if(MSVC)
    # httplib.h is one very large header.
    target_compile_options(utts_rest PRIVATE /bigobj)
endif()
