#include "validator/worker/batch_builder.hpp"

#include "validator/core/batch.hpp"

namespace catena::validator {

BatchBuilder::BatchBuilder(
	std::size_t max_transactions,
	std::size_t max_bytes,
	std::uint32_t max_delay_ms)
	: max_transactions_(max_transactions)
	, max_bytes_(max_bytes)
	, max_delay_ms_(max_delay_ms)
{
}

bool BatchBuilder::canAdd(std::size_t bytes) const noexcept
{
	if (transaction_count_ >= max_transactions_)
	{
		return false;
	}
	return bytes <= max_bytes_ - serialized_.size();
}

Status BatchBuilder::addTransaction(std::span<const std::byte> serialized, std::uint64_t now_ms)
{
	if (serialized.size() != kTransactionSerializedSize)
	{
		return Status::error(ErrorCode::invalid_argument, "transaction payload has invalid size");
	}
	if (!canAdd(serialized.size()))
	{
		return Status::error(ErrorCode::queue_full, "transaction does not fit in current batch");
	}
	if (!has_first_transaction_)
	{
		has_first_transaction_ = true;
		first_transaction_ms_ = now_ms;
	}
	serialized_.insert(serialized_.end(), serialized.begin(), serialized.end());
	++transaction_count_;
	return Status::success();
}

bool BatchBuilder::reachedSizeThreshold() const noexcept
{
	if (transaction_count_ == 0)
	{
		return false;
	}
	return transaction_count_ >= max_transactions_ || serialized_.size() >= max_bytes_;
}

bool BatchBuilder::delayExpired(std::uint64_t now_ms) const noexcept
{
	if (!has_first_transaction_)
	{
		return false;
	}
	return now_ms >= first_transaction_ms_
		&& now_ms - first_transaction_ms_ >= static_cast<std::uint64_t>(max_delay_ms_);
}

Result<Batch> BatchBuilder::finalize(ValidatorId author, BatchId id, std::uint64_t timestamp_ms)
{
	if (transaction_count_ == 0)
	{
		return makeError(ErrorCode::invalid_state, "cannot finalize an empty batch");
	}
	Batch batch{};
	batch.descriptor.id = id;
	batch.descriptor.author = author;
	batch.descriptor.transaction_count = static_cast<std::uint32_t>(transaction_count_);
	batch.descriptor.byte_size = static_cast<std::uint64_t>(serialized_.size());
	batch.timestamp = timestamp_ms;
	batch.serialized_transactions = std::move(serialized_);

	const auto hash = computeBatchHash(batch);
	if (!hash.has_value())
	{
		reset();
		return std::unexpected(hash.error());
	}
	batch.descriptor.hash = *hash;
	reset();
	return batch;
}

void BatchBuilder::reset()
{
	serialized_.clear();
	transaction_count_ = 0;
	has_first_transaction_ = false;
	first_transaction_ms_ = 0;
}

} // namespace catena::validator
