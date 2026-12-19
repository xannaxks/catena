/*
 * @file main_thread.hpp
 * @brief Worker Main thread: batching, persistence, and availability forwarding.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <thread>

#include "validator/core/config.hpp"
#include "validator/core/status.hpp"
#include "validator/storage/batch_store.hpp"
#include "validator/worker/batch_builder.hpp"
#include "validator/worker/buffer_pool.hpp"
#include "validator/worker/queues.hpp"
#include "validator/worker/worker_stats.hpp"

namespace catena::validator {

/// @brief Consumes transactions, forms batches, persists them, and forwards availability.
class MainThread {
public:
	MainThread(
		const WorkerConfig& worker_config,
		const NetworkConfig& network_config,
		WorkerQueues& queues,
		BufferPool& transaction_pool,
		BufferPool& batch_pool,
		BatchStore& batch_store,
		WorkerStats& stats);

	~MainThread();

	MainThread(const MainThread&) = delete;
	MainThread& operator=(const MainThread&) = delete;

	[[nodiscard]] Status start();
	void stop();

private:
	void run();
	void processTransactions(std::uint64_t now_mono_ms, std::uint64_t now_wall_ms);
	void processTransaction(
		const TransactionDescriptor& descriptor,
		std::uint64_t now_mono_ms,
		std::uint64_t now_wall_ms);
	void finalizeLocalBatch(std::uint64_t now_wall_ms);
	void advanceLocalPersistence();
	void processIncomingBatches();
	void handleIncomingBatch(const IncomingBatch& incoming);
	void processDisseminationCompletions();
	void flushPendingQueues();

	WorkerConfig worker_config_;
	NetworkConfig network_config_;
	WorkerQueues& queues_;
	BufferPool& transaction_pool_;
	BufferPool& batch_pool_;
	BatchStore& batch_store_;
	WorkerStats& stats_;

	BatchBuilder builder_;
	BatchId next_batch_id_{1};
	std::optional<Batch> pending_local_batch_;
	bool pending_local_persisted_{false};
	std::uint64_t next_persistence_retry_ms_{0};
	std::optional<OutboundBatch> pending_outbound_;
	std::optional<PersistenceCompletionEvent> pending_persistence_event_;
	std::optional<AvailableBatch> pending_available_;

	std::atomic<bool> stop_requested_{false};
	std::thread thread_;
};

} // namespace catena::validator
