add_library(catena_api STATIC
	deployment.cpp
	json.cpp
	http_server.cpp
	validator_api.cpp
)

target_include_directories(catena_api
	PUBLIC
		${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(catena_api
	PUBLIC
		catena_validator
		OpenSSL::Crypto
	PRIVATE
		catena_options
		catena_sanitizers
)

catena_enable_ipo(catena_api)

add_executable(catena-validator-api
	main.cpp
)

target_link_libraries(catena-validator-api
	PRIVATE
		catena_api
		catena_options
		catena_sanitizers
)

catena_enable_ipo(catena-validator-api)
