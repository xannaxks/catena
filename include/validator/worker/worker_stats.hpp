/*
 * @file worker_stats.hpp
 * @brief Atomic counters exposed for observability and tests.
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace catena::validator {

/// @brief Worker runtime counters. Counters are monotonic and atomic.
struct WorkerStats {
	std::atomic<std::uint64_t> accepted_connections{0};
	std::atomic<std::uint64_t> accepted_transactions{0};
	std::atomic<std::uint64_t> local_batches_persisted{0};
	std::atomic<std::uint64_t> incoming_batches_persisted{0};
	std::atomic<std::uint64_t> incoming_batches_duplicate{0};
	std::atomic<std::uint64_t> persistence_failures{0};
	std::atomic<std::uint64_t> dissemination_completions{0};
	std::atomic<std::uint64_t> connected_peers{0};
	std::atomic<std::uint64_t> peer_batches_received{0};
	std::atomic<std::uint64_t> peer_batches_sent{0};
	std::atomic<std::uint64_t> retries_exhausted{0};
};

} // namespace catena::validator
