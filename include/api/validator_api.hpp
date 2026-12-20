/*
 * @file validator_api.hpp
 * @brief HTTP wallet/session API backed by a running Catena validator node.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "validator/core/crypto.hpp"
#include "validator/core/status.hpp"

namespace catena::validator {
class ValidatorNode;
}

namespace catena::api {

/// @brief Configuration for the validator HTTP API server.
struct ValidatorApiOptions {
	std::string host{"127.0.0.1"};
	std::uint16_t port{8080};
	std::string network{"testnet"};
	std::vector<std::string> allowed_origins{
		"http://localhost:5173",
		"http://127.0.0.1:5173",
		"http://localhost:4173",
		"http://127.0.0.1:4173"};
	std::uint64_t challenge_ttl_seconds{120};
	std::uint64_t session_ttl_seconds{86400};
	bool secure_cookies{false};

	/// @brief Optional development faucet key; enables POST /v1/dev/faucet.
	std::optional<validator::SigningKey> faucet_key;
	std::uint64_t faucet_default_amount{10000000000ULL};
	std::uint64_t faucet_max_amount{1000000000000ULL};
};

/// @brief Exposes the wallet/session/transaction HTTP API for one validator.
///
/// The API is a backend layer only: private keys and mnemonics never reach it.
/// Challenge-response login verifies Ed25519 signatures, sessions are bounded
/// to 24 hours, and transaction submissions are verified locally and then
/// forwarded to the validator Worker client ingress as framed signed
/// transactions.
class ValidatorApiServer {
public:
	~ValidatorApiServer();

	ValidatorApiServer(const ValidatorApiServer&) = delete;
	ValidatorApiServer& operator=(const ValidatorApiServer&) = delete;

	/// @brief Creates an API server bound to @p node (which must outlive it).
	[[nodiscard]] static validator::Result<std::unique_ptr<ValidatorApiServer>> create(
		validator::ValidatorNode& node,
		ValidatorApiOptions options = {});

	/// @brief Starts the HTTP listener.
	[[nodiscard]] validator::Status start();

	/// @brief Stops the HTTP listener.
	void stop();

	[[nodiscard]] std::uint16_t boundPort() const noexcept;
	[[nodiscard]] const ValidatorApiOptions& options() const noexcept;

private:
	struct Impl;
	explicit ValidatorApiServer(std::unique_ptr<Impl> impl);
	std::unique_ptr<Impl> impl_;
};

} // namespace catena::api
