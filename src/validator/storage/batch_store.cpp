#include "validator/storage/batch_store.hpp"

#include "validator/storage/serialization/codec.hpp"

namespace catena::validator {

BatchStore::BatchStore(Database& database, bool sync_writes)
	: database_(database), sync_writes_(sync_writes)
{
}

Result<BatchPutResult> BatchStore::put(const Batch& batch)
{
	const auto exists_result = database_.exists(
		ColumnFamilyId::batches,
		std::as_bytes(std::span{std::string_view{batchKey(batch.descriptor.hash)}}));
	if (!exists_result)
	{
		return std::unexpected(exists_result.error());
	}
	if (*exists_result)
	{
		return BatchPutResult::duplicate;
	}

	const auto encoded = encodeBatch(batch);
	if (!encoded)
	{
		return std::unexpected(encoded.error());
	}
	const auto key = batchKey(batch.descriptor.hash);
	const auto status = database_.put(
		ColumnFamilyId::batches,
		std::as_bytes(std::span{std::string_view{key}}),
		*encoded,
		sync_writes_);
	if (!status)
	{
		return std::unexpected(status);
	}
	return BatchPutResult::stored;
}

Result<Batch> BatchStore::get(const Hash& hash) const
{
	const auto key = batchKey(hash);
	const auto stored = database_.get(
		ColumnFamilyId::batches,
		std::as_bytes(std::span{std::string_view{key}}));
	if (!stored)
	{
		return std::unexpected(stored.error());
	}
	return decodeBatch(*stored);
}

Result<bool> BatchStore::exists(const Hash& hash) const
{
	const auto key = batchKey(hash);
	return database_.exists(
		ColumnFamilyId::batches,
		std::as_bytes(std::span{std::string_view{key}}));
}

Status BatchStore::erase(const Hash& hash)
{
	const auto key = batchKey(hash);
	return database_.erase(
		ColumnFamilyId::batches,
		std::as_bytes(std::span{std::string_view{key}}),
		sync_writes_);
}

} // namespace catena::validator
