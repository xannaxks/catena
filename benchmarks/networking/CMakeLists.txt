add_executable(catena_networking_benchmarks
	networking_benchmarks.cpp
)

target_link_libraries(catena_networking_benchmarks
	PRIVATE
		catena_validator
		benchmark::benchmark
)

catena_configure_target(catena_networking_benchmarks)
