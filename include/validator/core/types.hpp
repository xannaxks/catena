/*
 * @file types.hpp
 * @brief Core value types shared by Worker, Primary, execution, and storage.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

#include "validator/core/status.hpp"

namespace catena::validator {

/// @brief Size of a content hash in bytes.
inline constexpr std::size_t kHashSize = 32;

/// @brief Size of a public key in bytes.
inline constexpr std::size_t kPublicKeySize = 32;

/// @brief Size of an Ed25519 signature in bytes.
inline constexpr std::size_t kSignatureSize = 64;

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

/// @brief Account or validator public key.
struct PublicKey {
	std::array<std::uint8_t, kPublicKeySize> bytes{};

	/// @brief Returns true when every byte is zero (the unset key).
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

	friend constexpr bool operator==(const PublicKey&, const PublicKey&) noexcept = default;
	friend constexpr auto operator<=>(const PublicKey&, const PublicKey&) noexcept = default;
};

/// @brief Ed25519 signature bytes.
using Signature = std::array<std::uint8_t, kSignatureSize>;

/// @brief Hash functor for PublicKey maps.
struct PublicKeyHash {
	[[nodiscard]] std::size_t operator()(const PublicKey& key) const noexcept
	{
		std::size_t hash = 1469598103934665603ULL;
		for (const auto byte : key.bytes)
		{
			hash ^= static_cast<std::size_t>(byte);
			hash *= 1099511628211ULL;
		}
		return hash;
	}
};

/// @brief Hash functor for Hash-keyed maps.
struct HashHash {
	[[nodiscard]] std::size_t operator()(const Hash& key) const noexcept
	{
		std::size_t hash = 1469598103934665603ULL;
		for (const auto byte : key.bytes)
		{
			hash ^= static_cast<std::size_t>(byte);
			hash *= 1099511628211ULL;
		}
		return hash;
	}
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

/// @brief Structured transaction payload.
struct Transaction {
	PublicKey sender{};
	PublicKey recipient{};
	std::uint64_t amount{};
	std::uint64_t nonce{};
	Signature signature{};
};

/// @brief Canonical serialized size of the unsigned transaction body in bytes.
inline constexpr std::size_t kTransactionBodySize =
	kPublicKeySize + kPublicKeySize + 8 + 8;

/// @brief Canonical serialized size of a signed Transaction in bytes.
inline constexpr std::size_t kTransactionSerializedSize =
	kTransactionBodySize + kSignatureSize;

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

/// @brief Finalized account balance and nonce.
struct AccountState {
	std::uint64_t balance{};
	std::uint64_t nonce{};
};

/// @brief A single account state update.
struct AccountUpdate {
	PublicKey public_key{};
	AccountState state{};
};

/// @brief Reference to an ordered batch inside a finalized block.
struct OrderedBatchRef {
	BatchId id{};
	Hash hash{};
};

/// @brief Finalized block metadata and ordered batch references.
struct Block {
	std::uint64_t height{};
	Hash hash{};
	Hash previous_hash{};
	std::uint64_t timestamp{};
	std::vector<OrderedBatchRef> batches;
	Hash state_root{};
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
	std::uint64_t timestamp{};
};

/// @brief Incoming peer batch awaiting persistence by Worker Main.
struct IncomingBatch {
	BatchDescriptor batch{};
	BufferSlot buffer_slot{kInvalidBufferSlot};
	std::uint32_t payload_length{};
};

/// @brief Locally persisted batch awaiting dissemination by Worker Propagate.
struct OutboundBatch {
	BatchDescriptor batch{};
	BufferSlot buffer_slot{kInvalidBufferSlot};
	std::uint32_t payload_length{};
	std::uint64_t timestamp{};
};

/// @brief Batch descriptor forwarded from Worker Main to Primary.
struct AvailableBatch {
	BatchDescriptor batch{};
	std::uint64_t timestamp{};
};

/// @brief Flags carried by an ordered batch output event.
enum class OrderedOutputFlags : std::uint8_t {
	none = 0,
	last_in_block = 1,
};

/// @brief Consensus-ordered batch descriptor emitted by Primary to execution.
struct OrderedBatchOutput {
	std::uint64_t block_height{};
	std::uint64_t consensus_round{};
	std::uint64_t timestamp{};
	BatchDescriptor batch{};
	std::uint8_t flags{};
};

/// @brief Execution completion notification from execution to Primary.
struct ExecutionCompletionEvent {
	std::uint64_t block_height{};
	Hash block_hash{};
	ErrorCode status{ErrorCode::ok};
};

static_assert(std::is_trivially_copyable_v<Hash>);
static_assert(std::is_trivially_copyable_v<PublicKey>);
static_assert(std::is_trivially_copyable_v<TransactionDescriptor>);
static_assert(std::is_trivially_copyable_v<BatchDescriptor>);
static_assert(std::is_trivially_copyable_v<PersistenceCompletionEvent>);
static_assert(std::is_trivially_copyable_v<DisseminationCompletionEvent>);
static_assert(std::is_trivially_copyable_v<IncomingBatch>);
static_assert(std::is_trivially_copyable_v<OutboundBatch>);
static_assert(std::is_trivially_copyable_v<AvailableBatch>);
static_assert(std::is_trivially_copyable_v<OrderedBatchOutput>);
static_assert(std::is_trivially_copyable_v<ExecutionCompletionEvent>);

} // namespace catena::validator
