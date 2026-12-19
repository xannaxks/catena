add_executable(catena_integration_tests
	validator/spsc_handoff_test.cpp
	validator/worker_node_test.cpp
	validator/primary_node_test.cpp
	validator/validator_node_test.cpp
)

target_link_libraries(catena_integration_tests
	PRIVATE
		catena_validator
		catena_options
		catena_sanitizers
		GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(catena_integration_tests ${CATENA_GTEST_PROPERTIES})
