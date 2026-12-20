#include "validator/storage/state_store.hpp"

#include <rocksdb/write_batch.h>

#include "validator/storage/block_store.hpp"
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

StateStore::StateStore(Database& database, bool sync_writes)
	: database_(database), sync_writes_(sync_writes)
{
}

Result<AccountState> StateStore::getAccount(const PublicKey& public_key) const
{
	const auto key = accountKey(public_key);
	const auto stored = database_.get(
		ColumnFamilyId::accounts,
		asBytes(std::string_view{key}));
	if (!stored)
	{
		if (stored.error().code() == ErrorCode::not_found)
		{
			return AccountState{};
		}
		return std::unexpected(stored.error());
	}
	return decodeAccountState(*stored);
}

Status StateStore::putAccount(const PublicKey& public_key, const AccountState& state)
{
	const auto key = accountKey(public_key);
	const auto encoded = encodeAccountState(state);
	return database_.put(
		ColumnFamilyId::accounts,
		asBytes(std::string_view{key}),
		encoded,
		sync_writes_);
}

Status StateStore::applyUpdates(std::span<const AccountUpdate> updates)
{
	rocksdb::WriteBatch batch;
	for (const auto& update : updates)
	{
		const auto key = accountKey(update.public_key);
		const auto encoded = encodeAccountState(update.state);
		database_.appendPut(
			batch,
			ColumnFamilyId::accounts,
			std::string_view{key},
			std::string_view(
				reinterpret_cast<const char*>(encoded.data()),
				encoded.size()));
	}
	return database_.write(batch, sync_writes_);
}

Status StateStore::commitBlock(
	const Block& block,
	std::span<const AccountUpdate> updates,
	std::span<const TransactionOutcome> outcomes)
{
	BlockStore blocks(database_, false);
	const auto continuity = blocks.validateContinuity(block);
	if (!continuity)
	{
		return continuity;
	}

	const auto encoded_block = encodeBlock(block);
	if (!encoded_block)
	{
		return encoded_block.error();
	}

	BinaryWriter height_writer;
	height_writer.writeU64(block.height);
	const auto height_bytes = height_writer.take();

	rocksdb::WriteBatch batch;
	const auto block_storage_key = blockKey(block.height);
	database_.appendPut(
		batch,
		ColumnFamilyId::blocks,
		std::string_view{block_storage_key},
		std::string_view(
			reinterpret_cast<const char*>(encoded_block->data()),
			encoded_block->size()));
	for (const auto& update : updates)
	{
		const auto key = accountKey(update.public_key);
		const auto encoded = encodeAccountState(update.state);
		database_.appendPut(
			batch,
			ColumnFamilyId::accounts,
			std::string_view{key},
			std::string_view(
				reinterpret_cast<const char*>(encoded.data()),
				encoded.size()));
	}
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
			reinterpret_cast<const char*>(block.hash.bytes.data()),
			block.hash.bytes.size()));
	for (const auto& outcome : outcomes)
	{
		const auto key = transactionOutcomeKey(outcome.id);
		const auto existing = database_.exists(
			ColumnFamilyId::metadata,
			asBytes(std::string_view{key}));
		if (!existing)
		{
			return existing.error();
		}
		if (*existing)
		{
			continue;
		}
		BinaryWriter value_writer;
		value_writer.writeU8(outcome.applied ? 1U : 0U);
		value_writer.writeU64(block.height);
		const auto value = value_writer.take();
		database_.appendPut(
			batch,
			ColumnFamilyId::metadata,
			std::string_view{key},
			std::string_view(
				reinterpret_cast<const char*>(value.data()),
				value.size()));
	}
	return database_.write(batch, sync_writes_);
}

Result<StoredTransactionOutcome> StateStore::getTransactionOutcome(const Hash& id) const
{
	const auto key = transactionOutcomeKey(id);
	const auto stored = database_.get(
		ColumnFamilyId::metadata,
		asBytes(std::string_view{key}));
	if (!stored)
	{
		return std::unexpected(stored.error());
	}
	BinaryReader reader(*stored);
	const auto applied = reader.readU8();
	if (!applied)
	{
		return std::unexpected(applied.error());
	}
	if (*applied > 1U)
	{
		return makeError(ErrorCode::corruption, "invalid transaction outcome status");
	}
	const auto height = reader.readU64();
	if (!height)
	{
		return std::unexpected(height.error());
	}
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::corruption, "trailing bytes after transaction outcome");
	}
	return StoredTransactionOutcome{*applied == 1U, *height};
}

Result<std::vector<std::pair<PublicKey, AccountState>>> StateStore::loadAllAccounts() const
{
	const auto entries = database_.scan(ColumnFamilyId::accounts);
	if (!entries)
	{
		return std::unexpected(entries.error());
	}

	std::vector<std::pair<PublicKey, AccountState>> accounts;
	accounts.reserve(entries->size());
	for (const auto& [key, value] : *entries)
	{
		constexpr std::string_view kPrefix = "account:";
		if (key.size() != kPrefix.size() + kPublicKeySize
			|| std::string_view(key).substr(0, kPrefix.size()) != kPrefix)
		{
			return makeError(ErrorCode::corruption, "invalid account key in storage");
		}
		PublicKey public_key{};
		for (std::size_t i = 0; i < kPublicKeySize; ++i)
		{
			public_key.bytes[i] = static_cast<std::uint8_t>(
				static_cast<unsigned char>(key[kPrefix.size() + i]));
		}
		std::vector<std::byte> value_bytes(value.size());
		for (std::size_t i = 0; i < value.size(); ++i)
		{
			value_bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(value[i]));
		}
		const auto state = decodeAccountState(value_bytes);
		if (!state)
		{
			return std::unexpected(state.error());
		}
		accounts.emplace_back(public_key, *state);
	}
	return accounts;
}

} // namespace catena::validator
