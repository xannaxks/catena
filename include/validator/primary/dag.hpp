/*
 * @file dag.hpp
 * @brief Local DAG index of validated consensus certificates.
 */

#pragma once

#include <cstdint>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/primary/consensus.hpp"

namespace catena::validator {

/// @brief Result of inserting a certificate into the local DAG.
enum class DagInsertResult : std::uint8_t {
	added,                    ///< Certificate was accepted and indexed.
	duplicate,                ///< Certificate was already present.
	missing_dependency,       ///< At least one parent certificate is unknown.
	conflicting_certificate,  ///< A different certificate already exists for the round and author.
	invalid_parent_round,     ///< A parent is not from the immediately preceding round.
	duplicate_parent_author,  ///< Two parents have the same author.
};

/// @brief Stores validated certificates indexed by hash, round, and author.
///
/// The DAG performs structural dependency checks only. Signature and quorum
/// validation happens before insertion via validateCertificate().
class Dag {
public:
	/// @brief Inserts @p certificate if its dependencies are present.
	[[nodiscard]] DagInsertResult insert(const Certificate& certificate);

	/// @brief Returns true when @p hash is present.
	[[nodiscard]] bool contains(const Hash& hash) const;

	/// @brief Returns a pointer to a stored certificate, or nullptr.
	[[nodiscard]] const Certificate* get(const Hash& hash) const;

	/// @brief Returns certificate hashes in @p round sorted by author.
	[[nodiscard]] std::vector<Hash> certificatesInRound(std::uint64_t round) const;

	/// @brief Returns the number of certificates in @p round.
	[[nodiscard]] std::size_t roundCount(std::uint64_t round) const;

	/// @brief Returns the number of certificates in @p round that reference @p parent_hash.
	[[nodiscard]] std::size_t supportCount(const Hash& parent_hash, std::uint64_t round) const;

	/// @brief Returns the causal closure of @p root sorted by (round, author).
	[[nodiscard]] std::vector<Hash> causalClosure(const Hash& root) const;

	/// @brief Returns the highest round present, or 0 when empty.
	[[nodiscard]] std::uint64_t maxRound() const noexcept;

	/// @brief Returns the total number of stored certificates.
	[[nodiscard]] std::size_t size() const noexcept { return certificates_.size(); }

	/// @brief Removes certificates strictly below @p min_round and returns the removed count.
	std::size_t trimBeforeRound(std::uint64_t min_round);

	/// @brief Returns all stored certificates.
	[[nodiscard]] std::vector<const Certificate*> allCertificates() const;

private:
	std::unordered_map<Hash, Certificate, HashHash> certificates_;
	std::map<std::uint64_t, std::map<ValidatorId, Hash>> by_round_;
};

} // namespace catena::validator
