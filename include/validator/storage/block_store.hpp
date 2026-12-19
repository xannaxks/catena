/*
 * @file block_store.hpp
 * @brief Persistent storage for finalized blocks.
 */

#pragma once

#include <cstdint>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/storage/database.hpp"

namespace catena::validator {

/// @brief Stores and retrieves finalized blocks with continuity validation.
class BlockStore {
public:
	/// @param database Shared validator database.
	/// @param sync_writes When true, writes wait for durable synchronization.
	BlockStore(Database& database, bool sync_writes = true);

	/// @brief Stores a block after validating continuity and preventing overwrite.
	[[nodiscard]] Status put(const Block& block);

	/// @brief Retrieves a block by height.
	[[nodiscard]] Result<Block> get(std::uint64_t height) const;

	/// @brief Retrieves the latest committed block.
	[[nodiscard]] Result<Block> getLatest() const;

	/// @brief Retrieves the latest committed block height.
	[[nodiscard]] Result<std::uint64_t> getLatestHeight() const;

	/// @brief Retrieves the latest committed block hash.
	[[nodiscard]] Result<Hash> getLatestHash() const;

	/// @brief Validates that @p block extends the current committed chain.
	[[nodiscard]] Status validateContinuity(const Block& block) const;

private:
	Database& database_;
	bool sync_writes_;
};

} // namespace catena::validator
