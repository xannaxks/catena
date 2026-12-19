/*
 * @file batch_store.hpp
 * @brief Persistent, content-addressed storage for transaction batches.
 */

#pragma once

#include <cstddef>
#include <memory>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/storage/database.hpp"

namespace catena::validator {

/// @brief Result of storing a batch.
enum class BatchPutResult : std::uint8_t {
	stored,    ///< The batch was newly written.
	duplicate, ///< A durable copy already existed; no second write was performed.
};

/// @brief Stores and retrieves transaction batches keyed by batch hash.
class BatchStore {
public:
	/// @param database Shared validator database.
	/// @param sync_writes When true, writes wait for durable synchronization.
	BatchStore(Database& database, bool sync_writes = true);

	/// @brief Persists @p batch. Duplicate deliveries are idempotent.
	[[nodiscard]] Result<BatchPutResult> put(const Batch& batch);

	/// @brief Retrieves a batch by content hash.
	[[nodiscard]] Result<Batch> get(const Hash& hash) const;

	/// @brief Returns true if a batch with @p hash is stored.
	[[nodiscard]] Result<bool> exists(const Hash& hash) const;

	/// @brief Erases a stored batch.
	[[nodiscard]] Status erase(const Hash& hash);

private:
	Database& database_;
	bool sync_writes_;
};

} // namespace catena::validator
