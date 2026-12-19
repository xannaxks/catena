/*
 * @file primary_node.hpp
 * @brief Primary consensus thread, networking, DAG state, and execution handoff.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

class Database;

/// @brief SPSC rings connecting Primary with Execution.
///
/// Available Batch Ingress is owned by WorkerQueues and consumed by Primary.
/// Ordered Batch Output is produced by Primary and consumed by Execution.
/// Execution Completion is produced by Execution and consumed by Primary.
struct PrimaryQueues {
	BoundedSPSCRing<OrderedBatchOutput> ordered_batch_output;
	BoundedSPSCRing<ExecutionCompletionEvent> execution_completion;

	explicit PrimaryQueues(const PrimaryConfig& config)
		: ordered_batch_output(config.ordered_batch_queue_capacity)
		, execution_completion(config.execution_completion_queue_capacity)
	{
	}

	PrimaryQueues(const PrimaryQueues&) = delete;
	PrimaryQueues& operator=(const PrimaryQueues&) = delete;
};

/// @brief Observability counters for the Primary thread.
struct PrimaryStats {
	std::atomic<std::uint64_t> available_batches_received{0};
	std::atomic<std::uint64_t> headers_created{0};
	std::atomic<std::uint64_t> headers_received{0};
	std::atomic<std::uint64_t> votes_sent{0};
	std::atomic<std::uint64_t> votes_received{0};
	std::atomic<std::uint64_t> certificates_formed{0};
	std::atomic<std::uint64_t> certificates_received{0};
	std::atomic<std::uint64_t> certificate_store_failures{0};
	std::atomic<std::uint64_t> certificate_validation_failures{0};
	std::atomic<std::uint64_t> invalid_messages{0};
	std::atomic<std::uint64_t> frames_dropped{0};
	std::atomic<std::uint64_t> leaders_committed{0};
	std::atomic<std::uint64_t> batches_ordered{0};
	std::atomic<std::uint64_t> blocks_emitted{0};
	std::atomic<std::uint64_t> execution_completions_received{0};
	std::atomic<std::uint64_t> execution_failures{0};
	std::atomic<std::uint64_t> connected_peers{0};
};

/// @brief Owns the single Primary thread, DAG, consensus networking, and ordering.
class PrimaryNode {
public:
	~PrimaryNode();

	PrimaryNode(const PrimaryNode&) = delete;
	PrimaryNode& operator=(const PrimaryNode&) = delete;

	/// @brief Validates configuration and committee keys and constructs a Primary.
	///
	/// @param config Validator configuration.
	/// @param database Shared validator database used for certificate persistence.
	/// @param available_batch_ingress Worker-to-Primary SPSC queue.
	/// @param signing_key This validator's identity key.
	/// @param committee_keys Public key for every committee validator id.
	[[nodiscard]] static Result<std::unique_ptr<PrimaryNode>> create(
		const ValidatorConfig& config,
		Database& database,
		BoundedSPSCRing<AvailableBatch>& available_batch_ingress,
		const SigningKey& signing_key,
		std::map<ValidatorId, PublicKey> committee_keys);

	/// @brief Restores DAG, ordering state, and latest block height from storage.
	///
	/// Must be called before start() when restarting an existing validator.
	/// Recovered certificates are replayed through the deterministic orderer so
	/// batches not present in persisted blocks are emitted again exactly once.
	[[nodiscard]] Status recover();

	/// @brief Binds the Primary listener and starts the Primary thread.
	[[nodiscard]] Status start();

	/// @brief Stops the Primary thread and releases sockets.
	void stop();

	[[nodiscard]] bool running() const noexcept;
	[[nodiscard]] PrimaryQueues& queues() noexcept;
	[[nodiscard]] const PrimaryQueues& queues() const noexcept;
	[[nodiscard]] PrimaryStats& stats() noexcept;
	[[nodiscard]] const PrimaryStats& stats() const noexcept;
	[[nodiscard]] std::uint16_t boundPort() const noexcept;

private:
	PrimaryNode(
		const ValidatorConfig& config,
		Database& database,
		BoundedSPSCRing<AvailableBatch>& available_batch_ingress,
		const SigningKey& signing_key,
		std::map<ValidatorId, PublicKey> committee_keys);

	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace catena::validator
