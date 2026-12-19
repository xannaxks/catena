/*
 * @file propagate_thread.hpp
 * @brief Worker Propagate thread: peer batch dissemination and persistence ACKs.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <poll.h>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "validator/core/config.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/worker/buffer_pool.hpp"
#include "validator/worker/dissemination_tracker.hpp"
#include "validator/worker/framing.hpp"
#include "validator/worker/queues.hpp"
#include "validator/worker/worker_stats.hpp"

namespace catena::validator {

/// @brief Maintains peer-worker connections and exchanges batches and ACKs.
class PropagateThread {
public:
	PropagateThread(
		const WorkerConfig& worker_config,
		const NetworkConfig& network_config,
		WorkerQueues& queues,
		BufferPool& batch_pool,
		WorkerStats& stats);

	~PropagateThread();

	PropagateThread(const PropagateThread&) = delete;
	PropagateThread& operator=(const PropagateThread&) = delete;

	[[nodiscard]] Status start();
	void stop();

	/// @brief Actual bound peer listening port.
	[[nodiscard]] std::uint16_t boundPort() const noexcept { return bound_port_; }

private:
	enum class ConnectionState : std::uint8_t {
		free_slot,
		disconnected,
		connecting,
		connected,
	};

	struct Connection {
		Connection(std::size_t max_frame_size, std::size_t max_buffered)
			: decoder(max_frame_size, max_buffered)
		{
		}

		ConnectionState state{ConnectionState::free_slot};
		bool outgoing{false};
		ValidatorId expected_peer{kInvalidValidatorId};
		ValidatorId peer_id{kInvalidValidatorId};
		bool hello_received{false};
		bool blocked{false};
		int fd{-1};
		std::string host;
		std::uint16_t port{0};
		FrameDecoder decoder;
		std::vector<std::byte> outbox;
		std::size_t outbox_offset{0};
		std::uint64_t next_connect_ms{0};
		std::uint64_t last_activity_ms{0};
	};

	struct PendingIncoming {
		std::vector<ValidatorId> waiters;
	};

	struct PendingAck {
		ValidatorId peer{kInvalidValidatorId};
		PeerAck ack{};
	};

	void run();
	void cleanup();
	[[nodiscard]] Status setupListener();
	[[nodiscard]] Status setupOutgoingTargets();
	void attemptConnect(std::size_t index, std::uint64_t now_ms);
	void acceptIncoming(std::uint64_t now_ms);
	void handlePollEvents(
		const std::vector<::pollfd>& poll_fds,
		const std::vector<std::size_t>& connection_indices,
		std::uint64_t now_ms);
	void receiveOnConnection(std::size_t index, std::uint64_t now_ms);
	void processPeerFrames(std::size_t index, std::uint64_t now_ms);
	bool handleHello(std::size_t index, std::span<const std::byte> frame);
	bool handleAck(std::size_t index, std::span<const std::byte> frame);
	bool handleIncomingBatch(std::size_t index, std::span<const std::byte> frame);
	void flushConnectionSend(std::size_t index);
	bool enqueueFrame(Connection& connection, std::span<const std::byte> frame);
	bool sendBatchFrameToPeer(ValidatorId peer_id, std::span<const std::byte> frame);
	void closeConnection(std::size_t index, std::uint64_t now_ms);
	void processPersistenceCompletions();
	void flushPendingAcks();
	void processOutboundBatches(std::uint64_t now_ms);
	void processRetries(std::uint64_t now_ms);
	void flushPendingCompletions();
	void emitCompletion(const OutboundBatch& batch, std::uint32_t acknowledged_peers);
	void flushAllSends();

	WorkerConfig worker_config_;
	NetworkConfig network_config_;
	WorkerQueues& queues_;
	BufferPool& batch_pool_;
	WorkerStats& stats_;

	DisseminationTracker tracker_;
	std::unordered_map<ValidatorId, std::size_t> peer_conn_;
	std::unordered_map<Hash, PendingIncoming, HashHash> pending_incoming_;
	std::vector<PendingAck> pending_acks_;
	std::vector<DisseminationCompletionEvent> pending_completions_;
	std::vector<Connection> connections_;

	int listen_fd_{-1};
	std::uint16_t bound_port_{0};
	std::size_t max_peer_frame_size_{0};
	std::size_t max_buffered_bytes_{0};
	std::size_t outbox_limit_{0};
	std::size_t max_pending_acks_{0};

	std::atomic<bool> stop_requested_{false};
	std::thread thread_;
};

} // namespace catena::validator
