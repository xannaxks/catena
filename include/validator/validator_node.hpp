/*
 * @file validator_node.hpp
 * @brief Composes Worker, Primary, and Execution into one validator node.
 */

#pragma once

#include <map>
#include <memory>
#include <string>

#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/execution/execution_node.hpp"
#include "validator/primary/primary_node.hpp"
#include "validator/storage/database.hpp"
#include "validator/worker/worker_node.hpp"

namespace catena::validator {

/// @brief Owns the shared database and all validator subsystem nodes.
///
/// The Worker's available-batch ingress feeds Primary, and Primary's ordered
/// batch output feeds Execution. The database is owned here and shared by all
/// subsystems; stop order is Worker, Primary, Execution, then database close.
class ValidatorNode {
public:
	~ValidatorNode();

	ValidatorNode(const ValidatorNode&) = delete;
	ValidatorNode& operator=(const ValidatorNode&) = delete;

	/// @brief Opens storage and constructs Worker, Primary, and Execution.
	[[nodiscard]] static Result<std::unique_ptr<ValidatorNode>> create(
		const ValidatorConfig& config,
		const SigningKey& signing_key,
		std::map<ValidatorId, PublicKey> committee_keys,
		const std::string& database_path);

	/// @brief Restores Primary ordering and Execution state from storage.
	///
	/// Must be called before start() when restarting an existing validator.
	/// start() calls recover() implicitly when it has not been called yet.
	[[nodiscard]] Status recover();

	/// @brief Starts Execution, Primary, and Worker threads.
	[[nodiscard]] Status start();

	/// @brief Stops all threads and closes the shared database.
	void stop();

	[[nodiscard]] bool running() const noexcept { return running_; }
	[[nodiscard]] bool stopped() const noexcept { return stopped_; }
	[[nodiscard]] const ValidatorConfig& config() const noexcept { return config_; }

	[[nodiscard]] Database& database() noexcept { return *database_; }
	[[nodiscard]] WorkerNode& worker() noexcept { return *worker_; }
	[[nodiscard]] const WorkerNode& worker() const noexcept { return *worker_; }
	[[nodiscard]] PrimaryNode& primary() noexcept { return *primary_; }
	[[nodiscard]] const PrimaryNode& primary() const noexcept { return *primary_; }
	[[nodiscard]] ExecutionNode& execution() noexcept { return *execution_; }
	[[nodiscard]] const ExecutionNode& execution() const noexcept { return *execution_; }

private:
	ValidatorNode(
		const ValidatorConfig& config,
		std::unique_ptr<Database> database,
		std::unique_ptr<WorkerNode> worker,
		std::unique_ptr<PrimaryNode> primary,
		std::unique_ptr<ExecutionNode> execution);

	ValidatorConfig config_;
	std::unique_ptr<Database> database_;
	std::unique_ptr<WorkerNode> worker_;
	std::unique_ptr<PrimaryNode> primary_;
	std::unique_ptr<ExecutionNode> execution_;
	bool recovered_{false};
	bool running_{false};
	bool stopped_{false};
};

} // namespace catena::validator
