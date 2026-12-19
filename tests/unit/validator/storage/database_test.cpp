#include <gtest/gtest.h>

#include <span>
#include <string>
#include <string_view>

#include <rocksdb/write_batch.h>

#include "storage_test_utils.hpp"
#include "validator/storage/database.hpp"

using namespace catena::validator;
using catena::test::TempDirectory;

namespace {

std::span<const std::byte> bytesOf(std::string_view value)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size());
}

} // namespace

TEST(Database, OpenCloseAndReopen) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	EXPECT_TRUE((*db)->isOpen());

	EXPECT_TRUE((*db)->close().ok());
	EXPECT_FALSE((*db)->isOpen());

	auto reopened = Database::open(dir.string());
	ASSERT_TRUE(reopened.has_value());
	EXPECT_TRUE((*reopened)->isOpen());
}

TEST(Database, PutGetExistsEraseRoundTrip) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());

	const std::string key = "key";
	const std::string value = "value";
	ASSERT_TRUE((*db)->put(ColumnFamilyId::metadata, bytesOf(key), bytesOf(value), true).ok());

	auto stored = (*db)->get(ColumnFamilyId::metadata, bytesOf(key));
	ASSERT_TRUE(stored.has_value());
	EXPECT_EQ(stored->size(), value.size());

	auto exists = (*db)->exists(ColumnFamilyId::metadata, bytesOf(key));
	ASSERT_TRUE(exists.has_value());
	EXPECT_TRUE(*exists);

	ASSERT_TRUE((*db)->erase(ColumnFamilyId::metadata, bytesOf(key), true).ok());
	exists = (*db)->exists(ColumnFamilyId::metadata, bytesOf(key));
	ASSERT_TRUE(exists.has_value());
	EXPECT_FALSE(*exists);

	auto missing = (*db)->get(ColumnFamilyId::metadata, bytesOf(key));
	ASSERT_FALSE(missing.has_value());
	EXPECT_EQ(missing.error().code(), ErrorCode::not_found);
}

TEST(Database, WriteBatchIsAtomicAndPersistsAcrossReopen) {
	TempDirectory dir;
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		rocksdb::WriteBatch batch;
		(*db)->appendPut(batch, ColumnFamilyId::metadata, "alpha", "one");
		(*db)->appendPut(batch, ColumnFamilyId::certificates, "beta", "two");
		ASSERT_TRUE((*db)->write(batch, true).ok());
	}

	auto reopened = Database::open(dir.string());
	ASSERT_TRUE(reopened.has_value());
	auto alpha = (*reopened)->get(ColumnFamilyId::metadata, bytesOf("alpha"));
	ASSERT_TRUE(alpha.has_value());
	EXPECT_EQ(alpha->size(), 3U);
	auto beta = (*reopened)->get(ColumnFamilyId::certificates, bytesOf("beta"));
	ASSERT_TRUE(beta.has_value());
	EXPECT_EQ(beta->size(), 3U);
}

TEST(Database, ClosedDatabaseRejectsOperations) {
	Database db;
	EXPECT_FALSE(db.isOpen());
	EXPECT_EQ(db.put(ColumnFamilyId::metadata, bytesOf("k"), bytesOf("v"), true).code(), ErrorCode::closed);
	auto get = db.get(ColumnFamilyId::metadata, bytesOf("k"));
	ASSERT_FALSE(get.has_value());
	EXPECT_EQ(get.error().code(), ErrorCode::closed);
	auto exists = db.exists(ColumnFamilyId::metadata, bytesOf("k"));
	ASSERT_FALSE(exists.has_value());
	EXPECT_EQ(exists.error().code(), ErrorCode::closed);
}

TEST(Database, ScanReturnsKeysInOrder) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	ASSERT_TRUE((*db)->put(ColumnFamilyId::metadata, bytesOf("b"), bytesOf("2"), false).ok());
	ASSERT_TRUE((*db)->put(ColumnFamilyId::metadata, bytesOf("a"), bytesOf("1"), false).ok());
	ASSERT_TRUE((*db)->put(ColumnFamilyId::metadata, bytesOf("c"), bytesOf("3"), false).ok());

	auto entries = (*db)->scan(ColumnFamilyId::metadata);
	ASSERT_TRUE(entries.has_value());
	ASSERT_EQ(entries->size(), 3U);
	EXPECT_EQ((*entries)[0].first, "a");
	EXPECT_EQ((*entries)[1].first, "b");
	EXPECT_EQ((*entries)[2].first, "c");
}

TEST(Database, FlushSucceedsOnOpenDatabase) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	ASSERT_TRUE((*db)->put(ColumnFamilyId::metadata, bytesOf("k"), bytesOf("v"), true).ok());
	EXPECT_TRUE((*db)->flush().ok());
}
