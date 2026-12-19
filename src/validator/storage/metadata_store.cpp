#include "validator/storage/metadata_store.hpp"

#include <rocksdb/write_batch.h>

#include "validator/storage/metadata_keys.hpp"
#include "validator/storage/serialization/codec.hpp"

namespace catena::validator {

namespace {

std::span<const std::byte> asBytes(std::string_view value)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size());
}

} // namespace

MetadataStore::MetadataStore(Database& database, bool sync_writes)
	: database_(database), sync_writes_(sync_writes)
{
}

Result<std::uint64_t> MetadataStore::getLatestBlockHeight() const
{
	const auto stored = database_.get(
		ColumnFamilyId::metadata,
		asBytes(kLatestBlockHeightKey));
	if (!stored)
	{
		return std::unexpected(stored.error());
	}
	BinaryReader reader(*stored);
	const auto height = reader.readU64();
	if (!height)
	{
		return std::unexpected(height.error());
	}
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after latest block height");
	}
	return *height;
}

Result<Hash> MetadataStore::getLatestBlockHash() const
{
	const auto stored = database_.get(
		ColumnFamilyId::metadata,
		asBytes(kLatestBlockHashKey));
	if (!stored)
	{
		return std::unexpected(stored.error());
	}
	if (stored->size() != kHashSize)
	{
		return makeError(ErrorCode::corruption, "invalid latest block hash length");
	}
	Hash hash{};
	for (std::size_t i = 0; i < kHashSize; ++i)
	{
		hash.bytes[i] = static_cast<std::uint8_t>((*stored)[i]);
	}
	return hash;
}

Status MetadataStore::setLatestBlock(std::uint64_t height, const Hash& hash)
{
	BinaryWriter height_writer;
	height_writer.writeU64(height);
	const auto height_bytes = height_writer.take();

	rocksdb::WriteBatch batch;
	database_.appendPut(
		batch,
		ColumnFamilyId::metadata,
		kLatestBlockHeightKey,
		std::string_view(
			reinterpret_cast<const char*>(height_bytes.data()),
			height_bytes.size()));
	database_.appendPut(
		batch,
		ColumnFamilyId::metadata,
		kLatestBlockHashKey,
		std::string_view(
			reinterpret_cast<const char*>(hash.bytes.data()),
			hash.bytes.size()));
	return database_.write(batch, sync_writes_);
}

} // namespace catena::validator
