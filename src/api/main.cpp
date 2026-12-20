#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "api/deployment.hpp"
#include "api/validator_api.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/types.hpp"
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
		<< "  --validator-host <addr>       Validator network listen address (default 127.0.0.1)\n"
		<< "  --client-port <port>          Validator client ingress port (default 7000)\n"
		<< "  --worker-port <port>          Validator worker peer port (default 7001)\n"
		<< "  --primary-port <port>         Validator primary consensus port (default 7002)\n"
		<< "  --validator-id <id>           This validator's committee id (default 0)\n"
		<< "  --committee-size <n>          Committee size (default 1)\n"
		<< "  --max-faults <f>              Byzantine fault tolerance (default 0)\n"
		<< "  --peer <id>@<host>:<worker>:<primary>\n"
		<< "                                Peer endpoint (repeatable; required for multi-validator)\n"
		<< "  --committee-key <id>:<hex>    Committee Ed25519 public key (repeatable)\n"
		<< "  --db <path>                   Validator database directory (default data/validator0)\n"
		<< "  --network <name>              Network name (default testnet)\n"
		<< "  --key-file <path>             Validator signing key file (default <db>/validator.key)\n"
		<< "  --faucet-key-file <path>      Faucet signing key file (default <db>/faucet.key)\n"
		<< "  --genesis-file <path>         Shared genesis allocation JSON file\n"
		<< "  --genesis-allocation <u64>    Dev single-validator faucet genesis balance\n"
		<< "  --cors-origin <origin>        Allowed CORS origin (repeatable)\n"
		<< "  --secure-cookies              Add Secure to session cookies (HTTPS deployments)\n"
		<< "  --busy-polling                Enable busy polling in validator threads\n"
		<< "  --no-faucet                   Disable the development faucet endpoint\n"
		<< "  --no-api                      Run validator only (no HTTP API listener)\n"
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

bool parseU32(std::string_view text, std::uint32_t& value)
{
	std::uint32_t parsed = 0;
	const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed, 10);
	if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
	{
		return false;
	}
	value = parsed;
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

bool parseSize(std::string_view text, std::size_t& value)
{
	std::uint64_t parsed = 0;
	if (!parseU64(text, parsed) || parsed > static_cast<std::uint64_t>(SIZE_MAX))
	{
		return false;
	}
	value = static_cast<std::size_t>(parsed);
	return true;
}

int hexNibble(char value)
{
	if (value >= '0' && value <= '9')
	{
		return value - '0';
	}
	if (value >= 'a' && value <= 'f')
	{
		return value - 'a' + 10;
	}
	if (value >= 'A' && value <= 'F')
	{
		return value - 'A' + 10;
	}
	return -1;
}

bool parsePublicKeyHex(std::string_view text, PublicKey& key)
{
	if (text.size() != kPublicKeySize * 2U)
	{
		return false;
	}
	PublicKey parsed{};
	for (std::size_t i = 0; i < kPublicKeySize; ++i)
	{
		const int high = hexNibble(text[2U * i]);
		const int low = hexNibble(text[2U * i + 1U]);
		if (high < 0 || low < 0)
		{
			return false;
		}
		parsed.bytes[i] = static_cast<std::uint8_t>((high << 4) | low);
	}
	if (parsed.isZero())
	{
		return false;
	}
	key = parsed;
	return true;
}

struct PeerSpec {
	ValidatorId id{0};
	std::string host;
	std::uint16_t worker_port{0};
	std::uint16_t primary_port{0};
};

bool parsePeerSpec(std::string_view text, PeerSpec& peer)
{
	const auto at = text.find('@');
	if (at == std::string_view::npos)
	{
		return false;
	}
	if (!parseU32(text.substr(0, at), peer.id))
	{
		return false;
	}
	const std::string_view endpoint = text.substr(at + 1U);
	const auto first_colon = endpoint.find(':');
	if (first_colon == std::string_view::npos || first_colon == 0)
	{
		return false;
	}
	peer.host = std::string(endpoint.substr(0, first_colon));
	const std::string_view ports = endpoint.substr(first_colon + 1U);
	const auto second_colon = ports.find(':');
	if (second_colon == std::string_view::npos)
	{
		return false;
	}
	if (!parseU16(ports.substr(0, second_colon), peer.worker_port)
		|| !parseU16(ports.substr(second_colon + 1U), peer.primary_port))
	{
		return false;
	}
	return peer.worker_port != 0 && peer.primary_port != 0;
}

bool parseCommitteeKeySpec(
	std::string_view text,
	ValidatorId& id,
	PublicKey& key)
{
	const auto colon = text.find(':');
	if (colon == std::string_view::npos)
	{
		return false;
	}
	return parseU32(text.substr(0, colon), id)
		&& parsePublicKeyHex(text.substr(colon + 1U), key);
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

} // namespace

int main(int argc, char** argv)
{
	std::string host = "127.0.0.1";
	std::uint16_t api_port = 8080;
	std::string validator_host = "127.0.0.1";
	std::uint16_t client_port = 7000;
	std::uint16_t worker_port = 7001;
	std::uint16_t primary_port = 7002;
	ValidatorId validator_id = 0;
	std::size_t committee_size = 1;
	std::size_t max_faults = 0;
	std::string db_path = "data/validator0";
	std::string network = "testnet";
	std::string key_file;
	std::string faucet_key_file;
	std::string genesis_file;
	std::uint64_t genesis_allocation = 1000000000000000ULL;
	std::vector<std::string> cors_origins;
	std::vector<std::string> peer_specs;
	std::vector<std::string> committee_key_specs;
	bool secure_cookies = false;
	bool busy_polling = false;
	bool enable_faucet = true;
	bool enable_api = true;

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
		else if (arg == "--validator-host")
		{
			validator_host = std::string(nextValue(arg));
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
		else if (arg == "--validator-id")
		{
			if (!parseU32(nextValue(arg), validator_id))
			{
				std::cerr << "invalid --validator-id\n";
				return 2;
			}
		}
		else if (arg == "--committee-size")
		{
			if (!parseSize(nextValue(arg), committee_size) || committee_size == 0)
			{
				std::cerr << "invalid --committee-size\n";
				return 2;
			}
		}
		else if (arg == "--max-faults")
		{
			if (!parseSize(nextValue(arg), max_faults))
			{
				std::cerr << "invalid --max-faults\n";
				return 2;
			}
		}
		else if (arg == "--peer")
		{
			peer_specs.emplace_back(nextValue(arg));
		}
		else if (arg == "--committee-key")
		{
			committee_key_specs.emplace_back(nextValue(arg));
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
		else if (arg == "--genesis-file")
		{
			genesis_file = std::string(nextValue(arg));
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
		else if (arg == "--no-api")
		{
			enable_api = false;
		}
		else
		{
			std::cerr << "unknown argument: " << arg << "\n";
			printUsage();
			return 2;
		}
	}

	if (validator_id >= committee_size)
	{
		std::cerr << "--validator-id must be less than --committee-size\n";
		return 2;
	}
	if (max_faults >= committee_size || committee_size < 3 * max_faults + 1)
	{
		std::cerr << "--committee-size must be at least 3 * --max-faults + 1\n";
		return 2;
	}
	if (genesis_file.empty() && committee_size > 1)
	{
		std::cerr << "multi-validator deployments require --genesis-file so every validator commits the same genesis block\n";
		return 2;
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

	const bool need_faucet_key = enable_faucet || genesis_file.empty();
	std::optional<SigningKey> faucet_key;
	if (need_faucet_key)
	{
		auto loaded_faucet = loadOrCreateKey(faucet_key_file);
		if (!loaded_faucet)
		{
			std::cerr << "failed to load faucet key: " << loaded_faucet.error().message() << "\n";
			return 1;
		}
		faucet_key = std::move(*loaded_faucet);
	}

	std::map<ValidatorId, PublicKey> committee;
	if (committee_key_specs.empty())
	{
		if (committee_size != 1)
		{
			std::cerr << "--committee-key is required for every validator when --committee-size > 1\n";
			return 2;
		}
		committee.emplace(0, validator_key->publicKey());
	}
	else
	{
		for (const auto& spec : committee_key_specs)
		{
			ValidatorId id = 0;
			PublicKey key{};
			if (!parseCommitteeKeySpec(spec, id, key))
			{
				std::cerr << "invalid --committee-key (expected <id>:<64-hex-public-key>)\n";
				return 2;
			}
			if (!committee.emplace(id, key).second)
			{
				std::cerr << "duplicate --committee-key for validator " << id << "\n";
				return 2;
			}
		}
		if (committee.size() != committee_size)
		{
			std::cerr << "--committee-key count must equal --committee-size\n";
			return 2;
		}
		for (ValidatorId id = 0; id < committee_size; ++id)
		{
			if (!committee.contains(id))
			{
				std::cerr << "missing --committee-key for validator " << id << "\n";
				return 2;
			}
		}
		const auto self_key = committee.find(validator_id);
		if (self_key == committee.end() || !(self_key->second == validator_key->publicKey()))
		{
			std::cerr << "validator signing key does not match --committee-key for validator "
					  << validator_id << "\n";
			return 2;
		}
	}

	std::vector<PeerEndpoint> peers;
	std::set<ValidatorId> peer_ids;
	for (const auto& spec : peer_specs)
	{
		PeerSpec parsed{};
		if (!parsePeerSpec(spec, parsed))
		{
			std::cerr << "invalid --peer (expected <id>@<host>:<worker_port>:<primary_port>)\n";
			return 2;
		}
		if (parsed.id == validator_id || parsed.id >= committee_size)
		{
			std::cerr << "peer id " << parsed.id << " is not another member of this committee\n";
			return 2;
		}
		if (!peer_ids.insert(parsed.id).second)
		{
			std::cerr << "duplicate --peer for validator " << parsed.id << "\n";
			return 2;
		}
		peers.push_back(PeerEndpoint{
			parsed.id,
			parsed.host,
			parsed.worker_port,
			parsed.primary_port});
	}
	if (committee_size > 1)
	{
		if (peers.size() != committee_size - 1)
		{
			std::cerr << "provide exactly one --peer for every other committee validator\n";
			return 2;
		}
		for (ValidatorId id = 0; id < committee_size; ++id)
		{
			if (id != validator_id && !peer_ids.contains(id))
			{
				std::cerr << "missing --peer for validator " << id << "\n";
				return 2;
			}
		}
	}
	else if (!peers.empty())
	{
		std::cerr << "single-validator deployments must not configure --peer\n";
		return 2;
	}

	ValidatorConfig config{};
	config.primary.committee_size = committee_size;
	config.primary.max_faults = max_faults;
	config.primary.busy_polling = busy_polling;
	config.execution.busy_polling = busy_polling;
	config.worker.busy_polling = busy_polling;
	config.worker.max_batch_transactions = 1024;
	config.worker.max_batch_delay_ms = 5;
	config.worker.dissemination_ack_threshold =
		committee_size > 1 ? committee_size - 1 : 0;
	config.worker.propagation_retry_interval_ms = 100;
	config.worker.propagation_retry_limit = 20;
	config.network.validator_id = validator_id;
	config.network.listen_host = validator_host;
	config.network.client_port = client_port;
	config.network.worker_peer_port = worker_port;
	config.network.primary_port = primary_port;
	config.network.peers = std::move(peers);
	if (!config.isValid())
	{
		std::cerr << "invalid validator configuration\n";
		return 1;
	}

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

	if (!genesis_file.empty())
	{
		std::ifstream file(genesis_file, std::ios::binary);
		if (!file)
		{
			std::cerr << "failed to open genesis file: " << genesis_file << "\n";
			return 1;
		}
		const std::string content(
			(std::istreambuf_iterator<char>(file)),
			std::istreambuf_iterator<char>());
		const auto spec = catena::api::parseGenesisSpec(content);
		if (!spec)
		{
			std::cerr << "invalid genesis file: " << spec.error().message() << "\n";
			return 1;
		}
		const Status committed = catena::api::commitGenesisBlock(*node, *spec);
		if (!committed)
		{
			std::cerr << "failed to commit genesis block: " << committed.message() << "\n";
			return 1;
		}
	}
	else
	{
		const Status committed = catena::api::commitDevFaucetGenesis(
			*node,
			faucet_key->publicKey(),
			genesis_allocation);
		if (!committed)
		{
			std::cerr << "failed to commit genesis block: " << committed.message() << "\n";
			return 1;
		}
	}

	const Status started = node->start();
	if (!started)
	{
		std::cerr << "failed to start validator: " << started.message() << "\n";
		return 1;
	}

	std::unique_ptr<catena::api::ValidatorApiServer> api;
	if (enable_api)
	{
		catena::api::ValidatorApiOptions options;
		options.host = host;
		options.port = api_port;
		options.network = network;
		options.secure_cookies = secure_cookies;
		if (!cors_origins.empty())
		{
			options.allowed_origins = cors_origins;
		}
		if (enable_faucet && faucet_key.has_value())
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
		api = std::move(*api_created);
		const Status api_started = api->start();
		if (!api_started)
		{
			std::cerr << "failed to start API server: " << api_started.message() << "\n";
			node->stop();
			return 1;
		}
	}

	std::signal(SIGINT, handleSignal);
	std::signal(SIGTERM, handleSignal);

	std::cout
		<< "Catena validator running\n"
		<< "  validator_id=" << validator_id
		<< " validator_public_key=" << toHex(validator_key->publicKey().bytes)
		<< " committee_size=" << committee_size
		<< " max_faults=" << max_faults
		<< " network=" << network << "\n"
		<< "  client_port=" << node->worker().clientPort()
		<< " worker_port=" << worker_port
		<< " primary_port=" << primary_port
		<< " peers=" << config.network.peers.size() << "\n";
	if (api)
	{
		std::cout
			<< "  api=http://" << host << ":" << api->boundPort()
			<< " faucet=" << (enable_faucet ? "enabled" : "disabled") << "\n";
	}
	else
	{
		std::cout << "  api=disabled\n";
	}
	std::cout.flush();

	while (!g_stop_requested.load(std::memory_order_acquire))
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}

	if (api)
	{
		api->stop();
	}
	node->stop();
	std::cout << "Catena validator stopped\n";
	return 0;
}
