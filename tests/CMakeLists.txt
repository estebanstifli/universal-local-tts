# Unit tests: pure logic plus the scheduler driven by a test-only engine. No model weights needed.
add_executable(utts_unit_tests
    unit/main.cpp
    unit/test_text.cpp
    unit/test_pcm.cpp
    unit/test_catalog.cpp
    unit/test_config.cpp
    unit/test_downloads.cpp
    unit/test_mp3.cpp
    unit/mp3_decoder.cpp
    unit/test_service.cpp
    unit/test_prepare.cpp
    unit/test_check.cpp
    unit/test_system_voices.cpp
    unit/test_speechd.cpp
    unit/test_macvoices.cpp)
target_link_libraries(utts_unit_tests PRIVATE utts_core utts_mp3 utts_miniaudio utts_json utts_speechd_module utts_macvoices_request
    utts_doctest utts_build_flags)
# The catalog that ships is checked as data too.
target_compile_definitions(utts_unit_tests PRIVATE UTTS_SOURCE_CATALOG="${CMAKE_SOURCE_DIR}/catalog/models.json")
add_test(NAME unit COMMAND utts_unit_tests)

# Transport tests: the real IPC and REST servers, the REST access rules and the client SDK, in
# front of a service that runs the test-only engine. No model weights needed.
add_executable(utts_api_tests
    api/main.cpp
    api/test_fetcher.cpp
    api/test_security.cpp
    api/test_ipc.cpp
    api/test_rest.cpp
    api/test_sdk.cpp)
target_link_libraries(utts_api_tests PRIVATE
    utts_ipc_server utts_ipc utts_rest utts_api utts_core utts_client_static utts_sdk_cpp
    utts_json utts_httplib utts_doctest utts_build_flags)
if(MSVC)
    target_compile_options(utts_api_tests PRIVATE /bigobj)
endif()
if(APPLE)
    target_sources(utts_api_tests PRIVATE api/test_mach.cpp)
endif()
add_test(NAME api COMMAND utts_api_tests)
set_tests_properties(api PROPERTIES TIMEOUT 300)

if(UTTS_BUILD_DESKTOP)
    add_subdirectory(desktop)
endif()

if(NOT UTTS_BUILD_SERVICE)
    return()
endif()

# Integration tests: the real audio.cpp engine and real model weights. They are skipped, and say
# so, when the models directory is missing.
add_executable(utts_integration_tests
    integration/main.cpp
    integration/test_engine.cpp
    integration/test_more_models.cpp)
target_link_libraries(utts_integration_tests PRIVATE
    utts_engine_audiocpp utts_core utts_json utts_doctest utts_build_flags)
target_compile_definitions(utts_integration_tests PRIVATE
    UTTS_DEFAULT_TEST_MODELS_DIR="${UTTS_TEST_MODELS_DIR}"
    UTTS_SOURCE_CATALOG="${CMAKE_SOURCE_DIR}/catalog/models.json")
add_dependencies(utts_integration_tests utts_engine_runtime)
add_test(NAME integration COMMAND utts_integration_tests)
set_tests_properties(integration PROPERTIES TIMEOUT 1800)

# Benchmark tool. Not a test: it only measures and prints.
add_executable(utts_bench benchmarks/utts_bench.cpp)
target_link_libraries(utts_bench PRIVATE utts_engine_audiocpp utts_core utts_json utts_build_flags)
add_dependencies(utts_bench utts_engine_runtime utts_catalog)
