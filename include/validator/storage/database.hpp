/*
 * @file database.hpp
 * @brief RocksDB wrapper owning the validator's local database and column families.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rocksdb/write_batch.h>

#include "validator/core/status.hpp"

namespace catena::validator {

/// @brief Column families owned by a validator database.
enum class ColumnFamilyId : std::size_t {
	batches = 0,
	blocks,
	accounts,
	metadata,
	certificates,
	count,
};

/// @brief Database configuration.
struct DatabaseOptions {
	bool create_if_missing{true};
	std::uint32_t max_background_jobs{2};
};

/// @brief Owns one embedded RocksDB instance and its column family handles.
class Database {
public:
	Database();
	~Database();

	Database(const Database&) = delete;
	Database& operator=(const Database&) = delete;

	/// @brief Opens or creates a database at @p path with all required column families.
	[[nodiscard]] static Result<std::unique_ptr<Database>> open(
		const std::string& path,
		const DatabaseOptions& options = {});

	/// @brief Closes the database. Safe to call multiple times.
	Status close();

	/// @brief Returns true while the database is open.
	[[nodiscard]] bool isOpen() const noexcept;

	/// @brief Writes a single key-value pair.
	Status put(
		ColumnFamilyId cf,
		std::span<const std::byte> key,
		std::span<const std::byte> value,
		bool sync);

	/// @brief Reads a value; returns ErrorCode::not_found when the key is absent.
	[[nodiscard]] Result<std::vector<std::byte>> get(
		ColumnFamilyId cf,
		std::span<const std::byte> key) const;

	/// @brief Returns true if the key exists.
	[[nodiscard]] Result<bool> exists(
		ColumnFamilyId cf,
		std::span<const std::byte> key) const;

	/// @brief Deletes a key.
	Status erase(ColumnFamilyId cf, std::span<const std::byte> key, bool sync);

	/// @brief Atomically applies a RocksDB WriteBatch.
	Status write(rocksdb::WriteBatch& batch, bool sync);

	/// @brief Appends a key-value put to @p batch for a column family owned by this database.
	void appendPut(
		rocksdb::WriteBatch& batch,
		ColumnFamilyId cf,
		std::span<const std::byte> key,
		std::span<const std::byte> value) const;

	/// @brief Appends a string key-value put to @p batch for a column family owned by this database.
	void appendPut(
		rocksdb::WriteBatch& batch,
		ColumnFamilyId cf,
		std::string_view key,
		std::string_view value) const;

	/// @brief Returns all key-value pairs in a column family in lexicographic key order.
	[[nodiscard]] Result<std::vector<std::pair<std::string, std::string>>> scan(
		ColumnFamilyId cf) const;

	/// @brief Flushes memtables to disk.
	Status flush();

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace catena::validator
