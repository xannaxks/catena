/*
 * @file transaction.hpp
 * @brief Canonical transaction serialization and decoding.
 */

#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "validator/core/crypto.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Domain separator prefixed to every canonical transaction signing payload.
inline constexpr std::string_view kTransactionSignatureDomain =
	"catena.transaction.v1";

/// @brief Serializes the unsigned transaction body into its canonical 80-byte form.
///
/// Layout: sender(32) || recipient(32) || amount(u64 BE) || nonce(u64 BE).
[[nodiscard]] Result<std::vector<std::byte>> serializeTransactionBody(
	const Transaction& transaction);

/// @brief Serializes a signed transaction into its canonical 144-byte representation.
///
/// Layout: unsigned body(80) || Ed25519 signature(64).
[[nodiscard]] Result<std::vector<std::byte>> serializeTransaction(const Transaction& transaction);

/// @brief Decodes a signed transaction from exactly @ref kTransactionSerializedSize bytes.
[[nodiscard]] Result<Transaction> deserializeTransaction(std::span<const std::byte> bytes);

/// @brief Returns the exact byte string signed by the sender.
///
/// Layout: domain string bytes || canonical unsigned transaction body.
[[nodiscard]] Result<std::vector<std::byte>> transactionSigningPayload(
	const Transaction& transaction);

/// @brief Signs @p transaction in place using @p signing_key.
///
/// The signing key must correspond to @ref Transaction::sender.
[[nodiscard]] Status signTransaction(
	const SigningKey& signing_key,
	Transaction& transaction);

/// @brief Verifies @ref Transaction::signature against @ref Transaction::sender.
[[nodiscard]] Status verifyTransactionSignature(const Transaction& transaction);

} // namespace catena::validator
