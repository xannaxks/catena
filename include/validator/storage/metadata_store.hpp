/*
 * @file metadata_store.hpp
 * @brief Blockchain and recovery metadata stored in the metadata column family.
 */

#pragma once

#include <cstdint>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/storage/database.hpp"

namespace catena::validator {

/// @brief Reads and writes latest-block recovery metadata.
class MetadataStore {
public:
	/// @param database Shared validator database.
	/// @param sync_writes When true, writes wait for durable synchronization.
	MetadataStore(Database& database, bool sync_writes = true);

	/// @brief Returns the latest committed block height, or not_found if none exists.
	[[nodiscard]] Result<std::uint64_t> getLatestBlockHeight() const;

	/// @brief Returns the latest committed block hash, or not_found if none exists.
	[[nodiscard]] Result<Hash> getLatestBlockHash() const;

	/// @brief Stores latest block height and hash.
	[[nodiscard]] Status setLatestBlock(std::uint64_t height, const Hash& hash);

private:
	Database& database_;
	bool sync_writes_;
};

} // namespace catena::validator
