#include "validator/worker/accept_thread.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "validator/worker/thread_util.hpp"

namespace catena::validator {

namespace {

std::uint64_t monotonicNowMs()
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

} // namespace

AcceptThread::AcceptThread(
	const WorkerConfig& worker_config,
	const NetworkConfig& network_config,
	BoundedSPSCRing<TransactionDescriptor>& ingress,
	BufferPool& transaction_pool,
	WorkerStats& stats)
	: worker_config_(worker_config)
	, network_config_(network_config)
	, ingress_(ingress)
	, transaction_pool_(transaction_pool)
	, stats_(stats)
{
	const auto max_frame = kTransactionSerializedSize;
	const auto max_buffered = std::max<std::size_t>(
		worker_config_.transaction_buffer_size * 2U,
		kTransactionSerializedSize * 8U);
	connections_.reserve(worker_config_.max_connections);
	for (std::size_t i = 0; i < worker_config_.max_connections; ++i)
	{
		connections_.emplace_back(max_frame, max_buffered);
	}
}

AcceptThread::~AcceptThread()
{
	stop();
	cleanup();
}

Status AcceptThread::start()
{
	auto setup = setupListener();
	if (!setup.ok())
	{
		cleanup();
		return setup;
	}
	auto ring = IoRing::create(worker_config_.io_uring_entries);
	if (!ring.has_value())
	{
		cleanup();
		return ring.error();
	}
	ring_ = std::move(*ring);
	use_buffer_ring_ = false;
	if (worker_config_.use_provided_buffer_ring)
	{
		setup = setupBufferRing();
		if (setup.ok())
		{
			use_buffer_ring_ = true;
		}
		else
		{
			// Some kernels reject provided buffer ring registration. Fall back
			// to non-blocking recv on the existing io_uring accept/send path.
			buffer_ring_ = nullptr;
			recv_storage_.clear();
		}
	}
	setup = armAccept();
	if (!setup.ok())
	{
		cleanup();
		return setup;
	}
	setup = ring_->submit();
	if (!setup.ok())
	{
		cleanup();
		return setup;
	}
	try
	{
		thread_ = std::thread(&AcceptThread::run, this);
	}
	catch (const std::exception& error)
	{
		cleanup();
		return Status::error(ErrorCode::invalid_state, std::string("failed to start Accept thread: ") + error.what());
	}
	return Status::success();
}

void AcceptThread::stop()
{
	stop_requested_.store(true, std::memory_order_release);
	if (thread_.joinable())
	{
		thread_.join();
	}
}

Status AcceptThread::setupListener()
{
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_PASSIVE;

	addrinfo* results = nullptr;
	const auto host = network_config_.listen_host.empty() ? "127.0.0.1" : network_config_.listen_host;
	const auto port = std::to_string(network_config_.client_port);
	const auto resolve = getaddrinfo(host.c_str(), port.c_str(), &hints, &results);
	if (resolve != 0)
	{
		return Status::error(
			ErrorCode::io_error,
			std::string("failed to resolve client listen address: ") + gai_strerror(resolve));
	}

	int fd = -1;
	for (auto* entry = results; entry != nullptr; entry = entry->ai_next)
	{
		const auto candidate = socket(
			entry->ai_family,
			entry->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
			entry->ai_protocol);
		if (candidate < 0)
		{
			continue;
		}
		int reuse = 1;
		(void)setsockopt(candidate, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
		if (bind(candidate, entry->ai_addr, entry->ai_addrlen) == 0)
		{
			fd = candidate;
			break;
		}
		close(candidate);
	}
	freeaddrinfo(results);

	if (fd < 0)
	{
		return Status::error(
			ErrorCode::io_error,
			std::string("failed to bind client listener: ") + std::strerror(errno));
	}

	const auto backlog = static_cast<int>(std::clamp<std::size_t>(
		worker_config_.max_connections,
		16,
		static_cast<std::size_t>(SOMAXCONN)));
	if (listen(fd, backlog) != 0)
	{
		const auto error = errno;
		close(fd);
		return Status::error(
			ErrorCode::io_error,
			std::string("failed to listen for clients: ") + std::strerror(error));
	}

	sockaddr_storage address{};
	socklen_t length = sizeof(address);
	if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0
		&& address.ss_family == AF_INET)
	{
		bound_port_ = ntohs(reinterpret_cast<sockaddr_in*>(&address)->sin_port);
	}
	else
	{
		bound_port_ = network_config_.client_port;
	}
	listen_fd_ = fd;
	return Status::success();
}

Status AcceptThread::setupBufferRing()
{
	recv_capacity_ = worker_config_.io_uring_entries;
	recv_slot_size_ = worker_config_.transaction_buffer_size;
	if (recv_capacity_ == 0 || recv_slot_size_ == 0)
	{
		return Status::error(ErrorCode::invalid_argument, "invalid receive buffer ring configuration");
	}
	recv_storage_.resize(recv_capacity_ * recv_slot_size_);
	int error = 0;
	buffer_ring_ = io_uring_setup_buf_ring(
		ring_->raw(),
		static_cast<unsigned>(recv_capacity_),
		static_cast<int>(kRecvBufferGroup),
		0,
		&error);
	if (buffer_ring_ == nullptr)
	{
		return Status::error(
			ErrorCode::io_error,
			std::string("io_uring_setup_buf_ring failed: ") + std::strerror(-error));
	}
	io_uring_buf_ring_init(buffer_ring_);
	const auto mask = io_uring_buf_ring_mask(static_cast<unsigned>(recv_capacity_));
	for (std::size_t i = 0; i < recv_capacity_; ++i)
	{
		io_uring_buf_ring_add(
			buffer_ring_,
			recv_storage_.data() + i * recv_slot_size_,
			static_cast<unsigned>(recv_slot_size_),
			static_cast<unsigned short>(i),
			mask,
			static_cast<int>(i));
	}
	io_uring_buf_ring_advance(buffer_ring_, static_cast<int>(recv_capacity_));
	return Status::success();
}

io_uring_sqe* AcceptThread::getSqe()
{
	auto* sqe = io_uring_get_sqe(ring_->raw());
	if (sqe != nullptr)
	{
		return sqe;
	}
	const auto submitted = ring_->submit();
	if (!submitted.ok())
	{
		return nullptr;
	}
	return io_uring_get_sqe(ring_->raw());
}

Status AcceptThread::armAccept()
{
	auto* sqe = getSqe();
	if (sqe == nullptr)
	{
		return Status::error(ErrorCode::queue_full, "io_uring submission queue is full");
	}
	io_uring_prep_multishot_accept(
		sqe,
		listen_fd_,
		nullptr,
		nullptr,
		SOCK_NONBLOCK | SOCK_CLOEXEC);
	sqe->user_data = makeUserData(OpKind::accept, 0, 0);
	accept_armed_ = true;
	return Status::success();
}

bool AcceptThread::armRecv(Connection& connection, std::size_t index)
{
	if (!connection.active || connection.fd < 0)
	{
		return false;
	}
	if (!use_buffer_ring_)
	{
		connection.recv_armed = false;
		connection.recv_needs_rearm = false;
		return true;
	}
	auto* sqe = getSqe();
	if (sqe == nullptr)
	{
		connection.recv_needs_rearm = true;
		return false;
	}
	io_uring_prep_recv_multishot(sqe, connection.fd, nullptr, 0, 0);
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = static_cast<std::uint16_t>(kRecvBufferGroup);
	sqe->user_data = makeUserData(OpKind::recv, index, connection.generation);
	connection.recv_armed = true;
	connection.recv_needs_rearm = false;
	return true;
}

void AcceptThread::submitSend(Connection& connection, std::size_t index)
{
	if (!connection.active || connection.fd < 0 || connection.send_in_flight
		|| connection.outbox_offset >= connection.outbox.size())
	{
		return;
	}
	auto* sqe = getSqe();
	if (sqe == nullptr)
	{
		return;
	}
	const auto remaining = connection.outbox.size() - connection.outbox_offset;
	io_uring_prep_send(
		sqe,
		connection.fd,
		connection.outbox.data() + connection.outbox_offset,
		remaining,
		MSG_NOSIGNAL);
	sqe->user_data = makeUserData(OpKind::send, index, connection.generation);
	connection.send_in_flight = true;
}

void AcceptThread::run()
{
	applyThreadCpuAffinity(worker_config_.accept_cpu);
	const auto idle_timeout_ms = static_cast<std::uint64_t>(worker_config_.connection_idle_timeout_ms);

	while (!stop_requested_.load(std::memory_order_acquire))
	{
		bool did_work = false;
		for (std::size_t processed = 0; processed < 256; ++processed)
		{
			io_uring_cqe* cqe = nullptr;
			const auto peeked = ring_->peek(cqe);
			if (!peeked.has_value() || !*peeked)
			{
				break;
			}
			did_work = true;
			handleCompletion(cqe);
			ring_->cqeSeen(cqe);
		}

		if (!use_buffer_ring_)
		{
			pollFallbackConnections(monotonicNowMs());
		}

		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			auto& connection = connections_[i];
			if (!connection.active)
			{
				continue;
			}
			if (connection.decoder.buffered() > 0)
			{
				processConnectionData(connection, i);
			}
			if (connection.active && connection.recv_needs_rearm && !connection.recv_armed)
			{
				(void)armRecv(connection, i);
			}
		}

		expireIdleConnections(monotonicNowMs());

		if (!stop_requested_.load(std::memory_order_acquire))
		{
			const auto submitted = ring_->submit();
			if (!submitted.ok())
			{
				break;
			}
		}

		if (!did_work)
		{
			if (!worker_config_.busy_polling)
			{
				std::this_thread::sleep_for(std::chrono::microseconds(100));
			}
			else
			{
				std::this_thread::yield();
			}
		}

		(void)idle_timeout_ms;
	}

	cleanup();
}

void AcceptThread::handleCompletion(io_uring_cqe* cqe)
{
	switch (userDataKind(cqe->user_data))
	{
	case OpKind::accept:
		handleAccept(cqe);
		break;
	case OpKind::recv:
		handleRecv(cqe);
		break;
	case OpKind::send:
		handleSend(cqe);
		break;
	default:
		break;
	}
}

void AcceptThread::handleAccept(io_uring_cqe* cqe)
{
	const auto result = cqe->res;
	if (result >= 0)
	{
		const auto fd = result;
		std::size_t slot = connections_.size();
		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			if (!connections_[i].active)
			{
				slot = i;
				break;
			}
		}
		if (slot == connections_.size())
		{
			close(fd);
		}
		else
		{
			auto& connection = connections_[slot];
			connection.active = true;
			connection.fd = fd;
			++connection.generation;
			if (connection.generation == 0)
			{
				connection.generation = 1;
			}
			connection.decoder.clear();
			connection.outbox.clear();
			connection.outbox_offset = 0;
			connection.send_in_flight = false;
			connection.recv_armed = false;
			connection.recv_needs_rearm = false;
			connection.last_activity_ms = monotonicNowMs();
			stats_.accepted_connections.fetch_add(1, std::memory_order_relaxed);
			if (!armRecv(connection, slot))
			{
				closeConnection(connection);
			}
		}
	}

	const bool more = (cqe->flags & kCqeMoreFlag) != 0;
	if (!more)
	{
		accept_armed_ = false;
		if (!stop_requested_.load(std::memory_order_acquire)
			&& result != -ECANCELED
			&& armAccept().ok())
		{
			// Accept multishot re-armed.
		}
	}
}

void AcceptThread::handleRecv(io_uring_cqe* cqe)
{
	const auto user_data = cqe->user_data;
	const auto index = userDataIndex(user_data);
	const auto generation = userDataGeneration(user_data);
	const auto result = cqe->res;
	const bool has_buffer = (cqe->flags & kCqeBufferFlag) != 0;
	const auto buffer_id = has_buffer
		? static_cast<BufferSlot>(cqe->flags >> kCqeBufferShift)
		: kInvalidBufferSlot;
	const bool more = (cqe->flags & kCqeMoreFlag) != 0;

	bool active_match = false;
	if (index < connections_.size())
	{
		auto& connection = connections_[index];
		if (connection.active && connection.generation == generation)
		{
			active_match = true;
			connection.last_activity_ms = monotonicNowMs();
			if (result > 0)
			{
				if (has_buffer && buffer_id < recv_capacity_)
				{
					const auto offset = static_cast<std::size_t>(buffer_id) * recv_slot_size_;
					const auto length = std::min<std::size_t>(
						static_cast<std::size_t>(result),
						recv_slot_size_);
					const auto appended = connection.decoder.append(
						std::span<const std::byte>(recv_storage_.data() + offset, length));
					if (!appended.ok())
					{
						closeConnection(connection);
					}
					else
					{
						processConnectionData(connection, index);
					}
				}
				else
				{
					closeConnection(connection);
				}
			}
			else if (result == -ENOBUFS)
			{
				connection.recv_needs_rearm = true;
			}
			else
			{
				closeConnection(connection);
			}

			if (active_match && connection.active && connection.generation == generation)
			{
				if (!more)
				{
					connection.recv_armed = false;
					if (result > 0 || result == -ENOBUFS)
					{
						connection.recv_needs_rearm = true;
					}
				}
			}
		}
	}

	if (has_buffer && buffer_id < recv_capacity_)
	{
		const auto offset = static_cast<std::size_t>(buffer_id) * recv_slot_size_;
		const auto mask = io_uring_buf_ring_mask(static_cast<unsigned>(recv_capacity_));
		io_uring_buf_ring_add(
			buffer_ring_,
			recv_storage_.data() + offset,
			static_cast<unsigned>(recv_slot_size_),
			static_cast<unsigned short>(buffer_id),
			mask,
			0);
		io_uring_buf_ring_advance(buffer_ring_, 1);
	}
}

void AcceptThread::handleSend(io_uring_cqe* cqe)
{
	const auto user_data = cqe->user_data;
	const auto index = userDataIndex(user_data);
	const auto generation = userDataGeneration(user_data);
	if (index >= connections_.size())
	{
		return;
	}
	auto& connection = connections_[index];
	if (!connection.active || connection.generation != generation)
	{
		return;
	}
	connection.send_in_flight = false;
	connection.last_activity_ms = monotonicNowMs();
	const auto result = cqe->res;
	if (result <= 0)
	{
		closeConnection(connection);
		return;
	}
	connection.outbox_offset += static_cast<std::size_t>(result);
	if (connection.outbox_offset >= connection.outbox.size())
	{
		connection.outbox.clear();
		connection.outbox_offset = 0;
	}
	else
	{
		connection.outbox.erase(
			connection.outbox.begin(),
			connection.outbox.begin() + static_cast<std::ptrdiff_t>(connection.outbox_offset));
		connection.outbox_offset = 0;
		submitSend(connection, index);
	}
}

void AcceptThread::processConnectionData(Connection& connection, std::size_t index)
{
	if (!connection.active)
	{
		return;
	}
	while (!stop_requested_.load(std::memory_order_acquire))
	{
		const auto peeked = connection.decoder.peek();
		if (!peeked.has_value())
		{
			closeConnection(connection);
			return;
		}
		if (!peeked->has_value())
		{
			return;
		}
		const auto frame = **peeked;
		if (frame.size() != kTransactionSerializedSize)
		{
			closeConnection(connection);
			return;
		}
		if (connection.outbox.size() + kClientAckFrameSize > kMaxOutboxBytes)
		{
			return;
		}

		BufferSlot slot = kInvalidBufferSlot;
		while (!stop_requested_.load(std::memory_order_acquire))
		{
			slot = transaction_pool_.acquire();
			if (slot != kInvalidBufferSlot)
			{
				break;
			}
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
		if (slot == kInvalidBufferSlot)
		{
			return;
		}

		const auto destination = transaction_pool_.buffer(slot);
		if (destination.size() < frame.size())
		{
			transaction_pool_.release(slot);
			closeConnection(connection);
			return;
		}
		std::memcpy(destination.data(), frame.data(), frame.size());
		const TransactionDescriptor descriptor{
			slot,
			0,
			static_cast<std::uint32_t>(frame.size()),
		};
		if (!ingress_.push(descriptor))
		{
			transaction_pool_.release(slot);
			std::this_thread::sleep_for(std::chrono::microseconds(50));
			continue;
		}

		stats_.accepted_transactions.fetch_add(1, std::memory_order_relaxed);
		connection.decoder.consume();

		if (connection.outbox_offset == connection.outbox.size())
		{
			connection.outbox.clear();
			connection.outbox_offset = 0;
		}
		const auto ack = encodeClientAckFrame(ClientAckStatus::accepted);
		connection.outbox.insert(connection.outbox.end(), ack.begin(), ack.end());
		if (!connection.send_in_flight)
		{
			submitSend(connection, index);
		}
	}
}

void AcceptThread::closeConnection(Connection& connection)
{
	if (!connection.active)
	{
		return;
	}
	if (connection.fd >= 0)
	{
		close(connection.fd);
		connection.fd = -1;
	}
	connection.active = false;
	++connection.generation;
	if (connection.generation == 0)
	{
		connection.generation = 1;
	}
	connection.decoder.clear();
	connection.outbox.clear();
	connection.outbox_offset = 0;
	connection.send_in_flight = false;
	connection.recv_armed = false;
	connection.recv_needs_rearm = false;
}

void AcceptThread::expireIdleConnections(std::uint64_t now_ms)
{
	const auto timeout = static_cast<std::uint64_t>(worker_config_.connection_idle_timeout_ms);
	for (auto& connection : connections_)
	{
		if (!connection.active)
		{
			continue;
		}
		if (now_ms >= connection.last_activity_ms
			&& now_ms - connection.last_activity_ms >= timeout)
		{
			closeConnection(connection);
		}
	}
}

void AcceptThread::pollFallbackConnections(std::uint64_t now_ms)
{
	for (std::size_t i = 0; i < connections_.size(); ++i)
	{
		auto& connection = connections_[i];
		if (!connection.active || connection.fd < 0)
		{
			continue;
		}
		for (int reads = 0; reads < 16 && connection.active; ++reads)
		{
			const ssize_t received = ::recv(
				connection.fd,
				fallback_recv_buffer_.data(),
				fallback_recv_buffer_.size(),
				MSG_DONTWAIT);
			if (received > 0)
			{
				connection.last_activity_ms = now_ms;
				const auto appended = connection.decoder.append(
					std::span<const std::byte>(
						fallback_recv_buffer_.data(),
						static_cast<std::size_t>(received)));
				if (!appended.ok())
				{
					closeConnection(connection);
					break;
				}
				processConnectionData(connection, i);
				continue;
			}
			if (received == 0)
			{
				closeConnection(connection);
				break;
			}
			if (errno == EINTR)
			{
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK)
			{
				break;
			}
			closeConnection(connection);
			break;
		}
	}
}

void AcceptThread::cleanup()
{
	for (auto& connection : connections_)
	{
		if (connection.active || connection.fd >= 0)
		{
			if (connection.fd >= 0)
			{
				close(connection.fd);
				connection.fd = -1;
			}
			connection.active = false;
		}
	}
	if (listen_fd_ >= 0)
	{
		close(listen_fd_);
		listen_fd_ = -1;
	}
	if (ring_ != nullptr && buffer_ring_ != nullptr)
	{
		(void)io_uring_free_buf_ring(
			ring_->raw(),
			buffer_ring_,
			static_cast<unsigned>(recv_capacity_),
			static_cast<int>(kRecvBufferGroup));
		buffer_ring_ = nullptr;
	}
	use_buffer_ring_ = false;
	ring_.reset();
}

} // namespace catena::validator
