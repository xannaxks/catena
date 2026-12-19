/*
 * @file transaction.hpp
 * @brief Canonical transaction serialization and decoding.
 */

#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Serializes a transaction into its canonical 80-byte representation.
[[nodiscard]] Result<std::vector<std::byte>> serializeTransaction(const Transaction& transaction);

/// @brief Decodes a transaction from exactly @ref kTransactionSerializedSize bytes.
[[nodiscard]] Result<Transaction> deserializeTransaction(std::span<const std::byte> bytes);

} // namespace catena::validator
