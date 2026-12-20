#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../storage/storage_test_utils.hpp"
#include "validator/core/batch.hpp"
#include "validator/core/config.hpp"
#include "validator/core/transaction.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/primary/primary_node.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/storage/state_store.hpp"

using namespace catena::validator;
using catena::test::TempDirectory;
using catena::test::makePublicKey;

namespace {

ValidatorConfig makeExecutionConfig()
{
	ValidatorConfig config{};
	config.execution.busy_polling = false;
	return config;
}

std::unordered_map<PublicKey, SigningKey, PublicKeyHash>& testKeyRegistry()
{
	static std::unordered_map<PublicKey, SigningKey, PublicKeyHash> registry;
	return registry;
}

PublicKey makeAccountKey(std::uint8_t seed_byte)
{
	std::array<std::uint8_t, 32> seed{};
	seed.fill(seed_byte);
	auto key = SigningKey::fromSeed(seed);
	EXPECT_TRUE(key.has_value());
	const PublicKey public_key = key->publicKey();
	testKeyRegistry().emplace(public_key, std::move(*key));
	return public_key;
}

void commitGenesis(
	Database& database,
	std::uint64_t timestamp,
	const std::vector<AccountUpdate>& accounts)
{
	std::map<PublicKey, AccountState> state;
	std::vector<AccountUpdate> updates;
	for (const auto& update : accounts)
	{
		state[update.public_key] = update.state;
		updates.push_back(update);
	}
	Block genesis{};
	genesis.height = 1;
	genesis.previous_hash = Hash{};
	genesis.timestamp = timestamp;
	genesis.state_root = computeStateRoot(state);
	genesis.hash = computeBlockHash(genesis);
	StateStore store(database, true);
	ASSERT_TRUE(store.commitBlock(genesis, updates).ok());
}

Batch makeStoredBatch(
	BatchStore& store,
	BatchId id,
	const std::vector<Transaction>& transactions,
	std::uint64_t timestamp = 1000)
{
	Batch batch{};
	batch.descriptor.id = id;
	batch.descriptor.author = 0;
	batch.descriptor.transaction_count =
		static_cast<std::uint32_t>(transactions.size());
	batch.timestamp = timestamp;
	for (const auto& transaction : transactions)
	{
		const auto serialized = serializeTransaction(transaction);
		EXPECT_TRUE(serialized.has_value());
		if (serialized)
		{
			batch.serialized_transactions.insert(
				batch.serialized_transactions.end(),
				serialized->begin(),
				serialized->end());
		}
	}
	batch.descriptor.byte_size = batch.serialized_transactions.size();
	const auto hash = computeBatchHash(batch);
	EXPECT_TRUE(hash.has_value());
	if (hash)
	{
		batch.descriptor.hash = *hash;
	}
	const auto put = store.put(batch);
	EXPECT_TRUE(put.has_value());
	return batch;
}

OrderedBatchOutput makeOutput(
	const Batch& batch,
	std::uint64_t block_height,
	bool last_in_block)
{
	OrderedBatchOutput output{};
	output.block_height = block_height;
	output.consensus_round = block_height * 2;
	output.timestamp = 5000 + block_height;
	output.batch = batch.descriptor;
	output.flags = last_in_block
		? static_cast<std::uint8_t>(OrderedOutputFlags::last_in_block)
		: static_cast<std::uint8_t>(OrderedOutputFlags::none);
	return output;
}

bool waitForCompletion(
	BoundedSPSCRing<ExecutionCompletionEvent>& completions,
	ExecutionCompletionEvent& event,
	int timeout_ms = 2000)
{
	const auto deadline = std::chrono::steady_clock::now()
		+ std::chrono::milliseconds(timeout_ms);
	while (std::chrono::steady_clock::now() < deadline)
	{
		if (completions.pop(event))
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return completions.pop(event);
}

Transaction makeTransaction(
	const PublicKey& sender,
	const PublicKey& recipient,
	std::uint64_t amount,
	std::uint64_t nonce)
{
	Transaction transaction{};
	transaction.sender = sender;
	transaction.recipient = recipient;
	transaction.amount = amount;
	transaction.nonce = nonce;
	const auto key = testKeyRegistry().find(sender);
	if (key != testKeyRegistry().end())
	{
		EXPECT_TRUE(signTransaction(key->second, transaction).ok());
	}
	return transaction;
}

struct ExecutionFixture {
	TempDirectory dir;
	std::unique_ptr<Database> database;
	PrimaryQueues queues;
	std::unique_ptr<ExecutionNode> node;
	ValidatorConfig config;

	explicit ExecutionFixture(ValidatorConfig fixture_config = makeExecutionConfig())
		: queues(fixture_config.primary)
		, config(fixture_config)
	{
		auto opened = Database::open(dir.string());
		EXPECT_TRUE(opened.has_value());
		if (opened)
		{
			database = std::move(*opened);
			createNode();
		}
	}

	void createNode()
	{
		auto created = ExecutionNode::create(
			config,
			*database,
			queues.ordered_batch_output,
			queues.execution_completion);
		ASSERT_TRUE(created.has_value());
		node = std::move(*created);
	}
};

} // namespace

TEST(ExecutionNode, AppliesBalancesNoncesAndCommitsAtomicBlock)
{
	ExecutionFixture fixture;
	const PublicKey alice = makeAccountKey(0x11);
	const PublicKey bob = makeAccountKey(0x22);
	commitGenesis(
		*fixture.database,
		100,
		{AccountUpdate{alice, AccountState{1000, 0}},
		 AccountUpdate{bob, AccountState{50, 0}}});

	ASSERT_TRUE(fixture.node->recover().ok());
	ASSERT_TRUE(fixture.node->start().ok());

	BatchStore batch_store(*fixture.database, true);
	const Batch batch = makeStoredBatch(
		batch_store,
		1,
		{makeTransaction(alice, bob, 200, 0),
		 makeTransaction(alice, bob, 100, 0),
		 makeTransaction(alice, alice, 50, 1)});
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(batch, 2, true)));

	ExecutionCompletionEvent completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		completion));
	EXPECT_EQ(completion.block_height, 2U);
	EXPECT_EQ(completion.status, ErrorCode::ok);
	EXPECT_FALSE(completion.block_hash.isZero());

	StateStore state(*fixture.database, false);
	const auto alice_state = state.getAccount(alice);
	ASSERT_TRUE(alice_state.has_value());
	EXPECT_EQ(alice_state->balance, 800U);
	EXPECT_EQ(alice_state->nonce, 2U);
	const auto bob_state = state.getAccount(bob);
	ASSERT_TRUE(bob_state.has_value());
	EXPECT_EQ(bob_state->balance, 250U);
	EXPECT_EQ(bob_state->nonce, 0U);

	BlockStore blocks(*fixture.database, false);
	const auto block = blocks.get(2);
	ASSERT_TRUE(block.has_value());
	EXPECT_EQ(block->height, 2U);
	EXPECT_EQ(block->batches.size(), 1U);
	EXPECT_EQ(block->batches[0].id, 1U);
	EXPECT_EQ(block->batches[0].hash, batch.descriptor.hash);
	EXPECT_EQ(block->hash, completion.block_hash);
	EXPECT_EQ(computeBlockHash(*block), block->hash);

	std::map<PublicKey, AccountState> expected_state;
	expected_state[alice] = *alice_state;
	expected_state[bob] = *bob_state;
	EXPECT_EQ(block->state_root, computeStateRoot(expected_state));

	EXPECT_EQ(fixture.node->stats().blocks_executed.load(), 1U);
	EXPECT_EQ(fixture.node->stats().batches_executed.load(), 1U);
	EXPECT_EQ(fixture.node->stats().transactions_applied.load(), 2U);
	EXPECT_EQ(fixture.node->stats().transactions_rejected.load(), 1U);
	EXPECT_EQ(fixture.node->stats().last_committed_height.load(), 2U);

	fixture.node->stop();
}

TEST(ExecutionNode, MultiBatchBlockUsesSequentialPendingState)
{
	ExecutionFixture fixture;
	const PublicKey alice = makeAccountKey(0x31);
	const PublicKey bob = makeAccountKey(0x32);
	commitGenesis(
		*fixture.database,
		100,
		{AccountUpdate{alice, AccountState{100, 0}},
		 AccountUpdate{bob, AccountState{0, 0}}});
	ASSERT_TRUE(fixture.node->start().ok());

	BatchStore batch_store(*fixture.database, true);
	const Batch first = makeStoredBatch(
		batch_store,
		10,
		{makeTransaction(alice, bob, 60, 0)});
	const Batch second = makeStoredBatch(
		batch_store,
		11,
		{makeTransaction(alice, bob, 40, 1),
		 makeTransaction(bob, alice, 25, 0)});
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(first, 2, false)));
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(second, 2, true)));

	ExecutionCompletionEvent completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		completion));
	EXPECT_EQ(completion.block_height, 2U);
	EXPECT_EQ(completion.status, ErrorCode::ok);

	StateStore state(*fixture.database, false);
	const auto alice_state = state.getAccount(alice);
	ASSERT_TRUE(alice_state.has_value());
	EXPECT_EQ(alice_state->balance, 25U);
	EXPECT_EQ(alice_state->nonce, 2U);
	const auto bob_state = state.getAccount(bob);
	ASSERT_TRUE(bob_state.has_value());
	EXPECT_EQ(bob_state->balance, 75U);
	EXPECT_EQ(bob_state->nonce, 1U);

	BlockStore blocks(*fixture.database, false);
	const auto block = blocks.get(2);
	ASSERT_TRUE(block.has_value());
	ASSERT_EQ(block->batches.size(), 2U);
	EXPECT_EQ(block->batches[0].hash, first.descriptor.hash);
	EXPECT_EQ(block->batches[1].hash, second.descriptor.hash);

	fixture.node->stop();
}

TEST(ExecutionNode, FailureDoesNotCommitPendingStateAndRecoveryReplays)
{
	ExecutionFixture fixture;
	const PublicKey alice = makeAccountKey(0x41);
	const PublicKey bob = makeAccountKey(0x42);
	commitGenesis(
		*fixture.database,
		100,
		{AccountUpdate{alice, AccountState{500, 0}}});
	ASSERT_TRUE(fixture.node->start().ok());

	BatchStore batch_store(*fixture.database, true);
	const Batch valid = makeStoredBatch(
		batch_store,
		20,
		{makeTransaction(alice, bob, 100, 0)});
	BatchDescriptor missing{};
	missing.id = 21;
	missing.hash.bytes.fill(0xAB);
	OrderedBatchOutput missing_output{};
	missing_output.block_height = 2;
	missing_output.consensus_round = 4;
	missing_output.timestamp = 5002;
	missing_output.batch = missing;
	missing_output.flags = static_cast<std::uint8_t>(
		OrderedOutputFlags::last_in_block);

	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(valid, 2, false)));
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(missing_output));

	ExecutionCompletionEvent completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		completion));
	EXPECT_EQ(completion.block_height, 2U);
	EXPECT_EQ(completion.status, ErrorCode::not_found);
	EXPECT_TRUE(fixture.node->failed());
	EXPECT_EQ(fixture.node->stats().execution_failures.load(), 1U);
	EXPECT_EQ(fixture.node->stats().blocks_executed.load(), 0U);

	StateStore state(*fixture.database, false);
	const auto alice_state = state.getAccount(alice);
	ASSERT_TRUE(alice_state.has_value());
	EXPECT_EQ(alice_state->balance, 500U);
	EXPECT_EQ(alice_state->nonce, 0U);
	BlockStore blocks(*fixture.database, false);
	const auto latest_height = blocks.getLatestHeight();
	ASSERT_TRUE(latest_height.has_value());
	EXPECT_EQ(*latest_height, 1U);
	fixture.node->stop();
	fixture.node.reset();
	fixture.createNode();
	ASSERT_TRUE(fixture.node->recover().ok());
	EXPECT_EQ(fixture.node->stats().last_committed_height.load(), 1U);
	ASSERT_TRUE(fixture.node->start().ok());

	const Batch replay = makeStoredBatch(
		batch_store,
		22,
		{makeTransaction(alice, bob, 100, 0)});
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(replay, 2, true)));
	ExecutionCompletionEvent replay_completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		replay_completion));
	EXPECT_EQ(replay_completion.block_height, 2U);
	EXPECT_EQ(replay_completion.status, ErrorCode::ok);
	StateStore recovered_state(*fixture.database, false);
	const auto recovered_alice = recovered_state.getAccount(alice);
	ASSERT_TRUE(recovered_alice.has_value());
	EXPECT_EQ(recovered_alice->balance, 400U);
	EXPECT_EQ(recovered_alice->nonce, 1U);
	fixture.node->stop();
}

TEST(ExecutionNode, RejectsOverflowInsufficientBalanceAndBadNonce)
{
	ExecutionFixture fixture;
	const PublicKey alice = makeAccountKey(0x51);
	const PublicKey bob = makeAccountKey(0x52);
	const PublicKey carol = makeAccountKey(0x53);
	const PublicKey dave = makeAccountKey(0x54);
	commitGenesis(
		*fixture.database,
		100,
		{AccountUpdate{alice, AccountState{10, 0}},
		 AccountUpdate{bob, AccountState{std::numeric_limits<std::uint64_t>::max() - 5, 0}}});
	ASSERT_TRUE(fixture.node->start().ok());

	BatchStore batch_store(*fixture.database, true);
	const Batch batch = makeStoredBatch(
		batch_store,
		30,
		{makeTransaction(alice, bob, 10, 0),
		 makeTransaction(alice, carol, 5, 0),
		 makeTransaction(alice, carol, 6, 1),
		 makeTransaction(alice, dave, 0, 1)});
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(batch, 2, true)));

	ExecutionCompletionEvent completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		completion));
	EXPECT_EQ(completion.status, ErrorCode::ok);
	EXPECT_EQ(fixture.node->stats().transactions_applied.load(), 2U);
	EXPECT_EQ(fixture.node->stats().transactions_rejected.load(), 2U);

	StateStore state(*fixture.database, false);
	const auto alice_state = state.getAccount(alice);
	ASSERT_TRUE(alice_state.has_value());
	EXPECT_EQ(alice_state->balance, 5U);
	EXPECT_EQ(alice_state->nonce, 2U);
	const auto carol_state = state.getAccount(carol);
	ASSERT_TRUE(carol_state.has_value());
	EXPECT_EQ(carol_state->balance, 5U);
	EXPECT_EQ(carol_state->nonce, 0U);
	const auto dave_state = state.getAccount(dave);
	ASSERT_TRUE(dave_state.has_value());
	EXPECT_EQ(dave_state->balance, 0U);
	EXPECT_EQ(dave_state->nonce, 0U);
	const auto bob_state = state.getAccount(bob);
	ASSERT_TRUE(bob_state.has_value());
	EXPECT_EQ(
		bob_state->balance,
		std::numeric_limits<std::uint64_t>::max() - 5);
	fixture.node->stop();
}

TEST(ExecutionNode, RecoveryVerifiesStateRootAndIgnoresCommittedDuplicates)
{
	ExecutionFixture fixture;
	const PublicKey alice = makeAccountKey(0x61);
	const PublicKey bob = makeAccountKey(0x62);
	commitGenesis(
		*fixture.database,
		100,
		{AccountUpdate{alice, AccountState{1000, 0}}});
	ASSERT_TRUE(fixture.node->start().ok());

	BatchStore batch_store(*fixture.database, true);
	const Batch first = makeStoredBatch(
		batch_store,
		40,
		{makeTransaction(alice, bob, 100, 0)});
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(first, 2, true)));
	ExecutionCompletionEvent completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		completion));
	ASSERT_EQ(completion.status, ErrorCode::ok);

	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(first, 2, true)));
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	ExecutionCompletionEvent duplicate{};
	EXPECT_FALSE(fixture.queues.execution_completion.pop(duplicate));
	fixture.node->stop();

	{
		auto created = ExecutionNode::create(
			makeExecutionConfig(),
			*fixture.database,
			fixture.queues.ordered_batch_output,
			fixture.queues.execution_completion);
		ASSERT_TRUE(created.has_value());
		auto recovered = std::move(*created);
		ASSERT_TRUE(recovered->recover().ok());
		EXPECT_EQ(recovered->stats().last_committed_height.load(), 2U);

		ASSERT_TRUE(recovered->start().ok());
		const Batch second = makeStoredBatch(
			batch_store,
			41,
			{makeTransaction(alice, bob, 200, 1)});
		ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
			makeOutput(second, 3, true)));
		ExecutionCompletionEvent next{};
		ASSERT_TRUE(waitForCompletion(
			fixture.queues.execution_completion,
			next));
		EXPECT_EQ(next.block_height, 3U);
		EXPECT_EQ(next.status, ErrorCode::ok);
		StateStore state(*fixture.database, false);
		const auto alice_state = state.getAccount(alice);
		ASSERT_TRUE(alice_state.has_value());
		EXPECT_EQ(alice_state->balance, 700U);
		EXPECT_EQ(alice_state->nonce, 2U);
		recovered->stop();
	}

	StateStore state(*fixture.database, false);
	ASSERT_TRUE(state.putAccount(alice, AccountState{1, 99}).ok());
	auto created = ExecutionNode::create(
		makeExecutionConfig(),
		*fixture.database,
		fixture.queues.ordered_batch_output,
		fixture.queues.execution_completion);
	ASSERT_TRUE(created.has_value());
	const Status corrupt = (*created)->recover();
	EXPECT_EQ(corrupt.code(), ErrorCode::corruption);
}

TEST(ExecutionNode, RejectsOutOfOrderBlockHeight)
{
	ExecutionFixture fixture;
	commitGenesis(*fixture.database, 100, {});
	ASSERT_TRUE(fixture.node->start().ok());

	BatchStore batch_store(*fixture.database, true);
	const Batch batch = makeStoredBatch(
		batch_store,
		50,
		{makeTransaction(makeAccountKey(0x71), makeAccountKey(0x72), 1, 0)});
	ASSERT_TRUE(fixture.queues.ordered_batch_output.push(
		makeOutput(batch, 3, true)));
	ExecutionCompletionEvent completion{};
	ASSERT_TRUE(waitForCompletion(
		fixture.queues.execution_completion,
		completion));
	EXPECT_EQ(completion.block_height, 3U);
	EXPECT_EQ(completion.status, ErrorCode::invalid_state);
	EXPECT_EQ(fixture.node->stats().blocks_executed.load(), 0U);
	BlockStore blocks(*fixture.database, false);
	const auto latest_height = blocks.getLatestHeight();
	ASSERT_TRUE(latest_height.has_value());
	EXPECT_EQ(*latest_height, 1U);
	fixture.node->stop();
}
