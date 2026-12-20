#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <vector>

#include "validator/core/crypto.hpp"
#include "validator/worker/framing.hpp"

using namespace catena::validator;

namespace {

std::vector<std::byte> makeTransactionPayload(std::uint8_t seed)
{
	std::vector<std::byte> payload(kTransactionSerializedSize);
	for (std::size_t i = 0; i < payload.size(); ++i)
	{
		payload[i] = static_cast<std::byte>((seed + i) & 0xFFU);
	}
	return payload;
}

} // namespace

TEST(WorkerFraming, ClientAckRoundTrip)
{
	const auto accepted = encodeClientAckFrame(ClientAckStatus::accepted);
	auto decoded = decodeClientAckFrame(accepted);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(*decoded, ClientAckStatus::accepted);

	const auto rejected = encodeClientAckFrame(ClientAckStatus::rejected);
	decoded = decodeClientAckFrame(rejected);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(*decoded, ClientAckStatus::rejected);

	const auto malformed = encodeClientAckFrame(ClientAckStatus::malformed);
	decoded = decodeClientAckFrame(malformed);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(*decoded, ClientAckStatus::malformed);
}

TEST(WorkerFraming, ClientAckRejectsBadFrames)
{
	const auto frame = encodeClientAckFrame(ClientAckStatus::accepted);
	std::vector<std::byte> short_frame(frame.begin(), frame.begin() + 4);
	EXPECT_FALSE(decodeClientAckFrame(short_frame).has_value());

	auto bad_length = frame;
	bad_length[3] = std::byte{2};
	EXPECT_FALSE(decodeClientAckFrame(bad_length).has_value());

	auto bad_status = frame;
	bad_status[4] = std::byte{3};
	EXPECT_FALSE(decodeClientAckFrame(bad_status).has_value());
}

TEST(WorkerFraming, FrameDecoderHandlesPartialAndCoalescedClientFrames)
{
	FrameDecoder decoder(kTransactionSerializedSize, 1024);
	const auto payload = makeTransactionPayload(1);
	const auto frame = encodeClientTransactionFrame(payload);
	ASSERT_EQ(frame.size(), kTransactionSerializedSize + kClientFrameHeaderSize);

	// Partial header.
	auto appended = decoder.append(
		std::span<const std::byte>(frame.data(), 2));
	ASSERT_TRUE(appended.ok());
	auto peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	EXPECT_FALSE(peeked->has_value());

	// Rest of header and partial payload.
	appended = decoder.append(
		std::span<const std::byte>(frame.data() + 2, 10));
	ASSERT_TRUE(appended.ok());
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	EXPECT_FALSE(peeked->has_value());

	// Remaining payload.
	appended = decoder.append(
		std::span<const std::byte>(frame.data() + 12, frame.size() - 12));
	ASSERT_TRUE(appended.ok());
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	EXPECT_EQ(peeked->value().size(), kTransactionSerializedSize);
	EXPECT_EQ(peeked->value().front(), payload.front());
	EXPECT_EQ(peeked->value().back(), payload.back());
	decoder.consume();
	EXPECT_EQ(decoder.buffered(), 0U);

	// Two coalesced frames in one append.
	const auto second = makeTransactionPayload(7);
	const auto frame2 = encodeClientTransactionFrame(second);
	std::vector<std::byte> combined = frame;
	combined.insert(combined.end(), frame2.begin(), frame2.end());
	appended = decoder.append(combined);
	ASSERT_TRUE(appended.ok());
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	EXPECT_EQ(peeked->value().front(), payload.front());
	decoder.consume();
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	EXPECT_EQ(peeked->value().front(), second.front());
	decoder.consume();
	EXPECT_EQ(decoder.buffered(), 0U);
}

TEST(WorkerFraming, FrameDecoderRejectsOversizedAndOverflowingFrames)
{
	const auto frame_size = kTransactionSerializedSize + kClientFrameHeaderSize;
	FrameDecoder decoder(kTransactionSerializedSize, frame_size + 32U);
	const auto payload = makeTransactionPayload(3);
	const auto frame = encodeClientTransactionFrame(payload);
	auto appended = decoder.append(frame);
	ASSERT_TRUE(appended.ok());

	// A second frame appended before consuming the first exceeds max buffered.
	std::vector<std::byte> too_much = frame;
	too_much.insert(too_much.end(), frame.begin(), frame.end());
	appended = decoder.append(too_much);
	EXPECT_FALSE(appended.ok());
	EXPECT_EQ(decoder.buffered(), frame.size());

	// Consuming the first frame compacts the buffer and allows more data.
	decoder.consume();
	EXPECT_EQ(decoder.buffered(), 0U);
	appended = decoder.append(frame);
	EXPECT_TRUE(appended.ok());
}

TEST(WorkerFraming, FrameDecoderRejectsFrameLargerThanMax)
{
	FrameDecoder decoder(kTransactionSerializedSize, 1024);
	const auto oversized = static_cast<std::uint32_t>(kTransactionSerializedSize + 1U);
	std::array<std::byte, 4> header{};
	header[0] = std::byte{0};
	header[1] = std::byte{0};
	header[2] = static_cast<std::byte>((oversized >> 8U) & 0xFFU);
	header[3] = static_cast<std::byte>(oversized & 0xFFU);
	const auto appended = decoder.append(header);
	ASSERT_TRUE(appended.ok());
	const auto peeked = decoder.peek();
	EXPECT_FALSE(peeked.has_value());
}

TEST(WorkerFraming, PeerMessagesRoundTrip)
{
	const auto hello_frame = encodePeerHelloFrame(3);
	FrameDecoder decoder(1024, 2048);
	ASSERT_TRUE(decoder.append(hello_frame).ok());
	auto peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	EXPECT_EQ(peerMessageType(peeked->value()).value(), PeerMessageType::hello);
	auto hello = decodePeerHello(peeked->value());
	ASSERT_TRUE(hello.has_value());
	EXPECT_EQ(hello->version, kPeerProtocolVersion);
	EXPECT_EQ(hello->validator_id, 3U);
	decoder.consume();

	const auto encoded_batch = makeTransactionPayload(5);
	const auto batch_frame = encodePeerBatchFrame(encoded_batch);
	ASSERT_TRUE(decoder.append(batch_frame).ok());
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	EXPECT_EQ(peerMessageType(peeked->value()).value(), PeerMessageType::batch);
	EXPECT_EQ(peeked->value().size(), encoded_batch.size() + 1);
	decoder.consume();

	PeerAck ack{};
	ack.batch_id = 42;
	const auto batch_hash = sha256(encoded_batch);
	ASSERT_TRUE(batch_hash.has_value());
	ack.batch_hash = *batch_hash;
	ack.status = kPeerAckSuccess;
	const auto ack_frame = encodePeerAckFrame(ack);
	ASSERT_TRUE(decoder.append(ack_frame).ok());
	peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	auto decoded_ack = decodePeerAck(peeked->value());
	ASSERT_TRUE(decoded_ack.has_value());
	EXPECT_EQ(decoded_ack->batch_id, 42U);
	EXPECT_EQ(decoded_ack->batch_hash, ack.batch_hash);
	EXPECT_EQ(decoded_ack->status, kPeerAckSuccess);
}

TEST(WorkerFraming, PeerDecodersRejectWrongTypesAndTrailingBytes)
{
	const auto hello_frame = encodePeerHelloFrame(1);
	FrameDecoder decoder(1024, 2048);
	ASSERT_TRUE(decoder.append(hello_frame).ok());
	auto peeked = decoder.peek();
	ASSERT_TRUE(peeked.has_value());
	ASSERT_TRUE(peeked->has_value());
	const auto payload = peeked->value();

	EXPECT_FALSE(decodePeerAck(payload).has_value());

	std::vector<std::byte> trailing(payload.begin(), payload.end());
	trailing.push_back(std::byte{0});
	EXPECT_FALSE(decodePeerHello(trailing).has_value());

	std::vector<std::byte> bad_version(payload.begin(), payload.end());
	bad_version[1] = std::byte{9};
	EXPECT_FALSE(decodePeerHello(bad_version).has_value());

	std::vector<std::byte> bad_type(payload.begin(), payload.end());
	bad_type[0] = std::byte{9};
	EXPECT_FALSE(peerMessageType(bad_type).has_value());
}
