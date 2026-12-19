/*
 * @file bullshark.hpp
 * @brief Deterministic Bullshark-profile leader commit and ordering.
 */

#pragma once

#include <cstdint>
#include <unordered_set>
#include <vector>

#include "validator/core/types.hpp"
#include "validator/primary/dag.hpp"

namespace catena::validator {

/// @brief Result of deciding one even-round leader.
struct BullsharkCommit {
	std::uint64_t round{0};
	ValidatorId leader{kInvalidValidatorId};
	Hash leader_certificate{};
	std::vector<Hash> ordered_certificates;
};

/// @brief Deterministic Bullshark-profile ordering over a certificate DAG.
///
/// Profile rules (Catena v1):
/// - Decision rounds are even rounds starting at 2.
/// - The leader of round r is (r / 2) % committee_size.
/// - A leader certificate commits when at least quorum (2f + 1) certificates
///   in round r + 1 reference it as a parent.
/// - If the leader is not supported by a quorum and at least quorum
///   certificates exist in round r + 2, the leader round is skipped.
/// - A committed leader emits its not-yet-committed causal closure ordered by
///   (round ascending, author ascending).
class BullsharkOrderer {
public:
	BullsharkOrderer(std::size_t committee_size, std::size_t max_faults);

	/// @brief Attempts to decide all currently decidable leader rounds.
	[[nodiscard]] std::vector<BullsharkCommit> advance(const Dag& dag);

	/// @brief Returns the leader validator for @p round.
	[[nodiscard]] ValidatorId leaderForRound(std::uint64_t round) const noexcept;

	/// @brief Returns true when @p round is a decision (even) round.
	[[nodiscard]] static constexpr bool isDecisionRound(std::uint64_t round) noexcept
	{
		return round >= 2 && (round % 2) == 0;
	}

	/// @brief Next undecided decision round.
	[[nodiscard]] std::uint64_t nextDecisionRound() const noexcept { return next_decision_round_; }

	/// @brief Returns true when @p hash has already been emitted in a commit.
	[[nodiscard]] bool isCommitted(const Hash& hash) const;

	/// @brief Marks all currently loaded certificates as committed during recovery.
	void markRecovered(const Dag& dag);

	/// @brief Returns the number of committed certificates.
	[[nodiscard]] std::size_t committedCount() const noexcept
	{
		return committed_certificates_.size();
	}

private:
	std::size_t committee_size_;
	std::size_t max_faults_;
	std::size_t quorum_;
	std::uint64_t next_decision_round_{2};
	std::unordered_set<Hash, HashHash> committed_certificates_;
};

} // namespace catena::validator
