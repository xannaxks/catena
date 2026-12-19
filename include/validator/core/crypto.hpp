/*
 * @file crypto.hpp
 * @brief Hashing and Ed25519 signing helpers backed by OpenSSL.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Returns the lowercase hexadecimal representation of @p data.
[[nodiscard]] std::string toHex(std::span<const std::uint8_t> data);

/// @brief Computes SHA-256 over @p data.
[[nodiscard]] Result<Hash> sha256(std::span<const std::byte> data);

/// @brief Computes SHA-256 over @p data.
[[nodiscard]] Result<Hash> sha256(std::span<const std::uint8_t> data);

/// @brief Computes SHA-256 over a string view.
[[nodiscard]] Result<Hash> sha256(std::string_view data);

/// @brief Ed25519 signing key with its derived public key.
class SigningKey {
public:
	/// @brief Generates a fresh random signing key.
	[[nodiscard]] static Result<SigningKey> generate();

	/// @brief Reconstructs a signing key from a 32-byte seed.
	[[nodiscard]] static Result<SigningKey> fromSeed(std::span<const std::uint8_t, 32> seed);

	/// @brief Loads a raw 32-byte seed from a file.
	[[nodiscard]] static Result<SigningKey> loadFromFile(const std::string& path);

	/// @brief Saves the raw 32-byte seed to a file with owner-only permissions.
	[[nodiscard]] Status saveToFile(const std::string& path) const;

	/// @brief Derived public key.
	[[nodiscard]] const PublicKey& publicKey() const noexcept { return public_key_; }

	/// @brief Signs @p message using Ed25519.
	[[nodiscard]] Result<Signature> sign(std::span<const std::byte> message) const;

private:
	SigningKey(std::array<std::uint8_t, 32> seed, PublicKey public_key);

	std::array<std::uint8_t, 32> seed_{};
	PublicKey public_key_{};
};

/// @brief Verifies an Ed25519 signature over @p message.
[[nodiscard]] Status verifySignature(
	const PublicKey& public_key,
	std::span<const std::byte> message,
	const Signature& signature);

} // namespace catena::validator
