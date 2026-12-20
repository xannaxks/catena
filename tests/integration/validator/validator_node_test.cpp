#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <functional>
#include <map>
#include <sstream>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/validator_node.hpp"
#include "validator/worker/framing.hpp"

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
			/ ("catena_validator_test_" + std::to_string(::getpid()) + "_"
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

bool submitTransaction(std::uint16_t client_port, const Transaction& transaction)
{
	const auto serialized = serializeTransaction(transaction);
	EXPECT_TRUE(serialized.has_value());
	if (!serialized)
	{
		return false;
	}
	const int client = connectToPort(client_port);
	if (client < 0)
	{
		return false;
	}
	const auto frame = encodeClientTransactionFrame(*serialized);
	const bool sent = sendAll(client, frame);
	std::array<std::byte, kClientAckFrameSize> ack{};
	bool accepted = false;
	if (sent && readExactWithTimeout(client, ack, 2000))
	{
		const auto status = decodeClientAckFrame(ack);
		accepted = status.has_value() && *status == ClientAckStatus::accepted;
	}
	::close(client);
	return accepted;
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

Transaction makeSelfTransfer(const PublicKey& key, std::uint64_t nonce)
{
	Transaction transaction{};
	transaction.sender = key;
	transaction.recipient = key;
	transaction.amount = 0;
	transaction.nonce = nonce;
	const auto signing_key = testKeyRegistry().find(key);
	if (signing_key != testKeyRegistry().end())
	{
		EXPECT_TRUE(signTransaction(signing_key->second, transaction).ok());
	}
	return transaction;
}

ValidatorConfig makeConfig(
	ValidatorId validator_id,
	std::size_t committee_size,
	std::size_t max_faults,
	const std::vector<std::uint16_t>& ports)
{
	ValidatorConfig config{};
	config.primary.committee_size = committee_size;
	config.primary.max_faults = max_faults;
	config.primary.busy_polling = false;
	config.execution.busy_polling = false;
	config.worker.busy_polling = false;
	config.worker.max_batch_delay_ms = 5;
	config.worker.max_batch_transactions = 2;
	config.worker.max_connections = 32;
	config.worker.max_peer_connections = 16;
	config.worker.transaction_buffer_pool_capacity = 64;
	config.worker.batch_buffer_pool_capacity = 16;
	config.worker.io_uring_entries = 64;
	config.worker.dissemination_ack_threshold = committee_size - 1;
	// Allow slower durable persistence to finish before dissemination gives up.
	config.worker.propagation_retry_interval_ms = 100;
	config.worker.propagation_retry_limit = 50;
	config.network.validator_id = validator_id;
	config.network.listen_host = "127.0.0.1";
	const std::size_t base = static_cast<std::size_t>(validator_id) * 3U;
	config.network.client_port = ports[base];
	config.network.worker_peer_port = ports[base + 1];
	config.network.primary_port = ports[base + 2];
	for (std::size_t i = 0; i < committee_size; ++i)
	{
		if (i == validator_id)
		{
			continue;
		}
		const std::size_t peer_base = i * 3U;
		config.network.peers.push_back(PeerEndpoint{
			static_cast<ValidatorId>(i),
			"127.0.0.1",
			ports[peer_base + 1],
			ports[peer_base + 2]});
	}
	return config;
}

std::map<ValidatorId, PublicKey> makeCommitteeKeys(
	const std::vector<SigningKey>& keys)
{
	std::map<ValidatorId, PublicKey> committee;
	for (std::size_t i = 0; i < keys.size(); ++i)
	{
		committee.emplace(static_cast<ValidatorId>(i), keys[i].publicKey());
	}
	return committee;
}

std::string describeValidatorNodes(
	const std::vector<std::unique_ptr<ValidatorNode>>& nodes)
{
	std::ostringstream out;
	for (std::size_t i = 0; i < nodes.size(); ++i)
	{
		const auto& node = nodes[i];
		out << "\nnode " << i
			<< " local_batches=" << node->worker().stats().local_batches_persisted.load()
			<< " incoming=" << node->worker().stats().incoming_batches_persisted.load()
			<< " dissemination=" << node->worker().stats().dissemination_completions.load()
			<< " worker_peers=" << node->worker().stats().connected_peers.load()
			<< " retry_exhausted=" << node->worker().stats().retries_exhausted.load()
			<< " available=" << node->primary().stats().available_batches_received.load()
			<< " certs=" << node->primary().stats().certificates_formed.load()
			<< " ordered=" << node->primary().stats().batches_ordered.load()
			<< " blocks=" << node->primary().stats().blocks_emitted.load()
			<< " primary_peers=" << node->primary().stats().connected_peers.load()
			<< " exec_blocks=" << node->execution().stats().blocks_executed.load()
			<< " exec_fail=" << node->execution().stats().execution_failures.load();
	}
	return out.str();
}

} // namespace

TEST(ValidatorNode, EndToEndCommitAndRestartRecovery)
{
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);
	const ValidatorConfig config = makeConfig(0, 1, 0, ports);
	ASSERT_TRUE(config.isValid());
	auto signing_key = SigningKey::generate();
	ASSERT_TRUE(signing_key.has_value());
	const std::map<ValidatorId, PublicKey> committee{
		{0, signing_key->publicKey()}};
	const PublicKey account = makeAccountKey(0x33);

	TempDirectory dir;
	{
		auto created = ValidatorNode::create(
			config,
			*signing_key,
			committee,
			dir.path().string());
		ASSERT_TRUE(created.has_value());
		auto node = std::move(*created);
		ASSERT_TRUE(node->start().ok());

		ASSERT_TRUE(submitTransaction(config.network.client_port, makeSelfTransfer(account, 0)));
		ASSERT_TRUE(waitFor(
			[&]() {
				return node->execution().stats().blocks_executed.load() >= 1U;
			},
			3000));
		EXPECT_TRUE(waitFor(
			[&]() {
				return node->primary().stats().execution_completions_received.load() >= 1U;
			},
			1000));
		EXPECT_EQ(node->execution().stats().transactions_applied.load(), 1U);
		EXPECT_EQ(node->execution().stats().transactions_rejected.load(), 0U);
		EXPECT_GE(node->primary().stats().batches_ordered.load(), 1U);
		EXPECT_GE(node->worker().stats().local_batches_persisted.load(), 1U);
		EXPECT_GE(node->worker().stats().dissemination_completions.load(), 1U);

		BlockStore blocks(node->database(), true);
		StateStore state(node->database(), true);
		auto first = blocks.getLatest();
		ASSERT_TRUE(first.has_value());
		EXPECT_EQ(first->height, 1U);
		EXPECT_EQ(first->batches.size(), 1U);
		EXPECT_EQ(first->hash, computeBlockHash(*first));
		std::map<PublicKey, AccountState> expected_state{
			{account, AccountState{0, 1}}};
		EXPECT_EQ(first->state_root, computeStateRoot(expected_state));
		auto account_state = state.getAccount(account);
		ASSERT_TRUE(account_state.has_value());
		EXPECT_EQ(account_state->balance, 0U);
		EXPECT_EQ(account_state->nonce, 1U);

		ASSERT_TRUE(submitTransaction(config.network.client_port, makeSelfTransfer(account, 1)));
		ASSERT_TRUE(waitFor(
			[&]() {
				return node->execution().stats().blocks_executed.load() >= 2U;
			},
			3000));
		auto second = blocks.getLatest();
		ASSERT_TRUE(second.has_value());
		EXPECT_EQ(second->height, 2U);
		EXPECT_EQ(second->previous_hash, first->hash);
		EXPECT_EQ(second->hash, computeBlockHash(*second));
		expected_state[account] = AccountState{0, 2};
		EXPECT_EQ(second->state_root, computeStateRoot(expected_state));
		account_state = state.getAccount(account);
		ASSERT_TRUE(account_state.has_value());
		EXPECT_EQ(account_state->nonce, 2U);
		node->stop();
	}

	{
		auto created = ValidatorNode::create(
			config,
			*signing_key,
			committee,
			dir.path().string());
		ASSERT_TRUE(created.has_value());
		auto node = std::move(*created);
		ASSERT_TRUE(node->start().ok());
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		EXPECT_EQ(node->execution().stats().blocks_executed.load(), 0U);
		BlockStore blocks(node->database(), true);
		auto latest = blocks.getLatest();
		ASSERT_TRUE(latest.has_value());
		EXPECT_EQ(latest->height, 2U);

		ASSERT_TRUE(submitTransaction(config.network.client_port, makeSelfTransfer(account, 2)));
		ASSERT_TRUE(waitFor(
			[&]() {
				return node->execution().stats().blocks_executed.load() >= 1U;
			},
			3000));
		latest = blocks.getLatest();
		ASSERT_TRUE(latest.has_value());
		EXPECT_EQ(latest->height, 3U);
		StateStore state(node->database(), true);
		const auto account_state = state.getAccount(account);
		ASSERT_TRUE(account_state.has_value());
		EXPECT_EQ(account_state->nonce, 3U);
		node->stop();
	}
}

TEST(ValidatorNode, FourValidatorsCommitDeterministicallyEndToEnd)
{
	constexpr std::size_t kCommitteeSize = 4;
	constexpr std::size_t kMaxFaults = 1;
	const auto ports = allocateDistinctFreePorts(kCommitteeSize * 3U);
	ASSERT_EQ(ports.size(), kCommitteeSize * 3U);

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
	std::vector<std::unique_ptr<ValidatorNode>> nodes;
	for (std::size_t i = 0; i < kCommitteeSize; ++i)
	{
		const ValidatorConfig config = makeConfig(
			static_cast<ValidatorId>(i),
			kCommitteeSize,
			kMaxFaults,
			ports);
		ASSERT_TRUE(config.isValid());
		dirs.push_back(std::make_unique<TempDirectory>());
		auto created = ValidatorNode::create(
			config,
			keys[i],
			committee,
			dirs.back()->path().string());
		ASSERT_TRUE(created.has_value());
		nodes.push_back(std::move(*created));
	}
	for (auto& node : nodes)
	{
		ASSERT_TRUE(node->start().ok());
	}
	ASSERT_TRUE(waitFor(
		[&]() {
			for (const auto& node : nodes)
			{
				if (node->worker().stats().connected_peers.load() < kCommitteeSize - 1
					|| node->primary().stats().connected_peers.load() < kCommitteeSize - 1)
				{
					return false;
				}
			}
			return true;
		},
		10000));

	const PublicKey account0 = makeAccountKey(0x44);
	ASSERT_TRUE(submitTransaction(
		ports[0],
		makeSelfTransfer(account0, 0)));
	const bool first_block_committed = waitFor(
		[&]() {
			for (const auto& node : nodes)
			{
				if (node->execution().stats().blocks_executed.load() < 1U)
				{
					return false;
				}
			}
			return true;
		},
		15000);
	ASSERT_TRUE(first_block_committed) << describeValidatorNodes(nodes);

	std::vector<Block> first_blocks;
	for (const auto& node : nodes)
	{
		BlockStore blocks(node->database(), true);
		auto latest = blocks.getLatest();
		ASSERT_TRUE(latest.has_value());
		EXPECT_EQ(latest->height, 1U);
		EXPECT_EQ(latest->hash, computeBlockHash(*latest));
		EXPECT_EQ(latest->batches.size(), 1U);
		EXPECT_EQ(node->execution().stats().transactions_applied.load(), 1U);
		EXPECT_EQ(node->execution().stats().transactions_rejected.load(), 0U);
		first_blocks.push_back(*latest);
	}
	for (std::size_t i = 1; i < first_blocks.size(); ++i)
	{
		EXPECT_EQ(first_blocks[i].hash, first_blocks[0].hash);
		EXPECT_EQ(first_blocks[i].state_root, first_blocks[0].state_root);
		EXPECT_EQ(first_blocks[i].batches.size(), first_blocks[0].batches.size());
		if (!first_blocks[i].batches.empty()
			&& !first_blocks[0].batches.empty())
		{
			EXPECT_EQ(first_blocks[i].batches[0].id, first_blocks[0].batches[0].id);
			EXPECT_EQ(first_blocks[i].batches[0].hash, first_blocks[0].batches[0].hash);
		}
	}

	const PublicKey account1 = makeAccountKey(0x55);
	ASSERT_TRUE(submitTransaction(ports[3], makeSelfTransfer(account1, 0)));
	ASSERT_TRUE(waitFor(
		[&]() {
			for (const auto& node : nodes)
			{
				if (node->execution().stats().blocks_executed.load() < 2U)
				{
					return false;
				}
			}
			return true;
		},
		15000));

	std::vector<Block> second_blocks;
	for (const auto& node : nodes)
	{
		BlockStore blocks(node->database(), true);
		auto latest = blocks.getLatest();
		ASSERT_TRUE(latest.has_value());
		EXPECT_EQ(latest->height, 2U);
		EXPECT_EQ(latest->previous_hash, first_blocks[0].hash);
		EXPECT_EQ(latest->hash, computeBlockHash(*latest));
		EXPECT_EQ(latest->batches.size(), 1U);
		EXPECT_EQ(node->execution().stats().transactions_applied.load(), 2U);
		EXPECT_EQ(node->execution().stats().transactions_rejected.load(), 0U);
		second_blocks.push_back(*latest);
		StateStore state(node->database(), true);
		const auto state0 = state.getAccount(account0);
		const auto state1 = state.getAccount(account1);
		ASSERT_TRUE(state0.has_value());
		ASSERT_TRUE(state1.has_value());
		EXPECT_EQ(state0->nonce, 1U);
		EXPECT_EQ(state1->nonce, 1U);
	}
	for (std::size_t i = 1; i < second_blocks.size(); ++i)
	{
		EXPECT_EQ(second_blocks[i].hash, second_blocks[0].hash);
		EXPECT_EQ(second_blocks[i].state_root, second_blocks[0].state_root);
		EXPECT_EQ(second_blocks[i].batches.size(), second_blocks[0].batches.size());
		if (!second_blocks[i].batches.empty()
			&& !second_blocks[0].batches.empty())
		{
			EXPECT_EQ(
				second_blocks[i].batches[0].hash,
				second_blocks[0].batches[0].hash);
		}
	}

	for (auto& node : nodes)
	{
		node->stop();
	}
	nodes.clear();
	dirs.clear();
}
