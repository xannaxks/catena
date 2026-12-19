#include "validator/primary/framing.hpp"

#include <algorithm>
#include <array>

namespace catena::validator {

namespace {

std::vector<std::byte> encodeFrame(PrimaryMessageType type, std::span<const std::byte> body)
{
	const std::size_t payload_size = 1 + body.size();
	std::vector<std::byte> frame(4 + payload_size);
	const auto length = static_cast<std::uint32_t>(payload_size);
	frame[0] = static_cast<std::byte>((length >> 24U) & 0xFFU);
	frame[1] = static_cast<std::byte>((length >> 16U) & 0xFFU);
	frame[2] = static_cast<std::byte>((length >> 8U) & 0xFFU);
	frame[3] = static_cast<std::byte>(length & 0xFFU);
	frame[4] = static_cast<std::byte>(static_cast<std::uint8_t>(type));
	if (!body.empty())
	{
		std::copy(body.begin(), body.end(), frame.begin() + 5);
	}
	return frame;
}

} // namespace

std::vector<std::byte> encodePrimaryHelloFrame(ValidatorId validator_id)
{
	std::array<std::byte, 5> body{};
	body[0] = static_cast<std::byte>(kPrimaryProtocolVersion);
	body[1] = static_cast<std::byte>((validator_id >> 24U) & 0xFFU);
	body[2] = static_cast<std::byte>((validator_id >> 16U) & 0xFFU);
	body[3] = static_cast<std::byte>((validator_id >> 8U) & 0xFFU);
	body[4] = static_cast<std::byte>(validator_id & 0xFFU);
	return encodeFrame(PrimaryMessageType::hello, body);
}

std::vector<std::byte> encodePrimaryHeaderFrame(std::span<const std::byte> encoded_header)
{
	return encodeFrame(PrimaryMessageType::header, encoded_header);
}

std::vector<std::byte> encodePrimaryVoteFrame(std::span<const std::byte> encoded_vote)
{
	return encodeFrame(PrimaryMessageType::vote, encoded_vote);
}

std::vector<std::byte> encodePrimaryCertificateFrame(
	std::span<const std::byte> encoded_certificate)
{
	return encodeFrame(PrimaryMessageType::certificate, encoded_certificate);
}

Result<PrimaryMessageType> primaryMessageType(std::span<const std::byte> payload)
{
	if (payload.empty())
	{
		return makeError(ErrorCode::protocol_error, "empty primary message");
	}
	const auto type = static_cast<std::uint8_t>(payload[0]);
	if (type > static_cast<std::uint8_t>(PrimaryMessageType::certificate))
	{
		return makeError(ErrorCode::protocol_error, "unknown primary message type");
	}
	return static_cast<PrimaryMessageType>(type);
}

Result<ValidatorId> decodePrimaryHello(std::span<const std::byte> payload)
{
	const auto type = primaryMessageType(payload);
	if (!type)
	{
		return std::unexpected(type.error());
	}
	if (*type != PrimaryMessageType::hello)
	{
		return makeError(ErrorCode::protocol_error, "expected primary hello message");
	}
	if (payload.size() != 1 + 5)
	{
		return makeError(ErrorCode::protocol_error, "invalid primary hello size");
	}
	if (static_cast<std::uint8_t>(payload[1]) != kPrimaryProtocolVersion)
	{
		return makeError(ErrorCode::protocol_error, "unsupported primary protocol version");
	}
	ValidatorId id = 0;
	for (std::size_t i = 0; i < 4; ++i)
	{
		id = (id << 8U) | static_cast<std::uint8_t>(payload[2 + i]);
	}
	return id;
}

Result<std::span<const std::byte>> primaryPayloadBody(
	std::span<const std::byte> payload,
	PrimaryMessageType expected_type)
{
	const auto type = primaryMessageType(payload);
	if (!type)
	{
		return std::unexpected(type.error());
	}
	if (*type != expected_type)
	{
		return makeError(ErrorCode::protocol_error, "unexpected primary message type");
	}
	return payload.subspan(1);
}

} // namespace catena::validator
