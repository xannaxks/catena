add_executable(catena_unit_tests
    validator/components/lock_free/spsc_test.cpp
    validator/core/types_test.cpp
    validator/core/config_test.cpp
)

target_link_libraries(catena_unit_tests
    PRIVATE
        catena_validator
        catena_options
        catena_sanitizers
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(catena_unit_tests)
