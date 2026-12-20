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
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "api/json.hpp"
#include "api/validator_api.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"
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
			/ ("catena_api_test_" + std::to_string(::getpid()) + "_"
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

struct HttpReply {
	int status{0};
	std::map<std::string, std::string> headers;
	std::string body;
};

bool sendAll(int fd, std::string_view data)
{
	std::size_t offset = 0;
	while (offset < data.size())
	{
		const ssize_t sent = ::send(
			fd,
			data.data() + offset,
			data.size() - offset,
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

std::string lowerCopy(std::string_view value)
{
	std::string result;
	result.reserve(value.size());
	for (const char c : value)
	{
		result.push_back(
			c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
	}
	return result;
}

HttpReply httpRequest(
	std::uint16_t port,
	const std::string& method,
	const std::string& path,
	const std::string& body = {},
	std::map<std::string, std::string> headers = {})
{
	HttpReply reply;
	const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
	{
		return reply;
	}
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(port);
	if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		::close(fd);
		return reply;
	}

	std::string request = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
	if (!body.empty() && !headers.contains("Content-Type"))
	{
		request += "Content-Type: application/json\r\n";
	}
	if (!body.empty() || method == "POST")
	{
		request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
	}
	for (const auto& [name, value] : headers)
	{
		request += name + ": " + value + "\r\n";
	}
	request += "\r\n";
	request += body;
	if (!sendAll(fd, request))
	{
		::close(fd);
		return reply;
	}

	std::string raw;
	char buffer[4096];
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (std::chrono::steady_clock::now() < deadline)
	{
		pollfd entry{};
		entry.fd = fd;
		entry.events = POLLIN;
		const int ready = ::poll(&entry, 1, 100);
		if (ready < 0 && errno == EINTR)
		{
			continue;
		}
		if (ready == 0)
		{
			continue;
		}
		const ssize_t received = ::recv(fd, buffer, sizeof(buffer), 0);
		if (received > 0)
		{
			raw.append(buffer, static_cast<std::size_t>(received));
			continue;
		}
		if (received < 0 && errno == EINTR)
		{
			continue;
		}
		break;
	}
	::close(fd);

	const auto header_end = raw.find("\r\n\r\n");
	if (header_end == std::string::npos)
	{
		return reply;
	}
	const std::string_view header_text(raw.data(), header_end);
	const auto first_line_end = header_text.find("\r\n");
	const std::string_view status_line = first_line_end == std::string_view::npos
		? header_text
		: header_text.substr(0, first_line_end);
	const auto first_space = status_line.find(' ');
	const auto second_space = status_line.find(
		' ',
		first_space == std::string_view::npos ? 0 : first_space + 1);
	if (first_space != std::string_view::npos && second_space != std::string_view::npos)
	{
		reply.status = std::atoi(std::string(status_line.substr(
			first_space + 1,
			second_space - first_space - 1)).c_str());
	}
	if (first_line_end != std::string_view::npos)
	{
		std::size_t offset = first_line_end + 2U;
		while (offset < header_text.size())
		{
			const auto next = header_text.find("\r\n", offset);
			const auto end = next == std::string_view::npos ? header_text.size() : next;
			const std::string_view line = header_text.substr(offset, end - offset);
			const auto colon = line.find(':');
			if (colon != std::string_view::npos && colon > 0)
			{
				std::string_view value = line.substr(colon + 1U);
				while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
				{
					value.remove_prefix(1U);
				}
				reply.headers[lowerCopy(line.substr(0, colon))] = std::string(value);
			}
			offset = end + 2U;
		}
	}
	reply.body = raw.substr(header_end + 4U);
	return reply;
}

std::optional<JsonValue> parseJson(const HttpReply& reply)
{
	auto parsed = JsonValue::parse(reply.body);
	if (!parsed)
	{
		return std::nullopt;
	}
	return std::move(*parsed);
}

std::string hexOf(const PublicKey& key)
{
	return toHex(key.bytes);
}

std::string hexOf(const Signature& signature)
{
	return toHex(signature);
}

std::string cookiePair(const std::string& set_cookie)
{
	const auto semicolon = set_cookie.find(';');
	return semicolon == std::string::npos
		? set_cookie
		: set_cookie.substr(0, semicolon);
}

std::vector<std::uint8_t> decodeHex(std::string_view text)
{
	std::vector<std::uint8_t> result;
	if (text.size() % 2U != 0)
	{
		return result;
	}
	result.resize(text.size() / 2U);
	for (std::size_t i = 0; i < result.size(); ++i)
	{
		const auto digit = [](char value) -> int {
			if (value >= '0' && value <= '9') return value - '0';
			if (value >= 'a' && value <= 'f') return value - 'a' + 10;
			if (value >= 'A' && value <= 'F') return value - 'A' + 10;
			return -1;
		};
		const int high = digit(text[2U * i]);
		const int low = digit(text[2U * i + 1U]);
		if (high < 0 || low < 0)
		{
			return {};
		}
		result[i] = static_cast<std::uint8_t>((high << 4) | low);
	}
	return result;
}

ValidatorConfig makeApiTestConfig(const std::vector<std::uint16_t>& ports)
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

struct ApiFixture {
	TempDirectory dir;
	std::vector<std::uint16_t> ports;
	ValidatorConfig config;
	SigningKey validator_key;
	SigningKey faucet_key;
	std::unique_ptr<ValidatorNode> node;
	std::unique_ptr<ValidatorApiServer> api;
	std::uint16_t api_port{0};

	static SigningKey generateKey()
	{
		auto key = SigningKey::generate();
		EXPECT_TRUE(key.has_value());
		return std::move(*key);
	}

	explicit ApiFixture(
		std::uint64_t session_ttl = 86400,
		std::uint64_t challenge_ttl = 120)
		: ports(allocateDistinctFreePorts(3))
		, config(makeApiTestConfig(ports))
		, validator_key(generateKey())
		, faucet_key(generateKey())
	{
		EXPECT_TRUE(config.isValid());

		auto created = ValidatorNode::create(
			config,
			validator_key,
			{{0, validator_key.publicKey()}},
			dir.path().string());
		EXPECT_TRUE(created.has_value());
		if (!created)
		{
			return;
		}
		node = std::move(*created);

		const AccountState faucet_state{1000000000000ULL, 0};
		const std::map<PublicKey, AccountState> state{
			{faucet_key.publicKey(), faucet_state}};
		Block genesis{};
		genesis.height = 1;
		genesis.previous_hash = Hash{};
		genesis.timestamp = 100;
		genesis.state_root = computeStateRoot(state);
		genesis.hash = computeBlockHash(genesis);
		const std::array<AccountUpdate, 1> updates{
			AccountUpdate{faucet_key.publicKey(), faucet_state}};
		StateStore store(node->database(), true);
		EXPECT_TRUE(store.commitBlock(genesis, updates).ok());
		const Status start_status = node->start();
		EXPECT_TRUE(start_status.ok()) << start_status.message();

		ValidatorApiOptions options;
		options.host = "127.0.0.1";
		options.port = 0;
		options.network = "testnet";
		options.session_ttl_seconds = session_ttl;
		options.challenge_ttl_seconds = challenge_ttl;
		options.faucet_key = faucet_key;
		auto api_created = ValidatorApiServer::create(*node, std::move(options));
		EXPECT_TRUE(api_created.has_value());
		if (!api_created)
		{
			return;
		}
		api = std::move(*api_created);
		EXPECT_TRUE(api->start().ok());
		api_port = api->boundPort();
	}

	~ApiFixture()
	{
		if (api)
		{
			api->stop();
		}
		if (node)
		{
			node->stop();
		}
	}

	HttpReply registerAccount(const PublicKey& key)
	{
		return httpRequest(
			api_port,
			"POST",
			"/v1/accounts",
			std::string("{\"publicKey\":\"") + hexOf(key) + "\"}",
			{{"X-Catena-Request", "1"}});
	}

	std::string login(const SigningKey& key)
	{
		const auto challenge_reply = httpRequest(
			api_port,
			"POST",
			"/v1/auth/challenge",
			std::string("{\"publicKey\":\"") + hexOf(key.publicKey()) + "\"}",
			{{"X-Catena-Request", "1"}});
		EXPECT_EQ(challenge_reply.status, 200);
		const auto challenge_body = parseJson(challenge_reply);
		EXPECT_TRUE(challenge_body.has_value());
		if (!challenge_body)
		{
			return {};
		}
		const auto* challenge_id = challenge_body->member("challengeId");
		const auto* challenge_hex = challenge_body->member("challenge");
		EXPECT_TRUE(challenge_id != nullptr && challenge_id->isString());
		EXPECT_TRUE(challenge_hex != nullptr && challenge_hex->isString());
		if (challenge_id == nullptr || challenge_hex == nullptr)
		{
			return {};
		}
		const auto challenge_bytes = decodeHex(challenge_hex->stringValue());
		const auto signature = key.sign(std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(challenge_bytes.data()),
			challenge_bytes.size()));
		EXPECT_TRUE(signature.has_value());
		if (!signature)
		{
			return {};
		}
		const std::string body =
			std::string("{\"publicKey\":\"") + hexOf(key.publicKey())
			+ "\",\"challengeId\":\"" + challenge_id->stringValue()
			+ "\",\"signature\":\"" + hexOf(*signature) + "\"}";
		const auto verify_reply = httpRequest(
			api_port,
			"POST",
			"/v1/auth/verify",
			body,
			{{"X-Catena-Request", "1"}});
		EXPECT_EQ(verify_reply.status, 200);
		const auto cookie = verify_reply.headers.find("set-cookie");
		EXPECT_NE(cookie, verify_reply.headers.end());
		return cookie == verify_reply.headers.end()
			? std::string{}
			: cookiePair(cookie->second);
	}

	Transaction makeTransaction(
		const SigningKey& sender,
		const PublicKey& recipient,
		std::uint64_t amount,
		std::uint64_t nonce) const
	{
		Transaction transaction{};
		transaction.sender = sender.publicKey();
		transaction.recipient = recipient;
		transaction.amount = amount;
		transaction.nonce = nonce;
		EXPECT_TRUE(signTransaction(sender, transaction).ok());
		return transaction;
	}

	static std::string transactionBody(
		const Transaction& transaction,
		std::string_view network = "testnet")
	{
		return std::string("{\"version\":1,\"network\":\"") + std::string(network)
			+ "\",\"sender\":\"" + hexOf(transaction.sender)
			+ "\",\"recipient\":\"" + hexOf(transaction.recipient)
			+ "\",\"amount\":\"" + std::to_string(transaction.amount)
			+ "\",\"nonce\":\"" + std::to_string(transaction.nonce)
			+ "\",\"signature\":\"" + hexOf(transaction.signature) + "\"}";
	}

	HttpReply submit(
		const std::string& cookie,
		const Transaction& transaction,
		bool include_csrf = true) const
	{
		std::map<std::string, std::string> headers{
			{"Content-Type", "application/json"},
			{"Cookie", cookie}};
		if (include_csrf)
		{
			headers["X-Catena-Request"] = "1";
		}
		return httpRequest(
			api_port,
			"POST",
			"/v1/transactions",
			transactionBody(transaction),
			std::move(headers));
	}

	HttpReply transactionStatus(const std::string& cookie, const std::string& id) const
	{
		return httpRequest(
			api_port,
			"GET",
			"/v1/transactions/" + id,
			{},
			{{"Cookie", cookie}});
	}

	bool waitForTransactionStatus(
		const std::string& cookie,
		const std::string& id,
		std::string& status,
		int timeout_ms = 4000) const
	{
		const auto deadline = std::chrono::steady_clock::now()
			+ std::chrono::milliseconds(timeout_ms);
		while (std::chrono::steady_clock::now() < deadline)
		{
			const auto reply = transactionStatus(cookie, id);
			if (reply.status == 200)
			{
				const auto body = parseJson(reply);
				if (body)
				{
					const auto* value = body->member("status");
					if (value != nullptr && value->isString())
					{
						status = value->stringValue();
						if (status == "confirmed" || status == "failed")
						{
							return true;
						}
					}
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}
};

} // namespace

TEST(ValidatorApi, RegisterChallengeLoginAndSession)
{
	ApiFixture fixture;
	ASSERT_TRUE(fixture.node != nullptr);
	ASSERT_TRUE(fixture.api != nullptr);
	ASSERT_NE(fixture.api_port, 0);

	auto wallet = SigningKey::generate();
	ASSERT_TRUE(wallet.has_value());
	const PublicKey public_key = wallet->publicKey();

	const auto first_register = fixture.registerAccount(public_key);
	EXPECT_EQ(first_register.status, 201);
	const auto second_register = fixture.registerAccount(public_key);
	EXPECT_EQ(second_register.status, 200);

	const auto no_csrf = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/challenge",
		std::string("{\"publicKey\":\"") + hexOf(public_key) + "\"}");
	EXPECT_EQ(no_csrf.status, 403);

	const auto no_session = httpRequest(fixture.api_port, "GET", "/v1/auth/session");
	EXPECT_EQ(no_session.status, 401);

	const auto cookie = fixture.login(*wallet);
	ASSERT_FALSE(cookie.empty());

	const auto session = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/auth/session",
		{},
		{{"Cookie", cookie}});
	ASSERT_EQ(session.status, 200);
	const auto session_body = parseJson(session);
	ASSERT_TRUE(session_body.has_value());
	const auto* session_key = session_body->member("publicKey");
	ASSERT_TRUE(session_key != nullptr && session_key->isString());
	EXPECT_EQ(session_key->stringValue(), hexOf(public_key));

	const auto account = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(public_key),
		{},
		{{"Cookie", cookie}});
	ASSERT_EQ(account.status, 200);
	const auto account_body = parseJson(account);
	ASSERT_TRUE(account_body.has_value());
	EXPECT_EQ(account_body->member("balance")->stringValue(), "0");
	EXPECT_EQ(account_body->member("nonce")->stringValue(), "0");
	EXPECT_EQ(account_body->member("network")->stringValue(), "testnet");

	const auto balance = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(public_key) + "/balance",
		{},
		{{"Cookie", cookie}});
	ASSERT_EQ(balance.status, 200);
	EXPECT_EQ(parseJson(balance)->member("balance")->stringValue(), "0");

	const auto nonce = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(public_key) + "/nonce",
		{},
		{{"Cookie", cookie}});
	ASSERT_EQ(nonce.status, 200);
	EXPECT_EQ(parseJson(nonce)->member("nonce")->stringValue(), "0");

	auto other = SigningKey::generate();
	ASSERT_TRUE(other.has_value());
	const auto forbidden = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(other->publicKey()),
		{},
		{{"Cookie", cookie}});
	EXPECT_EQ(forbidden.status, 403);

	const auto logout = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/logout",
		"{}",
		{{"Cookie", cookie}, {"X-Catena-Request", "1"}});
	EXPECT_EQ(logout.status, 204);
	const auto after_logout = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/auth/session",
		{},
		{{"Cookie", cookie}});
	EXPECT_EQ(after_logout.status, 401);
}

TEST(ValidatorApi, ChallengeReuseAndSignatureValidation)
{
	ApiFixture fixture;
	auto wallet = SigningKey::generate();
	ASSERT_TRUE(wallet.has_value());
	ASSERT_EQ(fixture.registerAccount(wallet->publicKey()).status, 201);

	auto unregistered = SigningKey::generate();
	ASSERT_TRUE(unregistered.has_value());
	const auto unknown_account = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/challenge",
		std::string("{\"publicKey\":\"") + hexOf(unregistered->publicKey()) + "\"}",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(unknown_account.status, 404);

	const auto challenge_reply = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/challenge",
		std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey()) + "\"}",
		{{"X-Catena-Request", "1"}});
	ASSERT_EQ(challenge_reply.status, 200);
	const auto challenge_body = parseJson(challenge_reply);
	ASSERT_TRUE(challenge_body.has_value());
	const std::string challenge_id = challenge_body->member("challengeId")->stringValue();
	const auto challenge_bytes = decodeHex(
		challenge_body->member("challenge")->stringValue());
	ASSERT_EQ(challenge_bytes.size(), 32U);

	const auto bad_signature = unregistered->sign(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(challenge_bytes.data()),
		challenge_bytes.size()));
	ASSERT_TRUE(bad_signature.has_value());
	const std::string verify_prefix =
		std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey())
		+ "\",\"challengeId\":\"" + challenge_id + "\",\"signature\":\"";
	const auto bad_verify = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/verify",
		verify_prefix + hexOf(*bad_signature) + "\"}",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(bad_verify.status, 401);
	EXPECT_EQ(parseJson(bad_verify)->member("error")->member("code")->stringValue(), "invalid_signature");

	const auto good_signature = wallet->sign(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(challenge_bytes.data()),
		challenge_bytes.size()));
	ASSERT_TRUE(good_signature.has_value());
	const auto reused = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/verify",
		verify_prefix + hexOf(*good_signature) + "\"}",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(reused.status, 401);
	EXPECT_EQ(parseJson(reused)->member("error")->member("code")->stringValue(), "challenge_used");

	const auto unknown_challenge = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/verify",
		std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey())
			+ "\",\"challengeId\":\"deadbeef\",\"signature\":\""
			+ hexOf(*good_signature) + "\"}",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(unknown_challenge.status, 401);
	EXPECT_EQ(
		parseJson(unknown_challenge)->member("error")->member("code")->stringValue(),
		"invalid_challenge");

	const auto malformed = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/accounts",
		"{\"publicKey\":",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(malformed.status, 400);
	EXPECT_EQ(parseJson(malformed)->member("error")->member("code")->stringValue(), "invalid_json");

	const auto unknown_endpoint = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/unknown");
	EXPECT_EQ(unknown_endpoint.status, 404);
}

TEST(ValidatorApi, TransactionLifecycleAndFaucet)
{
	ApiFixture fixture;
	auto wallet = SigningKey::generate();
	auto recipient = SigningKey::generate();
	ASSERT_TRUE(wallet.has_value());
	ASSERT_TRUE(recipient.has_value());
	ASSERT_EQ(fixture.registerAccount(wallet->publicKey()).status, 201);
	ASSERT_EQ(fixture.registerAccount(recipient->publicKey()).status, 201);
	const std::string wallet_cookie = fixture.login(*wallet);
	const std::string recipient_cookie = fixture.login(*recipient);
	ASSERT_FALSE(wallet_cookie.empty());
	ASSERT_FALSE(recipient_cookie.empty());

	const auto faucet_reply = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/dev/faucet",
		"{}",
		{{"Content-Type", "application/json"},
		 {"Cookie", wallet_cookie},
		 {"X-Catena-Request", "1"}});
	ASSERT_EQ(faucet_reply.status, 200);
	const auto faucet_body = parseJson(faucet_reply);
	ASSERT_TRUE(faucet_body.has_value());
	const std::string faucet_tx_id = faucet_body->member("transactionId")->stringValue();
	std::string faucet_status;
	ASSERT_TRUE(fixture.waitForTransactionStatus(
		wallet_cookie,
		faucet_tx_id,
		faucet_status));
	EXPECT_EQ(faucet_status, "confirmed");

	const auto funded_account = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(wallet->publicKey()),
		{},
		{{"Cookie", wallet_cookie}});
	ASSERT_EQ(funded_account.status, 200);
	const auto funded_body = parseJson(funded_account);
	EXPECT_EQ(funded_body->member("balance")->stringValue(), "10000000000");
	EXPECT_EQ(funded_body->member("nonce")->stringValue(), "0");

	const auto transaction = fixture.makeTransaction(
		*wallet,
		recipient->publicKey(),
		500000000ULL,
		0);
	const auto submit_reply = fixture.submit(wallet_cookie, transaction);
	ASSERT_EQ(submit_reply.status, 202);
	const auto submit_body = parseJson(submit_reply);
	ASSERT_TRUE(submit_body.has_value());
	const std::string transaction_id = submit_body->member("transactionId")->stringValue();
	EXPECT_EQ(transaction_id.size(), 64U);
	EXPECT_EQ(submit_body->member("status")->stringValue(), "pending");

	std::string status;
	ASSERT_TRUE(fixture.waitForTransactionStatus(
		wallet_cookie,
		transaction_id,
		status));
	EXPECT_EQ(status, "confirmed");
	const auto confirmed_reply = fixture.transactionStatus(wallet_cookie, transaction_id);
	const auto confirmed_body = parseJson(confirmed_reply);
	ASSERT_TRUE(confirmed_body.has_value());
	EXPECT_EQ(confirmed_body->member("status")->stringValue(), "confirmed");
	const auto* block_height = confirmed_body->member("blockHeight");
	ASSERT_TRUE(block_height != nullptr && block_height->isNumber());
	EXPECT_GE(std::stoull(block_height->numberRaw()), 3ULL);

	const auto duplicate_reply = fixture.submit(wallet_cookie, transaction);
	EXPECT_EQ(duplicate_reply.status, 200);
	const auto duplicate_body = parseJson(duplicate_reply);
	EXPECT_EQ(
		duplicate_body->member("transactionId")->stringValue(),
		transaction_id);
	EXPECT_EQ(duplicate_body->member("status")->stringValue(), "confirmed");

	const auto sender_account = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(wallet->publicKey()),
		{},
		{{"Cookie", wallet_cookie}});
	ASSERT_EQ(sender_account.status, 200);
	const auto sender_body = parseJson(sender_account);
	EXPECT_EQ(sender_body->member("balance")->stringValue(), "9500000000");
	EXPECT_EQ(sender_body->member("nonce")->stringValue(), "1");

	const auto recipient_account = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/accounts/" + hexOf(recipient->publicKey()),
		{},
		{{"Cookie", recipient_cookie}});
	ASSERT_EQ(recipient_account.status, 200);
	const auto recipient_body = parseJson(recipient_account);
	EXPECT_EQ(recipient_body->member("balance")->stringValue(), "500000000");
	EXPECT_EQ(recipient_body->member("nonce")->stringValue(), "0");

	const auto stale = fixture.makeTransaction(
		*wallet,
		recipient->publicKey(),
		100000000ULL,
		0);
	const auto stale_reply = fixture.submit(wallet_cookie, stale);
	EXPECT_EQ(stale_reply.status, 409);
	const auto stale_body = parseJson(stale_reply);
	EXPECT_EQ(stale_body->member("error")->member("code")->stringValue(), "stale_nonce");
	EXPECT_EQ(stale_body->member("currentNonce")->stringValue(), "1");

	const auto poor = fixture.makeTransaction(
		*wallet,
		recipient->publicKey(),
		9500000001ULL,
		1);
	const auto poor_reply = fixture.submit(wallet_cookie, poor);
	EXPECT_EQ(poor_reply.status, 422);
	EXPECT_EQ(
		parseJson(poor_reply)->member("error")->member("code")->stringValue(),
		"insufficient_funds");

	auto bad_signature = fixture.makeTransaction(
		*wallet,
		recipient->publicKey(),
		100ULL,
		1);
	bad_signature.signature[0] ^= 0xFFU;
	const auto bad_signature_reply = fixture.submit(wallet_cookie, bad_signature);
	EXPECT_EQ(bad_signature_reply.status, 400);
	EXPECT_EQ(
		parseJson(bad_signature_reply)->member("error")->member("code")->stringValue(),
		"invalid_signature");

	const auto no_csrf = fixture.submit(wallet_cookie, transaction, false);
	EXPECT_EQ(no_csrf.status, 403);
	EXPECT_EQ(
		parseJson(no_csrf)->member("error")->member("code")->stringValue(),
		"csrf_header_missing");

	const auto unauthenticated = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/transactions",
		ApiFixture::transactionBody(transaction),
		{{"Content-Type", "application/json"}, {"X-Catena-Request", "1"}});
	EXPECT_EQ(unauthenticated.status, 401);

	const auto wrong_network = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/transactions",
		ApiFixture::transactionBody(transaction, "mainnet"),
		{{"Content-Type", "application/json"},
		 {"Cookie", wallet_cookie},
		 {"X-Catena-Request", "1"}});
	EXPECT_EQ(wrong_network.status, 400);
	EXPECT_EQ(
		parseJson(wrong_network)->member("error")->member("code")->stringValue(),
		"network_mismatch");

	Transaction zero_recipient = fixture.makeTransaction(
		*wallet,
		recipient->publicKey(),
		100ULL,
		1);
	zero_recipient.recipient = PublicKey{};
	EXPECT_TRUE(signTransaction(*wallet, zero_recipient).ok());
	const auto zero_reply = fixture.submit(wallet_cookie, zero_recipient);
	EXPECT_EQ(zero_reply.status, 400);
	EXPECT_EQ(
		parseJson(zero_reply)->member("error")->member("code")->stringValue(),
		"invalid_public_key");

	const auto network_status = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/network/status");
	ASSERT_EQ(network_status.status, 200);
	const auto network_body = parseJson(network_status);
	EXPECT_EQ(network_body->member("network")->stringValue(), "testnet");
	EXPECT_TRUE(network_body->member("running")->boolValue());
	EXPECT_GE(
		std::stoull(network_body->member("latestBlockHeight")->numberRaw()),
		3ULL);
}

TEST(ValidatorApi, ChallengeAndSessionExpiryAndOptionBounds)
{
	ApiFixture fixture(/*session_ttl*/ 2, /*challenge_ttl*/ 2);
	auto wallet = SigningKey::generate();
	ASSERT_TRUE(wallet.has_value());
	ASSERT_EQ(fixture.registerAccount(wallet->publicKey()).status, 201);

	const auto challenge_reply = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/challenge",
		std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey()) + "\"}",
		{{"X-Catena-Request", "1"}});
	ASSERT_EQ(challenge_reply.status, 200);
	const auto challenge_body = parseJson(challenge_reply);
	const std::string challenge_id = challenge_body->member("challengeId")->stringValue();
	const auto challenge_bytes = decodeHex(
		challenge_body->member("challenge")->stringValue());
	const auto signature = wallet->sign(std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(challenge_bytes.data()),
		challenge_bytes.size()));
	ASSERT_TRUE(signature.has_value());
	std::this_thread::sleep_for(std::chrono::milliseconds(2200));
	const auto expired_challenge = httpRequest(
		fixture.api_port,
		"POST",
		"/v1/auth/verify",
		std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey())
			+ "\",\"challengeId\":\"" + challenge_id
			+ "\",\"signature\":\"" + hexOf(*signature) + "\"}",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(expired_challenge.status, 401);
	EXPECT_EQ(
		parseJson(expired_challenge)->member("error")->member("code")->stringValue(),
		"challenge_expired");

	const std::string cookie = fixture.login(*wallet);
	ASSERT_FALSE(cookie.empty());
	const auto active_session = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/auth/session",
		{},
		{{"Cookie", cookie}});
	EXPECT_EQ(active_session.status, 200);
	std::this_thread::sleep_for(std::chrono::milliseconds(2200));
	const auto expired_session = httpRequest(
		fixture.api_port,
		"GET",
		"/v1/auth/session",
		{},
		{{"Cookie", cookie}});
	EXPECT_EQ(expired_session.status, 401);

	ValidatorApiOptions invalid_session;
	invalid_session.session_ttl_seconds = 90000;
	EXPECT_FALSE(ValidatorApiServer::create(*fixture.node, invalid_session).has_value());
	ValidatorApiOptions invalid_challenge;
	invalid_challenge.challenge_ttl_seconds = 601;
	EXPECT_FALSE(ValidatorApiServer::create(*fixture.node, invalid_challenge).has_value());
}

TEST(ValidatorApi, RestartRecoversGenesisAndRegistration)
{
	TempDirectory dir;
	const auto ports = allocateDistinctFreePorts(3);
	ASSERT_EQ(ports.size(), 3U);
	const ValidatorConfig config = makeApiTestConfig(ports);
	ASSERT_TRUE(config.isValid());

	auto validator_key = SigningKey::generate();
	auto faucet_key = SigningKey::generate();
	auto wallet = SigningKey::generate();
	ASSERT_TRUE(validator_key.has_value());
	ASSERT_TRUE(faucet_key.has_value());
	ASSERT_TRUE(wallet.has_value());

	const auto createAndStartNode = [&]() -> std::unique_ptr<ValidatorNode> {
		auto created = ValidatorNode::create(
			config,
			*validator_key,
			{{0, validator_key->publicKey()}},
			dir.path().string());
		EXPECT_TRUE(created.has_value());
		if (!created)
		{
			return nullptr;
		}
		auto node = std::move(*created);
		BlockStore blocks(node->database(), true);
		const auto latest = blocks.getLatestHeight();
		if (!latest && latest.error().code() == ErrorCode::not_found)
		{
			const AccountState faucet_state{1000000000000ULL, 0};
			const std::map<PublicKey, AccountState> state{
				{faucet_key->publicKey(), faucet_state}};
			Block genesis{};
			genesis.height = 1;
			genesis.previous_hash = Hash{};
			genesis.timestamp = 100;
			genesis.state_root = computeStateRoot(state);
			genesis.hash = computeBlockHash(genesis);
			const std::array<AccountUpdate, 1> updates{
				AccountUpdate{faucet_key->publicKey(), faucet_state}};
			StateStore store(node->database(), true);
			EXPECT_TRUE(store.commitBlock(genesis, updates).ok());
		}
		const Status started = node->start();
		EXPECT_TRUE(started.ok()) << started.message();
		return node;
	};

	{
		auto node = createAndStartNode();
		ASSERT_TRUE(node != nullptr);
		ValidatorApiOptions options;
		options.port = 0;
		options.faucet_key = *faucet_key;
		auto api = ValidatorApiServer::create(*node, std::move(options));
		ASSERT_TRUE(api.has_value());
		ASSERT_TRUE((*api)->start().ok());
		const auto registered = httpRequest(
			(*api)->boundPort(),
			"POST",
			"/v1/accounts",
			std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey()) + "\"}",
			{{"X-Catena-Request", "1"}});
		EXPECT_EQ(registered.status, 201);
		(*api)->stop();
		node->stop();
	}

	auto restarted = createAndStartNode();
	ASSERT_TRUE(restarted != nullptr);
	ValidatorApiOptions options;
	options.port = 0;
	options.faucet_key = *faucet_key;
	auto api = ValidatorApiServer::create(*restarted, std::move(options));
	ASSERT_TRUE(api.has_value());
	ASSERT_TRUE((*api)->start().ok());
	const std::uint16_t port = (*api)->boundPort();

	const auto status = httpRequest(port, "GET", "/v1/network/status");
	ASSERT_EQ(status.status, 200);
	const auto status_body = parseJson(status);
	ASSERT_TRUE(status_body.has_value());
	EXPECT_EQ(status_body->member("latestBlockHeight")->numberRaw(), "1");

	const auto challenge = httpRequest(
		port,
		"POST",
		"/v1/auth/challenge",
		std::string("{\"publicKey\":\"") + hexOf(wallet->publicKey()) + "\"}",
		{{"X-Catena-Request", "1"}});
	EXPECT_EQ(challenge.status, 200);

	(*api)->stop();
	restarted->stop();
}
