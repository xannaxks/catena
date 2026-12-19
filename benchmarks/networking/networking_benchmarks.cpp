#include "../common/bench_utils.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/batch.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/worker/batch_builder.hpp"
#include "validator/worker/dissemination_tracker.hpp"
#include "validator/worker/framing.hpp"
#include "validator/worker/worker_node.hpp"

using namespace catena::validator;
using namespace catena::benchmarks;

namespace {

ValidatorConfig makeTwoNodeConfig(
	ValidatorId id,
	const std::vector<std::uint16_t>& ports,
	ValidatorId peer_id)
{
	const std::size_t base = static_cast<std::size_t>(id) * 3U;
	const std::size_t peer_base = static_cast<std::size_t>(peer_id) * 3U;
	ValidatorConfig config{};
	config.primary.committee_size = 2;
	config.primary.max_faults = 0;
	config.primary.busy_polling = false;
	config.execution.busy_polling = false;
	config.worker.busy_polling = false;
	config.worker.max_connections = 16;
	config.worker.max_peer_connections = 8;
	config.worker.max_batch_transactions = 1;
	config.worker.max_batch_delay_ms = 1;
	config.worker.transaction_buffer_pool_capacity = 64;
	config.worker.batch_buffer_pool_capacity = 16;
	config.worker.io_uring_entries = 32;
	config.worker.dissemination_ack_threshold = 1;
	config.worker.propagation_retry_interval_ms = 25;
	config.network.validator_id = id;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[base];
	config.network.worker_peer_port = ports[base + 1];
	config.network.primary_port = ports[base + 2];
	config.network.peers.push_back(PeerEndpoint{
		peer_id,
		"127.0.0.1",
		ports[peer_base + 1],
		ports[peer_base + 2],
	});
	return config;
}

bool waitFor(const std::function<bool()>& predicate, int timeout_ms)
{
	const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
	while (Clock::now() < deadline)
	{
		if (predicate())
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return predicate();
}

} // namespace

static void BM_ClientTransactionAdmission(benchmark::State& state)
{
	const auto ports = allocateDistinctFreePorts(3);
	if (ports.size() != 3U)
	{
		state.SkipWithError("failed to allocate ports");
		return;
	}
	const ValidatorConfig config =
		makeSingleValidatorConfig(ports, 1024, 5, false);
	TempDirectory dir;
	auto created = WorkerNode::create(config, dir.string());
	if (!created)
	{
		state.SkipWithError("failed to create worker node");
		return;
	}
	auto node = std::move(*created);
	if (!node->start().ok())
	{
		state.SkipWithError("failed to start worker node");
		return;
	}
	const int client = connectToPort(node->clientPort());
	if (client < 0)
	{
		node->stop();
		state.SkipWithError("failed to connect client");
		return;
	}

	const auto serialized = makeSerializedTransaction(1);
	const auto frame = encodeClientTransactionFrame(serialized);
	std::array<std::byte, kClientAckFrameSize> ack{};
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	bool failed = false;
	for (auto _ : state)
	{
		(void)_;
		const auto start = Clock::now();
		const bool sent = sendAll(client, frame);
		const bool read = sent && readExactWithTimeout(client, ack, 2000);
		const auto end = Clock::now();
		if (!read)
		{
			failed = true;
			break;
		}
		samples.push_back(elapsedNs(start, end));
	}
	::close(client);
	node->stop();
	if (failed)
	{
		state.SkipWithError("client admission failed");
		return;
	}
	reportLatency(state, std::move(samples));
}

static void BM_FrameEncodeAndDecode(benchmark::State& state)
{
	const auto serialized = makeSerializedTransaction(1);
	const auto frame = encodeClientTransactionFrame(serialized);
	FrameDecoder decoder(4096, 16384);
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	for (auto _ : state)
	{
		(void)_;
		const auto start = Clock::now();
		const auto encoded = encodeClientTransactionFrame(serialized);
		const auto appended = decoder.append(encoded);
		const auto peeked = decoder.peek();
		if (appended.ok() && peeked.has_value() && peeked->has_value())
		{
			decoder.consume();
		}
		const auto end = Clock::now();
		samples.push_back(elapsedNs(start, end));
	}
	reportLatency(state, std::move(samples));
}

static void BM_SpscHandoffLatency(benchmark::State& state)
{
	BoundedSPSCRing<AvailableBatch> queue(1024);
	BoundedSPSCRing<std::uint64_t> ack(1024);
	std::atomic<bool> stop{false};
	std::vector<std::uint64_t> samples;
	std::thread consumer([&]() {
		while (!stop.load(std::memory_order_acquire))
		{
			AvailableBatch batch{};
			if (queue.pop(batch))
			{
				const auto now = static_cast<std::uint64_t>(
					std::chrono::duration_cast<std::chrono::nanoseconds>(
						Clock::now().time_since_epoch())
						.count());
				samples.push_back(now >= batch.timestamp ? now - batch.timestamp : 0U);
				std::uint64_t token = 1;
				while (!ack.push(token))
				{
					std::this_thread::yield();
				}
			}
			else
			{
				std::this_thread::yield();
			}
		}
	});

	for (auto _ : state)
	{
		(void)_;
		AvailableBatch batch{};
		batch.batch.id = 1;
		batch.batch.hash.bytes.fill(0x42);
		batch.timestamp = static_cast<std::uint64_t>(
			std::chrono::duration_cast<std::chrono::nanoseconds>(
				Clock::now().time_since_epoch())
				.count());
		while (!queue.push(batch))
		{
			std::this_thread::yield();
		}
		std::uint64_t token = 0;
		while (!ack.pop(token))
		{
			std::this_thread::yield();
		}
	}
	stop.store(true, std::memory_order_release);
	consumer.join();
	reportLatency(state, std::move(samples));
}

static void BM_BatchFormation(benchmark::State& state)
{
	constexpr std::size_t kTransactionsPerBatch = 128;
	std::vector<std::vector<std::byte>> transactions;
	transactions.reserve(kTransactionsPerBatch);
	for (std::size_t i = 0; i < kTransactionsPerBatch; ++i)
	{
		transactions.push_back(makeSerializedTransaction(i + 1U));
	}
	BatchBuilder builder(kTransactionsPerBatch, 1U << 20U, 5);
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	std::uint64_t batch_id = 1;
	for (auto _ : state)
	{
		(void)_;
		builder.reset();
		const auto start = Clock::now();
		bool ok = true;
		for (const auto& serialized : transactions)
		{
			if (!builder.addTransaction(serialized, 1000).ok())
			{
				ok = false;
				break;
			}
		}
		if (ok)
		{
			const auto finalized = builder.finalize(0, batch_id, 1000);
			ok = finalized.has_value();
		}
		const auto end = Clock::now();
		if (!ok)
		{
			state.SkipWithError("batch formation failed");
			return;
		}
		++batch_id;
		samples.push_back(elapsedNs(start, end));
	}
	reportLatency(state, std::move(samples));
}

static void BM_LocalBatchPersistence(benchmark::State& state)
{
	TempDirectory dir;
	auto opened = Database::open(dir.string());
	if (!opened)
	{
		state.SkipWithError("failed to open database");
		return;
	}
	auto database = std::move(*opened);
	BatchStore store(*database, true);
	Batch batch{};
	batch.descriptor.author = 0;
	batch.descriptor.transaction_count = 1;
	batch.timestamp = 1000;
	batch.serialized_transactions = makeSerializedTransaction(1);
	batch.descriptor.byte_size = batch.serialized_transactions.size();
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	std::uint64_t next_id = 1;
	bool failed = false;
	for (auto _ : state)
	{
		(void)_;
		batch.descriptor.id = next_id++;
		const auto hash = computeBatchHash(batch);
		if (!hash)
		{
			failed = true;
			break;
		}
		batch.descriptor.hash = *hash;
		const auto start = Clock::now();
		const auto stored = store.put(batch);
		const auto end = Clock::now();
		if (!stored)
		{
			failed = true;
			break;
		}
		samples.push_back(elapsedNs(start, end));
	}
	if (failed)
	{
		state.SkipWithError("batch persistence failed");
		return;
	}
	reportLatency(state, std::move(samples));
}

static void BM_DisseminationThresholdCompletion(benchmark::State& state)
{
	DisseminationTracker tracker(3);
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	std::uint64_t sequence = 1;
	for (auto _ : state)
	{
		(void)_;
		OutboundBatch outbound{};
		outbound.batch.id = sequence;
		outbound.batch.hash.bytes.fill(0);
		outbound.batch.hash.bytes[0] = static_cast<std::uint8_t>(sequence & 0xFFU);
		outbound.batch.hash.bytes[1] = static_cast<std::uint8_t>((sequence >> 8U) & 0xFFU);
		++sequence;
		bool completion_due = false;
		const auto start = Clock::now();
		tracker.add(outbound, 0, completion_due);
		std::uint32_t acknowledged = 0;
		if (tracker.recordAck(outbound.batch.hash, 0, true, acknowledged)
			!= AckOutcome::counted)
		{
			state.SkipWithError("first ack was not counted");
			return;
		}
		if (tracker.recordAck(outbound.batch.hash, 1, true, acknowledged)
			!= AckOutcome::counted)
		{
			state.SkipWithError("second ack was not counted");
			return;
		}
		const auto outcome = tracker.recordAck(
			outbound.batch.hash,
			2,
			true,
			acknowledged);
		tracker.remove(outbound.batch.hash);
		const auto end = Clock::now();
		if (outcome != AckOutcome::threshold_reached)
		{
			state.SkipWithError("threshold completion failed");
			return;
		}
		samples.push_back(elapsedNs(start, end));
	}
	reportLatency(state, std::move(samples));
}

static void BM_PeerBatchPersistenceAckRoundTrip(benchmark::State& state)
{
	const auto ports = allocateDistinctFreePorts(6);
	if (ports.size() != 6U)
	{
		state.SkipWithError("failed to allocate ports");
		return;
	}
	const ValidatorConfig config0 = makeTwoNodeConfig(0, ports, 1);
	const ValidatorConfig config1 = makeTwoNodeConfig(1, ports, 0);
	if (!config0.isValid() || !config1.isValid())
	{
		state.SkipWithError("invalid two-node config");
		return;
	}
	TempDirectory dir0;
	TempDirectory dir1;
	auto created1 = WorkerNode::create(config1, dir1.string());
	auto created0 = WorkerNode::create(config0, dir0.string());
	if (!created1 || !created0)
	{
		state.SkipWithError("failed to create worker nodes");
		return;
	}
	auto node1 = std::move(*created1);
	auto node0 = std::move(*created0);
	if (!node1->start().ok() || !node0->start().ok())
	{
		node0->stop();
		node1->stop();
		state.SkipWithError("failed to start worker nodes");
		return;
	}
	if (!waitFor(
			[&]() {
				return node0->stats().connected_peers.load() == 1U
					&& node1->stats().connected_peers.load() == 1U;
			},
			3000))
	{
		node0->stop();
		node1->stop();
		state.SkipWithError("peers failed to connect");
		return;
	}
	const int client = connectToPort(node0->clientPort());
	if (client < 0)
	{
		node0->stop();
		node1->stop();
		state.SkipWithError("failed to connect client");
		return;
	}

	std::array<std::byte, kClientAckFrameSize> ack{};
	std::vector<std::uint64_t> samples;
	samples.reserve(static_cast<std::size_t>(state.max_iterations));
	std::uint64_t expected_completions = 1;
	bool failed = false;
	for (auto _ : state)
	{
		(void)_;
		const auto serialized = makeSerializedTransaction(expected_completions);
		const auto frame = encodeClientTransactionFrame(serialized);
		if (!sendAll(client, frame) || !readExactWithTimeout(client, ack, 2000))
		{
			failed = true;
			break;
		}
		const auto start = Clock::now();
		const auto deadline = start + std::chrono::milliseconds(2000);
		while (node0->stats().dissemination_completions.load() < expected_completions
			&& Clock::now() < deadline)
		{
			std::this_thread::yield();
		}
		const auto end = Clock::now();
		if (node0->stats().dissemination_completions.load() < expected_completions)
		{
			failed = true;
			break;
		}
		++expected_completions;
		samples.push_back(elapsedNs(start, end));
	}
	::close(client);
	node0->stop();
	node1->stop();
	if (failed)
	{
		state.SkipWithError("peer persistence ACK round trip failed");
		return;
	}
	reportLatency(state, std::move(samples));
}

BENCHMARK(BM_ClientTransactionAdmission)
	->Iterations(500)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_FrameEncodeAndDecode)
	->Iterations(2000)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_SpscHandoffLatency)
	->Iterations(2000)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_BatchFormation)
	->Iterations(200)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_LocalBatchPersistence)
	->Iterations(50)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_DisseminationThresholdCompletion)
	->Iterations(5000)
	->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_PeerBatchPersistenceAckRoundTrip)
	->Iterations(30)
	->Unit(benchmark::kMicrosecond);

BENCHMARK_MAIN();
