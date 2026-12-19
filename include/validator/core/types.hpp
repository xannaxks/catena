/*
 * @file types.hpp
 * @brief Core value types shared by Worker, Primary, and storage.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

namespace catena::validator {

/// @brief Size of a content hash in bytes.
inline constexpr std::size_t kHashSize = 32;

/// @brief Content identifier for batches, blocks, and headers.
struct Hash {
	std::array<std::uint8_t, kHashSize> bytes{};

	/// @brief Returns true when every byte is zero (the unset hash).
	[[nodiscard]] constexpr bool isZero() const noexcept
	{
		for (const auto byte : bytes)
		{
			if (byte != 0)
			{
				return false;
			}
		}
		return true;
	}

	friend constexpr bool operator==(const Hash&, const Hash&) noexcept = default;
	friend constexpr auto operator<=>(const Hash&, const Hash&) noexcept = default;
};

/// @brief Unique identifier of a validator in the permissioned committee.
using ValidatorId = std::uint32_t;

/// @brief Sentinel value for an unset validator identifier.
inline constexpr ValidatorId kInvalidValidatorId = std::numeric_limits<ValidatorId>::max();

/// @brief Unique identifier assigned to a batch by its authoring Worker.
using BatchId = std::uint64_t;

/// @brief Sentinel value for an unset batch identifier.
inline constexpr BatchId kInvalidBatchId = std::numeric_limits<BatchId>::max();

/// @brief Identifier of a preallocated receive-buffer slot.
using BufferSlot = std::uint32_t;

/// @brief Sentinel value for an unset buffer slot.
inline constexpr BufferSlot kInvalidBufferSlot = std::numeric_limits<BufferSlot>::max();

/// @brief Owned serialized transaction payload.
struct Transaction {
	std::vector<std::byte> payload;
};

/// @brief Non-owning reference to one framed transaction inside a receive buffer.
///
/// The referenced buffer slot remains owned by the producer until the descriptor
/// is successfully published to a queue. After publication the consumer owns the
/// slot and must release it back to the buffer pool only after processing.
struct TransactionDescriptor {
	BufferSlot buffer_slot{kInvalidBufferSlot};
	std::uint32_t offset{};
	std::uint32_t length{};
};

/// @brief Metadata identifying a persisted batch without copying its payload.
struct BatchDescriptor {
	BatchId id{};
	Hash hash{};
	ValidatorId author{};
	std::uint32_t transaction_count{};
	std::uint64_t byte_size{};
};

/// @brief Stored batch including its serialized transactions.
struct Batch {
	BatchDescriptor descriptor{};
	std::uint64_t timestamp{};
	std::vector<std::byte> serialized_transactions;
};

/// @brief Result of persisting an incoming batch.
enum class PersistenceOutcome : std::uint8_t {
	persisted,         ///< The batch was written durably by this operation.
	already_persisted, ///< A durable copy already existed; no second write was needed.
	failed,            ///< Persistence failed; no success ACK may be sent.
};

/// @brief Event published by Worker Main after handling an incoming batch.
struct PersistenceCompletionEvent {
	BatchDescriptor batch{};
	PersistenceOutcome outcome{PersistenceOutcome::failed};
};

/// @brief Event published by Worker Propagate when the ACK threshold is reached.
struct DisseminationCompletionEvent {
	BatchDescriptor batch{};
	std::uint32_t acknowledged_peers{};
};

static_assert(std::is_trivially_copyable_v<Hash>);
static_assert(std::is_trivially_copyable_v<TransactionDescriptor>);
static_assert(std::is_trivially_copyable_v<BatchDescriptor>);
static_assert(std::is_trivially_copyable_v<PersistenceCompletionEvent>);
static_assert(std::is_trivially_copyable_v<DisseminationCompletionEvent>);

} // namespace catena::validator
