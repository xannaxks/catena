/*
 * @file worker_node.hpp
 * @brief Composes the Worker subsystem threads, storage, pools, and queues.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "validator/core/config.hpp"
#include "validator/core/status.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/worker/accept_thread.hpp"
#include "validator/worker/buffer_pool.hpp"
#include "validator/worker/main_thread.hpp"
#include "validator/worker/propagate_thread.hpp"
#include "validator/worker/queues.hpp"
#include "validator/worker/worker_stats.hpp"

namespace catena::validator {

/// @brief Owns and runs the complete Worker subsystem for one validator.
class WorkerNode {
public:
	~WorkerNode();

	WorkerNode(const WorkerNode&) = delete;
	WorkerNode& operator=(const WorkerNode&) = delete;

	/// @brief Opens the validator database and constructs the Worker subsystem.
	[[nodiscard]] static Result<std::unique_ptr<WorkerNode>> create(
		const ValidatorConfig& config,
		const std::string& database_path);

	/// @brief Constructs the Worker subsystem using an externally owned database.
	///
	/// The caller must keep @p database alive until after stop() returns.
	[[nodiscard]] static Result<std::unique_ptr<WorkerNode>> create(
		const ValidatorConfig& config,
		Database& database);

	/// @brief Starts Propagate, Main, and Accept threads.
	[[nodiscard]] Status start();

	/// @brief Stops all Worker threads and closes an internally owned database.
	void stop();

	[[nodiscard]] WorkerQueues& queues() noexcept { return queues_; }
	[[nodiscard]] const WorkerQueues& queues() const noexcept { return queues_; }
	[[nodiscard]] WorkerStats& stats() noexcept { return stats_; }
	[[nodiscard]] const WorkerStats& stats() const noexcept { return stats_; }
	[[nodiscard]] BatchStore& batchStore() noexcept { return batch_store_; }
	[[nodiscard]] Database& database() noexcept { return *database_; }
	[[nodiscard]] const ValidatorConfig& config() const noexcept { return config_; }
	[[nodiscard]] std::uint16_t clientPort() const noexcept { return accept_.boundPort(); }
	[[nodiscard]] std::uint16_t peerPort() const noexcept { return propagate_.boundPort(); }
	[[nodiscard]] bool running() const noexcept { return running_; }

private:
	WorkerNode(const ValidatorConfig& config, std::unique_ptr<Database> database);
	WorkerNode(const ValidatorConfig& config, Database& database);

	ValidatorConfig config_;
	std::unique_ptr<Database> owned_database_;
	Database* database_;
	BatchStore batch_store_;
	BufferPool transaction_pool_;
	BufferPool batch_pool_;
	WorkerQueues queues_;
	WorkerStats stats_;
	AcceptThread accept_;
	MainThread main_;
	PropagateThread propagate_;
	bool running_{false};
};

} // namespace catena::validator
