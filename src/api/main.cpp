#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "api/validator_api.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/types.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/validator_node.hpp"

namespace {

using namespace catena::validator;

std::atomic<bool> g_stop_requested{false};

void handleSignal(int)
{
	g_stop_requested.store(true, std::memory_order_release);
}

void printUsage()
{
	std::cout
		<< "Usage: catena-validator-api [options]\n"
		<< "  --host <addr>                 API listen address (default 127.0.0.1)\n"
		<< "  --port <port>                 API listen port (default 8080, 0 = ephemeral)\n"
		<< "  --client-port <port>          Validator client ingress port (default 7000)\n"
		<< "  --worker-port <port>          Validator worker peer port (default 7001)\n"
		<< "  --primary-port <port>         Validator primary consensus port (default 7002)\n"
		<< "  --db <path>                   Validator database directory (default data/validator0)\n"
		<< "  --network <name>              Network name (default testnet)\n"
		<< "  --key-file <path>             Validator signing key file (default <db>/validator.key)\n"
		<< "  --faucet-key-file <path>      Faucet signing key file (default <db>/faucet.key)\n"
		<< "  --genesis-allocation <u64>    Faucet genesis balance in base units\n"
		<< "  --cors-origin <origin>        Allowed CORS origin (repeatable)\n"
		<< "  --secure-cookies              Add Secure to session cookies (HTTPS deployments)\n"
		<< "  --busy-polling                Enable busy polling in validator threads\n"
		<< "  --no-faucet                   Disable the development faucet endpoint\n"
		<< "  --help                        Show this help\n";
}

bool parseU16(std::string_view text, std::uint16_t& value)
{
	unsigned int parsed = 0;
	const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed, 10);
	if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || parsed > 65535U)
	{
		return false;
	}
	value = static_cast<std::uint16_t>(parsed);
	return true;
}

bool parseU64(std::string_view text, std::uint64_t& value)
{
	std::uint64_t parsed = 0;
	const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed, 10);
	if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
	{
		return false;
	}
	value = parsed;
	return true;
}

Result<SigningKey> loadOrCreateKey(const std::string& path)
{
	if (std::filesystem::exists(path))
	{
		return SigningKey::loadFromFile(path);
	}
	auto generated = SigningKey::generate();
	if (!generated)
	{
		return generated;
	}
	const Status saved = generated->saveToFile(path);
	if (!saved)
	{
		return std::unexpected(saved);
	}
	return generated;
}

bool commitGenesisIfNeeded(
	ValidatorNode& node,
	const PublicKey& faucet_key,
	std::uint64_t allocation,
	std::string& error)
{
	BlockStore blocks(node.database(), true);
	const auto latest = blocks.getLatestHeight();
	if (latest)
	{
		return true;
	}
	if (latest.error().code() != ErrorCode::not_found)
	{
		error = "failed to read latest block height: " + latest.error().message();
		return false;
	}

	const AccountState faucet_state{allocation, 0};
	const std::map<PublicKey, AccountState> state{
		{faucet_key, faucet_state}};
	Block genesis{};
	genesis.height = 1;
	genesis.previous_hash = Hash{};
	genesis.timestamp = static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch())
			.count());
	genesis.state_root = computeStateRoot(state);
	genesis.hash = computeBlockHash(genesis);

	const std::array<AccountUpdate, 1> updates{
		AccountUpdate{faucet_key, faucet_state}};
	StateStore store(node.database(), true);
	const Status committed = store.commitBlock(genesis, updates);
	if (!committed)
	{
		error = "failed to commit genesis block: " + committed.message();
		return false;
	}
	return true;
}

} // namespace

int main(int argc, char** argv)
{
	std::string host = "127.0.0.1";
	std::uint16_t api_port = 8080;
	std::uint16_t client_port = 7000;
	std::uint16_t worker_port = 7001;
	std::uint16_t primary_port = 7002;
	std::string db_path = "data/validator0";
	std::string network = "testnet";
	std::string key_file;
	std::string faucet_key_file;
	std::uint64_t genesis_allocation = 1000000000000000ULL;
	std::vector<std::string> cors_origins;
	bool secure_cookies = false;
	bool busy_polling = false;
	bool enable_faucet = true;

	for (int i = 1; i < argc; ++i)
	{
		const std::string_view arg = argv[i];
		const auto nextValue = [&](std::string_view name) -> std::string_view {
			if (i + 1 >= argc)
			{
				std::cerr << "missing value for " << name << "\n";
				std::exit(2);
			}
			return argv[++i];
		};
		if (arg == "--help" || arg == "-h")
		{
			printUsage();
			return 0;
		}
		if (arg == "--host")
		{
			host = std::string(nextValue(arg));
		}
		else if (arg == "--port")
		{
			if (!parseU16(nextValue(arg), api_port))
			{
				std::cerr << "invalid --port\n";
				return 2;
			}
		}
		else if (arg == "--client-port")
		{
			if (!parseU16(nextValue(arg), client_port))
			{
				std::cerr << "invalid --client-port\n";
				return 2;
			}
		}
		else if (arg == "--worker-port")
		{
			if (!parseU16(nextValue(arg), worker_port))
			{
				std::cerr << "invalid --worker-port\n";
				return 2;
			}
		}
		else if (arg == "--primary-port")
		{
			if (!parseU16(nextValue(arg), primary_port))
			{
				std::cerr << "invalid --primary-port\n";
				return 2;
			}
		}
		else if (arg == "--db")
		{
			db_path = std::string(nextValue(arg));
		}
		else if (arg == "--network")
		{
			network = std::string(nextValue(arg));
		}
		else if (arg == "--key-file")
		{
			key_file = std::string(nextValue(arg));
		}
		else if (arg == "--faucet-key-file")
		{
			faucet_key_file = std::string(nextValue(arg));
		}
		else if (arg == "--genesis-allocation")
		{
			if (!parseU64(nextValue(arg), genesis_allocation))
			{
				std::cerr << "invalid --genesis-allocation\n";
				return 2;
			}
		}
		else if (arg == "--cors-origin")
		{
			cors_origins.emplace_back(nextValue(arg));
		}
		else if (arg == "--secure-cookies")
		{
			secure_cookies = true;
		}
		else if (arg == "--busy-polling")
		{
			busy_polling = true;
		}
		else if (arg == "--no-faucet")
		{
			enable_faucet = false;
		}
		else
		{
			std::cerr << "unknown argument: " << arg << "\n";
			printUsage();
			return 2;
		}
	}

	if (key_file.empty())
	{
		key_file = db_path + "/validator.key";
	}
	if (faucet_key_file.empty())
	{
		faucet_key_file = db_path + "/faucet.key";
	}

	std::error_code filesystem_error;
	std::filesystem::create_directories(db_path, filesystem_error);
	if (filesystem_error)
	{
		std::cerr << "failed to create database directory: " << filesystem_error.message() << "\n";
		return 1;
	}
	const auto ensure_parent_directory = [](const std::string& path) {
		const auto parent = std::filesystem::path(path).parent_path();
		if (!parent.empty())
		{
			std::error_code error;
			std::filesystem::create_directories(parent, error);
		}
	};
	ensure_parent_directory(key_file);
	ensure_parent_directory(faucet_key_file);

	auto validator_key = loadOrCreateKey(key_file);
	if (!validator_key)
	{
		std::cerr << "failed to load validator key: " << validator_key.error().message() << "\n";
		return 1;
	}
	auto faucet_key = loadOrCreateKey(faucet_key_file);
	if (!faucet_key)
	{
		std::cerr << "failed to load faucet key: " << faucet_key.error().message() << "\n";
		return 1;
	}

	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.primary.busy_polling = busy_polling;
	config.execution.busy_polling = busy_polling;
	config.worker.busy_polling = busy_polling;
	config.worker.max_batch_transactions = 1024;
	config.worker.max_batch_delay_ms = 5;
	config.worker.dissemination_ack_threshold = 0;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = client_port;
	config.network.worker_peer_port = worker_port;
	config.network.primary_port = primary_port;
	if (!config.isValid())
	{
		std::cerr << "invalid validator configuration\n";
		return 1;
	}

	const std::map<ValidatorId, PublicKey> committee{
		{0, validator_key->publicKey()}};
	auto created = ValidatorNode::create(
		config,
		*validator_key,
		committee,
		db_path);
	if (!created)
	{
		std::cerr << "failed to create validator: " << created.error().message() << "\n";
		return 1;
	}
	auto node = std::move(*created);

	std::string genesis_error;
	if (!commitGenesisIfNeeded(
			*node,
			faucet_key->publicKey(),
			genesis_allocation,
			genesis_error))
	{
		std::cerr << genesis_error << "\n";
		return 1;
	}

	const Status started = node->start();
	if (!started)
	{
		std::cerr << "failed to start validator: " << started.message() << "\n";
		return 1;
	}

	catena::api::ValidatorApiOptions options;
	options.host = host;
	options.port = api_port;
	options.network = network;
	options.secure_cookies = secure_cookies;
	if (!cors_origins.empty())
	{
		options.allowed_origins = cors_origins;
	}
	if (enable_faucet)
	{
		options.faucet_key = *faucet_key;
	}

	auto api_created = catena::api::ValidatorApiServer::create(*node, std::move(options));
	if (!api_created)
	{
		std::cerr << "failed to create API server: " << api_created.error().message() << "\n";
		node->stop();
		return 1;
	}
	auto api = std::move(*api_created);
	const Status api_started = api->start();
	if (!api_started)
	{
		std::cerr << "failed to start API server: " << api_started.message() << "\n";
		node->stop();
		return 1;
	}

	std::signal(SIGINT, handleSignal);
	std::signal(SIGTERM, handleSignal);

	std::cout
		<< "Catena validator API listening on http://" << host << ":"
		<< api->boundPort() << "\n"
		<< "network=" << network
		<< " client_port=" << node->worker().clientPort()
		<< " validator_id=0"
		<< " faucet=" << (enable_faucet ? "enabled" : "disabled")
		<< "\n";

	while (!g_stop_requested.load(std::memory_order_acquire))
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}

	api->stop();
	node->stop();
	std::cout << "Catena validator API stopped\n";
	return 0;
}
