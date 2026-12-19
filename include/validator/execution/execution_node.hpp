/*
 * @file execution_node.hpp
 * @brief Deterministic transaction execution and finalized state commit.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/config.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

class Database;

/// @brief Computes the canonical block hash over all block fields except @ref Block::hash.
///
/// The hash covers version 1, height, previous hash, timestamp, ordered batch
/// references, and state root using little-endian canonical encoding.
[[nodiscard]] Hash computeBlockHash(const Block& block);

/// @brief Computes the deterministic state root for a finalized account set.
///
/// Accounts are ordered by ascending public key bytes and encoded as
/// `public_key (32) || balance u64 LE || nonce u64 LE`. The root is SHA-256 over
/// the concatenation of all records.
[[nodiscard]] Hash computeStateRoot(const std::map<PublicKey, AccountState>& accounts);

/// @brief Observability counters for the Execution thread.
struct ExecutionStats {
	std::atomic<std::uint64_t> blocks_executed{0};
	std::atomic<std::uint64_t> batches_executed{0};
	std::atomic<std::uint64_t> transactions_applied{0};
	std::atomic<std::uint64_t> transactions_rejected{0};
	std::atomic<std::uint64_t> execution_failures{0};
	std::atomic<std::uint64_t> completions_emitted{0};
	std::atomic<std::uint64_t> last_committed_height{0};
};

/// @brief Owns the single Execution thread and deterministic finalized-state commit.
///
/// The execution thread consumes Ordered Batch Output events from Primary,
/// loads referenced batches from storage, applies transactions in consensus
/// order, and atomically commits each block, account update set, and latest
/// block metadata through StateStore. Pending account updates for the block in
/// progress are kept separate from the finalized account cache, which is only
/// updated after a successful commit.
class ExecutionNode {
public:
	~ExecutionNode();

	ExecutionNode(const ExecutionNode&) = delete;
	ExecutionNode& operator=(const ExecutionNode&) = delete;

	/// @brief Validates configuration and constructs an Execution subsystem.
	[[nodiscard]] static Result<std::unique_ptr<ExecutionNode>> create(
		const ValidatorConfig& config,
		Database& database,
		BoundedSPSCRing<OrderedBatchOutput>& ordered_batch_output,
		BoundedSPSCRing<ExecutionCompletionEvent>& execution_completion);

	/// @brief Verifies persisted block/state consistency and initializes the finalized cache.
	///
	/// Must be called before start() when restarting an existing validator. May
	/// be called implicitly by start() when not already recovered.
	[[nodiscard]] Status recover();

	/// @brief Starts the Execution thread.
	[[nodiscard]] Status start();

	/// @brief Stops the Execution thread.
	void stop();

	[[nodiscard]] bool running() const noexcept;
	[[nodiscard]] bool failed() const noexcept;
	[[nodiscard]] ExecutionStats& stats() noexcept;
	[[nodiscard]] const ExecutionStats& stats() const noexcept;

private:
	ExecutionNode(
		const ValidatorConfig& config,
		Database& database,
		BoundedSPSCRing<OrderedBatchOutput>& ordered_batch_output,
		BoundedSPSCRing<ExecutionCompletionEvent>& execution_completion);

	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace catena::validator
