/*
 * @file batch_builder.hpp
 * @brief Accumulates serialized transactions into batches using configured thresholds.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Builds batches bounded by transaction count, byte size, and delay.
class BatchBuilder {
public:
	BatchBuilder(std::size_t max_transactions, std::size_t max_bytes, std::uint32_t max_delay_ms);

	/// @brief Returns true when one more transaction of @p bytes fits in the current batch.
	[[nodiscard]] bool canAdd(std::size_t bytes) const noexcept;

	/// @brief Appends one serialized transaction and records @p now_ms for delay tracking.
	[[nodiscard]] Status addTransaction(std::span<const std::byte> serialized, std::uint64_t now_ms);

	/// @brief Returns true when the current batch has reached a size/count threshold.
	[[nodiscard]] bool reachedSizeThreshold() const noexcept;

	/// @brief Returns true when a non-empty batch has exceeded the maximum delay.
	[[nodiscard]] bool delayExpired(std::uint64_t now_ms) const noexcept;

	/// @brief Finalizes the current batch, assigns identity/hash, and resets the builder.
	[[nodiscard]] Result<Batch> finalize(
		ValidatorId author,
		BatchId id,
		std::uint64_t timestamp_ms);

	/// @brief Discards the current in-progress batch.
	void reset();

	[[nodiscard]] bool empty() const noexcept { return serialized_.empty(); }
	[[nodiscard]] std::size_t transactionCount() const noexcept { return transaction_count_; }
	[[nodiscard]] std::size_t byteSize() const noexcept { return serialized_.size(); }

private:
	std::size_t max_transactions_{};
	std::size_t max_bytes_{};
	std::uint32_t max_delay_ms_{};
	std::vector<std::byte> serialized_;
	std::size_t transaction_count_{0};
	bool has_first_transaction_{false};
	std::uint64_t first_transaction_ms_{0};
};

} // namespace catena::validator
