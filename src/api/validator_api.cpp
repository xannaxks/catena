#include "api/validator_api.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/rand.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "api/http_server.hpp"
#include "api/json.hpp"
#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/status.hpp"
#include "validator/core/transaction.hpp"
#include "validator/core/types.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/storage/serialization/codec.hpp"
#include "validator/storage/state_store.hpp"
#include "validator/validator_node.hpp"
#include "validator/worker/framing.hpp"

namespace catena::api {

namespace {

using validator::AccountState;
using validator::ErrorCode;
using validator::Hash;
using validator::PublicKey;
using validator::Signature;
using validator::SigningKey;
using validator::Status;
using validator::Transaction;
using validator::ValidatorNode;

constexpr std::size_t kChallengeIdBytes = 16;
constexpr std::size_t kChallengeBytes = 32;
constexpr std::size_t kSessionTokenBytes = 32;
constexpr std::string_view kRegistrationPrefix = "accountreg:";
constexpr std::string_view kSessionCookieName = "catena_session";

std::uint64_t nowSeconds()
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch())
			.count());
}

std::span<const std::byte> asBytes(std::string_view value)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(value.data()),
		value.size());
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

bool decodeHexFixed(std::string_view text, std::size_t expected_bytes, std::uint8_t* out)
{
	if (text.size() != expected_bytes * 2U)
	{
		return false;
	}
	for (std::size_t i = 0; i < expected_bytes; ++i)
	{
		const int high = hexNibble(text[2U * i]);
		const int low = hexNibble(text[2U * i + 1U]);
		if (high < 0 || low < 0)
		{
			return false;
		}
		out[i] = static_cast<std::uint8_t>((high << 4) | low);
	}
	return true;
}

bool parsePublicKey(std::string_view text, PublicKey& key)
{
	PublicKey parsed{};
	if (!decodeHexFixed(text, validator::kPublicKeySize, parsed.bytes.data()))
	{
		return false;
	}
	if (parsed.isZero())
	{
		return false;
	}
	key = parsed;
	return true;
}

bool parseSignature(std::string_view text, Signature& signature)
{
	return decodeHexFixed(text, validator::kSignatureSize, signature.data());
}

bool parseHash(std::string_view text, Hash& hash)
{
	return decodeHexFixed(text, validator::kHashSize, hash.bytes.data());
}

bool parseUint64(std::string_view text, std::uint64_t& value)
{
	if (text.empty())
	{
		return false;
	}
	std::uint64_t parsed = 0;
	const auto* begin = text.data();
	const auto* end = text.data() + text.size();
	const auto result = std::from_chars(begin, end, parsed, 10);
	if (result.ec != std::errc{} || result.ptr != end)
	{
		return false;
	}
	value = parsed;
	return true;
}

std::string toHexString(const PublicKey& key)
{
	return validator::toHex(key.bytes);
}

std::string registrationKey(const PublicKey& key)
{
	std::string result(kRegistrationPrefix);
	result.append(
		reinterpret_cast<const char*>(key.bytes.data()),
		key.bytes.size());
	return result;
}

bool randomBytes(std::size_t count, std::vector<std::uint8_t>& out)
{
	out.resize(count);
	return RAND_bytes(out.data(), static_cast<int>(out.size())) == 1;
}

std::string randomHex(std::size_t bytes)
{
	std::vector<std::uint8_t> buffer;
	if (!randomBytes(bytes, buffer))
	{
		return {};
	}
	return validator::toHex(buffer);
}

std::string_view trimView(std::string_view value)
{
	while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
	{
		value.remove_prefix(1);
	}
	while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
	{
		value.remove_suffix(1);
	}
	return value;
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

struct Challenge {
	PublicKey public_key{};
	std::vector<std::uint8_t> challenge;
	std::uint64_t expires_at{0};
	bool used{false};
};

struct Session {
	PublicKey public_key{};
	std::uint64_t expires_at{0};
};

struct TransactionRecord {
	Hash id{};
	PublicKey sender{};
	PublicKey recipient{};
	PublicKey owner{};
	std::uint64_t amount{0};
	std::uint64_t nonce{0};
	std::uint64_t submitted_at{0};
};

bool sendAll(int fd, std::span<const std::byte> data)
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

bool readExact(int fd, std::span<std::byte> destination, int timeout_ms)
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

} // namespace

struct ValidatorApiServer::Impl {
	ValidatorNode& node_;
	ValidatorApiOptions options_;
	std::unique_ptr<HttpServer> server_;

	std::mutex mutex_;
	std::unordered_map<std::string, Challenge> challenges_;
	std::unordered_map<std::string, Session> sessions_;
	std::unordered_map<std::string, TransactionRecord> transactions_;

	std::mutex faucet_mutex_;
	std::uint64_t faucet_next_nonce_{0};
	bool faucet_nonce_initialized_{false};

	Impl(ValidatorNode& node, ValidatorApiOptions options)
		: node_(node)
		, options_(std::move(options))
	{
	}

	HttpResponse jsonResponse(
		int status,
		std::map<std::string, JsonValue> members) const
	{
		HttpResponse response;
		response.status = status;
		response.body = JsonValue::makeObject(std::move(members)).dump();
		return response;
	}

	HttpResponse errorResponse(
		int status,
		std::string code,
		std::string message,
		std::map<std::string, JsonValue> extra = {}) const
	{
		std::map<std::string, JsonValue> error{
			{"code", JsonValue::makeString(std::move(code))},
			{"message", JsonValue::makeString(std::move(message))},
		};
		std::map<std::string, JsonValue> root{
			{"error", JsonValue::makeObject(std::move(error))},
		};
		for (auto& [key, value] : extra)
		{
			root.emplace(std::move(key), std::move(value));
		}
		return jsonResponse(status, std::move(root));
	}

	bool originAllowed(const HttpRequest& request) const
	{
		const auto* origin = request.header("origin");
		if (origin == nullptr || origin->empty())
		{
			return true;
		}
		return std::find(
				   options_.allowed_origins.begin(),
				   options_.allowed_origins.end(),
				   *origin)
			!= options_.allowed_origins.end();
	}

	void addCorsHeaders(const HttpRequest& request, HttpResponse& response) const
	{
		const auto* origin = request.header("origin");
		if (origin == nullptr || origin->empty())
		{
			return;
		}
		if (std::find(
				options_.allowed_origins.begin(),
				options_.allowed_origins.end(),
				*origin)
			== options_.allowed_origins.end())
		{
			return;
		}
		response.headers["Access-Control-Allow-Origin"] = *origin;
		response.headers["Vary"] = "Origin";
		response.headers["Access-Control-Allow-Credentials"] = "true";
	}

	void cleanupExpiredLocked(std::uint64_t now)
	{
		for (auto it = challenges_.begin(); it != challenges_.end();)
		{
			if (it->second.expires_at <= now)
			{
				it = challenges_.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = sessions_.begin(); it != sessions_.end();)
		{
			if (it->second.expires_at <= now)
			{
				it = sessions_.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	std::optional<std::string> extractToken(const HttpRequest& request) const
	{
		if (const auto* cookie = request.header("cookie"))
		{
			std::string_view text = *cookie;
			while (!text.empty())
			{
				const auto separator = text.find(';');
				const std::string_view part = separator == std::string_view::npos
					? text
					: text.substr(0, separator);
				const auto equals = part.find('=');
				if (equals != std::string_view::npos)
				{
					const std::string_view name = trimView(part.substr(0, equals));
					const std::string_view value = trimView(part.substr(equals + 1U));
					if (name == kSessionCookieName && !value.empty())
					{
						return std::string(value);
					}
				}
				if (separator == std::string_view::npos)
				{
					break;
				}
				text.remove_prefix(separator + 1U);
			}
		}
		if (const auto* authorization = request.header("authorization"))
		{
			const std::string lowered = lowerCopy(*authorization);
			if (lowered.starts_with("bearer "))
			{
				const std::string_view token = trimView(
					std::string_view(*authorization).substr(7U));
				if (!token.empty())
				{
					return std::string(token);
				}
			}
		}
		return std::nullopt;
	}

	std::optional<Session> authenticate(const HttpRequest& request)
	{
		const auto token = extractToken(request);
		if (!token)
		{
			return std::nullopt;
		}
		const std::uint64_t now = nowSeconds();
		std::lock_guard lock(mutex_);
		cleanupExpiredLocked(now);
		const auto it = sessions_.find(*token);
		if (it == sessions_.end() || it->second.expires_at <= now)
		{
			return std::nullopt;
		}
		return it->second;
	}

	bool isRegistered(const PublicKey& key) const
	{
		const std::string storage_key = registrationKey(key);
		const auto exists = node_.database().exists(
			validator::ColumnFamilyId::metadata,
			asBytes(storage_key));
		return exists.has_value() && *exists;
	}

	std::optional<AccountState> loadAccount(const PublicKey& key) const
	{
		validator::StateStore store(node_.database(), false);
		auto state = store.getAccount(key);
		if (!state)
		{
			return std::nullopt;
		}
		return *state;
	}

	HttpResponse accountResponse(
		int status,
		const PublicKey& key,
		const AccountState& state) const
	{
		std::map<std::string, JsonValue> members{
			{"publicKey", JsonValue::makeString(toHexString(key))},
			{"balance", JsonValue::makeString(std::to_string(state.balance))},
			{"nonce", JsonValue::makeString(std::to_string(state.nonce))},
			{"network", JsonValue::makeString(options_.network)},
		};
		return jsonResponse(status, std::move(members));
	}

	JsonValue accountJson(const PublicKey& key, const AccountState& state) const
	{
		std::map<std::string, JsonValue> members{
			{"publicKey", JsonValue::makeString(toHexString(key))},
			{"balance", JsonValue::makeString(std::to_string(state.balance))},
			{"nonce", JsonValue::makeString(std::to_string(state.nonce))},
			{"network", JsonValue::makeString(options_.network)},
		};
		return JsonValue::makeObject(std::move(members));
	}

	std::optional<JsonValue> parseBody(
		const HttpRequest& request,
		HttpResponse& error) const
	{
		if (const auto* content_type = request.header("content-type"))
		{
			if (!lowerCopy(*content_type).starts_with("application/json"))
			{
				error = errorResponse(
					415,
					"unsupported_media_type",
					"Content-Type must be application/json");
				return std::nullopt;
			}
		}
		auto parsed = JsonValue::parse(request.body);
		if (!parsed || !parsed->isObject())
		{
			error = errorResponse(
				400,
				"invalid_json",
				"request body must be a JSON object");
			return std::nullopt;
		}
		return std::move(*parsed);
	}

	Status submitToWorker(std::span<const std::byte> serialized) const
	{
		if (!node_.running())
		{
			return Status::error(ErrorCode::invalid_state, "validator is not running");
		}
		const std::uint16_t port = node_.worker().clientPort();
		if (port == 0)
		{
			return Status::error(ErrorCode::invalid_state, "validator client port is not bound");
		}

		const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0)
		{
			return Status::error(
				ErrorCode::io_error,
				std::string("failed to create validator client socket: ")
					+ std::strerror(errno));
		}
		timeval timeout{};
		timeout.tv_sec = 2;
		(void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
		(void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = htons(port);
		if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
		{
			const int error = errno;
			::close(fd);
			return Status::error(
				ErrorCode::connection_error,
				std::string("failed to connect to validator ingress: ")
					+ std::strerror(error));
		}

		const auto frame = validator::encodeClientTransactionFrame(serialized);
		const bool sent = sendAll(fd, frame);
		std::array<std::byte, validator::kClientAckFrameSize> ack{};
		const bool received = sent && readExact(fd, ack, 2000);
		::close(fd);
		if (!sent)
		{
			return Status::error(ErrorCode::io_error, "failed to send transaction to validator");
		}
		if (!received)
		{
			return Status::error(ErrorCode::timeout, "timed out waiting for validator ACK");
		}
		const auto status = validator::decodeClientAckFrame(ack);
		if (!status || *status != validator::ClientAckStatus::accepted)
		{
			return Status::error(
				ErrorCode::protocol_error,
				"validator rejected transaction frame");
		}
		return Status::success();
	}

	std::string sessionCookie(const std::string& token) const
	{
		std::string cookie = std::string(kSessionCookieName) + "=" + token
			+ "; HttpOnly; SameSite=Strict; Path=/; Max-Age="
			+ std::to_string(options_.session_ttl_seconds);
		if (options_.secure_cookies)
		{
			cookie.append("; Secure");
		}
		return cookie;
	}

	std::string clearSessionCookie() const
	{
		std::string cookie = std::string(kSessionCookieName)
			+ "=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0";
		if (options_.secure_cookies)
		{
			cookie.append("; Secure");
		}
		return cookie;
	}

	HttpResponse handleRegister(const HttpRequest& request)
	{
		HttpResponse error;
		const auto body = parseBody(request, error);
		if (!body)
		{
			return error;
		}
		const auto* public_key_value = body->member("publicKey");
		if (public_key_value == nullptr || !public_key_value->isString())
		{
			return errorResponse(400, "invalid_request", "publicKey is required");
		}
		PublicKey public_key{};
		if (!parsePublicKey(public_key_value->stringValue(), public_key))
		{
			return errorResponse(
				400,
				"invalid_public_key",
				"publicKey must be a non-zero 32-byte hex value");
		}

		const std::string storage_key = registrationKey(public_key);
		const auto key_bytes = asBytes(storage_key);
		auto exists = node_.database().exists(
			validator::ColumnFamilyId::metadata,
			key_bytes);
		if (!exists)
		{
			return errorResponse(500, "storage_error", "failed to check account registration");
		}
		bool created = false;
		if (!*exists)
		{
			const char value = '1';
			const Status put = node_.database().put(
				validator::ColumnFamilyId::metadata,
				key_bytes,
				std::span<const std::byte>(
					reinterpret_cast<const std::byte*>(&value),
					1U),
				true);
			if (!put)
			{
				return errorResponse(500, "storage_error", "failed to register account");
			}
			created = true;
		}
		const auto state = loadAccount(public_key);
		if (!state)
		{
			return errorResponse(500, "storage_error", "failed to load account state");
		}
		return accountResponse(created ? 201 : 200, public_key, *state);
	}

	HttpResponse handleChallenge(const HttpRequest& request)
	{
		HttpResponse error;
		const auto body = parseBody(request, error);
		if (!body)
		{
			return error;
		}
		const auto* public_key_value = body->member("publicKey");
		if (public_key_value == nullptr || !public_key_value->isString())
		{
			return errorResponse(400, "invalid_request", "publicKey is required");
		}
		PublicKey public_key{};
		if (!parsePublicKey(public_key_value->stringValue(), public_key))
		{
			return errorResponse(
				400,
				"invalid_public_key",
				"publicKey must be a non-zero 32-byte hex value");
		}
		if (!isRegistered(public_key))
		{
			return errorResponse(404, "account_not_found", "account is not registered");
		}

		std::vector<std::uint8_t> challenge_bytes;
		if (!randomBytes(kChallengeBytes, challenge_bytes))
		{
			return errorResponse(500, "random_error", "failed to generate challenge");
		}
		const std::string challenge_id = randomHex(kChallengeIdBytes);
		if (challenge_id.empty())
		{
			return errorResponse(500, "random_error", "failed to generate challenge id");
		}
		const std::uint64_t expires_at = nowSeconds() + options_.challenge_ttl_seconds;
		{
			const std::uint64_t now = nowSeconds();
			std::lock_guard lock(mutex_);
			cleanupExpiredLocked(now);
			challenges_[challenge_id] = Challenge{
				public_key,
				challenge_bytes,
				expires_at,
				false};
		}
		std::map<std::string, JsonValue> members{
			{"challengeId", JsonValue::makeString(challenge_id)},
			{"challenge", JsonValue::makeString(validator::toHex(challenge_bytes))},
			{"expiresAt", JsonValue::makeNumber(std::to_string(expires_at))},
		};
		return jsonResponse(200, std::move(members));
	}

	HttpResponse handleVerify(const HttpRequest& request)
	{
		HttpResponse error;
		const auto body = parseBody(request, error);
		if (!body)
		{
			return error;
		}
		const auto* public_key_value = body->member("publicKey");
		const auto* challenge_id_value = body->member("challengeId");
		const auto* signature_value = body->member("signature");
		if (public_key_value == nullptr || !public_key_value->isString()
			|| challenge_id_value == nullptr || !challenge_id_value->isString()
			|| signature_value == nullptr || !signature_value->isString())
		{
			return errorResponse(
				400,
				"invalid_request",
				"publicKey, challengeId, and signature are required");
		}
		PublicKey public_key{};
		Signature signature{};
		if (!parsePublicKey(public_key_value->stringValue(), public_key))
		{
			return errorResponse(
				400,
				"invalid_public_key",
				"publicKey must be a non-zero 32-byte hex value");
		}
		if (!parseSignature(signature_value->stringValue(), signature))
		{
			return errorResponse(
				400,
				"invalid_signature",
				"signature must be a 64-byte hex value");
		}
		const std::string& challenge_id = challenge_id_value->stringValue();

		std::vector<std::uint8_t> challenge_bytes;
		{
			const std::uint64_t now = nowSeconds();
			std::lock_guard lock(mutex_);
			const auto it = challenges_.find(challenge_id);
			if (it == challenges_.end())
			{
				return errorResponse(401, "invalid_challenge", "challenge is unknown");
			}
			if (it->second.used)
			{
				return errorResponse(401, "challenge_used", "challenge has already been used");
			}
			if (it->second.expires_at <= now)
			{
				return errorResponse(401, "challenge_expired", "challenge has expired");
			}
			if (!(it->second.public_key == public_key))
			{
				return errorResponse(401, "invalid_challenge", "challenge does not match public key");
			}
			challenge_bytes = it->second.challenge;
			it->second.used = true;
		}

		const Status verified = validator::verifySignature(
			public_key,
			std::span<const std::byte>(
				reinterpret_cast<const std::byte*>(challenge_bytes.data()),
				challenge_bytes.size()),
			signature);
		if (!verified.ok())
		{
			return errorResponse(401, "invalid_signature", "challenge signature is invalid");
		}

		const std::string token = randomHex(kSessionTokenBytes);
		if (token.empty())
		{
			return errorResponse(500, "random_error", "failed to generate session token");
		}
		const std::uint64_t expires_at = nowSeconds() + options_.session_ttl_seconds;
		{
			std::lock_guard lock(mutex_);
			sessions_[token] = Session{public_key, expires_at};
		}
		const auto state = loadAccount(public_key);
		if (!state)
		{
			return errorResponse(500, "storage_error", "failed to load account state");
		}
		std::map<std::string, JsonValue> members{
			{"publicKey", JsonValue::makeString(toHexString(public_key))},
			{"expiresAt", JsonValue::makeNumber(std::to_string(expires_at))},
			{"account", accountJson(public_key, *state)},
		};
		HttpResponse response = jsonResponse(200, std::move(members));
		response.headers["Set-Cookie"] = sessionCookie(token);
		return response;
	}

	HttpResponse handleSession(const HttpRequest& request)
	{
		const auto session = authenticate(request);
		if (!session)
		{
			return errorResponse(401, "session_invalid", "session is missing or expired");
		}
		const auto state = loadAccount(session->public_key);
		if (!state)
		{
			return errorResponse(500, "storage_error", "failed to load account state");
		}
		std::map<std::string, JsonValue> members{
			{"publicKey", JsonValue::makeString(toHexString(session->public_key))},
			{"expiresAt", JsonValue::makeNumber(std::to_string(session->expires_at))},
			{"account", accountJson(session->public_key, *state)},
		};
		return jsonResponse(200, std::move(members));
	}

	HttpResponse handleLogout(const HttpRequest& request)
	{
		const auto token = extractToken(request);
		if (token)
		{
			std::lock_guard lock(mutex_);
			sessions_.erase(*token);
		}
		HttpResponse response;
		response.status = 204;
		response.headers["Set-Cookie"] = clearSessionCookie();
		return response;
	}

	HttpResponse handleAccountGet(const HttpRequest& request)
	{
		constexpr std::string_view prefix = "/v1/accounts/";
		const std::string_view rest = std::string_view(request.path).substr(prefix.size());
		std::string_view public_key_text = rest;
		std::string_view action;
		const auto slash = rest.find('/');
		if (slash != std::string_view::npos)
		{
			public_key_text = rest.substr(0, slash);
			action = rest.substr(slash + 1U);
		}
		PublicKey public_key{};
		if (!parsePublicKey(public_key_text, public_key))
		{
			return errorResponse(
				400,
				"invalid_public_key",
				"publicKey must be a non-zero 32-byte hex value");
		}
		const auto session = authenticate(request);
		if (!session)
		{
			return errorResponse(401, "session_invalid", "session is missing or expired");
		}
		if (!(session->public_key == public_key))
		{
			return errorResponse(403, "forbidden", "session does not own this account");
		}
		if (!isRegistered(public_key))
		{
			return errorResponse(404, "account_not_found", "account is not registered");
		}
		const auto state = loadAccount(public_key);
		if (!state)
		{
			return errorResponse(500, "storage_error", "failed to load account state");
		}
		if (action.empty())
		{
			return accountResponse(200, public_key, *state);
		}
		if (action == "balance")
		{
			std::map<std::string, JsonValue> members{
				{"balance", JsonValue::makeString(std::to_string(state->balance))},
			};
			return jsonResponse(200, std::move(members));
		}
		if (action == "nonce")
		{
			std::map<std::string, JsonValue> members{
				{"nonce", JsonValue::makeString(std::to_string(state->nonce))},
			};
			return jsonResponse(200, std::move(members));
		}
		return errorResponse(404, "not_found", "endpoint not found");
	}

	HttpResponse handleNetworkStatus() const
	{
		std::map<std::string, JsonValue> members{
			{"network", JsonValue::makeString(options_.network)},
			{"validatorId", JsonValue::makeNumber(
							   std::to_string(node_.config().network.validator_id))},
			{"running", JsonValue::makeBool(node_.running())},
		};
		validator::BlockStore blocks(node_.database(), false);
		auto height = blocks.getLatestHeight();
		if (height)
		{
			members.emplace(
				"latestBlockHeight",
				JsonValue::makeNumber(std::to_string(*height)));
			const auto hash = blocks.getLatestHash();
			if (!hash)
			{
				return errorResponse(500, "storage_error", "failed to load latest block hash");
			}
			members.emplace(
				"latestBlockHash",
				JsonValue::makeString(validator::toHex(hash->bytes)));
		}
		else if (height.error().code() == ErrorCode::not_found)
		{
			members.emplace("latestBlockHeight", JsonValue::makeNull());
			members.emplace("latestBlockHash", JsonValue::makeNull());
		}
		else
		{
			return errorResponse(500, "storage_error", "failed to load latest block height");
		}
		return jsonResponse(200, std::move(members));
	}

	HttpResponse transactionStatusResponse(
		const std::string& id_hex,
		const Hash& id,
		bool known) const
	{
		validator::StateStore store(node_.database(), false);
		const auto outcome = store.getTransactionOutcome(id);
		if (outcome)
		{
			std::map<std::string, JsonValue> members{
				{"transactionId", JsonValue::makeString(id_hex)},
				{"status", JsonValue::makeString(outcome->applied ? "confirmed" : "failed")},
				{"blockHeight", JsonValue::makeNumber(std::to_string(outcome->block_height))},
			};
			if (!outcome->applied)
			{
				members.emplace("reason", JsonValue::makeString("rejected_by_execution"));
			}
			return jsonResponse(200, std::move(members));
		}
		if (outcome.error().code() != ErrorCode::not_found)
		{
			return errorResponse(500, "storage_error", "failed to load transaction outcome");
		}
		if (known)
		{
			std::map<std::string, JsonValue> members{
				{"transactionId", JsonValue::makeString(id_hex)},
				{"status", JsonValue::makeString("pending")},
			};
			return jsonResponse(200, std::move(members));
		}
		return errorResponse(404, "transaction_not_found", "transaction not found");
	}

	HttpResponse handleSubmitTransaction(const HttpRequest& request)
	{
		const auto session = authenticate(request);
		if (!session)
		{
			return errorResponse(401, "session_invalid", "session is missing or expired");
		}
		HttpResponse error;
		const auto body = parseBody(request, error);
		if (!body)
		{
			return error;
		}

		const auto* version_value = body->member("version");
		if (version_value == nullptr
			|| (!version_value->isNumber() && !version_value->isString()))
		{
			return errorResponse(400, "invalid_request", "version is required");
		}
		const std::string& version_text = version_value->isNumber()
			? version_value->numberRaw()
			: version_value->stringValue();
		if (version_text != "1")
		{
			return errorResponse(400, "unsupported_version", "only transaction version 1 is supported");
		}

		const auto* network_value = body->member("network");
		if (network_value == nullptr || !network_value->isString())
		{
			return errorResponse(400, "invalid_request", "network is required");
		}
		if (network_value->stringValue() != options_.network)
		{
			return errorResponse(400, "network_mismatch", "transaction network does not match this validator");
		}

		const auto* sender_value = body->member("sender");
		const auto* recipient_value = body->member("recipient");
		const auto* amount_value = body->member("amount");
		const auto* nonce_value = body->member("nonce");
		const auto* signature_value = body->member("signature");
		if (sender_value == nullptr || !sender_value->isString()
			|| recipient_value == nullptr || !recipient_value->isString()
			|| amount_value == nullptr || !amount_value->isString()
			|| nonce_value == nullptr || !nonce_value->isString()
			|| signature_value == nullptr || !signature_value->isString())
		{
			return errorResponse(
				400,
				"invalid_request",
				"sender, recipient, amount, nonce, and signature are required strings");
		}

		Transaction transaction{};
		if (!parsePublicKey(sender_value->stringValue(), transaction.sender)
			|| !parsePublicKey(recipient_value->stringValue(), transaction.recipient))
		{
			return errorResponse(
				400,
				"invalid_public_key",
				"sender and recipient must be non-zero 32-byte hex values");
		}
		if (!(transaction.sender == session->public_key))
		{
			return errorResponse(403, "sender_mismatch", "sender does not match authenticated session");
		}
		if (!parseUint64(amount_value->stringValue(), transaction.amount))
		{
			return errorResponse(400, "invalid_amount", "amount must be a decimal u64 string");
		}
		if (!parseUint64(nonce_value->stringValue(), transaction.nonce))
		{
			return errorResponse(400, "invalid_nonce", "nonce must be a decimal u64 string");
		}
		if (!parseSignature(signature_value->stringValue(), transaction.signature))
		{
			return errorResponse(400, "invalid_signature", "signature must be a 64-byte hex value");
		}
		if (!validator::verifyTransactionSignature(transaction).ok())
		{
			return errorResponse(400, "invalid_signature", "transaction signature is invalid");
		}

		const auto serialized = validator::serializeTransaction(transaction);
		if (!serialized)
		{
			return errorResponse(500, "serialization_error", "failed to serialize transaction");
		}
		const auto transaction_id = validator::sha256(*serialized);
		if (!transaction_id)
		{
			return errorResponse(500, "storage_error", "failed to hash transaction");
		}
		const std::string id_hex = validator::toHex(transaction_id->bytes);

		bool known = false;
		{
			std::lock_guard lock(mutex_);
			known = transactions_.contains(id_hex);
		}
		if (known)
		{
			return transactionStatusResponse(id_hex, *transaction_id, true);
		}
		{
			validator::StateStore store(node_.database(), false);
			const auto outcome = store.getTransactionOutcome(*transaction_id);
			if (outcome)
			{
				return transactionStatusResponse(id_hex, *transaction_id, false);
			}
			if (outcome.error().code() != ErrorCode::not_found)
			{
				return errorResponse(500, "storage_error", "failed to check transaction outcome");
			}
		}

		const auto state = loadAccount(session->public_key);
		if (!state)
		{
			return errorResponse(500, "storage_error", "failed to load account state");
		}
		if (transaction.nonce < state->nonce)
		{
			return errorResponse(
				409,
				"stale_nonce",
				"transaction nonce is stale",
				{{"currentNonce", JsonValue::makeString(std::to_string(state->nonce))}});
		}
		if (transaction.nonce > state->nonce)
		{
			return errorResponse(
				409,
				"invalid_nonce",
				"transaction nonce is ahead of account state",
				{{"currentNonce", JsonValue::makeString(std::to_string(state->nonce))}});
		}
		if (state->balance < transaction.amount)
		{
			return errorResponse(422, "insufficient_funds", "insufficient balance");
		}

		const Status submitted = submitToWorker(*serialized);
		if (!submitted.ok())
		{
			return errorResponse(503, "validator_unavailable", submitted.message());
		}
		{
			std::lock_guard lock(mutex_);
			transactions_.emplace(
				id_hex,
				TransactionRecord{
					*transaction_id,
					transaction.sender,
					transaction.recipient,
					session->public_key,
					transaction.amount,
					transaction.nonce,
					nowSeconds()});
		}
		std::map<std::string, JsonValue> members{
			{"transactionId", JsonValue::makeString(id_hex)},
			{"status", JsonValue::makeString("pending")},
		};
		return jsonResponse(202, std::move(members));
	}

	HttpResponse handleTransactionGet(const HttpRequest& request)
	{
		const auto session = authenticate(request);
		if (!session)
		{
			return errorResponse(401, "session_invalid", "session is missing or expired");
		}
		constexpr std::string_view prefix = "/v1/transactions/";
		const std::string_view id_text = std::string_view(request.path).substr(prefix.size());
		if (id_text.find('/') != std::string_view::npos)
		{
			return errorResponse(404, "not_found", "endpoint not found");
		}
		Hash id{};
		if (!parseHash(id_text, id))
		{
			return errorResponse(
				400,
				"invalid_transaction_id",
				"transaction id must be a 32-byte hex value");
		}
		const std::string id_hex = validator::toHex(id.bytes);
		bool known = false;
		{
			std::lock_guard lock(mutex_);
			const auto it = transactions_.find(id_hex);
			if (it != transactions_.end())
			{
				if (!(it->second.owner == session->public_key))
				{
					return errorResponse(403, "forbidden", "session does not own this transaction");
				}
				known = true;
			}
		}
		return transactionStatusResponse(id_hex, id, known);
	}

	HttpResponse handleFaucet(const HttpRequest& request)
	{
		if (!options_.faucet_key)
		{
			return errorResponse(404, "faucet_disabled", "development faucet is disabled");
		}
		const auto session = authenticate(request);
		if (!session)
		{
			return errorResponse(401, "session_invalid", "session is missing or expired");
		}
		std::uint64_t amount = options_.faucet_default_amount;
		if (!request.body.empty())
		{
			HttpResponse error;
			const auto body = parseBody(request, error);
			if (!body)
			{
				return error;
			}
			if (const auto* amount_value = body->member("amount"))
			{
				if (!amount_value->isString()
					|| !parseUint64(amount_value->stringValue(), amount))
				{
					return errorResponse(400, "invalid_amount", "amount must be a decimal u64 string");
				}
			}
		}
		if (amount == 0 || amount > options_.faucet_max_amount)
		{
			return errorResponse(400, "invalid_amount", "faucet amount is out of range");
		}

		std::lock_guard faucet_lock(faucet_mutex_);
		const PublicKey faucet_public_key = options_.faucet_key->publicKey();
		const auto faucet_state = loadAccount(faucet_public_key);
		if (!faucet_state)
		{
			return errorResponse(500, "storage_error", "failed to load faucet account");
		}
		if (!faucet_nonce_initialized_ || faucet_state->nonce > faucet_next_nonce_)
		{
			faucet_next_nonce_ = faucet_state->nonce;
			faucet_nonce_initialized_ = true;
		}
		if (faucet_state->balance < amount)
		{
			return errorResponse(422, "faucet_exhausted", "faucet has insufficient balance");
		}

		Transaction transaction{};
		transaction.sender = faucet_public_key;
		transaction.recipient = session->public_key;
		transaction.amount = amount;
		transaction.nonce = faucet_next_nonce_;
		if (!validator::signTransaction(*options_.faucet_key, transaction).ok())
		{
			return errorResponse(500, "signing_error", "failed to sign faucet transaction");
		}
		const auto serialized = validator::serializeTransaction(transaction);
		if (!serialized)
		{
			return errorResponse(500, "serialization_error", "failed to serialize faucet transaction");
		}
		const auto transaction_id = validator::sha256(*serialized);
		if (!transaction_id)
		{
			return errorResponse(500, "storage_error", "failed to hash faucet transaction");
		}
		const std::string id_hex = validator::toHex(transaction_id->bytes);
		const Status submitted = submitToWorker(*serialized);
		if (!submitted.ok())
		{
			return errorResponse(503, "validator_unavailable", submitted.message());
		}
		++faucet_next_nonce_;
		{
			std::lock_guard lock(mutex_);
			transactions_.emplace(
				id_hex,
				TransactionRecord{
					*transaction_id,
					transaction.sender,
					transaction.recipient,
					session->public_key,
					transaction.amount,
					transaction.nonce,
					nowSeconds()});
		}

		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (std::chrono::steady_clock::now() < deadline)
		{
			validator::StateStore store(node_.database(), false);
			const auto outcome = store.getTransactionOutcome(*transaction_id);
			if (outcome || outcome.error().code() != ErrorCode::not_found)
			{
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return transactionStatusResponse(id_hex, *transaction_id, true);
	}

	HttpResponse handleRequest(const HttpRequest& request)
	{
		if (request.method == "OPTIONS")
		{
			HttpResponse response;
			response.status = 204;
			addCorsHeaders(request, response);
			if (!originAllowed(request))
			{
				response.status = 403;
				return response;
			}
			response.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS";
			response.headers["Access-Control-Allow-Headers"] =
				"Content-Type, X-Catena-Request, Authorization, Idempotency-Key";
			response.headers["Access-Control-Max-Age"] = "600";
			return response;
		}
		if (!originAllowed(request))
		{
			HttpResponse response = errorResponse(
				403,
				"origin_not_allowed",
				"request origin is not allowed");
			addCorsHeaders(request, response);
			return response;
		}
		if (request.method == "POST")
		{
			const auto* csrf = request.header("x-catena-request");
			if (csrf == nullptr || *csrf != "1")
			{
				HttpResponse response = errorResponse(
					403,
					"csrf_header_missing",
					"X-Catena-Request: 1 header is required");
				addCorsHeaders(request, response);
				return response;
			}
		}

		HttpResponse response;
		const std::string& path = request.path;
		if (request.method == "GET" && path == "/v1/network/status")
		{
			response = handleNetworkStatus();
		}
		else if (request.method == "POST" && path == "/v1/accounts")
		{
			response = handleRegister(request);
		}
		else if (request.method == "POST" && path == "/v1/auth/challenge")
		{
			response = handleChallenge(request);
		}
		else if (request.method == "POST" && path == "/v1/auth/verify")
		{
			response = handleVerify(request);
		}
		else if (request.method == "GET" && path == "/v1/auth/session")
		{
			response = handleSession(request);
		}
		else if (request.method == "POST" && path == "/v1/auth/logout")
		{
			response = handleLogout(request);
		}
		else if (request.method == "GET" && path.starts_with("/v1/accounts/"))
		{
			response = handleAccountGet(request);
		}
		else if (request.method == "POST" && path == "/v1/transactions")
		{
			response = handleSubmitTransaction(request);
		}
		else if (request.method == "GET" && path.starts_with("/v1/transactions/"))
		{
			response = handleTransactionGet(request);
		}
		else if (request.method == "POST" && path == "/v1/dev/faucet")
		{
			response = handleFaucet(request);
		}
		else
		{
			response = errorResponse(404, "not_found", "endpoint not found");
		}
		addCorsHeaders(request, response);
		return response;
	}
};

ValidatorApiServer::ValidatorApiServer(std::unique_ptr<Impl> impl)
	: impl_(std::move(impl))
{
}

ValidatorApiServer::~ValidatorApiServer()
{
	stop();
}

validator::Result<std::unique_ptr<ValidatorApiServer>> ValidatorApiServer::create(
	ValidatorNode& node,
	ValidatorApiOptions options)
{
	if (options.session_ttl_seconds == 0 || options.session_ttl_seconds > 86400)
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"session_ttl_seconds must be between 1 and 86400");
	}
	if (options.challenge_ttl_seconds == 0 || options.challenge_ttl_seconds > 600)
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"challenge_ttl_seconds must be between 1 and 600");
	}
	if (options.faucet_default_amount == 0
		|| options.faucet_default_amount > options.faucet_max_amount)
	{
		return validator::makeError(
			ErrorCode::invalid_argument,
			"faucet default amount must be within the configured maximum");
	}
	auto impl = std::make_unique<Impl>(node, std::move(options));
	Impl* raw = impl.get();
	impl->server_ = std::make_unique<HttpServer>(
		impl->options_.host,
		impl->options_.port,
		[raw](const HttpRequest& request) {
			return raw->handleRequest(request);
		});
	return std::unique_ptr<ValidatorApiServer>(
		new ValidatorApiServer(std::move(impl)));
}

validator::Status ValidatorApiServer::start()
{
	return impl_->server_->start();
}

void ValidatorApiServer::stop()
{
	if (impl_ && impl_->server_)
	{
		impl_->server_->stop();
	}
}

std::uint16_t ValidatorApiServer::boundPort() const noexcept
{
	return impl_->server_ ? impl_->server_->boundPort() : 0;
}

const ValidatorApiOptions& ValidatorApiServer::options() const noexcept
{
	return impl_->options_;
}

} // namespace catena::api

