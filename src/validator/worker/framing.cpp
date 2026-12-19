#include "validator/worker/framing.hpp"

#include <array>
#include <cstring>

#include "validator/storage/serialization/codec.hpp"

namespace catena::validator {

namespace {

void writeU32BE(std::byte* out, std::uint32_t value)
{
	out[0] = static_cast<std::byte>((value >> 24U) & 0xFFU);
	out[1] = static_cast<std::byte>((value >> 16U) & 0xFFU);
	out[2] = static_cast<std::byte>((value >> 8U) & 0xFFU);
	out[3] = static_cast<std::byte>(value & 0xFFU);
}

std::uint32_t readU32BE(const std::byte* in)
{
	return (static_cast<std::uint32_t>(in[0]) << 24U)
		| (static_cast<std::uint32_t>(in[1]) << 16U)
		| (static_cast<std::uint32_t>(in[2]) << 8U)
		| static_cast<std::uint32_t>(in[3]);
}

std::vector<std::byte> encodePeerFrame(PeerMessageType type, std::span<const std::byte> body)
{
	const auto payload_size = 1U + body.size();
	std::vector<std::byte> frame(kClientFrameHeaderSize + payload_size);
	writeU32BE(frame.data(), static_cast<std::uint32_t>(payload_size));
	frame[kClientFrameHeaderSize] = static_cast<std::byte>(type);
	if (!body.empty())
	{
		std::memcpy(
			frame.data() + kClientFrameHeaderSize + 1,
			body.data(),
			body.size());
	}
	return frame;
}

} // namespace

std::array<std::byte, kClientAckFrameSize> encodeClientAckFrame(ClientAckStatus status)
{
	std::array<std::byte, kClientAckFrameSize> frame{};
	writeU32BE(frame.data(), 1U);
	frame[4] = static_cast<std::byte>(status);
	return frame;
}

Result<ClientAckStatus> decodeClientAckFrame(std::span<const std::byte> frame)
{
	if (frame.size() != kClientAckFrameSize)
	{
		return makeError(ErrorCode::protocol_error, "invalid client ACK frame size");
	}
	if (readU32BE(frame.data()) != 1U)
	{
		return makeError(ErrorCode::protocol_error, "invalid client ACK payload length");
	}
	const auto raw = static_cast<std::uint8_t>(frame[4]);
	if (raw > static_cast<std::uint8_t>(ClientAckStatus::malformed))
	{
		return makeError(ErrorCode::protocol_error, "unknown client ACK status");
	}
	return static_cast<ClientAckStatus>(raw);
}

std::vector<std::byte> encodeClientTransactionFrame(std::span<const std::byte> payload)
{
	std::vector<std::byte> frame(kClientFrameHeaderSize + payload.size());
	writeU32BE(frame.data(), static_cast<std::uint32_t>(payload.size()));
	if (!payload.empty())
	{
		std::memcpy(frame.data() + kClientFrameHeaderSize, payload.data(), payload.size());
	}
	return frame;
}

std::vector<std::byte> encodePeerHelloFrame(ValidatorId validator_id)
{
	BinaryWriter writer;
	writer.writeU8(kPeerProtocolVersion);
	writer.writeU32(validator_id);
	return encodePeerFrame(PeerMessageType::hello, writer.data());
}

std::vector<std::byte> encodePeerBatchFrame(std::span<const std::byte> encoded_batch)
{
	return encodePeerFrame(PeerMessageType::batch, encoded_batch);
}

std::vector<std::byte> encodePeerAckFrame(const PeerAck& ack)
{
	BinaryWriter writer;
	writer.writeU8(ack.version);
	writer.writeU8(ack.status);
	writer.writeU64(ack.batch_id);
	writer.writeHash(ack.batch_hash);
	return encodePeerFrame(PeerMessageType::ack, writer.data());
}

Result<PeerMessageType> peerMessageType(std::span<const std::byte> frame_payload)
{
	if (frame_payload.empty())
	{
		return makeError(ErrorCode::protocol_error, "empty peer frame payload");
	}
	const auto raw = static_cast<std::uint8_t>(frame_payload[0]);
	if (raw > static_cast<std::uint8_t>(PeerMessageType::ack))
	{
		return makeError(ErrorCode::protocol_error, "unknown peer message type");
	}
	return static_cast<PeerMessageType>(raw);
}

Result<PeerHello> decodePeerHello(std::span<const std::byte> frame_payload)
{
	const auto type = peerMessageType(frame_payload);
	if (!type.has_value())
	{
		return std::unexpected(type.error());
	}
	if (*type != PeerMessageType::hello)
	{
		return makeError(ErrorCode::protocol_error, "peer message is not a hello");
	}
	BinaryReader reader(frame_payload.subspan(1));
	const auto version = reader.readU8();
	if (!version.has_value())
	{
		return std::unexpected(version.error());
	}
	const auto validator_id = reader.readU32();
	if (!validator_id.has_value())
	{
		return std::unexpected(validator_id.error());
	}
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::protocol_error, "trailing bytes in peer hello");
	}
	if (*version != kPeerProtocolVersion)
	{
		return makeError(ErrorCode::protocol_error, "unsupported peer protocol version");
	}
	return PeerHello{*version, *validator_id};
}

Result<PeerAck> decodePeerAck(std::span<const std::byte> frame_payload)
{
	const auto type = peerMessageType(frame_payload);
	if (!type.has_value())
	{
		return std::unexpected(type.error());
	}
	if (*type != PeerMessageType::ack)
	{
		return makeError(ErrorCode::protocol_error, "peer message is not an ACK");
	}
	BinaryReader reader(frame_payload.subspan(1));
	const auto version = reader.readU8();
	if (!version.has_value())
	{
		return std::unexpected(version.error());
	}
	const auto status = reader.readU8();
	if (!status.has_value())
	{
		return std::unexpected(status.error());
	}
	const auto batch_id = reader.readU64();
	if (!batch_id.has_value())
	{
		return std::unexpected(batch_id.error());
	}
	const auto batch_hash = reader.readHash();
	if (!batch_hash.has_value())
	{
		return std::unexpected(batch_hash.error());
	}
	if (!reader.atEnd())
	{
		return makeError(ErrorCode::protocol_error, "trailing bytes in peer ACK");
	}
	if (*version != kPeerProtocolVersion)
	{
		return makeError(ErrorCode::protocol_error, "unsupported peer protocol version");
	}
	if (*status != kPeerAckSuccess && *status != kPeerAckFailure)
	{
		return makeError(ErrorCode::protocol_error, "unknown peer ACK status");
	}
	return PeerAck{*version, *status, *batch_id, *batch_hash};
}

FrameDecoder::FrameDecoder(std::size_t max_frame_size, std::size_t max_buffered_bytes)
	: max_frame_size_(max_frame_size)
	, max_buffered_bytes_(max_buffered_bytes)
{
}

Status FrameDecoder::append(std::span<const std::byte> bytes)
{
	if (read_offset_ > 0)
	{
		buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(read_offset_));
		read_offset_ = 0;
	}
	if (buffer_.size() + bytes.size() > max_buffered_bytes_)
	{
		return Status::error(ErrorCode::protocol_error, "frame buffer limit exceeded");
	}
	buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
	return Status::success();
}

Result<std::optional<std::span<const std::byte>>> FrameDecoder::peek()
{
	if (buffered() < kClientFrameHeaderSize)
	{
		return std::optional<std::span<const std::byte>>{std::nullopt};
	}
	const auto length = readU32BE(buffer_.data() + read_offset_);
	if (length > max_frame_size_)
	{
		return makeError(ErrorCode::protocol_error, "frame exceeds maximum size");
	}
	if (buffered() < kClientFrameHeaderSize + length)
	{
		return std::optional<std::span<const std::byte>>{std::nullopt};
	}
	return std::optional<std::span<const std::byte>>{
		std::span<const std::byte>(
			buffer_.data() + read_offset_ + kClientFrameHeaderSize,
			length)};
}

void FrameDecoder::consume()
{
	if (buffered() < kClientFrameHeaderSize)
	{
		return;
	}
	const auto length = readU32BE(buffer_.data() + read_offset_);
	const auto frame_size = kClientFrameHeaderSize + static_cast<std::size_t>(length);
	if (buffered() < frame_size)
	{
		return;
	}
	read_offset_ += frame_size;
	if (read_offset_ == buffer_.size())
	{
		buffer_.clear();
		read_offset_ = 0;
	}
}

void FrameDecoder::clear()
{
	buffer_.clear();
	read_offset_ = 0;
}

} // namespace catena::validator
