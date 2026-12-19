/*
 * @file dissemination_tracker.hpp
 * @brief Per-batch peer ACK tracking and deduplication for Worker Propagate.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Result of recording one peer persistence ACK.
enum class AckOutcome : std::uint8_t {
	unknown_batch,
	duplicate,
	failure,
	counted,
	threshold_reached,
};

/// @brief Tracks outstanding outbound batches and unique successful peer ACKs.
///
/// This is an initial counter-based dissemination mechanism. It is not a
/// cryptographic Narwhal availability certificate.
class DisseminationTracker {
public:
	struct Entry {
		OutboundBatch batch{};
		std::unordered_set<ValidatorId> acked_by;
		std::uint32_t retries{0};
		std::uint64_t last_sent_ms{0};
		bool completion_emitted{false};
	};

	explicit DisseminationTracker(std::size_t ack_threshold);

	/// @brief Registers an outbound batch.
	/// @return false when a batch with the same hash is already tracked.
	/// @param completion_due set true when the threshold is already satisfied.
	bool add(const OutboundBatch& batch, std::uint64_t now_ms, bool& completion_due);

	/// @brief Records a peer ACK. Duplicate peer ACKs do not increment the counter.
	[[nodiscard]] AckOutcome recordAck(
		const Hash& hash,
		ValidatorId peer,
		bool success,
		std::uint32_t& acknowledged_peers);

	/// @brief Returns true when @p hash is still tracked.
	[[nodiscard]] bool contains(const Hash& hash) const;

	/// @brief Returns true when @p peer has already acknowledged @p hash.
	[[nodiscard]] bool isAcked(const Hash& hash, ValidatorId peer) const;

	/// @brief Returns the tracked entry, or nullptr when absent.
	[[nodiscard]] const Entry* find(const Hash& hash) const;

	/// @brief Returns tracked batches whose retry interval has elapsed.
	[[nodiscard]] std::vector<const Entry*> collectRetryCandidates(
		std::uint64_t now_ms,
		std::uint64_t retry_interval_ms) const;

	/// @brief Records a retransmission attempt for @p hash and returns the new retry count.
	std::uint32_t markRetried(const Hash& hash, std::uint64_t now_ms);

	/// @brief Removes a completed or abandoned batch from tracking.
	void remove(const Hash& hash);

	[[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
	[[nodiscard]] std::size_t threshold() const noexcept { return ack_threshold_; }

private:
	std::size_t ack_threshold_{};
	std::unordered_map<Hash, Entry, HashHash> entries_;
};

} // namespace catena::validator
