# Unit tests: pure logic plus the scheduler driven by a test-only engine. No model weights needed.
add_executable(utts_unit_tests
    unit/main.cpp
    unit/test_text.cpp
    unit/test_pcm.cpp
    unit/test_catalog.cpp
    unit/test_config.cpp
    unit/test_service.cpp)
target_link_libraries(utts_unit_tests PRIVATE utts_core utts_json utts_doctest utts_build_flags)
add_test(NAME unit COMMAND utts_unit_tests)

# Integration tests: the real audio.cpp engine and real model weights. They are skipped, and say
# so, when the models directory is missing.
add_executable(utts_integration_tests
    integration/main.cpp
    integration/test_engine.cpp)
target_link_libraries(utts_integration_tests PRIVATE utts_core utts_json utts_doctest utts_build_flags)
target_compile_definitions(utts_integration_tests PRIVATE
    UTTS_DEFAULT_TEST_MODELS_DIR="${UTTS_TEST_MODELS_DIR}"
    UTTS_SOURCE_CATALOG="${CMAKE_SOURCE_DIR}/catalog/models.json")
add_dependencies(utts_integration_tests utts_engine_runtime)
add_test(NAME integration COMMAND utts_integration_tests)
set_tests_properties(integration PROPERTIES TIMEOUT 600)

# Benchmark tool. Not a test: it only measures and prints.
add_executable(utts_bench benchmarks/utts_bench.cpp)
target_link_libraries(utts_bench PRIVATE utts_core utts_json utts_build_flags)
add_dependencies(utts_bench utts_engine_runtime utts_catalog)
