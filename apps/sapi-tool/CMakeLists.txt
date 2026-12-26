# utts-sapi: registers the service's voices with Windows SAPI 5 and removes them.
add_executable(utts_sapi_tool main.cpp)
set_target_properties(utts_sapi_tool PROPERTIES OUTPUT_NAME utts-sapi)
target_link_libraries(utts_sapi_tool PRIVATE
    utts_sapi_support utts_client_static utts_json utts_build_flags shell32 advapi32)
