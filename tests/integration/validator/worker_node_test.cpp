#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "validator/core/batch.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
#include "validator/storage/database.hpp"
#include "validator/storage/serialization/codec.hpp"
#include "validator/worker/buffer_pool.hpp"
#include "validator/worker/framing.hpp"
#include "validator/worker/propagate_thread.hpp"
#include "validator/worker/queues.hpp"
#include "validator/worker/worker_node.hpp"
#include "validator/worker/worker_stats.hpp"

using namespace catena::validator;

namespace {

std::vector<std::uint16_t> allocateDistinctFreePorts(std::size_t count)
{
	std::vector<int> sockets;
	sockets.reserve(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
		EXPECT_GE(fd, 0);
		if (fd < 0)
		{
			continue;
		}
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = 0;
		EXPECT_EQ(
			::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)),
			0);
		sockets.push_back(fd);
	}
	std::vector<std::uint16_t> ports;
	ports.reserve(sockets.size());
	for (const int fd : sockets)
	{
		sockaddr_in address{};
		socklen_t length = sizeof(address);
		EXPECT_EQ(
			::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length),
			0);
		ports.push_back(ntohs(address.sin_port));
	}
	for (const int fd : sockets)
	{
		::close(fd);
	}
	return ports;
}

std::vector<std::byte> makeSerializedTransaction(std::uint64_t nonce)
{
	Transaction tx{};
	tx.sender.bytes.fill(0x11);
	tx.recipient.bytes.fill(0x22);
	tx.amount = 500 + nonce;
	tx.nonce = nonce;
	auto serialized = serializeTransaction(tx);
	EXPECT_TRUE(serialized.has_value());
	return std::move(*serialized);
}

int connectToPort(std::uint16_t port)
{
	const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
	{
		return -1;
	}
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(port);
	if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		::close(fd);
		return -1;
	}
	return fd;
}

bool sendAll(int fd, std::span<const std::byte> bytes)
{
	std::size_t offset = 0;
	while (offset < bytes.size())
	{
		const ssize_t sent = ::send(
			fd,
			bytes.data() + offset,
			bytes.size() - offset,
			MSG_NOSIGNAL);
		if (sent > 0)
		{
			offset += static_cast<std::size_t>(sent);
			continue;
		}
		if (sent < 0 && errno == EINTR)
		{
			continue;
		}
		return false;
	}
	return true;
}

bool readExactWithTimeout(
	int fd,
	std::span<std::byte> destination,
	int timeout_ms)
{
	std::size_t offset = 0;
	const auto deadline = std::chrono::steady_clock::now()
		+ std::chrono::milliseconds(timeout_ms);
	while (offset < destination.size())
	{
		const auto now = std::chrono::steady_clock::now();
		if (now >= deadline)
		{
			return false;
		}
		const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
			deadline - now)
								   .count();
		pollfd entry{};
		entry.fd = fd;
		entry.events = POLLIN;
		const int ready = ::poll(&entry, 1, static_cast<int>(remaining));
		if (ready < 0 && errno == EINTR)
		{
			continue;
		}
		if (ready <= 0)
		{
			return false;
		}
		const ssize_t received = ::recv(
			fd,
			destination.data() + offset,
			destination.size() - offset,
			0);
		if (received > 0)
		{
			offset += static_cast<std::size_t>(received);
			continue;
		}
		if (received < 0 && errno == EINTR)
		{
			continue;
		}
		return false;
	}
	return true;
}

bool readFrameWithTimeout(
	int fd,
	std::vector<std::byte>& payload,
	int timeout_ms)
{
	std::array<std::byte, 4> header{};
	if (!readExactWithTimeout(fd, header, timeout_ms))
	{
		return false;
	}
	const auto length = (static_cast<std::uint32_t>(header[0]) << 24U)
		| (static_cast<std::uint32_t>(header[1]) << 16U)
		| (static_cast<std::uint32_t>(header[2]) << 8U)
		| static_cast<std::uint32_t>(header[3]);
	if (length > 2U * 1024U * 1024U)
	{
		return false;
	}
	payload.resize(length);
	return readExactWithTimeout(fd, payload, timeout_ms);
}

bool waitFor(const std::function<bool()>& predicate, int timeout_ms)
{
	const auto deadline = std::chrono::steady_clock::now()
		+ std::chrono::milliseconds(timeout_ms);
	while (std::chrono::steady_clock::now() < deadline)
	{
		if (predicate())
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return predicate();
}

class TempDirectory {
public:
	TempDirectory()
	{
		const auto base = std::filesystem::temp_directory_path();
		path_ = base
			/ ("catena_worker_test_" + std::to_string(::getpid()) + "_"
			   + std::to_string(counter_++));
		std::error_code error;
		std::filesystem::remove_all(path_, error);
		std::filesystem::create_directories(path_, error);
	}

	~TempDirectory()
	{
		std::error_code error;
		std::filesystem::remove_all(path_, error);
	}

	[[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
	static inline std::uint64_t counter_{0};
	std::filesystem::path path_;
};

Batch makeTestBatch(BatchId id, ValidatorId author, std::uint64_t nonce)
{
	Batch batch{};
	batch.descriptor.id = id;
	batch.descriptor.author = author;
	batch.serialized_transactions = makeSerializedTransaction(nonce);
	batch.descriptor.transaction_count = 1;
	batch.descriptor.byte_size = batch.serialized_transactions.size();
	batch.timestamp = 123456 + id;
	auto hash = computeBatchHash(batch);
	EXPECT_TRUE(hash.has_value());
	batch.descriptor.hash = *hash;
	return batch;
}

ValidatorConfig makeTwoNodeConfig(
	ValidatorId id,
	const std::vector<std::uint16_t>& ports,
	ValidatorId peer_id,
	std::uint16_t peer_worker_port,
	std::uint16_t peer_primary_port)
{
	const std::size_t base = static_cast<std::size_t>(id) * 3U;
	ValidatorConfig config{};
	config.primary.committee_size = 2;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_batch_delay_ms = 5;
	config.worker.max_batch_transactions = 2;
	config.worker.max_connections = 16;
	config.worker.max_peer_connections = 8;
	config.worker.transaction_buffer_pool_capacity = 64;
	config.worker.batch_buffer_pool_capacity = 16;
	config.worker.io_uring_entries = 64;
	config.worker.dissemination_ack_threshold = 1;
	config.worker.propagation_retry_interval_ms = 250;
	config.network.validator_id = id;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[base];
	config.network.worker_peer_port = ports[base + 1];
	config.network.primary_port = ports[base + 2];
	config.network.peers.push_back(PeerEndpoint{
		peer_id,
		"127.0.0.1",
		peer_worker_port,
		peer_primary_port,
	});
	return config;
}

} // namespace

TEST(WorkerNode, IngestsPersistsDisseminatesAndAcknowledgesAcrossTwoNodes)
{
	const auto ports = allocateDistinctFreePorts(6);
	ASSERT_EQ(ports.size(), 6U);
	for (const auto port : ports)
	{
		ASSERT_NE(port, 0U);
	}

	// Node 1 has the higher validator id, so node 0 initiates the peer connection.
	const auto config1 = makeTwoNodeConfig(
		1,
		ports,
		0,
		ports[1],
		ports[2]);
	const auto config0 = makeTwoNodeConfig(
		0,
		ports,
		1,
		ports[4],
		ports[5]);
	ASSERT_TRUE(config0.isValid());
	ASSERT_TRUE(config1.isValid());

	TempDirectory dir0;
	TempDirectory dir1;
	auto node1 = WorkerNode::create(config1, dir1.path().string());
	ASSERT_TRUE(node1.has_value());
	auto node0 = WorkerNode::create(config0, dir0.path().string());
	ASSERT_TRUE(node0.has_value());

	ASSERT_TRUE((*node1)->start().ok());
	ASSERT_TRUE((*node0)->start().ok());

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node0)->stats().connected_peers.load() == 1U
				&& (*node1)->stats().connected_peers.load() == 1U;
		},
		3000));

	const int client = connectToPort((*node0)->clientPort());
	ASSERT_GE(client, 0);

	const auto transaction = makeSerializedTransaction(1);
	const auto frame = encodeClientTransactionFrame(transaction);
	ASSERT_TRUE(sendAll(client, frame));

	std::array<std::byte, kClientAckFrameSize> ack{};
	ASSERT_TRUE(readExactWithTimeout(client, ack, 2000));
	const auto ack_status = decodeClientAckFrame(ack);
	ASSERT_TRUE(ack_status.has_value());
	EXPECT_EQ(*ack_status, ClientAckStatus::accepted);
	::close(client);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node0)->stats().local_batches_persisted.load() >= 1U;
		},
		3000));
	EXPECT_EQ((*node0)->stats().accepted_transactions.load(), 1U);

	AvailableBatch available{};
	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node0)->queues().available_batch_ingress.pop(available);
		},
		3000));
	EXPECT_EQ(available.batch.author, 0U);
	EXPECT_EQ(available.batch.id, 1U);
	EXPECT_EQ(available.batch.transaction_count, 1U);
	EXPECT_EQ(available.batch.byte_size, kTransactionSerializedSize);
	EXPECT_GT(available.timestamp, 0U);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node1)->stats().incoming_batches_persisted.load() >= 1U;
		},
		3000));

	auto stored = (*node1)->batchStore().get(available.batch.hash);
	ASSERT_TRUE(stored.has_value());
	EXPECT_EQ(stored->descriptor.hash, available.batch.hash);
	EXPECT_EQ(stored->descriptor.id, available.batch.id);
	EXPECT_EQ(stored->descriptor.author, available.batch.author);
	EXPECT_EQ(stored->serialized_transactions.size(), kTransactionSerializedSize);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node0)->stats().dissemination_completions.load() >= 1U;
		},
		3000));
	EXPECT_GE((*node0)->stats().peer_batches_sent.load(), 1U);
	EXPECT_GE((*node1)->stats().peer_batches_received.load(), 1U);
	EXPECT_EQ((*node1)->stats().incoming_batches_persisted.load(), 1U);
	EXPECT_LE((*node1)->stats().incoming_batches_duplicate.load(), 1U);

	// Exactly one availability notification is produced for the batch.
	AvailableBatch extra{};
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_FALSE((*node0)->queues().available_batch_ingress.pop(extra));

	(*node0)->stop();
	(*node1)->stop();
	EXPECT_FALSE((*node0)->running());
	EXPECT_FALSE((*node1)->running());
}

TEST(WorkerNode, DoesNotForwardBatchBeforeDisseminationThreshold)
{
	const auto ports = allocateDistinctFreePorts(4);
	ASSERT_EQ(ports.size(), 4U);

	ValidatorConfig config{};
	config.primary.committee_size = 2;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_batch_delay_ms = 5;
	config.worker.max_batch_transactions = 2;
	config.worker.transaction_buffer_pool_capacity = 32;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.worker.dissemination_ack_threshold = 1;
	config.worker.propagation_retry_interval_ms = 25;
	config.worker.propagation_retry_limit = 2;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	config.network.peers.push_back(PeerEndpoint{1, "127.0.0.1", ports[3], ports[3]});
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto node = WorkerNode::create(config, dir.path().string());
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*node)->start().ok());

	const int client = connectToPort((*node)->clientPort());
	ASSERT_GE(client, 0);
	const auto serialized = makeSerializedTransaction(9);
	const auto frame = encodeClientTransactionFrame(serialized);
	ASSERT_TRUE(sendAll(client, frame));
	std::array<std::byte, kClientAckFrameSize> ack{};
	ASSERT_TRUE(readExactWithTimeout(client, ack, 2000));
	::close(client);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().local_batches_persisted.load() == 1U;
		},
		3000));

	// The peer is unreachable, so the dissemination threshold is never met.
	AvailableBatch available{};
	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().retries_exhausted.load() >= 1U;
		},
		3000));
	EXPECT_FALSE((*node)->queues().available_batch_ingress.pop(available));
	EXPECT_EQ((*node)->stats().dissemination_completions.load(), 0U);

	(*node)->stop();
}

TEST(WorkerNode, MalformedClientFrameIsRejectedWithoutIngestion)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.transaction_buffer_pool_capacity = 32;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto node = WorkerNode::create(config, dir.path().string());
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*node)->start().ok());

	const int client = connectToPort((*node)->clientPort());
	ASSERT_GE(client, 0);

	// Length prefix says 10 bytes, which is not a valid 80-byte transaction frame.
	std::array<std::byte, 14> malformed{};
	malformed[3] = std::byte{10};
	ASSERT_TRUE(sendAll(client, malformed));

	std::array<std::byte, kClientAckFrameSize> ack{};
	EXPECT_FALSE(readExactWithTimeout(client, ack, 500));
	::close(client);

	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ((*node)->stats().accepted_transactions.load(), 0U);
	EXPECT_EQ((*node)->stats().local_batches_persisted.load(), 0U);

	(*node)->stop();
}

TEST(PropagateThread, SendsAckOnlyAfterPersistenceCompletion)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	WorkerConfig worker{};
	worker.busy_polling = false;
	worker.max_connections = 8;
	worker.max_peer_connections = 8;
	worker.transaction_buffer_pool_capacity = 32;
	worker.batch_buffer_pool_capacity = 8;
	worker.io_uring_entries = 32;
	worker.dissemination_ack_threshold = 1;
	worker.propagation_retry_interval_ms = 20;
	ASSERT_TRUE(worker.isValid());

	NetworkConfig network{};
	network.validator_id = 1;
	network.listen_host = "127.0.0.1";
	network.client_port = ports[0];
	network.worker_peer_port = ports[1];
	network.primary_port = ports[2];
	network.peers.push_back(PeerEndpoint{0, "127.0.0.1", 6553, 6554});

	PrimaryConfig primary{};
	primary.committee_size = 2;
	primary.max_faults = 0;

	WorkerQueues queues(worker, primary);
	BufferPool batch_pool(worker.batch_buffer_size, worker.batch_buffer_pool_capacity);
	WorkerStats stats;
	PropagateThread propagate(worker, network, queues, batch_pool, stats);
	ASSERT_TRUE(propagate.start().ok());

	const int peer = connectToPort(propagate.boundPort());
	ASSERT_GE(peer, 0);

	std::vector<std::byte> frame_payload;
	ASSERT_TRUE(readFrameWithTimeout(peer, frame_payload, 2000));
	auto server_hello = decodePeerHello(frame_payload);
	ASSERT_TRUE(server_hello.has_value());
	EXPECT_EQ(server_hello->validator_id, 1U);

	const auto client_hello = encodePeerHelloFrame(0);
	ASSERT_TRUE(sendAll(peer, client_hello));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 1U; }, 2000));

	const auto first = makeTestBatch(1, 0, 1);
	const auto first_encoded = encodeBatch(first);
	ASSERT_TRUE(first_encoded.has_value());
	const auto first_frame = encodePeerBatchFrame(*first_encoded);
	ASSERT_TRUE(sendAll(peer, first_frame));

	IncomingBatch incoming{};
	ASSERT_TRUE(waitFor(
		[&]() { return queues.batch_inbound.pop(incoming); },
		2000));
	EXPECT_EQ(incoming.batch.hash, first.descriptor.hash);
	EXPECT_EQ(incoming.batch.id, 1U);
	EXPECT_EQ(incoming.payload_length, first_encoded->size());

	// No ACK may be sent before persistence completion.
	std::vector<std::byte> unexpected_ack;
	EXPECT_FALSE(readFrameWithTimeout(peer, unexpected_ack, 100));

	PersistenceCompletionEvent completion{};
	completion.batch = first.descriptor;
	completion.outcome = PersistenceOutcome::persisted;
	ASSERT_TRUE(queues.persistence_completion.push(completion));

	ASSERT_TRUE(readFrameWithTimeout(peer, frame_payload, 2000));
	auto ack = decodePeerAck(frame_payload);
	ASSERT_TRUE(ack.has_value());
	EXPECT_EQ(ack->status, kPeerAckSuccess);
	EXPECT_EQ(ack->batch_id, 1U);
	EXPECT_EQ(ack->batch_hash, first.descriptor.hash);
	batch_pool.release(incoming.buffer_slot);

	// A persistence failure must produce a failure ACK.
	const auto second = makeTestBatch(2, 0, 2);
	const auto second_encoded = encodeBatch(second);
	ASSERT_TRUE(second_encoded.has_value());
	const auto second_frame = encodePeerBatchFrame(*second_encoded);
	ASSERT_TRUE(sendAll(peer, second_frame));

	ASSERT_TRUE(waitFor(
		[&]() { return queues.batch_inbound.pop(incoming); },
		2000));
	EXPECT_EQ(incoming.batch.hash, second.descriptor.hash);

	completion.batch = second.descriptor;
	completion.outcome = PersistenceOutcome::failed;
	ASSERT_TRUE(queues.persistence_completion.push(completion));

	ASSERT_TRUE(readFrameWithTimeout(peer, frame_payload, 2000));
	ack = decodePeerAck(frame_payload);
	ASSERT_TRUE(ack.has_value());
	EXPECT_EQ(ack->status, kPeerAckFailure);
	EXPECT_EQ(ack->batch_id, 2U);
	EXPECT_EQ(ack->batch_hash, second.descriptor.hash);
	batch_pool.release(incoming.buffer_slot);

	::close(peer);
	propagate.stop();
}

TEST(WorkerNode, BackpressurePreservesAllTransactions)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_batch_transactions = 1;
	config.worker.max_batch_delay_ms = 5;
	config.worker.ingress_queue_capacity = 2;
	config.worker.transaction_buffer_pool_capacity = 2;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto node = WorkerNode::create(config, dir.path().string());
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*node)->start().ok());

	const int client = connectToPort((*node)->clientPort());
	ASSERT_GE(client, 0);

	for (std::uint64_t nonce = 1; nonce <= 4; ++nonce)
	{
		const auto frame = encodeClientTransactionFrame(makeSerializedTransaction(nonce));
		ASSERT_TRUE(sendAll(client, frame));
	}
	for (std::size_t i = 0; i < 4; ++i)
	{
		std::array<std::byte, kClientAckFrameSize> ack{};
		ASSERT_TRUE(readExactWithTimeout(client, ack, 3000));
		const auto status = decodeClientAckFrame(ack);
		ASSERT_TRUE(status.has_value());
		EXPECT_EQ(*status, ClientAckStatus::accepted);
	}
	::close(client);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().local_batches_persisted.load() == 4U;
		},
		5000));
	EXPECT_EQ((*node)->stats().accepted_transactions.load(), 4U);
	EXPECT_EQ((*node)->stats().persistence_failures.load(), 0U);

	(*node)->stop();
}

TEST(WorkerNode, PipelinedClientReceivesAllAcksAcrossPartialSends)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_batch_transactions = 256;
	// Keep the delay timer from splitting batches so the persisted batch count is deterministic.
	config.worker.max_batch_delay_ms = 60000;
	config.worker.ingress_queue_capacity = 4096;
	config.worker.transaction_buffer_pool_capacity = 4096;
	config.worker.batch_buffer_pool_capacity = 32;
	config.worker.io_uring_entries = 64;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto node = WorkerNode::create(config, dir.path().string());
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*node)->start().ok());

	constexpr std::size_t kTransactionCount = 8192;
	const int client = connectToPort((*node)->clientPort());
	ASSERT_GE(client, 0);
	const int receive_buffer = 2048;
	EXPECT_EQ(
		::setsockopt(client, SOL_SOCKET, SO_RCVBUF, &receive_buffer, sizeof(receive_buffer)),
		0);

	const auto sample_frame =
		encodeClientTransactionFrame(makeSerializedTransaction(1));
	std::vector<std::byte> payload;
	payload.reserve(kTransactionCount * sample_frame.size());
	for (std::uint64_t nonce = 1; nonce <= kTransactionCount; ++nonce)
	{
		const auto frame =
			encodeClientTransactionFrame(makeSerializedTransaction(nonce));
		payload.insert(payload.end(), frame.begin(), frame.end());
	}

	std::atomic<bool> read_ok{true};
	std::thread reader([&]() {
		// Delay reading so the server's ACK send fills the small receive window
		// and exercises the partial-send path while transactions are pipelined.
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		std::array<std::byte, kClientAckFrameSize> ack{};
		for (std::size_t i = 0; i < kTransactionCount; ++i)
		{
			if (!readExactWithTimeout(client, ack, 5000))
			{
				read_ok.store(false, std::memory_order_relaxed);
				return;
			}
			const auto status = decodeClientAckFrame(ack);
			if (!status.has_value() || *status != ClientAckStatus::accepted)
			{
				read_ok.store(false, std::memory_order_relaxed);
				return;
			}
		}
	});
	const bool sent = sendAll(client, payload);
	reader.join();
	EXPECT_TRUE(sent);
	EXPECT_TRUE(read_ok.load(std::memory_order_relaxed));
	::close(client);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().local_batches_persisted.load()
				>= kTransactionCount / config.worker.max_batch_transactions;
		},
		5000));
	EXPECT_EQ((*node)->stats().accepted_transactions.load(), kTransactionCount);
	EXPECT_EQ(
		(*node)->stats().local_batches_persisted.load(),
		kTransactionCount / config.worker.max_batch_transactions);
	EXPECT_EQ((*node)->stats().persistence_failures.load(), 0U);

	(*node)->stop();
}

TEST(WorkerNode, RestartAfterBatchPersistencePreservesBatches)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_batch_transactions = 1;
	config.worker.max_batch_delay_ms = 5;
	config.worker.transaction_buffer_pool_capacity = 32;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	Hash first_hash{};
	BatchId first_id = 0;
	{
		auto node = WorkerNode::create(config, dir.path().string());
		ASSERT_TRUE(node.has_value());
		ASSERT_TRUE((*node)->start().ok());

		const int client = connectToPort((*node)->clientPort());
		ASSERT_GE(client, 0);
		const auto frame = encodeClientTransactionFrame(makeSerializedTransaction(1));
		ASSERT_TRUE(sendAll(client, frame));
		std::array<std::byte, kClientAckFrameSize> ack{};
		ASSERT_TRUE(readExactWithTimeout(client, ack, 2000));
		const auto status = decodeClientAckFrame(ack);
		ASSERT_TRUE(status.has_value());
		EXPECT_EQ(*status, ClientAckStatus::accepted);
		::close(client);

		AvailableBatch available{};
		ASSERT_TRUE(waitFor(
			[&]() {
				return (*node)->queues().available_batch_ingress.pop(available);
			},
			3000));
		first_hash = available.batch.hash;
		first_id = available.batch.id;
		EXPECT_EQ(available.batch.transaction_count, 1U);
		(*node)->stop();
	}

	{
		auto database = Database::open(dir.path().string());
		ASSERT_TRUE(database.has_value());
		BatchStore store(**database, true);
		auto stored = store.get(first_hash);
		ASSERT_TRUE(stored.has_value());
		EXPECT_EQ(stored->descriptor.id, first_id);
		EXPECT_EQ(stored->descriptor.hash, first_hash);
		EXPECT_EQ(stored->descriptor.transaction_count, 1U);
		ASSERT_TRUE((*database)->close().ok());
	}

	{
		auto node = WorkerNode::create(config, dir.path().string());
		ASSERT_TRUE(node.has_value());
		ASSERT_TRUE((*node)->start().ok());
		auto stored = (*node)->batchStore().get(first_hash);
		ASSERT_TRUE(stored.has_value());
		EXPECT_EQ(stored->descriptor.hash, first_hash);

		const int client = connectToPort((*node)->clientPort());
		ASSERT_GE(client, 0);
		const auto frame = encodeClientTransactionFrame(makeSerializedTransaction(2));
		ASSERT_TRUE(sendAll(client, frame));
		std::array<std::byte, kClientAckFrameSize> ack{};
		ASSERT_TRUE(readExactWithTimeout(client, ack, 2000));
		::close(client);
		ASSERT_TRUE(waitFor(
			[&]() {
				return (*node)->stats().local_batches_persisted.load() >= 1U;
			},
			3000));
		EXPECT_EQ((*node)->stats().persistence_failures.load(), 0U);
		(*node)->stop();
	}
}

TEST(WorkerNode, PersistenceFailureDoesNotPublishAvailability)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_batch_transactions = 1;
	config.worker.max_batch_delay_ms = 5;
	config.worker.transaction_buffer_pool_capacity = 32;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto database = Database::open(dir.path().string());
	ASSERT_TRUE(database.has_value());
	auto node = WorkerNode::create(config, **database);
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*database)->close().ok());
	ASSERT_TRUE((*node)->start().ok());

	const int client = connectToPort((*node)->clientPort());
	ASSERT_GE(client, 0);
	const auto frame = encodeClientTransactionFrame(makeSerializedTransaction(1));
	ASSERT_TRUE(sendAll(client, frame));
	std::array<std::byte, kClientAckFrameSize> ack{};
	ASSERT_TRUE(readExactWithTimeout(client, ack, 2000));
	const auto status = decodeClientAckFrame(ack);
	ASSERT_TRUE(status.has_value());
	EXPECT_EQ(*status, ClientAckStatus::accepted);
	::close(client);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().persistence_failures.load() >= 1U;
		},
		3000));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ((*node)->stats().local_batches_persisted.load(), 0U);
	EXPECT_EQ((*node)->stats().dissemination_completions.load(), 0U);
	AvailableBatch available{};
	EXPECT_FALSE((*node)->queues().available_batch_ingress.pop(available));

	(*node)->stop();
}

TEST(WorkerNode, DuplicatePeerBatchIsPersistedOnceAndAcknowledged)
{
	const auto ports = allocateDistinctFreePorts(5);
	ASSERT_EQ(ports.size(), 5U);

	ValidatorConfig config{};
	config.primary.committee_size = 2;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_peer_connections = 8;
	config.worker.transaction_buffer_pool_capacity = 32;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.worker.dissemination_ack_threshold = 1;
	config.worker.propagation_retry_interval_ms = 1000;
	config.network.validator_id = 1;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	config.network.peers.push_back(PeerEndpoint{0, "127.0.0.1", ports[3], ports[4]});
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto node = WorkerNode::create(config, dir.path().string());
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*node)->start().ok());

	const int peer = connectToPort((*node)->peerPort());
	ASSERT_GE(peer, 0);
	std::vector<std::byte> payload;
	ASSERT_TRUE(readFrameWithTimeout(peer, payload, 2000));
	auto server_hello = decodePeerHello(payload);
	ASSERT_TRUE(server_hello.has_value());
	EXPECT_EQ(server_hello->validator_id, 1U);
	const auto hello = encodePeerHelloFrame(0);
	ASSERT_TRUE(sendAll(peer, hello));
	ASSERT_TRUE(waitFor(
		[&]() { return (*node)->stats().connected_peers.load() == 1U; },
		2000));

	const auto batch = makeTestBatch(1, 0, 5);
	const auto encoded = encodeBatch(batch);
	ASSERT_TRUE(encoded.has_value());
	const auto batch_frame = encodePeerBatchFrame(*encoded);
	ASSERT_TRUE(sendAll(peer, batch_frame));
	ASSERT_TRUE(sendAll(peer, batch_frame));

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().incoming_batches_persisted.load() == 1U
				&& (*node)->stats().incoming_batches_duplicate.load() >= 1U;
		},
		3000));

	ASSERT_TRUE(readFrameWithTimeout(peer, payload, 2000));
	const auto ack = decodePeerAck(payload);
	ASSERT_TRUE(ack.has_value());
	EXPECT_EQ(ack->status, kPeerAckSuccess);
	EXPECT_EQ(ack->batch_id, batch.descriptor.id);
	EXPECT_EQ(ack->batch_hash, batch.descriptor.hash);

	auto stored = (*node)->batchStore().get(batch.descriptor.hash);
	ASSERT_TRUE(stored.has_value());
	EXPECT_EQ(stored->descriptor.hash, batch.descriptor.hash);

	// A later duplicate delivery is idempotent and still acknowledged as success.
	ASSERT_TRUE(sendAll(peer, batch_frame));
	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().incoming_batches_duplicate.load() >= 2U;
		},
		3000));
	EXPECT_EQ((*node)->stats().incoming_batches_persisted.load(), 1U);
	ASSERT_TRUE(readFrameWithTimeout(peer, payload, 2000));
	const auto duplicate_ack = decodePeerAck(payload);
	ASSERT_TRUE(duplicate_ack.has_value());
	EXPECT_EQ(duplicate_ack->status, kPeerAckSuccess);
	EXPECT_EQ(duplicate_ack->batch_hash, batch.descriptor.hash);

	::close(peer);
	(*node)->stop();
}

TEST(PropagateThread, DuplicateAcksCompleteDisseminationOnce)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	WorkerConfig worker{};
	worker.busy_polling = false;
	worker.max_connections = 8;
	worker.max_peer_connections = 8;
	worker.transaction_buffer_pool_capacity = 32;
	worker.batch_buffer_pool_capacity = 8;
	worker.io_uring_entries = 32;
	worker.dissemination_ack_threshold = 2;
	worker.propagation_retry_interval_ms = 1000;

	NetworkConfig network{};
	network.validator_id = 2;
	network.listen_host = "127.0.0.1";
	network.client_port = ports[0];
	network.worker_peer_port = ports[1];
	network.primary_port = ports[2];
	network.peers.push_back(PeerEndpoint{0, "127.0.0.1", 6500, 6501});
	network.peers.push_back(PeerEndpoint{1, "127.0.0.1", 6502, 6503});

	PrimaryConfig primary{};
	primary.committee_size = 3;
	primary.max_faults = 0;

	WorkerQueues queues(worker, primary);
	BufferPool batch_pool(worker.batch_buffer_size, worker.batch_buffer_pool_capacity);
	WorkerStats stats;
	PropagateThread propagate(worker, network, queues, batch_pool, stats);
	ASSERT_TRUE(propagate.start().ok());

	const int peer0 = connectToPort(propagate.boundPort());
	const int peer1 = connectToPort(propagate.boundPort());
	ASSERT_GE(peer0, 0);
	ASSERT_GE(peer1, 0);

	std::vector<std::byte> payload;
	ASSERT_TRUE(readFrameWithTimeout(peer0, payload, 2000));
	ASSERT_TRUE(readFrameWithTimeout(peer1, payload, 2000));
	const auto hello0 = encodePeerHelloFrame(0);
	const auto hello1 = encodePeerHelloFrame(1);
	ASSERT_TRUE(sendAll(peer0, hello0));
	ASSERT_TRUE(sendAll(peer1, hello1));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 2U; }, 2000));

	const auto batch = makeTestBatch(1, 2, 1);
	const auto encoded = encodeBatch(batch);
	ASSERT_TRUE(encoded.has_value());
	const auto slot = batch_pool.acquire();
	ASSERT_NE(slot, kInvalidBufferSlot);
	const auto destination = batch_pool.buffer(slot);
	ASSERT_GE(destination.size(), encoded->size());
	std::memcpy(destination.data(), encoded->data(), encoded->size());
	ASSERT_TRUE(queues.batch_outbound.push(OutboundBatch{
		batch.descriptor,
		slot,
		static_cast<std::uint32_t>(encoded->size()),
		123,
	}));

	ASSERT_TRUE(readFrameWithTimeout(peer0, payload, 2000));
	EXPECT_EQ(peerMessageType(payload), PeerMessageType::batch);
	ASSERT_TRUE(readFrameWithTimeout(peer1, payload, 2000));
	EXPECT_EQ(peerMessageType(payload), PeerMessageType::batch);

	const auto ack0 = encodePeerAckFrame(PeerAck{
		kPeerProtocolVersion,
		kPeerAckSuccess,
		batch.descriptor.id,
		batch.descriptor.hash,
	});
	ASSERT_TRUE(sendAll(peer0, ack0));
	ASSERT_TRUE(sendAll(peer0, ack0));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	DisseminationCompletionEvent completion{};
	EXPECT_FALSE(queues.dissemination_completion.pop(completion));

	const auto ack1 = encodePeerAckFrame(PeerAck{
		kPeerProtocolVersion,
		kPeerAckSuccess,
		batch.descriptor.id,
		batch.descriptor.hash,
	});
	ASSERT_TRUE(sendAll(peer1, ack1));
	ASSERT_TRUE(waitFor(
		[&]() { return queues.dissemination_completion.pop(completion); },
		2000));
	EXPECT_EQ(completion.batch.hash, batch.descriptor.hash);
	EXPECT_EQ(completion.acknowledged_peers, 2U);

	ASSERT_TRUE(sendAll(peer1, ack1));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_FALSE(queues.dissemination_completion.pop(completion));

	// The outbound buffer slot is released exactly once on completion.
	std::vector<BufferSlot> slots;
	for (std::size_t i = 0; i < worker.batch_buffer_pool_capacity; ++i)
	{
		const auto acquired = batch_pool.acquire();
		ASSERT_NE(acquired, kInvalidBufferSlot);
		slots.push_back(acquired);
	}
	for (const auto acquired : slots)
	{
		batch_pool.release(acquired);
	}

	::close(peer0);
	::close(peer1);
	propagate.stop();
}

TEST(PropagateThread, BufferPoolExhaustionRetriesIncomingBatch)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	WorkerConfig worker{};
	worker.busy_polling = false;
	worker.max_connections = 8;
	worker.max_peer_connections = 8;
	worker.transaction_buffer_pool_capacity = 32;
	worker.batch_buffer_pool_capacity = 2;
	worker.io_uring_entries = 32;
	worker.dissemination_ack_threshold = 1;
	worker.propagation_retry_interval_ms = 1000;

	NetworkConfig network{};
	network.validator_id = 1;
	network.listen_host = "127.0.0.1";
	network.client_port = ports[0];
	network.worker_peer_port = ports[1];
	network.primary_port = ports[2];
	network.peers.push_back(PeerEndpoint{0, "127.0.0.1", 6500, 6501});

	PrimaryConfig primary{};
	primary.committee_size = 2;
	primary.max_faults = 0;

	WorkerQueues queues(worker, primary);
	BufferPool batch_pool(worker.batch_buffer_size, worker.batch_buffer_pool_capacity);
	WorkerStats stats;
	PropagateThread propagate(worker, network, queues, batch_pool, stats);
	ASSERT_TRUE(propagate.start().ok());

	const int peer = connectToPort(propagate.boundPort());
	ASSERT_GE(peer, 0);
	std::vector<std::byte> payload;
	ASSERT_TRUE(readFrameWithTimeout(peer, payload, 2000));
	ASSERT_TRUE(sendAll(peer, encodePeerHelloFrame(0)));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 1U; }, 2000));

	const auto slot0 = batch_pool.acquire();
	const auto slot1 = batch_pool.acquire();
	ASSERT_NE(slot0, kInvalidBufferSlot);
	ASSERT_NE(slot1, kInvalidBufferSlot);
	EXPECT_EQ(batch_pool.acquire(), kInvalidBufferSlot);

	const auto batch = makeTestBatch(1, 0, 1);
	const auto encoded = encodeBatch(batch);
	ASSERT_TRUE(encoded.has_value());
	ASSERT_TRUE(sendAll(peer, encodePeerBatchFrame(*encoded)));
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	IncomingBatch incoming{};
	EXPECT_FALSE(queues.batch_inbound.pop(incoming));
	EXPECT_EQ(stats.peer_batches_received.load(), 0U);

	batch_pool.release(slot0);
	ASSERT_TRUE(waitFor(
		[&]() { return stats.peer_batches_received.load() == 1U; },
		2000));
	ASSERT_TRUE(queues.batch_inbound.pop(incoming));
	EXPECT_EQ(incoming.batch.hash, batch.descriptor.hash);
	EXPECT_EQ(stats.peer_batches_received.load(), 1U);
	batch_pool.release(incoming.buffer_slot);
	batch_pool.release(slot1);

	::close(peer);
	propagate.stop();
}

TEST(PropagateThread, InboundQueueExhaustionRetriesWithoutDropping)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	WorkerConfig worker{};
	worker.busy_polling = false;
	worker.max_connections = 8;
	worker.max_peer_connections = 8;
	worker.inbound_queue_capacity = 2;
	worker.transaction_buffer_pool_capacity = 32;
	worker.batch_buffer_pool_capacity = 8;
	worker.io_uring_entries = 32;
	worker.dissemination_ack_threshold = 1;
	worker.propagation_retry_interval_ms = 1000;

	NetworkConfig network{};
	network.validator_id = 1;
	network.listen_host = "127.0.0.1";
	network.client_port = ports[0];
	network.worker_peer_port = ports[1];
	network.primary_port = ports[2];
	network.peers.push_back(PeerEndpoint{0, "127.0.0.1", 6500, 6501});

	PrimaryConfig primary{};
	primary.committee_size = 2;
	primary.max_faults = 0;

	WorkerQueues queues(worker, primary);
	BufferPool batch_pool(worker.batch_buffer_size, worker.batch_buffer_pool_capacity);
	WorkerStats stats;
	PropagateThread propagate(worker, network, queues, batch_pool, stats);
	ASSERT_TRUE(propagate.start().ok());

	const int peer = connectToPort(propagate.boundPort());
	ASSERT_GE(peer, 0);
	std::vector<std::byte> payload;
	ASSERT_TRUE(readFrameWithTimeout(peer, payload, 2000));
	ASSERT_TRUE(sendAll(peer, encodePeerHelloFrame(0)));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 1U; }, 2000));

	std::vector<std::vector<std::byte>> frames;
	for (BatchId id = 1; id <= 3; ++id)
	{
		const auto encoded = encodeBatch(makeTestBatch(id, 0, id));
		ASSERT_TRUE(encoded.has_value());
		frames.push_back(encodePeerBatchFrame(*encoded));
		ASSERT_TRUE(sendAll(peer, frames.back()));
	}
	ASSERT_TRUE(waitFor([&]() { return stats.peer_batches_received.load() == 2U; }, 2000));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ(stats.peer_batches_received.load(), 2U);

	IncomingBatch incoming{};
	ASSERT_TRUE(queues.batch_inbound.pop(incoming));
	batch_pool.release(incoming.buffer_slot);
	ASSERT_TRUE(waitFor([&]() { return stats.peer_batches_received.load() == 3U; }, 2000));
	while (queues.batch_inbound.pop(incoming))
	{
		batch_pool.release(incoming.buffer_slot);
	}

	::close(peer);
	propagate.stop();
}

TEST(PropagateThread, ReconnectsPeerAfterDisconnectAndRejectsDuplicateHello)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	WorkerConfig worker{};
	worker.busy_polling = false;
	worker.max_connections = 8;
	worker.max_peer_connections = 8;
	worker.transaction_buffer_pool_capacity = 32;
	worker.batch_buffer_pool_capacity = 8;
	worker.io_uring_entries = 32;
	worker.dissemination_ack_threshold = 1;
	worker.propagation_retry_interval_ms = 1000;

	NetworkConfig network{};
	network.validator_id = 1;
	network.listen_host = "127.0.0.1";
	network.client_port = ports[0];
	network.worker_peer_port = ports[1];
	network.primary_port = ports[2];
	network.peers.push_back(PeerEndpoint{0, "127.0.0.1", 6500, 6501});

	PrimaryConfig primary{};
	primary.committee_size = 2;
	primary.max_faults = 0;

	WorkerQueues queues(worker, primary);
	BufferPool batch_pool(worker.batch_buffer_size, worker.batch_buffer_pool_capacity);
	WorkerStats stats;
	PropagateThread propagate(worker, network, queues, batch_pool, stats);
	ASSERT_TRUE(propagate.start().ok());

	const int first = connectToPort(propagate.boundPort());
	ASSERT_GE(first, 0);
	std::vector<std::byte> payload;
	ASSERT_TRUE(readFrameWithTimeout(first, payload, 2000));
	ASSERT_TRUE(sendAll(first, encodePeerHelloFrame(0)));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 1U; }, 2000));

	::close(first);
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 0U; }, 2000));

	const int second = connectToPort(propagate.boundPort());
	ASSERT_GE(second, 0);
	ASSERT_TRUE(readFrameWithTimeout(second, payload, 2000));
	ASSERT_TRUE(sendAll(second, encodePeerHelloFrame(0)));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 1U; }, 2000));

	// A second hello on the same connection is a protocol violation and closes it.
	ASSERT_TRUE(sendAll(second, encodePeerHelloFrame(0)));
	ASSERT_TRUE(waitFor([&]() { return stats.connected_peers.load() == 0U; }, 2000));
	::close(second);

	propagate.stop();
}

TEST(WorkerNode, FallbackRecvPathIngestsTransactions)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.worker.busy_polling = false;
	config.worker.max_connections = 8;
	config.worker.max_batch_transactions = 1;
	config.worker.max_batch_delay_ms = 5;
	config.worker.transaction_buffer_pool_capacity = 32;
	config.worker.batch_buffer_pool_capacity = 8;
	config.worker.io_uring_entries = 32;
	config.worker.use_provided_buffer_ring = false;
	config.worker.dissemination_ack_threshold = 0;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	ASSERT_TRUE(config.isValid());

	TempDirectory dir;
	auto node = WorkerNode::create(config, dir.path().string());
	ASSERT_TRUE(node.has_value());
	ASSERT_TRUE((*node)->start().ok());

	const int client = connectToPort((*node)->clientPort());
	ASSERT_GE(client, 0);
	for (std::uint64_t nonce = 1; nonce <= 2; ++nonce)
	{
		const auto frame =
			encodeClientTransactionFrame(makeSerializedTransaction(nonce));
		ASSERT_TRUE(sendAll(client, frame));
		std::array<std::byte, kClientAckFrameSize> ack{};
		ASSERT_TRUE(readExactWithTimeout(client, ack, 2000));
		const auto status = decodeClientAckFrame(ack);
		ASSERT_TRUE(status.has_value());
		EXPECT_EQ(*status, ClientAckStatus::accepted);
	}
	::close(client);

	ASSERT_TRUE(waitFor(
		[&]() {
			return (*node)->stats().local_batches_persisted.load() >= 2U;
		},
		3000));
	EXPECT_EQ((*node)->stats().accepted_transactions.load(), 2U);
	EXPECT_EQ((*node)->stats().persistence_failures.load(), 0U);
	(*node)->stop();
}
