/*
 * @file codec.hpp
 * @brief Binary serialization primitives and storage object codecs.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Little-endian binary writer backed by a contiguous byte buffer.
class BinaryWriter {
public:
	void writeU8(std::uint8_t value);
	void writeU16(std::uint16_t value);
	void writeU32(std::uint32_t value);
	void writeU64(std::uint64_t value);
	void writeBool(bool value);
	void writeBytes(std::span<const std::byte> bytes);
	void writeBytes(std::span<const std::uint8_t> bytes);
	void writeString(std::string_view value);
	void writeHash(const Hash& hash);
	void writePublicKey(const PublicKey& key);
	void writeSignature(const Signature& signature);

	[[nodiscard]] const std::vector<std::byte>& data() const noexcept { return buffer_; }
	[[nodiscard]] std::vector<std::byte> take() noexcept { return std::move(buffer_); }

private:
	std::vector<std::byte> buffer_;
};

/// @brief Bounds-checked binary reader for canonical little-endian encoding.
class BinaryReader {
public:
	explicit BinaryReader(std::span<const std::byte> bytes) : bytes_(bytes) {}

	[[nodiscard]] Result<std::uint8_t> readU8();
	[[nodiscard]] Result<std::uint16_t> readU16();
	[[nodiscard]] Result<std::uint32_t> readU32();
	[[nodiscard]] Result<std::uint64_t> readU64();
	[[nodiscard]] Result<bool> readBool();
	[[nodiscard]] Result<std::span<const std::byte>> readBytes(std::size_t length);
	[[nodiscard]] Result<std::string> readString(std::size_t max_length = 1U << 20U);
	[[nodiscard]] Result<Hash> readHash();
	[[nodiscard]] Result<PublicKey> readPublicKey();
	[[nodiscard]] Result<Signature> readSignature();

	[[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - offset_; }
	[[nodiscard]] bool atEnd() const noexcept { return offset_ == bytes_.size(); }

private:
	std::span<const std::byte> bytes_;
	std::size_t offset_{0};
};

/// @brief Serializes a batch descriptor.
void encodeBatchDescriptor(BinaryWriter& writer, const BatchDescriptor& descriptor);

/// @brief Deserializes a batch descriptor.
[[nodiscard]] Result<BatchDescriptor> decodeBatchDescriptor(BinaryReader& reader);

/// @brief Serializes a batch.
[[nodiscard]] Result<std::vector<std::byte>> encodeBatch(const Batch& batch);

/// @brief Deserializes a batch.
[[nodiscard]] Result<Batch> decodeBatch(std::span<const std::byte> bytes);

/// @brief Serializes a block.
[[nodiscard]] Result<std::vector<std::byte>> encodeBlock(const Block& block);

/// @brief Deserializes a block.
[[nodiscard]] Result<Block> decodeBlock(std::span<const std::byte> bytes);

/// @brief Serializes account state.
[[nodiscard]] std::vector<std::byte> encodeAccountState(const AccountState& state);

/// @brief Deserializes account state.
[[nodiscard]] Result<AccountState> decodeAccountState(std::span<const std::byte> bytes);

/// @brief Encodes a batch storage key as "batch:" followed by the raw hash bytes.
[[nodiscard]] std::string batchKey(const Hash& hash);

/// @brief Encodes a block storage key as "block:" followed by big-endian height.
[[nodiscard]] std::string blockKey(std::uint64_t height);

/// @brief Encodes an account storage key as "account:" followed by the public key.
[[nodiscard]] std::string accountKey(const PublicKey& public_key);

/// @brief Encodes a certificate storage key as "certificate:" followed by the raw hash.
[[nodiscard]] std::string certificateKey(const Hash& hash);

/// @brief Encodes a transaction outcome key as "txoutcome:" followed by the raw transaction hash.
[[nodiscard]] std::string transactionOutcomeKey(const Hash& hash);

} // namespace catena::validator
