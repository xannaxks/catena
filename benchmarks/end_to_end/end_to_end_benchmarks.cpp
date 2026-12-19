#include "../common/bench_utils.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <thread>
#include <vector>

#include "validator/core/batch.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/primary/primary_node.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/validator_node.hpp"
#include "validator/worker/framing.hpp"

using namespace catena::validator;
using namespace catena::benchmarks;

namespace {

bool waitFor(const std::function<bool()>& predicate, int timeout_ms)
{
	const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
	while (Clock::now() < deadline)
	{
		if (predicate())
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::microseconds(100));
	}
	return predicate();
}

std::vector<std::byte> makeSelfTransferFrame(std::uint64_t nonce)
{
	const auto serialized = serializeTransaction(
		makeSelfTransfer(makeAccountKey(0x11), nonce));
	if (!serialized)
	{
		return {};
	}
	return encodeClientTransactionFrame(*serialized);
}

bool commitGenesis(Database& database)
{
	const PublicKey account = makeAccountKey(0x11);
	std::map<PublicKey, AccountState> state{{account, AccountState{0, 0}}};
	Block genesis{};
	genesis.height = 1;
	genesis.previous_hash = Hash{};
	genesis.timestamp = 100;
	genesis.state_root = computeStateRoot(state);
	genesis.hash = computeBlockHash(genesis);
	StateStore store(database, true);
	const std::array<AccountUpdate, 1> updates{
		AccountUpdate{account, AccountState{0, 0}}};
	return store.commitBlock(genesis, updates).ok();
}

} // namespace

static void BM_ExecutionBlockCommit(benchmark::State& state)
{
	TempDirectory dir;
	auto opened = Database::open(dir.string());
	if (!opened)
	{
		state.SkipWithError("failed to open database");
		return;
	}
	auto database = std::move(*opened);
	if (!commitGenesis(*database))
	{
		state.SkipWithError("failed to commit genesis");
		return;
	}
	ValidatorConfig config{};
	config.execution.busy_polling = false;
	PrimaryQueues queues(config.primary);
	auto created = ExecutionNode::create(
		config,
		*database,
		queues.ordered_batch_output,
		queues.execution_completion);
	if (!created)
	{
		state.SkipWithError("failed to create execution node");
		return;
	}
	auto node = std::move(*created);
	if (!node->recover().ok() || !node->start().ok())
	{
		node->stop();
		state.SkipWithError("failed to start execution node");
		return;
	}
	BatchStore batch_store(*database, true);
	const PublicKey account = makeAccountKey(0x11);
	std::uint64_t next_height = 2;
	std::uint64_t next_nonce = 0;
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	bool failed = false;
	for (auto _ : state)
	{
		(void)_;
		Batch batch{};
		batch.descriptor.id = next_height;
		batch.descriptor.author = 0;
		batch.descriptor.transaction_count = 16;
		batch.timestamp = 1000 + next_height;
		for (std::uint64_t i = 0; i < 16U; ++i)
		{
			const auto serialized = serializeTransaction(
				makeSelfTransfer(account, next_nonce + i));
			if (!serialized)
			{
				failed = true;
				break;
			}
			batch.serialized_transactions.insert(
				batch.serialized_transactions.end(),
				serialized->begin(),
				serialized->end());
		}
		if (failed)
		{
			break;
		}
		batch.descriptor.byte_size = batch.serialized_transactions.size();
		const auto hash = computeBatchHash(batch);
		if (!hash)
		{
			failed = true;
			break;
		}
		batch.descriptor.hash = *hash;
		if (!batch_store.put(batch))
		{
			failed = true;
			break;
		}
		OrderedBatchOutput output{};
		output.block_height = next_height;
		output.consensus_round = next_height * 2U;
		output.timestamp = 1000 + next_height;
		output.batch = batch.descriptor;
		output.flags = static_cast<std::uint8_t>(OrderedOutputFlags::last_in_block);
		const auto start = Clock::now();
		if (!queues.ordered_batch_output.push(output))
		{
			failed = true;
			break;
		}
		ExecutionCompletionEvent completion{};
		bool received = false;
		const auto deadline = start + std::chrono::milliseconds(2000);
		while (Clock::now() < deadline)
		{
			if (queues.execution_completion.pop(completion))
			{
				received = true;
				break;
			}
			std::this_thread::yield();
		}
		const auto end = Clock::now();
		if (!received || completion.status != ErrorCode::ok
			|| completion.block_height != next_height)
		{
			failed = true;
			break;
		}
		samples.push_back(elapsedNs(start, end));
		++next_height;
		next_nonce += 16U;
	}
	node->stop();
	if (failed)
	{
		state.SkipWithError("execution block commit failed");
		return;
	}
	reportLatency(state, std::move(samples));
}

static void BM_StateAccountLookup(benchmark::State& state)
{
	TempDirectory dir;
	auto opened = Database::open(dir.string());
	if (!opened)
	{
		state.SkipWithError("failed to open database");
		return;
	}
	auto database = std::move(*opened);
	StateStore store(*database, true);
	constexpr std::size_t kAccounts = 1024;
	std::vector<PublicKey> keys;
	keys.reserve(kAccounts);
	std::vector<AccountUpdate> updates;
	updates.reserve(kAccounts);
	for (std::size_t i = 0; i < kAccounts; ++i)
	{
		PublicKey key{};
		key.bytes.fill(0);
		for (std::size_t byte = 0; byte < 8U; ++byte)
		{
			key.bytes[byte] = static_cast<std::uint8_t>((i >> (8U * byte)) & 0xFFU);
		}
		keys.push_back(key);
		updates.push_back(AccountUpdate{
			key,
			AccountState{1000 + i, static_cast<std::uint64_t>(i)}});
	}
	if (!store.applyUpdates(updates).ok())
	{
		state.SkipWithError("failed to seed accounts");
		return;
	}
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	std::size_t index = 0;
	for (auto _ : state)
	{
		(void)_;
		const auto start = Clock::now();
		const auto account = store.getAccount(keys[index % kAccounts]);
		const auto end = Clock::now();
		++index;
		if (!account)
		{
			state.SkipWithError("account lookup failed");
			return;
		}
		samples.push_back(elapsedNs(start, end));
	}
	reportLatency(state, std::move(samples));
}

static void BM_ExecutionRecovery(benchmark::State& state)
{
	TempDirectory dir;
	auto opened = Database::open(dir.string());
	if (!opened)
	{
		state.SkipWithError("failed to open database");
		return;
	}
	auto database = std::move(*opened);
	StateStore store(*database, true);
	const PublicKey account = makeAccountKey(0x44);
	std::map<PublicKey, AccountState> state_accounts{
		{account, AccountState{0, 0}}};
	Block genesis{};
	genesis.height = 1;
	genesis.previous_hash = Hash{};
	genesis.timestamp = 100;
	genesis.state_root = computeStateRoot(state_accounts);
	genesis.hash = computeBlockHash(genesis);
	const std::array<AccountUpdate, 1> genesis_updates{
		AccountUpdate{account, AccountState{0, 0}}};
	if (!store.commitBlock(genesis, genesis_updates).ok())
	{
		state.SkipWithError("failed to commit genesis");
		return;
	}
	Hash previous = genesis.hash;
	constexpr std::uint64_t kBlocks = 32;
	for (std::uint64_t height = 2; height <= kBlocks + 1U; ++height)
	{
		const AccountState account_state{0, height - 1U};
		state_accounts[account] = account_state;
		Block block{};
		block.height = height;
		block.previous_hash = previous;
		block.timestamp = 100 + height;
		block.state_root = computeStateRoot(state_accounts);
		block.hash = computeBlockHash(block);
		const std::array<AccountUpdate, 1> updates{
			AccountUpdate{account, account_state}};
		if (!store.commitBlock(block, updates).ok())
		{
			state.SkipWithError("failed to commit recovery block");
			return;
		}
		previous = block.hash;
	}
	ValidatorConfig config{};
	config.execution.busy_polling = false;
	PrimaryQueues queues(config.primary);
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	for (auto _ : state)
	{
		(void)_;
		auto created = ExecutionNode::create(
			config,
			*database,
			queues.ordered_batch_output,
			queues.execution_completion);
		if (!created)
		{
			state.SkipWithError("failed to create execution node");
			return;
		}
		auto node = std::move(*created);
		const auto start = Clock::now();
		const auto recovered = node->recover();
		const auto end = Clock::now();
		if (!recovered.ok())
		{
			state.SkipWithError("recovery failed");
			return;
		}
		samples.push_back(elapsedNs(start, end));
	}
	reportLatency(state, std::move(samples));
}

static void BM_EndToEndTransactionConfirmation(benchmark::State& state)
{
	const auto ports = allocateDistinctFreePorts(3);
	if (ports.size() != 3U)
	{
		state.SkipWithError("failed to allocate ports");
		return;
	}
	const ValidatorConfig config =
		makeSingleValidatorConfig(ports, 1, 1, false);
	auto signing_key = SigningKey::generate();
	if (!signing_key)
	{
		state.SkipWithError("failed to generate signing key");
		return;
	}
	const std::map<ValidatorId, PublicKey> committee{
		{0, signing_key->publicKey()}};
	TempDirectory dir;
	auto created = ValidatorNode::create(
		config,
		*signing_key,
		committee,
		dir.string());
	if (!created)
	{
		state.SkipWithError("failed to create validator node");
		return;
	}
	auto node = std::move(*created);
	if (!node->start().ok())
	{
		node->stop();
		state.SkipWithError("failed to start validator node");
		return;
	}
	const int client = connectToPort(config.network.client_port);
	if (client < 0)
	{
		node->stop();
		state.SkipWithError("failed to connect client");
		return;
	}
	std::array<std::byte, kClientAckFrameSize> ack{};
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	std::uint64_t expected_blocks = 1;
	bool failed = false;
	for (auto _ : state)
	{
		(void)_;
		const auto frame = makeSelfTransferFrame(expected_blocks - 1U);
		if (frame.empty())
		{
			failed = true;
			break;
		}
		const auto start = Clock::now();
		const bool sent = sendAll(client, frame);
		const bool read = sent && readExactWithTimeout(client, ack, 2000);
		const auto ack_status = read ? decodeClientAckFrame(ack)
									 : Result<ClientAckStatus>(std::unexpected(
										   Status::error(
											   ErrorCode::protocol_error,
											   "ack read failed")));
		if (!read || !ack_status
			|| *ack_status != ClientAckStatus::accepted)
		{
			failed = true;
			break;
		}
		const auto deadline = start + std::chrono::milliseconds(3000);
		while (node->execution().stats().blocks_executed.load() < expected_blocks
			&& Clock::now() < deadline)
		{
			std::this_thread::yield();
		}
		const auto end = Clock::now();
		if (node->execution().stats().blocks_executed.load() < expected_blocks)
		{
			failed = true;
			break;
		}
		samples.push_back(elapsedNs(start, end));
		++expected_blocks;
	}
	::close(client);
	node->stop();
	if (failed)
	{
		state.SkipWithError("end-to-end confirmation failed");
		return;
	}
	reportLatency(state, std::move(samples));
}

static void BM_EndToEndTransactionThroughput(benchmark::State& state)
{
	const auto ports = allocateDistinctFreePorts(3);
	if (ports.size() != 3U)
	{
		state.SkipWithError("failed to allocate ports");
		return;
	}
	constexpr std::size_t kTransactions = 512;
	const ValidatorConfig config =
		makeSingleValidatorConfig(ports, 256, 5, false);
	auto signing_key = SigningKey::generate();
	if (!signing_key)
	{
		state.SkipWithError("failed to generate signing key");
		return;
	}
	const std::map<ValidatorId, PublicKey> committee{
		{0, signing_key->publicKey()}};
	TempDirectory dir;
	auto created = ValidatorNode::create(
		config,
		*signing_key,
		committee,
		dir.string());
	if (!created)
	{
		state.SkipWithError("failed to create validator node");
		return;
	}
	auto node = std::move(*created);
	if (!node->start().ok())
	{
		node->stop();
		state.SkipWithError("failed to start validator node");
		return;
	}
	const int client = connectToPort(config.network.client_port);
	if (client < 0)
	{
		node->stop();
		state.SkipWithError("failed to connect client");
		return;
	}
	std::vector<std::vector<std::byte>> frames;
	frames.reserve(kTransactions);
	for (std::size_t i = 0; i < kTransactions; ++i)
	{
		frames.push_back(makeSelfTransferFrame(i));
		if (frames.back().empty())
		{
			::close(client);
			node->stop();
			state.SkipWithError("failed to build transaction frame");
			return;
		}
	}
	std::array<std::byte, kClientAckFrameSize> ack{};
	const char* failure = nullptr;
	const auto start = Clock::now();
	for (const auto& frame : frames)
	{
		if (!sendAll(client, frame))
		{
			failure = "send failed";
			break;
		}
	}
	for (std::size_t i = 0; i < kTransactions && failure == nullptr; ++i)
	{
		if (!readExactWithTimeout(client, ack, 5000))
		{
			failure = "ack read failed";
			break;
		}
		const auto status = decodeClientAckFrame(ack);
		if (!status || *status != ClientAckStatus::accepted)
		{
			failure = "ack rejected";
			break;
		}
	}
	if (failure == nullptr)
	{
		const bool completed = waitFor(
			[&]() {
				return node->execution().stats().transactions_applied.load()
					>= kTransactions;
			},
			10000);
		if (!completed)
		{
			failure = "execution timeout";
		}
	}
	const auto end = Clock::now();
	::close(client);
	if (failure != nullptr)
	{
		std::cerr << "throughput failure: " << failure
				  << " accepted=" << node->worker().stats().accepted_transactions.load()
				  << " local_batches=" << node->worker().stats().local_batches_persisted.load()
				  << " dissemination=" << node->worker().stats().dissemination_completions.load()
				  << " headers=" << node->primary().stats().headers_created.load()
				  << " certs=" << node->primary().stats().certificates_formed.load()
				  << " ordered=" << node->primary().stats().batches_ordered.load()
				  << " blocks=" << node->execution().stats().blocks_executed.load()
				  << " applied=" << node->execution().stats().transactions_applied.load()
				  << " rejected=" << node->execution().stats().transactions_rejected.load()
				  << " failures=" << node->execution().stats().execution_failures.load()
				  << '\n';
	}
	node->stop();
	if (failure != nullptr)
	{
		state.SkipWithError("end-to-end throughput run failed");
		return;
	}
	const auto elapsed = elapsedNs(start, end);
	const double seconds = static_cast<double>(elapsed) / 1'000'000'000.0;
	state.counters["transactions"] = benchmark::Counter(
		static_cast<double>(kTransactions));
	state.counters["elapsed_ms"] = benchmark::Counter(
		static_cast<double>(elapsed) / 1'000'000.0);
	state.counters["tx_per_sec"] = benchmark::Counter(
		static_cast<double>(kTransactions) / seconds);
	state.SetIterationTime(seconds);
	state.SetItemsProcessed(static_cast<std::int64_t>(kTransactions));
}

BENCHMARK(BM_ExecutionBlockCommit)->Iterations(50)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_StateAccountLookup)->Iterations(5000)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_ExecutionRecovery)->Iterations(50)->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_EndToEndTransactionConfirmation)
	->Iterations(20)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_EndToEndTransactionThroughput)
	->Iterations(1)
	->UseManualTime()
	->Unit(benchmark::kMillisecond);

BENCHMARK_MAIN();
