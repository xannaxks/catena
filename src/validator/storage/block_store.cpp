#include "validator/storage/block_store.hpp"

#include <rocksdb/write_batch.h>

#include "validator/storage/metadata_keys.hpp"
#include "validator/storage/metadata_store.hpp"
#include "validator/storage/serialization/codec.hpp"

namespace catena::validator {

namespace {

std::vector<std::byte> encodeHeight(std::uint64_t height)
{
	BinaryWriter writer;
	writer.writeU64(height);
	return writer.take();
}

std::span<const std::byte> asBytes(std::string_view value)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size());
}

} // namespace

BlockStore::BlockStore(Database& database, bool sync_writes)
	: database_(database), sync_writes_(sync_writes)
{
}

Status BlockStore::validateContinuity(const Block& block) const
{
	if (block.height == 0)
	{
		return Status::error(ErrorCode::invalid_argument, "block height must start at 1");
	}
	if (block.hash.isZero())
	{
		return Status::error(ErrorCode::invalid_argument, "block hash must not be zero");
	}

	MetadataStore metadata(database_, false);
	const auto latest_height = metadata.getLatestBlockHeight();
	if (!latest_height)
	{
		if (latest_height.error().code() != ErrorCode::not_found)
		{
			return latest_height.error();
		}
		if (block.height != 1)
		{
			return Status::error(ErrorCode::invalid_state, "first block must have height 1");
		}
		if (!block.previous_hash.isZero())
		{
			return Status::error(ErrorCode::invalid_state, "first block must have zero previous hash");
		}
		return Status::success();
	}

	const auto latest_hash = metadata.getLatestBlockHash();
	if (!latest_hash)
	{
		return latest_hash.error();
	}
	if (block.height <= *latest_height)
	{
		return Status::error(ErrorCode::already_exists, "block height already committed");
	}
	if (block.height != *latest_height + 1)
	{
		return Status::error(ErrorCode::invalid_state, "block height is not contiguous");
	}
	if (!(block.previous_hash == *latest_hash))
	{
		return Status::error(ErrorCode::invalid_state, "block previous hash does not match latest block");
	}
	return Status::success();
}

Status BlockStore::put(const Block& block)
{
	const auto continuity = validateContinuity(block);
	if (!continuity)
	{
		return continuity;
	}

	const auto encoded = encodeBlock(block);
	if (!encoded)
	{
		return encoded.error();
	}
	const auto key = blockKey(block.height);
	const auto height_value = encodeHeight(block.height);

	rocksdb::WriteBatch batch;
	database_.appendPut(
		batch,
		ColumnFamilyId::blocks,
		std::string_view{key},
		std::string_view(reinterpret_cast<const char*>(encoded->data()), encoded->size()));
	database_.appendPut(
		batch,
		ColumnFamilyId::metadata,
		kLatestBlockHeightKey,
		std::string_view(reinterpret_cast<const char*>(height_value.data()), height_value.size()));
	database_.appendPut(
		batch,
		ColumnFamilyId::metadata,
		kLatestBlockHashKey,
		std::string_view(reinterpret_cast<const char*>(block.hash.bytes.data()), block.hash.bytes.size()));
	return database_.write(batch, sync_writes_);
}

Result<Block> BlockStore::get(std::uint64_t height) const
{
	const auto key = blockKey(height);
	const auto stored = database_.get(ColumnFamilyId::blocks, asBytes(std::string_view{key}));
	if (!stored)
	{
		return std::unexpected(stored.error());
	}
	return decodeBlock(*stored);
}

Result<Block> BlockStore::getLatest() const
{
	const auto height = getLatestHeight();
	if (!height)
	{
		return std::unexpected(height.error());
	}
	return get(*height);
}

Result<std::uint64_t> BlockStore::getLatestHeight() const
{
	MetadataStore metadata(database_, false);
	return metadata.getLatestBlockHeight();
}

Result<Hash> BlockStore::getLatestHash() const
{
	MetadataStore metadata(database_, false);
	return metadata.getLatestBlockHash();
}

} // namespace catena::validator
