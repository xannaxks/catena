add_executable(catena_end_to_end_benchmarks
	end_to_end_benchmarks.cpp
)

target_link_libraries(catena_end_to_end_benchmarks
	PRIVATE
		catena_validator
		benchmark::benchmark
)

catena_configure_target(catena_end_to_end_benchmarks)
