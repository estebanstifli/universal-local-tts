add_executable(utts-service main.cpp)
target_link_libraries(utts-service PRIVATE
    utts_engine_audiocpp utts_core utts_api utts_ipc_server utts_rest utts_build_flags)
add_dependencies(utts-service utts_engine_runtime utts_catalog)
