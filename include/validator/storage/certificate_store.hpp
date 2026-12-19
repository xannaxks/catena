/*
 * @file certificate_store.hpp
 * @brief Content-addressed storage for consensus certificates.
 */

#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/storage/database.hpp"

namespace catena::validator {

/// @brief Stores opaque serialized consensus certificates keyed by certificate hash.
class CertificateStore {
public:
	/// @param database Shared validator database.
	/// @param sync_writes When true, writes wait for durable synchronization.
	CertificateStore(Database& database, bool sync_writes = true);

	/// @brief Stores certificate bytes under @p hash. Duplicate hashes are idempotent.
	[[nodiscard]] Status put(const Hash& hash, std::span<const std::byte> serialized);

	/// @brief Retrieves serialized certificate bytes.
	[[nodiscard]] Result<std::vector<std::byte>> get(const Hash& hash) const;

	/// @brief Returns true if a certificate is stored.
	[[nodiscard]] Result<bool> exists(const Hash& hash) const;

	/// @brief Erases a certificate.
	[[nodiscard]] Status erase(const Hash& hash);

private:
	Database& database_;
	bool sync_writes_;
};

} // namespace catena::validator
