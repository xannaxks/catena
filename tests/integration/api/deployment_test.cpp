#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "api/deployment.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/validator_node.hpp"

using namespace catena::validator;
using namespace catena::api;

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

class TempDirectory {
public:
	TempDirectory()
	{
		const auto base = std::filesystem::temp_directory_path();
		path_ = base
			/ ("catena_deploy_test_" + std::to_string(::getpid()) + "_"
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

ValidatorConfig makeSingleValidatorConfig(const std::vector<std::uint16_t>& ports)
{
	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.primary.busy_polling = false;
	config.execution.busy_polling = false;
	config.worker.busy_polling = false;
	config.worker.max_connections = 16;
	config.worker.max_peer_connections = 8;
	config.worker.max_batch_transactions = 1;
	config.worker.max_batch_delay_ms = 5;
	config.worker.transaction_buffer_pool_capacity = 64;
	config.worker.batch_buffer_pool_capacity = 16;
	config.worker.io_uring_entries = 32;
	config.worker.dissemination_ack_threshold = 0;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	return config;
}

PublicKey keyFromByte(std::uint8_t seed)
{
	PublicKey key{};
	key.bytes.fill(seed);
	return key;
}

std::string keyHex(const PublicKey& key)
{
	return toHex(key.bytes);
}

} // namespace

TEST(Deployment, ParseGenesisSpec)
{
	const std::string key1 = std::string(64, '1');
	const std::string key2 = std::string(64, '2');
	const std::string json =
		"{\"timestamp\":1700000000,\"allocations\":["
		"{\"publicKey\":\"" + key1 + "\",\"balance\":\"1000\"},"
		"{\"publicKey\":\"" + key2 + "\",\"balance\":\"0\"}]}";
	auto spec = parseGenesisSpec(json);
	ASSERT_TRUE(spec.has_value()) << spec.error().message();
	EXPECT_EQ(spec->timestamp, 1700000000U);
	ASSERT_EQ(spec->allocations.size(), 2U);
	EXPECT_EQ(spec->allocations[0].public_key.bytes[0], 0x11U);
	EXPECT_EQ(spec->allocations[0].balance, 1000U);
	EXPECT_EQ(spec->allocations[1].public_key.bytes[0], 0x22U);
	EXPECT_EQ(spec->allocations[1].balance, 0U);

	EXPECT_FALSE(parseGenesisSpec("{").has_value());
	EXPECT_FALSE(parseGenesisSpec("[]").has_value());
	EXPECT_FALSE(parseGenesisSpec("{\"allocations\":[]}").has_value());
	EXPECT_FALSE(parseGenesisSpec("{\"timestamp\":1}").has_value());
	EXPECT_FALSE(parseGenesisSpec("{\"timestamp\":-1,\"allocations\":[]}").has_value());
	EXPECT_FALSE(parseGenesisSpec("{\"timestamp\":1,\"allocations\":{}}").has_value());
	EXPECT_FALSE(parseGenesisSpec(
					 "{\"timestamp\":1,\"allocations\":[{\"publicKey\":\""
					 + std::string(64, '0') + "\",\"balance\":\"1\"}]}")
					 .has_value());
	EXPECT_FALSE(parseGenesisSpec(
					 "{\"timestamp\":1,\"allocations\":[{\"publicKey\":\""
					 + key1 + "\",\"balance\":\"abc\"}]}")
					 .has_value());
	EXPECT_FALSE(parseGenesisSpec(
					 "{\"timestamp\":1,\"allocations\":[{\"publicKey\":\""
					 + key1 + "\",\"balance\":1}]}")
					 .has_value());
	EXPECT_FALSE(parseGenesisSpec(
					 "{\"timestamp\":1,\"allocations\":["
					 "{\"publicKey\":\"" + key1 + "\",\"balance\":\"1\"},"
					 "{\"publicKey\":\"" + key1 + "\",\"balance\":\"2\"}]}")
					 .has_value());
}

TEST(Deployment, CommitGenesisBlockIsDeterministicAndIdempotent)
{
	TempDirectory dir;
	const auto ports = allocateDistinctFreePorts(3);
	const ValidatorConfig config = makeSingleValidatorConfig(ports);
	ASSERT_TRUE(config.isValid());
	auto validator_key = SigningKey::generate();
	ASSERT_TRUE(validator_key.has_value());

	auto created = ValidatorNode::create(
		config,
		*validator_key,
		{{0, validator_key->publicKey()}},
		dir.path().string());
	ASSERT_TRUE(created.has_value());
	auto node = std::move(*created);

	const PublicKey faucet = keyFromByte(0x33);
	const PublicKey other = keyFromByte(0x44);
	GenesisSpec spec{};
	spec.timestamp = 1234;
	spec.allocations = {
		GenesisAllocation{faucet, 5000},
		GenesisAllocation{other, 7},
	};
	ASSERT_TRUE(commitGenesisBlock(*node, spec).ok());
	ASSERT_TRUE(commitGenesisBlock(*node, spec).ok());

	BlockStore blocks(node->database(), true);
	const auto latest = blocks.getLatest();
	ASSERT_TRUE(latest.has_value());
	EXPECT_EQ(latest->height, 1U);
	EXPECT_EQ(latest->timestamp, 1234U);
	EXPECT_TRUE(latest->batches.empty());
	EXPECT_TRUE(latest->previous_hash.isZero());
	const std::map<PublicKey, AccountState> expected{
		{faucet, AccountState{5000, 0}},
		{other, AccountState{7, 0}}};
	EXPECT_EQ(latest->state_root, computeStateRoot(expected));
	EXPECT_EQ(latest->hash, computeBlockHash(*latest));

	StateStore state(node->database(), true);
	const auto faucet_state = state.getAccount(faucet);
	const auto other_state = state.getAccount(other);
	ASSERT_TRUE(faucet_state.has_value());
	ASSERT_TRUE(other_state.has_value());
	EXPECT_EQ(faucet_state->balance, 5000U);
	EXPECT_EQ(other_state->balance, 7U);

	const Status started = node->start();
	ASSERT_TRUE(started.ok()) << started.message();
	node->stop();
}

TEST(Deployment, CommitDevFaucetGenesis)
{
	TempDirectory dir;
	const auto ports = allocateDistinctFreePorts(3);
	const ValidatorConfig config = makeSingleValidatorConfig(ports);
	ASSERT_TRUE(config.isValid());
	auto validator_key = SigningKey::generate();
	ASSERT_TRUE(validator_key.has_value());
	auto created = ValidatorNode::create(
		config,
		*validator_key,
		{{0, validator_key->publicKey()}},
		dir.path().string());
	ASSERT_TRUE(created.has_value());
	auto node = std::move(*created);

	const PublicKey faucet = keyFromByte(0x55);
	ASSERT_TRUE(commitDevFaucetGenesis(*node, faucet, 999).ok());
	BlockStore blocks(node->database(), true);
	const auto latest = blocks.getLatest();
	ASSERT_TRUE(latest.has_value());
	EXPECT_EQ(latest->timestamp, 1U);
	StateStore state(node->database(), true);
	const auto account = state.getAccount(faucet);
	ASSERT_TRUE(account.has_value());
	EXPECT_EQ(account->balance, 999U);
	EXPECT_EQ(keyHex(faucet).size(), 64U);
}
