#include <gtest/gtest.h>

#include "storage_test_utils.hpp"
#include "validator/storage/serialization/codec.hpp"

using namespace catena::validator;
using catena::test::makeBatch;
using catena::test::makeBlock;
using catena::test::makeHash;

TEST(BinaryCodec, IntegerAndStringRoundTrip) {
	BinaryWriter writer;
	writer.writeU8(0xAB);
	writer.writeU16(0x1234);
	writer.writeU32(0xDEADBEEF);
	writer.writeU64(0x0123456789ABCDEF);
	writer.writeBool(true);
	writer.writeString("catena");
	const auto encoded = writer.take();

	BinaryReader reader(encoded);
	const auto u8 = reader.readU8();
	ASSERT_TRUE(u8.has_value());
	EXPECT_EQ(*u8, 0xAB);
	const auto u16 = reader.readU16();
	ASSERT_TRUE(u16.has_value());
	EXPECT_EQ(*u16, 0x1234);
	const auto u32 = reader.readU32();
	ASSERT_TRUE(u32.has_value());
	EXPECT_EQ(*u32, 0xDEADBEEFU);
	const auto u64 = reader.readU64();
	ASSERT_TRUE(u64.has_value());
	EXPECT_EQ(*u64, 0x0123456789ABCDEFULL);
	const auto flag = reader.readBool();
	ASSERT_TRUE(flag.has_value());
	EXPECT_TRUE(*flag);
	const auto text = reader.readString();
	ASSERT_TRUE(text.has_value());
	EXPECT_EQ(*text, "catena");
	EXPECT_TRUE(reader.atEnd());
}

TEST(BinaryCodec, RejectsTruncatedInput) {
	BinaryWriter writer;
	writer.writeU64(42);
	const auto encoded = writer.take();
	BinaryReader reader(std::span<const std::byte>(encoded).first(4));
	const auto value = reader.readU64();
	ASSERT_FALSE(value.has_value());
	EXPECT_EQ(value.error().code(), ErrorCode::corruption);
}

TEST(BinaryCodec, RejectsInvalidBoolean) {
	const std::array<std::byte, 1> bytes{std::byte{2}};
	BinaryReader reader(bytes);
	const auto value = reader.readBool();
	ASSERT_FALSE(value.has_value());
	EXPECT_EQ(value.error().code(), ErrorCode::corruption);
}

TEST(BatchCodec, RoundTrip) {
	const auto batch = makeBatch(4, 3);
	const auto encoded = encodeBatch(batch);
	ASSERT_TRUE(encoded.has_value());
	const auto decoded = decodeBatch(*encoded);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(decoded->descriptor.id, batch.descriptor.id);
	EXPECT_EQ(decoded->descriptor.hash, batch.descriptor.hash);
	EXPECT_EQ(decoded->descriptor.author, batch.descriptor.author);
	EXPECT_EQ(decoded->descriptor.transaction_count, batch.descriptor.transaction_count);
	EXPECT_EQ(decoded->descriptor.byte_size, batch.descriptor.byte_size);
	EXPECT_EQ(decoded->timestamp, batch.timestamp);
	EXPECT_EQ(decoded->serialized_transactions, batch.serialized_transactions);
}

TEST(BatchCodec, RejectsTrailingBytesAndBadVersion) {
	const auto batch = makeBatch(5, 1);
	auto encoded = encodeBatch(batch);
	ASSERT_TRUE(encoded.has_value());
	encoded->push_back(std::byte{0});
	auto trailing = decodeBatch(*encoded);
	ASSERT_FALSE(trailing.has_value());
	EXPECT_EQ(trailing.error().code(), ErrorCode::corruption);

	auto bad_version = encodeBatch(batch);
	ASSERT_TRUE(bad_version.has_value());
	(*bad_version)[0] = std::byte{99};
	auto decoded = decodeBatch(*bad_version);
	ASSERT_FALSE(decoded.has_value());
	EXPECT_EQ(decoded.error().code(), ErrorCode::corruption);
}

TEST(BlockCodec, RoundTrip) {
	auto block = makeBlock(3, makeHash(2), 3);
	block.batches.push_back(OrderedBatchRef{BatchId{9}, makeHash(9)});
	const auto encoded = encodeBlock(block);
	ASSERT_TRUE(encoded.has_value());
	const auto decoded = decodeBlock(*encoded);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(decoded->height, block.height);
	EXPECT_EQ(decoded->hash, block.hash);
	EXPECT_EQ(decoded->previous_hash, block.previous_hash);
	EXPECT_EQ(decoded->timestamp, block.timestamp);
	EXPECT_EQ(decoded->state_root, block.state_root);
	ASSERT_EQ(decoded->batches.size(), 2U);
	EXPECT_EQ(decoded->batches[0].id, block.batches[0].id);
	EXPECT_EQ(decoded->batches[1].hash, block.batches[1].hash);
}

TEST(AccountCodec, RoundTripAndRejectsWrongLength) {
	const AccountState state{1234, 56};
	const auto encoded = encodeAccountState(state);
	const auto decoded = decodeAccountState(encoded);
	ASSERT_TRUE(decoded.has_value());
	EXPECT_EQ(decoded->balance, state.balance);
	EXPECT_EQ(decoded->nonce, state.nonce);

	const auto truncated = decodeAccountState(std::span<const std::byte>(encoded).first(8));
	ASSERT_FALSE(truncated.has_value());
	EXPECT_EQ(truncated.error().code(), ErrorCode::corruption);
}

TEST(StorageKeys, PrefixesAndOrdering) {
	const auto hash = makeHash(1);
	EXPECT_EQ(batchKey(hash).rfind("batch:", 0), 0U);
	EXPECT_EQ(certificateKey(hash).rfind("certificate:", 0), 0U);
	EXPECT_LT(blockKey(1), blockKey(2));
	EXPECT_LT(blockKey(255), blockKey(256));
}
