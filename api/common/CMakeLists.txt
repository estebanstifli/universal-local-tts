# The management API as JSON, shared by the IPC and REST transports.
add_library(utts_api STATIC src/api.cpp)
target_include_directories(utts_api PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_api
    PUBLIC utts_core utts_json
    PRIVATE utts_build_flags)
