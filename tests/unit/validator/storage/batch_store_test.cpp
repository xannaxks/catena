#include <gtest/gtest.h>

#include <span>
#include <string_view>

#include "storage_test_utils.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/storage/serialization/codec.hpp"

using namespace catena::validator;
using catena::test::TempDirectory;
using catena::test::makeBatch;

namespace {

std::span<const std::byte> bytesOf(std::string_view value)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size());
}

} // namespace

TEST(BatchStore, PutGetExists) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BatchStore store(**db);
	const auto batch = makeBatch(7, 3);

	auto put_result = store.put(batch);
	ASSERT_TRUE(put_result.has_value());
	EXPECT_EQ(*put_result, BatchPutResult::stored);

	auto exists = store.exists(batch.descriptor.hash);
	ASSERT_TRUE(exists.has_value());
	EXPECT_TRUE(*exists);

	auto loaded = store.get(batch.descriptor.hash);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->descriptor.id, batch.descriptor.id);
	EXPECT_EQ(loaded->descriptor.hash, batch.descriptor.hash);
	EXPECT_EQ(loaded->descriptor.author, batch.descriptor.author);
	EXPECT_EQ(loaded->descriptor.transaction_count, batch.descriptor.transaction_count);
	EXPECT_EQ(loaded->descriptor.byte_size, batch.descriptor.byte_size);
	EXPECT_EQ(loaded->timestamp, batch.timestamp);
	EXPECT_EQ(loaded->serialized_transactions, batch.serialized_transactions);
}

TEST(BatchStore, DuplicatePutIsIdempotent) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BatchStore store(**db);
	const auto batch = makeBatch(8, 2);

	ASSERT_TRUE(store.put(batch).has_value());
	auto second = store.put(batch);
	ASSERT_TRUE(second.has_value());
	EXPECT_EQ(*second, BatchPutResult::duplicate);

	Batch modified = batch;
	modified.timestamp = 999999;
	auto third = store.put(modified);
	ASSERT_TRUE(third.has_value());
	EXPECT_EQ(*third, BatchPutResult::duplicate);

	auto loaded = store.get(batch.descriptor.hash);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->timestamp, batch.timestamp);
}

TEST(BatchStore, MissingBatchReturnsNotFound) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BatchStore store(**db);

	auto loaded = store.get(catena::test::makeHash(42));
	ASSERT_FALSE(loaded.has_value());
	EXPECT_EQ(loaded.error().code(), ErrorCode::not_found);

	auto exists = store.exists(catena::test::makeHash(42));
	ASSERT_TRUE(exists.has_value());
	EXPECT_FALSE(*exists);
}

TEST(BatchStore, PersistsAcrossReopen) {
	TempDirectory dir;
	const auto batch = makeBatch(9, 1);
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		BatchStore store(**db);
		ASSERT_TRUE(store.put(batch).has_value());
	}
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		BatchStore store(**db);
		auto loaded = store.get(batch.descriptor.hash);
		ASSERT_TRUE(loaded.has_value());
		EXPECT_EQ(loaded->serialized_transactions, batch.serialized_transactions);
	}
}

TEST(BatchStore, CorruptedPayloadReturnsCorruption) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BatchStore store(**db);
	const auto hash = catena::test::makeHash(11);
	const auto key = batchKey(hash);
	const std::string garbage = "not-a-batch";
	ASSERT_TRUE((*db)->put(ColumnFamilyId::batches, bytesOf(key), bytesOf(garbage), true).ok());

	auto loaded = store.get(hash);
	ASSERT_FALSE(loaded.has_value());
	EXPECT_EQ(loaded.error().code(), ErrorCode::corruption);
}

TEST(BatchStore, EraseRemovesBatch) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BatchStore store(**db);
	const auto batch = makeBatch(12, 1);
	ASSERT_TRUE(store.put(batch).has_value());

	EXPECT_TRUE(store.erase(batch.descriptor.hash).ok());
	auto loaded = store.get(batch.descriptor.hash);
	ASSERT_FALSE(loaded.has_value());
	EXPECT_EQ(loaded.error().code(), ErrorCode::not_found);
}
