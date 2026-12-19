add_executable(catena_consensus_benchmarks
	consensus_benchmarks.cpp
)

target_link_libraries(catena_consensus_benchmarks
	PRIVATE
		catena_validator
		benchmark::benchmark
)

catena_configure_target(catena_consensus_benchmarks)
