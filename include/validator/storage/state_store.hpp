/*
 * @file state_store.hpp
 * @brief Persistent storage for finalized account state and atomic block commits.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/storage/database.hpp"

namespace catena::validator {

/// @brief Final execution outcome of one transaction included in a block.
struct TransactionOutcome {
	Hash id{};
	bool applied{false};
};

/// @brief Persisted execution outcome of a transaction.
struct StoredTransactionOutcome {
	bool applied{false};
	std::uint64_t block_height{0};
};

/// @brief Stores finalized account balances and nonces.
class StateStore {
public:
	/// @param database Shared validator database.
	/// @param sync_writes When true, writes wait for durable synchronization.
	StateStore(Database& database, bool sync_writes = true);

	/// @brief Loads an account; missing accounts return a zeroed state.
	[[nodiscard]] Result<AccountState> getAccount(const PublicKey& public_key) const;

	/// @brief Stores a single account state.
	[[nodiscard]] Status putAccount(const PublicKey& public_key, const AccountState& state);

	/// @brief Atomically applies a set of account updates.
	[[nodiscard]] Status applyUpdates(std::span<const AccountUpdate> updates);

	/// @brief Atomically commits a finalized block, account updates, and latest-block metadata.
	///
	/// Transaction outcomes are recorded once per transaction id; an existing
	/// outcome is preserved so resubmitted duplicates cannot rewrite history.
	[[nodiscard]] Status commitBlock(
		const Block& block,
		std::span<const AccountUpdate> updates,
		std::span<const TransactionOutcome> outcomes = {});

	/// @brief Loads the persisted outcome of a transaction; not_found when unexecuted.
	[[nodiscard]] Result<StoredTransactionOutcome> getTransactionOutcome(const Hash& id) const;

	/// @brief Loads all persisted accounts.
	[[nodiscard]] Result<std::vector<std::pair<PublicKey, AccountState>>> loadAllAccounts() const;

private:
	Database& database_;
	bool sync_writes_;
};

} // namespace catena::validator
