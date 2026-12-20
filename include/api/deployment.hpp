/*
 * @file deployment.hpp
 * @brief Genesis allocation parsing and deterministic genesis commit helpers.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {
class ValidatorNode;
}

namespace catena::api {

/// @brief One genesis account allocation in base units.
struct GenesisAllocation {
	validator::PublicKey public_key{};
	std::uint64_t balance{0};
};

/// @brief Deterministic genesis block specification shared by a validator set.
struct GenesisSpec {
	std::uint64_t timestamp{0};
	std::vector<GenesisAllocation> allocations;
};

/// @brief Parses a genesis JSON document.
///
/// Expected shape:
/// ```json
/// {
///   "timestamp": 1700000000,
///   "allocations": [
///     { "publicKey": "<64 hex chars>", "balance": "<decimal u64>" }
///   ]
/// }
/// ```
[[nodiscard]] validator::Result<GenesisSpec> parseGenesisSpec(std::string_view json);

/// @brief Commits a height-1 genesis allocation block when the database has no blocks.
///
/// Returns success when the database already contains a committed block.
[[nodiscard]] validator::Status commitGenesisBlock(
	validator::ValidatorNode& node,
	const GenesisSpec& spec);

/// @brief Commits the development single-validator faucet genesis allocation.
[[nodiscard]] validator::Status commitDevFaucetGenesis(
	validator::ValidatorNode& node,
	const validator::PublicKey& faucet_public_key,
	std::uint64_t allocation,
	std::uint64_t timestamp = 1);

} // namespace catena::api
