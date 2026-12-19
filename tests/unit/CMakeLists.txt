add_executable(catena_unit_tests
    validator/components/lock_free/spsc_test.cpp
    validator/core/types_test.cpp
    validator/core/config_test.cpp
    validator/core/crypto_test.cpp
    validator/storage/database_test.cpp
    validator/storage/batch_store_test.cpp
    validator/storage/block_store_test.cpp
    validator/storage/codec_test.cpp
    validator/primary/primary_consensus_test.cpp
    validator/execution/execution_node_test.cpp
    validator/worker/worker_framing_test.cpp
    validator/worker/worker_components_test.cpp
)

target_link_libraries(catena_unit_tests
    PRIVATE
        catena_validator
        catena_options
        catena_sanitizers
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(catena_unit_tests ${CATENA_GTEST_PROPERTIES})
