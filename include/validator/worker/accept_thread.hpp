/*
 * @file accept_thread.hpp
 * @brief Worker Accept thread: client TCP ingestion via io_uring.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/config.hpp"
#include "validator/core/status.hpp"
#include "validator/core/types.hpp"
#include "validator/networking/io.hpp"
#include "validator/worker/buffer_pool.hpp"
#include "validator/worker/framing.hpp"
#include "validator/worker/worker_stats.hpp"

struct io_uring_buf_ring;

namespace catena::validator {

/// @brief Accepts client connections and admits framed transactions into ingress.
class AcceptThread {
public:
	AcceptThread(
		const WorkerConfig& worker_config,
		const NetworkConfig& network_config,
		BoundedSPSCRing<TransactionDescriptor>& ingress,
		BufferPool& transaction_pool,
		WorkerStats& stats);

	~AcceptThread();

	AcceptThread(const AcceptThread&) = delete;
	AcceptThread& operator=(const AcceptThread&) = delete;

	/// @brief Binds, initializes io_uring, and starts the thread.
	[[nodiscard]] Status start();

	/// @brief Requests shutdown and joins the thread.
	void stop();

	/// @brief Actual bound client listening port.
	[[nodiscard]] std::uint16_t boundPort() const noexcept { return bound_port_; }

private:
	enum class OpKind : std::uint64_t {
		accept = 1,
		recv = 2,
		send = 3,
	};

	static constexpr std::size_t kMaxOutboxBytes = 65536;

	struct Connection {
		Connection(std::size_t max_frame_size, std::size_t max_buffered)
			: decoder(max_frame_size, max_buffered)
		{
			outbox.reserve(kMaxOutboxBytes);
		}

		bool active{false};
		std::uint32_t generation{0};
		int fd{-1};
		FrameDecoder decoder;
		std::vector<std::byte> outbox;
		std::size_t outbox_offset{0};
		bool send_in_flight{false};
		bool recv_armed{false};
		bool recv_needs_rearm{false};
		std::uint64_t last_activity_ms{0};
	};

	void run();
	void cleanup();
	void pollFallbackConnections(std::uint64_t now_ms);
	[[nodiscard]] Status setupListener();
	[[nodiscard]] Status setupBufferRing();
	[[nodiscard]] Status armAccept();
	[[nodiscard]] bool armRecv(Connection& connection, std::size_t index);
	void submitSend(Connection& connection, std::size_t index);
	void handleAccept(io_uring_cqe* cqe);
	void handleRecv(io_uring_cqe* cqe);
	void handleSend(io_uring_cqe* cqe);
	void handleCompletion(io_uring_cqe* cqe);
	void processConnectionData(Connection& connection, std::size_t index);
	void closeConnection(Connection& connection);
	void expireIdleConnections(std::uint64_t now_ms);
	[[nodiscard]] io_uring_sqe* getSqe();

	static constexpr std::uint64_t kCqeBufferShift = 16;
	static constexpr std::uint64_t kCqeMoreFlag = 1ULL << 1;
	static constexpr std::uint64_t kCqeBufferFlag = 1ULL;
	static constexpr unsigned kRecvBufferGroup = 1;

	static constexpr std::uint64_t makeUserData(OpKind kind, std::size_t index, std::uint32_t generation)
	{
		return (static_cast<std::uint64_t>(kind) << 56U)
			| ((static_cast<std::uint64_t>(index) & 0x00FFFFFFULL) << 32U)
			| static_cast<std::uint64_t>(generation);
	}

	static constexpr OpKind userDataKind(std::uint64_t user_data)
	{
		return static_cast<OpKind>(user_data >> 56U);
	}

	static constexpr std::size_t userDataIndex(std::uint64_t user_data)
	{
		return static_cast<std::size_t>((user_data >> 32U) & 0x00FFFFFFULL);
	}

	static constexpr std::uint32_t userDataGeneration(std::uint64_t user_data)
	{
		return static_cast<std::uint32_t>(user_data & 0xFFFFFFFFULL);
	}

	WorkerConfig worker_config_;
	NetworkConfig network_config_;
	BoundedSPSCRing<TransactionDescriptor>& ingress_;
	BufferPool& transaction_pool_;
	WorkerStats& stats_;

	std::unique_ptr<IoRing> ring_;
	io_uring_buf_ring* buffer_ring_{nullptr};
	bool use_buffer_ring_{false};
	std::array<std::byte, 512> fallback_recv_buffer_{};
	std::vector<std::byte> recv_storage_;
	std::size_t recv_capacity_{0};
	std::size_t recv_slot_size_{0};
	int listen_fd_{-1};
	std::uint16_t bound_port_{0};
	bool accept_armed_{false};

	std::vector<Connection> connections_;
	std::atomic<bool> stop_requested_{false};
	std::thread thread_;
};

} // namespace catena::validator
