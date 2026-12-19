/*
 * @file framing.hpp
 * @brief Length-prefixed TCP framing for Primary consensus messages.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Version of the Primary consensus wire protocol.
inline constexpr std::uint8_t kPrimaryProtocolVersion = 1;

/// @brief Primary message types carried inside length-prefixed frames.
enum class PrimaryMessageType : std::uint8_t {
	hello = 0,
	header = 1,
	vote = 2,
	certificate = 3,
};

/// @brief Encodes a Primary hello frame identifying the sender validator.
[[nodiscard]] std::vector<std::byte> encodePrimaryHelloFrame(ValidatorId validator_id);

/// @brief Encodes a Primary header frame around an encoded Header.
[[nodiscard]] std::vector<std::byte> encodePrimaryHeaderFrame(std::span<const std::byte> encoded_header);

/// @brief Encodes a Primary vote frame around an encoded Vote.
[[nodiscard]] std::vector<std::byte> encodePrimaryVoteFrame(std::span<const std::byte> encoded_vote);

/// @brief Encodes a Primary certificate frame around an encoded Certificate.
[[nodiscard]] std::vector<std::byte> encodePrimaryCertificateFrame(
	std::span<const std::byte> encoded_certificate);

/// @brief Returns the message type of a Primary frame payload (type byte included).
[[nodiscard]] Result<PrimaryMessageType> primaryMessageType(std::span<const std::byte> payload);

/// @brief Decodes a Primary hello payload into the sender validator id.
[[nodiscard]] Result<ValidatorId> decodePrimaryHello(std::span<const std::byte> payload);

/// @brief Returns the body of a Primary payload after the type byte.
[[nodiscard]] Result<std::span<const std::byte>> primaryPayloadBody(
	std::span<const std::byte> payload,
	PrimaryMessageType expected_type);

} // namespace catena::validator
