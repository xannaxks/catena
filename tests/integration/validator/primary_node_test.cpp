#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <span>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/primary/consensus.hpp"
#include "validator/primary/framing.hpp"
#include "validator/primary/primary_node.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/database.hpp"

using namespace catena::validator;

namespace {

struct NodePorts {
	std::uint16_t client{0};
	std::uint16_t worker{0};
	std::uint16_t primary{0};
};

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

std::vector<std::byte> encodeRawFrame(std::span<const std::byte> payload)
{
	std::vector<std::byte> frame(4 + payload.size());
	const auto length = static_cast<std::uint32_t>(payload.size());
	frame[0] = static_cast<std::byte>((length >> 24U) & 0xFFU);
	frame[1] = static_cast<std::byte>((length >> 16U) & 0xFFU);
	frame[2] = static_cast<std::byte>((length >> 8U) & 0xFFU);
	frame[3] = static_cast<std::byte>(length & 0xFFU);
	if (!payload.empty())
	{
		std::memcpy(frame.data() + 4, payload.data(), payload.size());
	}
	return frame;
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

bool popOutput(
	PrimaryNode& node,
	OrderedBatchOutput& output,
	int timeout_ms)
{
	return waitFor(
		[&]() { return node.queues().ordered_batch_output.pop(output); },
		timeout_ms);
}

class TempDirectory {
public:
	TempDirectory()
	{
		const auto base = std::filesystem::temp_directory_path();
		path_ = base
			/ ("catena_primary_test_" + std::to_string(::getpid()) + "_"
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

ValidatorConfig makeConfig(
	ValidatorId validator_id,
	std::size_t committee_size,
	std::size_t max_faults,
	const std::vector<NodePorts>& ports)
{
	ValidatorConfig config{};
	config.primary.committee_size = committee_size;
	config.primary.max_faults = max_faults;
	config.primary.busy_polling = false;
	config.worker.busy_polling = false;
	config.execution.busy_polling = false;
	config.network.validator_id = validator_id;
	config.network.client_port = ports[validator_id].client;
	config.network.worker_peer_port = ports[validator_id].worker;
	config.network.primary_port = ports[validator_id].primary;
	for (std::size_t i = 0; i < ports.size(); ++i)
	{
		if (i == validator_id)
		{
			continue;
		}
		PeerEndpoint peer{};
		peer.id = static_cast<ValidatorId>(i);
		peer.host = "127.0.0.1";
		peer.worker_port = ports[i].worker;
		peer.primary_port = ports[i].primary;
		config.network.peers.push_back(peer);
	}
	return config;
}

AvailableBatch makeAvailableBatch(BatchId id, std::uint8_t hash_seed)
{
	AvailableBatch batch{};
	batch.batch.id = id;
	batch.batch.hash.bytes.fill(hash_seed);
	batch.batch.author = 0;
	batch.batch.transaction_count = 1;
	batch.batch.byte_size = 80;
	batch.timestamp = 9000 + id;
	return batch;
}

std::map<ValidatorId, PublicKey> makeCommitteeKeys(
	const std::vector<SigningKey>& keys)
{
	std::map<ValidatorId, PublicKey> committee;
	for (std::size_t i = 0; i < keys.size(); ++i)
	{
		committee.emplace(
			static_cast<ValidatorId>(i),
			keys[i].publicKey());
	}
	return committee;
}

} // namespace

TEST(PrimaryNode, SingleValidatorOrdersAvailableBatchAndDeduplicates)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);
	const NodePorts node_ports{ports[0], ports[1], ports[2]};
	const ValidatorConfig config =
		makeConfig(0, 1, 0, std::vector<NodePorts>{node_ports});
	auto signing_key = SigningKey::generate();
	ASSERT_TRUE(signing_key.has_value());
	const std::map<ValidatorId, PublicKey> committee{
		{0, signing_key->publicKey()}};

	TempDirectory dir;
	auto opened = Database::open(dir.path().string());
	ASSERT_TRUE(opened.has_value());
	std::unique_ptr<Database> database = std::move(*opened);
	BoundedSPSCRing<AvailableBatch> available_ingress(
		config.primary.available_batch_queue_capacity);
	auto created = PrimaryNode::create(
		config,
		*database,
		available_ingress,
		*signing_key,
		committee);
	ASSERT_TRUE(created.has_value());
	auto primary = std::move(*created);
	ASSERT_TRUE(primary->recover().ok());
	ASSERT_TRUE(primary->start().ok());

	const AvailableBatch batch = makeAvailableBatch(7, 0x44);
	ASSERT_TRUE(available_ingress.push(batch));
	OrderedBatchOutput output{};
	ASSERT_TRUE(popOutput(*primary, output, 3000));
	EXPECT_EQ(output.block_height, 1U);
	EXPECT_EQ(output.consensus_round, 2U);
	EXPECT_EQ(output.batch.id, 7U);
	EXPECT_EQ(output.batch.hash, batch.batch.hash);
	EXPECT_EQ(
		output.flags,
		static_cast<std::uint8_t>(OrderedOutputFlags::last_in_block));
	EXPECT_GT(output.timestamp, 0U);
	EXPECT_EQ(primary->stats().batches_ordered.load(), 1U);
	EXPECT_EQ(primary->stats().blocks_emitted.load(), 1U);
	EXPECT_EQ(primary->stats().leaders_committed.load(), 1U);
	EXPECT_GE(primary->stats().certificates_formed.load(), 1U);
	EXPECT_EQ(primary->stats().available_batches_received.load(), 1U);

	ASSERT_TRUE(available_ingress.push(batch));
	EXPECT_TRUE(waitFor(
		[&]() {
			return primary->stats().available_batches_received.load() >= 2U;
		},
		1000));
	OrderedBatchOutput duplicate{};
	EXPECT_FALSE(popOutput(*primary, duplicate, 50));
	EXPECT_EQ(primary->stats().batches_ordered.load(), 1U);

	const auto certificates = database->scan(ColumnFamilyId::certificates);
	ASSERT_TRUE(certificates.has_value());
	EXPECT_GE(certificates->size(), 1U);
	primary->stop();
}

TEST(PrimaryNode, RecoveryReplaysUnpersistedBlocksAndSkipsPersistedBlocks)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);
	const NodePorts node_ports{ports[0], ports[1], ports[2]};
	const ValidatorConfig config =
		makeConfig(0, 1, 0, std::vector<NodePorts>{node_ports});
	auto signing_key = SigningKey::generate();
	ASSERT_TRUE(signing_key.has_value());
	const std::map<ValidatorId, PublicKey> committee{
		{0, signing_key->publicKey()}};

	TempDirectory dir;
	auto opened = Database::open(dir.path().string());
	ASSERT_TRUE(opened.has_value());
	std::unique_ptr<Database> database = std::move(*opened);
	OrderedBatchOutput first_output{};

	{
		BoundedSPSCRing<AvailableBatch> ingress(
			config.primary.available_batch_queue_capacity);
		auto created = PrimaryNode::create(
			config,
			*database,
			ingress,
			*signing_key,
			committee);
		ASSERT_TRUE(created.has_value());
		auto primary = std::move(*created);
		ASSERT_TRUE(primary->recover().ok());
		ASSERT_TRUE(primary->start().ok());
		ASSERT_TRUE(ingress.push(makeAvailableBatch(11, 0x55)));
		ASSERT_TRUE(popOutput(*primary, first_output, 3000));
		ASSERT_EQ(first_output.block_height, 1U);
		primary->stop();
	}

	{
		BoundedSPSCRing<AvailableBatch> ingress(
			config.primary.available_batch_queue_capacity);
		auto created = PrimaryNode::create(
			config,
			*database,
			ingress,
			*signing_key,
			committee);
		ASSERT_TRUE(created.has_value());
		auto recovered = std::move(*created);
		ASSERT_TRUE(recovered->recover().ok());
		ASSERT_TRUE(recovered->start().ok());
		OrderedBatchOutput replayed{};
		ASSERT_TRUE(popOutput(*recovered, replayed, 3000));
		EXPECT_EQ(replayed.block_height, first_output.block_height);
		EXPECT_EQ(replayed.consensus_round, first_output.consensus_round);
		EXPECT_EQ(replayed.timestamp, first_output.timestamp);
		EXPECT_EQ(replayed.batch.id, first_output.batch.id);
		EXPECT_EQ(replayed.batch.hash, first_output.batch.hash);
		EXPECT_EQ(replayed.flags, first_output.flags);
		recovered->stop();
	}

	Block committed{};
	committed.height = first_output.block_height;
	committed.hash.bytes.fill(0x77);
	committed.previous_hash = Hash{};
	committed.timestamp = first_output.timestamp;
	committed.batches.push_back(
		OrderedBatchRef{first_output.batch.id, first_output.batch.hash});
	committed.state_root.bytes.fill(0x88);
	{
		BlockStore blocks(*database, true);
		ASSERT_TRUE(blocks.put(committed).ok());
	}

	{
		BoundedSPSCRing<AvailableBatch> ingress(
			config.primary.available_batch_queue_capacity);
		auto created = PrimaryNode::create(
			config,
			*database,
			ingress,
			*signing_key,
			committee);
		ASSERT_TRUE(created.has_value());
		auto recovered = std::move(*created);
		ASSERT_TRUE(recovered->recover().ok());
		ASSERT_TRUE(recovered->start().ok());
		OrderedBatchOutput duplicate{};
		EXPECT_FALSE(popOutput(*recovered, duplicate, 100));
		ASSERT_TRUE(ingress.push(makeAvailableBatch(12, 0x66)));
		OrderedBatchOutput second{};
		ASSERT_TRUE(popOutput(*recovered, second, 3000));
		EXPECT_EQ(second.block_height, 2U);
		EXPECT_EQ(second.batch.id, 12U);
		EXPECT_EQ(second.batch.hash, makeAvailableBatch(12, 0x66).batch.hash);
		recovered->stop();
	}
}

TEST(PrimaryNode, FourValidatorsFormQuorumAndOrderDeterministically)
{
	constexpr std::size_t kCommitteeSize = 4;
	constexpr std::size_t kMaxFaults = 1;
	const auto ports = allocateDistinctFreePorts(kCommitteeSize * 3);
	ASSERT_EQ(ports.size(), kCommitteeSize * 3);
	std::vector<NodePorts> node_ports(kCommitteeSize);
	for (std::size_t i = 0; i < kCommitteeSize; ++i)
	{
		node_ports[i].client = ports[i * 3];
		node_ports[i].worker = ports[i * 3 + 1];
		node_ports[i].primary = ports[i * 3 + 2];
	}

	std::vector<SigningKey> keys;
	keys.reserve(kCommitteeSize);
	for (std::size_t i = 0; i < kCommitteeSize; ++i)
	{
		auto generated = SigningKey::generate();
		ASSERT_TRUE(generated.has_value());
		keys.push_back(std::move(*generated));
	}
	const auto committee = makeCommitteeKeys(keys);

	std::vector<std::unique_ptr<TempDirectory>> dirs;
	std::vector<std::unique_ptr<Database>> databases;
	std::vector<std::unique_ptr<BoundedSPSCRing<AvailableBatch>>> ingresses;
	std::vector<std::unique_ptr<PrimaryNode>> nodes;
	for (std::size_t i = 0; i < kCommitteeSize; ++i)
	{
		dirs.push_back(std::make_unique<TempDirectory>());
		auto opened = Database::open(dirs.back()->path().string());
		ASSERT_TRUE(opened.has_value());
		databases.push_back(std::move(*opened));
		const ValidatorConfig config = makeConfig(
			static_cast<ValidatorId>(i),
			kCommitteeSize,
			kMaxFaults,
			node_ports);
		ingresses.push_back(
			std::make_unique<BoundedSPSCRing<AvailableBatch>>(
				config.primary.available_batch_queue_capacity));
		auto created = PrimaryNode::create(
			config,
			*databases.back(),
			*ingresses.back(),
			keys[i],
			committee);
		ASSERT_TRUE(created.has_value());
		nodes.push_back(std::move(*created));
	}

	for (auto& node : nodes)
	{
		ASSERT_TRUE(node->recover().ok());
		ASSERT_TRUE(node->start().ok());
	}
	EXPECT_TRUE(waitFor(
		[&]() {
			for (const auto& node : nodes)
			{
				if (node->stats().connected_peers.load() < kCommitteeSize - 1)
				{
					return false;
				}
			}
			return true;
		},
		5000));

	ASSERT_TRUE(ingresses[0]->push(makeAvailableBatch(21, 0x99)));
	EXPECT_TRUE(waitFor(
		[&]() {
			for (const auto& node : nodes)
			{
				if (node->stats().batches_ordered.load() < 1U)
				{
					return false;
				}
			}
			return true;
		},
		5000));

	std::vector<OrderedBatchOutput> outputs;
	for (auto& node : nodes)
	{
		OrderedBatchOutput output{};
		ASSERT_TRUE(popOutput(*node, output, 1000));
		outputs.push_back(output);
		EXPECT_EQ(output.block_height, 1U);
		EXPECT_EQ(output.batch.id, 21U);
		EXPECT_EQ(
			output.batch.hash,
			makeAvailableBatch(21, 0x99).batch.hash);
		EXPECT_EQ(
			output.flags,
			static_cast<std::uint8_t>(OrderedOutputFlags::last_in_block));
		EXPECT_EQ(node->stats().batches_ordered.load(), 1U);
		EXPECT_EQ(node->stats().blocks_emitted.load(), 1U);
		EXPECT_GE(node->stats().leaders_committed.load(), 1U);
	}
	for (std::size_t i = 1; i < outputs.size(); ++i)
	{
		EXPECT_EQ(outputs[i].block_height, outputs[0].block_height);
		EXPECT_EQ(outputs[i].consensus_round, outputs[0].consensus_round);
		EXPECT_EQ(outputs[i].timestamp, outputs[0].timestamp);
		EXPECT_EQ(outputs[i].batch.id, outputs[0].batch.id);
		EXPECT_EQ(outputs[i].batch.hash, outputs[0].batch.hash);
		EXPECT_EQ(outputs[i].flags, outputs[0].flags);
	}

	for (auto& node : nodes)
	{
		node->stop();
	}
	nodes.clear();
	ingresses.clear();
	databases.clear();
	dirs.clear();
}

TEST(PrimaryNode, RejectsMalformedFramesAndByzantineMessagesWithoutCrash)
{
	constexpr std::size_t kCommitteeSize = 2;
	const auto ports = allocateDistinctFreePorts(kCommitteeSize * 3);
	ASSERT_EQ(ports.size(), kCommitteeSize * 3);
	std::vector<NodePorts> node_ports(kCommitteeSize);
	for (std::size_t i = 0; i < kCommitteeSize; ++i)
	{
		node_ports[i].client = ports[i * 3];
		node_ports[i].worker = ports[i * 3 + 1];
		node_ports[i].primary = ports[i * 3 + 2];
	}

	std::vector<SigningKey> keys;
	for (std::size_t i = 0; i < kCommitteeSize; ++i)
	{
		auto generated = SigningKey::generate();
		ASSERT_TRUE(generated.has_value());
		keys.push_back(std::move(*generated));
	}
	const auto committee = makeCommitteeKeys(keys);
	const ValidatorConfig config =
		makeConfig(1, kCommitteeSize, 0, node_ports);

	TempDirectory dir;
	auto opened = Database::open(dir.path().string());
	ASSERT_TRUE(opened.has_value());
	std::unique_ptr<Database> database = std::move(*opened);
	BoundedSPSCRing<AvailableBatch> ingress(
		config.primary.available_batch_queue_capacity);
	auto created = PrimaryNode::create(
		config,
		*database,
		ingress,
		keys[1],
		committee);
	ASSERT_TRUE(created.has_value());
	auto primary = std::move(*created);
	ASSERT_TRUE(primary->recover().ok());
	ASSERT_TRUE(primary->start().ok());

	const int peer = connectToPort(primary->boundPort());
	ASSERT_GE(peer, 0);
	std::vector<std::byte> payload;
	ASSERT_TRUE(readFrameWithTimeout(peer, payload, 2000));
	const auto server_hello = decodePrimaryHello(payload);
	ASSERT_TRUE(server_hello.has_value());
	EXPECT_EQ(*server_hello, 1U);
	ASSERT_TRUE(sendAll(peer, encodePrimaryHelloFrame(0)));
	ASSERT_TRUE(waitFor(
		[&]() { return primary->stats().connected_peers.load() == 1U; },
		2000));

	// Header authored by peer 0 but signed with validator 1's key must be rejected.
	Header bad_header{};
	bad_header.author = 0;
	bad_header.round = 1;
	bad_header.timestamp = 42;
	ASSERT_TRUE(signHeader(bad_header, keys[1]).ok());
	const auto encoded_header = encodeHeader(bad_header);
	ASSERT_TRUE(encoded_header.has_value());
	ASSERT_TRUE(sendAll(peer, encodePrimaryHeaderFrame(*encoded_header)));
	ASSERT_TRUE(waitFor(
		[&]() { return primary->stats().invalid_messages.load() >= 1U; },
		2000));

	// Vote for peer 0's header signed with the wrong key must be rejected.
	const auto bad_vote = createVote(bad_header, 0, keys[1]);
	ASSERT_TRUE(bad_vote.has_value());
	const auto encoded_vote = encodeVote(*bad_vote);
	ASSERT_TRUE(encoded_vote.has_value());
	ASSERT_TRUE(sendAll(peer, encodePrimaryVoteFrame(*encoded_vote)));
	ASSERT_TRUE(waitFor(
		[&]() { return primary->stats().invalid_messages.load() >= 2U; },
		2000));

	// Certificate with an invalid signature must be rejected.
	Certificate bad_certificate{};
	bad_certificate.header = bad_header;
	bad_certificate.signatures.push_back(
		SignatureEntry{0, bad_vote->signature});
	ASSERT_TRUE(finalizeCertificate(bad_certificate).has_value());
	const auto encoded_certificate = encodeCertificate(bad_certificate);
	ASSERT_TRUE(encoded_certificate.has_value());
	ASSERT_TRUE(sendAll(
		peer,
		encodePrimaryCertificateFrame(*encoded_certificate)));
	ASSERT_TRUE(waitFor(
		[&]() {
			return primary->stats().certificate_validation_failures.load() >= 1U;
		},
		2000));

	// Truncated message bodies are rejected without dropping the connection.
	const std::array<std::byte, 2> garbage{std::byte{0x01}, std::byte{0x02}};
	ASSERT_TRUE(sendAll(peer, encodePrimaryHeaderFrame(garbage)));
	ASSERT_TRUE(sendAll(peer, encodePrimaryVoteFrame(garbage)));
	ASSERT_TRUE(sendAll(peer, encodePrimaryCertificateFrame(garbage)));
	ASSERT_TRUE(waitFor(
		[&]() {
			return primary->stats().invalid_messages.load() >= 3U
				&& primary->stats().certificate_validation_failures.load() >= 2U;
		},
		2000));
	EXPECT_EQ(primary->stats().connected_peers.load(), 1U);

	// An unknown message type closes the connection.
	const std::array<std::byte, 1> unknown{std::byte{0xFF}};
	ASSERT_TRUE(sendAll(peer, encodeRawFrame(unknown)));
	ASSERT_TRUE(waitFor(
		[&]() {
			return primary->stats().frames_dropped.load() >= 1U
				&& primary->stats().connected_peers.load() == 0U;
		},
		2000));
	::close(peer);

	// Duplicate hello on an established connection is a protocol violation.
	const int duplicate = connectToPort(primary->boundPort());
	ASSERT_GE(duplicate, 0);
	ASSERT_TRUE(readFrameWithTimeout(duplicate, payload, 2000));
	ASSERT_TRUE(sendAll(duplicate, encodePrimaryHelloFrame(0)));
	ASSERT_TRUE(waitFor(
		[&]() { return primary->stats().connected_peers.load() == 1U; },
		2000));
	ASSERT_TRUE(sendAll(duplicate, encodePrimaryHelloFrame(0)));
	ASSERT_TRUE(waitFor(
		[&]() {
			return primary->stats().connected_peers.load() == 0U
				&& primary->stats().frames_dropped.load() >= 2U;
		},
		2000));
	::close(duplicate);

	primary->stop();
}
