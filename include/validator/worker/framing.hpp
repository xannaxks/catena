/*
 * @file framing.hpp
 * @brief Application-level TCP framing for client and peer-worker traffic.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "validator/core/status.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Client transaction frame: 4-byte big-endian length followed by payload.
inline constexpr std::size_t kClientFrameHeaderSize = 4;

/// @brief Client ingestion ACK frame: 4-byte length (1) followed by status byte.
inline constexpr std::size_t kClientAckFrameSize = 5;

/// @brief Status carried in a client ingestion ACK.
enum class ClientAckStatus : std::uint8_t {
	accepted = 0,
	rejected = 1,
	malformed = 2,
};

/// @brief Encodes a client ingestion ACK frame.
[[nodiscard]] std::array<std::byte, kClientAckFrameSize> encodeClientAckFrame(ClientAckStatus status);

/// @brief Decodes a client ingestion ACK frame.
[[nodiscard]] Result<ClientAckStatus> decodeClientAckFrame(std::span<const std::byte> frame);

/// @brief Encodes a client transaction frame around serialized transaction bytes.
[[nodiscard]] std::vector<std::byte> encodeClientTransactionFrame(std::span<const std::byte> payload);

/// @brief Version of the peer-worker framing protocol.
inline constexpr std::uint8_t kPeerProtocolVersion = 1;

/// @brief Message types carried inside peer-worker frames.
enum class PeerMessageType : std::uint8_t {
	hello = 0,
	batch = 1,
	ack = 2,
};

/// @brief Handshake message identifying the peer validator.
struct PeerHello {
	std::uint8_t version{kPeerProtocolVersion};
	ValidatorId validator_id{kInvalidValidatorId};
};

/// @brief Peer batch-persistence acknowledgment.
struct PeerAck {
	std::uint8_t version{kPeerProtocolVersion};
	std::uint8_t status{1}; ///< 0 = persisted, 1 = persistence failed.
	BatchId batch_id{kInvalidBatchId};
	Hash batch_hash{};
};

/// @brief Peer success status value in an ACK message.
inline constexpr std::uint8_t kPeerAckSuccess = 0;

/// @brief Peer failure status value in an ACK message.
inline constexpr std::uint8_t kPeerAckFailure = 1;

/// @brief Encodes a peer hello frame.
[[nodiscard]] std::vector<std::byte> encodePeerHelloFrame(ValidatorId validator_id);

/// @brief Encodes a peer batch frame around an encoded Batch payload.
[[nodiscard]] std::vector<std::byte> encodePeerBatchFrame(std::span<const std::byte> encoded_batch);

/// @brief Encodes a peer ACK frame.
[[nodiscard]] std::vector<std::byte> encodePeerAckFrame(const PeerAck& ack);

/// @brief Returns the message type of a peer frame payload (type byte included).
[[nodiscard]] Result<PeerMessageType> peerMessageType(std::span<const std::byte> frame_payload);

/// @brief Decodes a peer hello frame payload (type byte included).
[[nodiscard]] Result<PeerHello> decodePeerHello(std::span<const std::byte> frame_payload);

/// @brief Decodes a peer ACK frame payload (type byte included).
[[nodiscard]] Result<PeerAck> decodePeerAck(std::span<const std::byte> frame_payload);

/// @brief Incremental decoder for length-prefixed application frames.
///
/// append() may be called with arbitrary TCP chunks. peek() exposes the next
/// complete frame without consuming it; consume() advances past that frame.
/// Returned spans remain valid until the next append() or consume() call.
class FrameDecoder {
public:
	FrameDecoder(std::size_t max_frame_size, std::size_t max_buffered_bytes);

	/// @brief Appends received bytes, compacting consumed data when possible.
	[[nodiscard]] Status append(std::span<const std::byte> bytes);

	/// @brief Returns the next complete frame payload, or nullopt when incomplete.
	[[nodiscard]] Result<std::optional<std::span<const std::byte>>> peek();

	/// @brief Consumes the frame most recently returned by peek().
	void consume();

	/// @brief Clears all buffered data while keeping allocated capacity.
	void clear();

	/// @brief Number of unread buffered bytes.
	[[nodiscard]] std::size_t buffered() const noexcept { return buffer_.size() - read_offset_; }

private:
	std::size_t max_frame_size_;
	std::size_t max_buffered_bytes_;
	std::vector<std::byte> buffer_;
	std::size_t read_offset_{0};
};

} // namespace catena::validator
