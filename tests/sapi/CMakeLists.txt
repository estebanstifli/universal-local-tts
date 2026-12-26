# Tests of the SAPI 5 engine: its text planning, and the engine itself driven through SAPI's own
# voice object. The second part needs a service executable and a model, and skips without them.
add_executable(utts_sapi_tests
    main.cpp
    test_plan.cpp
    test_engine.cpp)
target_link_libraries(utts_sapi_tests PRIVATE
    utts_sapi_support utts_client_static utts_doctest utts_build_flags sapi ole32)
add_dependencies(utts_sapi_tests utts_sapi)

add_test(NAME sapi COMMAND utts_sapi_tests)
set_tests_properties(sapi PROPERTIES TIMEOUT 900)
if(UTTS_SAPI_TEST_SERVICE AND UTTS_TEST_MODELS_DIR)
    set_tests_properties(sapi PROPERTIES ENVIRONMENT
        "UTTS_SAPI_TEST_SERVICE=${UTTS_SAPI_TEST_SERVICE};UTTS_TEST_MODELS_DIR=${UTTS_TEST_MODELS_DIR}")
endif()
