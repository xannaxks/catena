set(CATENA_INTEGRATION_TEST_SOURCES
	validator/spsc_handoff_test.cpp
	validator/worker_node_test.cpp
	validator/primary_node_test.cpp
	validator/validator_node_test.cpp
)

if(TARGET catena_api)
	list(APPEND CATENA_INTEGRATION_TEST_SOURCES
		api/deployment_test.cpp
		api/validator_api_test.cpp
	)
endif()

add_executable(catena_integration_tests
	${CATENA_INTEGRATION_TEST_SOURCES}
)

target_link_libraries(catena_integration_tests
	PRIVATE
		catena_validator
		catena_options
		catena_sanitizers
		GTest::gtest_main
)

if(TARGET catena_api)
	target_link_libraries(catena_integration_tests PRIVATE catena_api)
endif()

include(GoogleTest)
gtest_discover_tests(catena_integration_tests ${CATENA_GTEST_PROPERTIES})
