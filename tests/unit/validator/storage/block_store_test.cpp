#include <gtest/gtest.h>

#include "storage_test_utils.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/certificate_store.hpp"
#include "validator/storage/metadata_store.hpp"
#include "validator/storage/state_store.hpp"

using namespace catena::validator;
using catena::test::TempDirectory;
using catena::test::makeBlock;
using catena::test::makeHash;
using catena::test::makePublicKey;

TEST(BlockStore, FirstBlockRules) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BlockStore store(**db);

	auto wrong_height = store.put(makeBlock(2, Hash{}, 1));
	EXPECT_EQ(wrong_height.code(), ErrorCode::invalid_state);

	auto wrong_prev = store.put(makeBlock(1, makeHash(9), 1));
	EXPECT_EQ(wrong_prev.code(), ErrorCode::invalid_state);

	EXPECT_TRUE(store.put(makeBlock(1, Hash{}, 1)).ok());
	auto latest = store.getLatest();
	ASSERT_TRUE(latest.has_value());
	EXPECT_EQ(latest->height, 1U);
}

TEST(BlockStore, RejectsGapForkAndOverwrite) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	BlockStore store(**db);
	const auto genesis = makeBlock(1, Hash{}, 1);
	const auto second = makeBlock(2, genesis.hash, 2);
	ASSERT_TRUE(store.put(genesis).ok());
	ASSERT_TRUE(store.put(second).ok());

	auto gap = store.put(makeBlock(4, second.hash, 4));
	EXPECT_EQ(gap.code(), ErrorCode::invalid_state);

	auto fork = store.put(makeBlock(3, makeHash(99), 3));
	EXPECT_EQ(fork.code(), ErrorCode::invalid_state);

	auto overwrite = store.put(makeBlock(2, genesis.hash, 5));
	EXPECT_EQ(overwrite.code(), ErrorCode::already_exists);
}

TEST(BlockStore, LatestMetadataAndRetrievalPersistAcrossReopen) {
	TempDirectory dir;
	Hash second_hash{};
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		BlockStore store(**db);
		const auto genesis = makeBlock(1, Hash{}, 1);
		const auto second = makeBlock(2, genesis.hash, 2);
		second_hash = second.hash;
		ASSERT_TRUE(store.put(genesis).ok());
		ASSERT_TRUE(store.put(second).ok());
	}
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		BlockStore store(**db);
		auto latest_height = store.getLatestHeight();
		ASSERT_TRUE(latest_height.has_value());
		EXPECT_EQ(*latest_height, 2U);
		auto latest_hash = store.getLatestHash();
		ASSERT_TRUE(latest_hash.has_value());
		EXPECT_EQ(*latest_hash, second_hash);
		auto latest = store.getLatest();
		ASSERT_TRUE(latest.has_value());
		EXPECT_EQ(latest->height, 2U);
		auto first = store.get(1);
		ASSERT_TRUE(first.has_value());
		EXPECT_EQ(first->height, 1U);
		auto missing = store.get(3);
		ASSERT_FALSE(missing.has_value());
		EXPECT_EQ(missing.error().code(), ErrorCode::not_found);
	}
}

TEST(MetadataStore, MissingAndRoundTrip) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	MetadataStore metadata(**db);

	auto missing_height = metadata.getLatestBlockHeight();
	ASSERT_FALSE(missing_height.has_value());
	EXPECT_EQ(missing_height.error().code(), ErrorCode::not_found);
	auto missing_hash = metadata.getLatestBlockHash();
	ASSERT_FALSE(missing_hash.has_value());
	EXPECT_EQ(missing_hash.error().code(), ErrorCode::not_found);

	const auto hash = makeHash(5);
	ASSERT_TRUE(metadata.setLatestBlock(7, hash).ok());
	auto height = metadata.getLatestBlockHeight();
	ASSERT_TRUE(height.has_value());
	EXPECT_EQ(*height, 7U);
	auto loaded = metadata.getLatestBlockHash();
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(*loaded, hash);
}

TEST(StateStore, MissingAccountDefaultsToZero) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	StateStore store(**db);

	auto account = store.getAccount(makePublicKey(3));
	ASSERT_TRUE(account.has_value());
	EXPECT_EQ(account->balance, 0U);
	EXPECT_EQ(account->nonce, 0U);
}

TEST(StateStore, ApplyUpdatesAndLoadAllAccounts) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	StateStore store(**db);
	const auto first_key = makePublicKey(1);
	const auto second_key = makePublicKey(2);
	const std::array<AccountUpdate, 2> updates{{
		AccountUpdate{first_key, AccountState{100, 1}},
		AccountUpdate{second_key, AccountState{250, 4}},
	}};

	ASSERT_TRUE(store.applyUpdates(updates).ok());
	auto first = store.getAccount(first_key);
	ASSERT_TRUE(first.has_value());
	EXPECT_EQ(first->balance, 100U);
	EXPECT_EQ(first->nonce, 1U);

	auto all = store.loadAllAccounts();
	ASSERT_TRUE(all.has_value());
	EXPECT_EQ(all->size(), 2U);
}

TEST(StateStore, CommitBlockAtomicallyUpdatesBlockAccountsAndMetadata) {
	TempDirectory dir;
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		StateStore store(**db);
		const auto block = makeBlock(1, Hash{}, 1);
		const auto key = makePublicKey(9);
		const std::array<AccountUpdate, 1> updates{{
			AccountUpdate{key, AccountState{500, 2}},
		}};
		ASSERT_TRUE(store.commitBlock(block, updates).ok());
	}
	{
		auto db = Database::open(dir.string());
		ASSERT_TRUE(db.has_value());
		StateStore store(**db);
		BlockStore blocks(**db);
		MetadataStore metadata(**db);
		auto block = blocks.get(1);
		ASSERT_TRUE(block.has_value());
		auto height = metadata.getLatestBlockHeight();
		ASSERT_TRUE(height.has_value());
		EXPECT_EQ(*height, 1U);
		auto account = store.getAccount(makePublicKey(9));
		ASSERT_TRUE(account.has_value());
		EXPECT_EQ(account->balance, 500U);
		EXPECT_EQ(account->nonce, 2U);
	}
}

TEST(StateStore, CommitBlockRejectsDiscontinuousBlockWithoutPartialWrites) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	StateStore store(**db);
	MetadataStore metadata(**db);

	const auto block = makeBlock(2, Hash{}, 1);
	const auto key = makePublicKey(9);
	const std::array<AccountUpdate, 1> updates{{
		AccountUpdate{key, AccountState{500, 2}},
	}};
	const auto status = store.commitBlock(block, updates);
	EXPECT_EQ(status.code(), ErrorCode::invalid_state);

	auto account = store.getAccount(key);
	ASSERT_TRUE(account.has_value());
	EXPECT_EQ(account->balance, 0U);
	auto height = metadata.getLatestBlockHeight();
	ASSERT_FALSE(height.has_value());
	EXPECT_EQ(height.error().code(), ErrorCode::not_found);
}

TEST(CertificateStore, PutGetExistsErase) {
	TempDirectory dir;
	auto db = Database::open(dir.string());
	ASSERT_TRUE(db.has_value());
	CertificateStore store(**db);
	const auto hash = makeHash(21);
	const std::vector<std::byte> payload{std::byte{1}, std::byte{2}, std::byte{3}};

	ASSERT_TRUE(store.put(hash, payload).ok());
	auto exists = store.exists(hash);
	ASSERT_TRUE(exists.has_value());
	EXPECT_TRUE(*exists);
	auto loaded = store.get(hash);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(*loaded, payload);

	ASSERT_TRUE(store.erase(hash).ok());
	auto missing = store.get(hash);
	ASSERT_FALSE(missing.has_value());
	EXPECT_EQ(missing.error().code(), ErrorCode::not_found);
}
