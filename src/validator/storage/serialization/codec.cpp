#include "validator/storage/serialization/codec.hpp"

#include <cstring>

namespace catena::validator {

namespace {

inline constexpr std::uint8_t kBatchVersion = 1;
inline constexpr std::uint8_t kBlockVersion = 1;
inline constexpr std::size_t kMaxSerializedBytes = 256U * 1024U * 1024U;
inline constexpr std::size_t kMaxBlockBatches = 1U << 20U;

std::string makePrefixedKey(std::string_view prefix, std::span<const std::byte> suffix)
{
	std::string key;
	key.reserve(prefix.size() + suffix.size());
	key.append(prefix);
	key.append(reinterpret_cast<const char*>(suffix.data()), suffix.size());
	return key;
}

} // namespace

void BinaryWriter::writeU8(std::uint8_t value)
{
	buffer_.push_back(static_cast<std::byte>(value));
}

void BinaryWriter::writeU16(std::uint16_t value)
{
	writeU8(static_cast<std::uint8_t>(value & 0xFFU));
	writeU8(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

void BinaryWriter::writeU32(std::uint32_t value)
{
	for (int shift = 0; shift < 32; shift += 8)
	{
		writeU8(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
	}
}

void BinaryWriter::writeU64(std::uint64_t value)
{
	for (int shift = 0; shift < 64; shift += 8)
	{
		writeU8(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
	}
}

void BinaryWriter::writeBool(bool value)
{
	writeU8(value ? 1U : 0U);
}

void BinaryWriter::writeBytes(std::span<const std::byte> bytes)
{
	buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

void BinaryWriter::writeBytes(std::span<const std::uint8_t> bytes)
{
	writeBytes(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(bytes.data()),
		bytes.size()));
}

void BinaryWriter::writeString(std::string_view value)
{
	writeU32(static_cast<std::uint32_t>(value.size()));
	writeBytes(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size()));
}

void BinaryWriter::writeHash(const Hash& hash)
{
	writeBytes(hash.bytes);
}

void BinaryWriter::writePublicKey(const PublicKey& key)
{
	writeBytes(key.bytes);
}

void BinaryWriter::writeSignature(const Signature& signature)
{
	writeBytes(signature);
}

Result<std::uint8_t> BinaryReader::readU8()
{
	const auto bytes = readBytes(1);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	return static_cast<std::uint8_t>((*bytes)[0]);
}

Result<std::uint16_t> BinaryReader::readU16()
{
	const auto bytes = readBytes(2);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	return static_cast<std::uint16_t>(
		static_cast<std::uint16_t>((*bytes)[0])
		| (static_cast<std::uint16_t>((*bytes)[1]) << 8U));
}

Result<std::uint32_t> BinaryReader::readU32()
{
	const auto bytes = readBytes(4);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	std::uint32_t value = 0;
	for (std::size_t i = bytes->size(); i-- > 0;)
	{
		value = (value << 8U) | static_cast<std::uint8_t>((*bytes)[i]);
	}
	return value;
}

Result<std::uint64_t> BinaryReader::readU64()
{
	const auto bytes = readBytes(8);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	std::uint64_t value = 0;
	for (std::size_t i = bytes->size(); i-- > 0;)
	{
		value = (value << 8U) | static_cast<std::uint8_t>((*bytes)[i]);
	}
	return value;
}

Result<bool> BinaryReader::readBool()
{
	const auto value = readU8();
	if (!value)
	{
		return std::unexpected(value.error());
	}
	if (*value > 1)
	{
		return makeError(ErrorCode::corruption, "invalid boolean encoding");
	}
	return *value == 1;
}

Result<std::span<const std::byte>> BinaryReader::readBytes(std::size_t length)
{
	if (length > remaining())
	{
		return makeError(ErrorCode::corruption, "unexpected end of input");
	}
	const auto result = bytes_.subspan(offset_, length);
	offset_ += length;
	return result;
}

Result<std::string> BinaryReader::readString(std::size_t max_length)
{
	const auto length = readU32();
	if (!length)
	{
		return std::unexpected(length.error());
	}
	if (*length > max_length)
	{
		return makeError(ErrorCode::corruption, "string exceeds maximum length");
	}
	const auto bytes = readBytes(*length);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	return std::string(
		reinterpret_cast<const char*>(bytes->data()),
		bytes->size());
}

Result<Hash> BinaryReader::readHash()
{
	const auto bytes = readBytes(kHashSize);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	Hash hash{};
	std::memcpy(hash.bytes.data(), bytes->data(), kHashSize);
	return hash;
}

Result<PublicKey> BinaryReader::readPublicKey()
{
	const auto bytes = readBytes(kPublicKeySize);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	PublicKey key{};
	std::memcpy(key.bytes.data(), bytes->data(), kPublicKeySize);
	return key;
}

Result<Signature> BinaryReader::readSignature()
{
	const auto bytes = readBytes(kSignatureSize);
	if (!bytes)
	{
		return std::unexpected(bytes.error());
	}
	Signature signature{};
	std::memcpy(signature.data(), bytes->data(), kSignatureSize);
	return signature;
}

void encodeBatchDescriptor(BinaryWriter& writer, const BatchDescriptor& descriptor)
{
	writer.writeU64(descriptor.id);
	writer.writeHash(descriptor.hash);
	writer.writeU32(descriptor.author);
	writer.writeU32(descriptor.transaction_count);
	writer.writeU64(descriptor.byte_size);
}

Result<BatchDescriptor> decodeBatchDescriptor(BinaryReader& reader)
{
	const auto id = reader.readU64();
	if (!id)
	{
		return std::unexpected(id.error());
	}
	const auto hash = reader.readHash();
	if (!hash)
	{
		return std::unexpected(hash.error());
	}
	const auto author = reader.readU32();
	if (!author)
	{
		return std::unexpected(author.error());
	}
	const auto transaction_count = reader.readU32();
	if (!transaction_count)
	{
		return std::unexpected(transaction_count.error());
	}
	const auto byte_size = reader.readU64();
	if (!byte_size)
	{
		return std::unexpected(byte_size.error());
	}

	BatchDescriptor descriptor{};
	descriptor.id = *id;
	descriptor.hash = *hash;
	descriptor.author = *author;
	descriptor.transaction_count = *transaction_count;
	descriptor.byte_size = *byte_size;
	return descriptor;
}

Result<std::vector<std::byte>> encodeBatch(const Batch& batch)
{
	BinaryWriter writer;
	writer.writeU8(kBatchVersion);
	encodeBatchDescriptor(writer, batch.descriptor);
	writer.writeU64(batch.timestamp);
	writer.writeU32(static_cast<std::uint32_t>(batch.serialized_transactions.size()));
	writer.writeBytes(batch.serialized_transactions);
	return writer.take();
}

Result<Batch> decodeBatch(std::span<const std::byte> bytes)
{
	BinaryReader reader(bytes);
	const auto version = reader.readU8();
	if (!version)
	{
		return std::unexpected(version.error());
	}
	if (*version != kBatchVersion)
	{
		return makeError(ErrorCode::corruption, "unsupported batch encoding version");
	}
	const auto descriptor = decodeBatchDescriptor(reader);
	if (!descriptor)
	{
		return std::unexpected(descriptor.error());
	}
	const auto timestamp = reader.readU64();
	if (!timestamp)
	{
		return std::unexpected(timestamp.error());
	}
	const auto payload_length = reader.readU32();
	if (!payload_length)
	{
		return std::unexpected(payload_length.error());
	}
	if (*payload_length > kMaxSerializedBytes)
	{
		return makeError(ErrorCode::corruption, "batch payload exceeds maximum size");
	}
	const auto payload = reader.readBytes(*payload_length);
	if (!payload)
	{
		return std::unexpected(payload.error());
	}
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after batch payload");
	}

	Batch batch{};
	batch.descriptor = *descriptor;
	batch.timestamp = *timestamp;
	batch.serialized_transactions.assign(payload->begin(), payload->end());
	return batch;
}

Result<std::vector<std::byte>> encodeBlock(const Block& block)
{
	BinaryWriter writer;
	writer.writeU8(kBlockVersion);
	writer.writeU64(block.height);
	writer.writeHash(block.hash);
	writer.writeHash(block.previous_hash);
	writer.writeU64(block.timestamp);
	writer.writeU32(static_cast<std::uint32_t>(block.batches.size()));
	for (const auto& ref : block.batches)
	{
		writer.writeU64(ref.id);
		writer.writeHash(ref.hash);
	}
	writer.writeHash(block.state_root);
	return writer.take();
}

Result<Block> decodeBlock(std::span<const std::byte> bytes)
{
	BinaryReader reader(bytes);
	const auto version = reader.readU8();
	if (!version)
	{
		return std::unexpected(version.error());
	}
	if (*version != kBlockVersion)
	{
		return makeError(ErrorCode::corruption, "unsupported block encoding version");
	}
	const auto height = reader.readU64();
	if (!height)
	{
		return std::unexpected(height.error());
	}
	const auto hash = reader.readHash();
	if (!hash)
	{
		return std::unexpected(hash.error());
	}
	const auto previous_hash = reader.readHash();
	if (!previous_hash)
	{
		return std::unexpected(previous_hash.error());
	}
	const auto timestamp = reader.readU64();
	if (!timestamp)
	{
		return std::unexpected(timestamp.error());
	}
	const auto batch_count = reader.readU32();
	if (!batch_count)
	{
		return std::unexpected(batch_count.error());
	}
	if (*batch_count > kMaxBlockBatches)
	{
		return makeError(ErrorCode::corruption, "block batch count exceeds maximum");
	}
	Block block{};
	block.height = *height;
	block.hash = *hash;
	block.previous_hash = *previous_hash;
	block.timestamp = *timestamp;
	block.batches.reserve(*batch_count);
	for (std::uint32_t i = 0; i < *batch_count; ++i)
	{
		const auto id = reader.readU64();
		if (!id)
		{
			return std::unexpected(id.error());
		}
		const auto batch_hash = reader.readHash();
		if (!batch_hash)
		{
			return std::unexpected(batch_hash.error());
		}
		OrderedBatchRef ref{};
		ref.id = *id;
		ref.hash = *batch_hash;
		block.batches.push_back(ref);
	}
	const auto state_root = reader.readHash();
	if (!state_root)
	{
		return std::unexpected(state_root.error());
	}
	block.state_root = *state_root;
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after block payload");
	}
	return block;
}

std::vector<std::byte> encodeAccountState(const AccountState& state)
{
	BinaryWriter writer;
	writer.writeU64(state.balance);
	writer.writeU64(state.nonce);
	return writer.take();
}

Result<AccountState> decodeAccountState(std::span<const std::byte> bytes)
{
	BinaryReader reader(bytes);
	const auto balance = reader.readU64();
	if (!balance)
	{
		return std::unexpected(balance.error());
	}
	const auto nonce = reader.readU64();
	if (!nonce)
	{
		return std::unexpected(nonce.error());
	}
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after account state");
	}
	AccountState state{};
	state.balance = *balance;
	state.nonce = *nonce;
	return state;
}

std::string batchKey(const Hash& hash)
{
	return makePrefixedKey("batch:", std::as_bytes(std::span{hash.bytes}));
}

std::string blockKey(std::uint64_t height)
{
	std::array<std::byte, 8> suffix{};
	for (std::size_t i = 0; i < suffix.size(); ++i)
	{
		suffix[i] = static_cast<std::byte>((height >> (56U - 8U * i)) & 0xFFU);
	}
	return makePrefixedKey("block:", suffix);
}

std::string accountKey(const PublicKey& public_key)
{
	return makePrefixedKey("account:", std::as_bytes(std::span{public_key.bytes}));
}

std::string certificateKey(const Hash& hash)
{
	return makePrefixedKey("certificate:", std::as_bytes(std::span{hash.bytes}));
}

std::string transactionOutcomeKey(const Hash& hash)
{
	return makePrefixedKey("txoutcome:", std::as_bytes(std::span{hash.bytes}));
}

} // namespace catena::validator
