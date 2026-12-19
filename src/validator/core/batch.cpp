#include "validator/core/batch.hpp"

#include <cstdint>
#include <limits>
#include <vector>

#include "validator/core/crypto.hpp"

namespace catena::validator {

namespace {

void appendU32(std::vector<std::byte>& out, std::uint32_t value)
{
	for (std::size_t i = 0; i < 4; ++i)
	{
		out.push_back(static_cast<std::byte>((value >> (8U * i)) & 0xFFU));
	}
}

void appendU64(std::vector<std::byte>& out, std::uint64_t value)
{
	for (std::size_t i = 0; i < 8; ++i)
	{
		out.push_back(static_cast<std::byte>((value >> (8U * i)) & 0xFFU));
	}
}

} // namespace

Result<Hash> computeBatchHash(const Batch& batch)
{
	std::vector<std::byte> encoded;
	encoded.reserve(8 + 4 + 8 + 4 + 8 + batch.serialized_transactions.size());
	appendU64(encoded, batch.descriptor.id);
	appendU32(encoded, batch.descriptor.author);
	appendU64(encoded, batch.timestamp);
	appendU32(encoded, batch.descriptor.transaction_count);
	appendU64(encoded, batch.descriptor.byte_size);
	encoded.insert(
		encoded.end(),
		batch.serialized_transactions.begin(),
		batch.serialized_transactions.end());
	return sha256(std::span<const std::byte>(encoded));
}

Status validateBatch(const Batch& batch, std::size_t max_batch_size)
{
	const auto& descriptor = batch.descriptor;
	if (descriptor.id == kInvalidBatchId)
	{
		return Status::error(ErrorCode::invalid_argument, "batch identifier is unset");
	}
	if (descriptor.transaction_count == 0)
	{
		return Status::error(ErrorCode::invalid_argument, "batch must contain at least one transaction");
	}
	if (descriptor.byte_size != batch.serialized_transactions.size())
	{
		return Status::error(ErrorCode::invalid_argument, "batch byte size does not match payload");
	}
	if (descriptor.byte_size > max_batch_size)
	{
		return Status::error(ErrorCode::invalid_argument, "batch exceeds maximum configured size");
	}
	if (descriptor.transaction_count
		> std::numeric_limits<std::size_t>::max() / kTransactionSerializedSize)
	{
		return Status::error(ErrorCode::invalid_argument, "batch transaction count overflows");
	}
	if (descriptor.byte_size
		!= static_cast<std::size_t>(descriptor.transaction_count) * kTransactionSerializedSize)
	{
		return Status::error(ErrorCode::invalid_argument, "batch payload is not a whole number of transactions");
	}

	const auto computed = computeBatchHash(batch);
	if (!computed.has_value())
	{
		return computed.error();
	}
	if (*computed != descriptor.hash)
	{
		return Status::error(ErrorCode::corruption, "batch hash does not match content");
	}
	return Status::success();
}

} // namespace catena::validator
