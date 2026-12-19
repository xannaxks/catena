#include "validator/worker/propagate_thread.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "validator/core/batch.hpp"
#include "validator/storage/serialization/codec.hpp"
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

bool isPeerConfigured(const NetworkConfig& config, ValidatorId id)
{
	for (const auto& peer : config.peers)
	{
		if (peer.id == id)
		{
			return true;
		}
	}
	return false;
}

} // namespace

PropagateThread::PropagateThread(
	const WorkerConfig& worker_config,
	const NetworkConfig& network_config,
	WorkerQueues& queues,
	BufferPool& batch_pool,
	WorkerStats& stats)
	: worker_config_(worker_config)
	, network_config_(network_config)
	, queues_(queues)
	, batch_pool_(batch_pool)
	, stats_(stats)
	, tracker_(worker_config.dissemination_ack_threshold)
	, max_peer_frame_size_(worker_config.max_batch_size + kBatchWireOverhead + 1)
	, max_buffered_bytes_(max_peer_frame_size_ + 4 + 65536)
	, outbox_limit_(max_peer_frame_size_ + 4 + 8192)
	, max_pending_acks_(std::max<std::size_t>(
		  64,
		  worker_config.persistence_completion_queue_capacity * 2))
{
	connections_.reserve(worker_config_.max_peer_connections);
	for (std::size_t i = 0; i < worker_config_.max_peer_connections; ++i)
	{
		connections_.emplace_back(max_peer_frame_size_, max_buffered_bytes_);
	}
}

PropagateThread::~PropagateThread()
{
	stop();
	cleanup();
}

Status PropagateThread::start()
{
	const auto listen_status = setupListener();
	if (!listen_status.ok())
	{
		return listen_status;
	}
	const auto target_status = setupOutgoingTargets();
	if (!target_status.ok())
	{
		cleanup();
		return target_status;
	}
	try
	{
		thread_ = std::thread(&PropagateThread::run, this);
	}
	catch (const std::exception& error)
	{
		cleanup();
		return Status::error(
			ErrorCode::invalid_state,
			std::string("failed to start Propagate thread: ") + error.what());
	}
	return Status::success();
}

void PropagateThread::stop()
{
	stop_requested_.store(true, std::memory_order_release);
	if (thread_.joinable())
	{
		thread_.join();
	}
	cleanup();
}

void PropagateThread::cleanup()
{
	if (listen_fd_ >= 0)
	{
		::close(listen_fd_);
		listen_fd_ = -1;
	}
	for (std::size_t i = 0; i < connections_.size(); ++i)
	{
		Connection& connection = connections_[i];
		if (connection.fd >= 0)
		{
			::close(connection.fd);
			connection.fd = -1;
		}
		connection.state = ConnectionState::free_slot;
		connection.outgoing = false;
		connection.expected_peer = kInvalidValidatorId;
		connection.peer_id = kInvalidValidatorId;
		connection.hello_received = false;
		connection.blocked = false;
		connection.decoder.clear();
		connection.outbox.clear();
		connection.outbox_offset = 0;
	}
	peer_conn_.clear();
	pending_incoming_.clear();
	pending_acks_.clear();
	pending_completions_.clear();
}

Status PropagateThread::setupListener()
{
	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	hints.ai_flags = AI_PASSIVE;

	addrinfo* results = nullptr;
	const std::string port_text = std::to_string(network_config_.worker_peer_port);
	const int lookup = getaddrinfo(
		network_config_.listen_host.c_str(),
		port_text.c_str(),
		&hints,
		&results);
	if (lookup != 0 || results == nullptr)
	{
		return Status::error(
			ErrorCode::connection_error,
			"failed to resolve peer listen address");
	}

	int listener = -1;
	for (auto* ai = results; ai != nullptr; ai = ai->ai_next)
	{
		const int fd = ::socket(
			ai->ai_family,
			ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
			ai->ai_protocol);
		if (fd < 0)
		{
			continue;
		}
		const int reuse = 1;
		(void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
		if (::bind(fd, ai->ai_addr, ai->ai_addrlen) != 0)
		{
			::close(fd);
			continue;
		}
		if (::listen(fd, static_cast<int>(worker_config_.max_peer_connections)) != 0)
		{
			::close(fd);
			continue;
		}
		listener = fd;
		break;
	}
	freeaddrinfo(results);

	if (listener < 0)
	{
		return Status::error(
			ErrorCode::connection_error,
			"failed to bind peer listen socket");
	}

	sockaddr_storage address{};
	socklen_t address_length = sizeof(address);
	if (::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &address_length) != 0)
	{
		::close(listener);
		return Status::error(ErrorCode::connection_error, "failed to query peer listen port");
	}
	if (address.ss_family == AF_INET)
	{
		const auto* v4 = reinterpret_cast<const sockaddr_in*>(&address);
		bound_port_ = ntohs(v4->sin_port);
	}
	else if (address.ss_family == AF_INET6)
	{
		const auto* v6 = reinterpret_cast<const sockaddr_in6*>(&address);
		bound_port_ = ntohs(v6->sin6_port);
	}
	else
	{
		bound_port_ = network_config_.worker_peer_port;
	}
	listen_fd_ = listener;
	return Status::success();
}

Status PropagateThread::setupOutgoingTargets()
{
	for (const auto& peer : network_config_.peers)
	{
		if (peer.id == network_config_.validator_id)
		{
			continue;
		}
		if (peer.id < network_config_.validator_id)
		{
			// Lower-id validators connect to higher-id validators.
			continue;
		}
		std::size_t slot = connections_.size();
		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			if (connections_[i].state == ConnectionState::free_slot)
			{
				slot = i;
				break;
			}
		}
		if (slot == connections_.size())
		{
			return Status::error(
				ErrorCode::invalid_state,
				"max_peer_connections is too small for configured peers");
		}
		Connection& connection = connections_[slot];
		connection.state = ConnectionState::disconnected;
		connection.outgoing = true;
		connection.expected_peer = peer.id;
		connection.peer_id = kInvalidValidatorId;
		connection.hello_received = false;
		connection.blocked = false;
		connection.fd = -1;
		connection.host = peer.host;
		connection.port = peer.worker_port;
		connection.decoder.clear();
		connection.outbox.clear();
		connection.outbox_offset = 0;
		connection.next_connect_ms = 0;
		connection.last_activity_ms = 0;
	}
	return Status::success();
}

void PropagateThread::run()
{
	applyThreadCpuAffinity(worker_config_.propagate_cpu);
	while (!stop_requested_.load(std::memory_order_acquire))
	{
		const auto now_ms = monotonicNowMs();

		flushPendingCompletions();
		processOutboundBatches(now_ms);
		processPersistenceCompletions();
		flushPendingAcks();
		processRetries(now_ms);

		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			Connection& connection = connections_[i];
			if (connection.state == ConnectionState::disconnected
				&& connection.outgoing
				&& now_ms >= connection.next_connect_ms)
			{
				attemptConnect(i, now_ms);
			}
			else if (connection.state == ConnectionState::connected
				&& connection.decoder.buffered() > 0)
			{
				processPeerFrames(i, now_ms);
			}
		}

		std::vector<pollfd> poll_fds;
		std::vector<std::size_t> connection_indices;
		poll_fds.reserve(connections_.size() + 1);
		connection_indices.reserve(connections_.size());

		if (listen_fd_ >= 0)
		{
			::pollfd listener{};
			listener.fd = listen_fd_;
			listener.events = POLLIN;
			poll_fds.push_back(listener);
			connection_indices.push_back(connections_.size());
		}

		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			const Connection& connection = connections_[i];
			if (connection.fd < 0)
			{
				continue;
			}
			short events = 0;
			if (connection.state == ConnectionState::connecting)
			{
				events = POLLOUT;
			}
			else if (connection.state == ConnectionState::connected)
			{
				if (!connection.blocked)
				{
					events |= POLLIN;
				}
				if (connection.outbox_offset < connection.outbox.size())
				{
					events |= POLLOUT;
				}
			}
			::pollfd entry{};
			entry.fd = connection.fd;
			entry.events = events;
			poll_fds.push_back(entry);
			connection_indices.push_back(i);
		}

		const int timeout_ms = worker_config_.busy_polling ? 0 : 1;
		const int ready = ::poll(
			poll_fds.data(),
			static_cast<nfds_t>(poll_fds.size()),
			timeout_ms);
		if (ready > 0)
		{
			handlePollEvents(poll_fds, connection_indices, now_ms);
		}
		else if (ready < 0 && errno != EINTR)
		{
			std::this_thread::sleep_for(std::chrono::microseconds(100));
		}

		flushAllSends();
		if (!worker_config_.busy_polling)
		{
			std::this_thread::sleep_for(std::chrono::microseconds(100));
		}
		else
		{
			std::this_thread::yield();
		}
	}
}

void PropagateThread::attemptConnect(std::size_t index, std::uint64_t now_ms)
{
	if (index >= connections_.size())
	{
		return;
	}
	Connection& connection = connections_[index];
	if (connection.state != ConnectionState::disconnected
		|| !connection.outgoing
		|| connection.fd >= 0)
	{
		return;
	}

	connection.outbox = encodePeerHelloFrame(network_config_.validator_id);
	connection.outbox_offset = 0;

	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	hints.ai_flags = AI_NUMERICSERV;

	addrinfo* results = nullptr;
	const std::string port_text = std::to_string(connection.port);
	const int lookup = getaddrinfo(
		connection.host.c_str(),
		port_text.c_str(),
		&hints,
		&results);
	if (lookup != 0 || results == nullptr)
	{
		connection.next_connect_ms =
			now_ms + worker_config_.propagation_retry_interval_ms;
		return;
	}

	int connected_fd = -1;
	bool in_progress = false;
	bool connected_now = false;
	for (auto* ai = results; ai != nullptr; ai = ai->ai_next)
	{
		const int fd = ::socket(
			ai->ai_family,
			ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
			ai->ai_protocol);
		if (fd < 0)
		{
			continue;
		}
		const int result = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
		if (result == 0)
		{
			connected_fd = fd;
			connected_now = true;
			break;
		}
		if (errno == EINPROGRESS)
		{
			connected_fd = fd;
			in_progress = true;
			break;
		}
		::close(fd);
	}
	freeaddrinfo(results);

	if (connected_fd < 0)
	{
		connection.next_connect_ms =
			now_ms + worker_config_.propagation_retry_interval_ms;
		return;
	}
	(void)in_progress;
	connection.fd = connected_fd;
	connection.state = connected_now
		? ConnectionState::connected
		: ConnectionState::connecting;
	connection.last_activity_ms = now_ms;
	if (connected_now)
	{
		flushConnectionSend(index);
	}
}

void PropagateThread::acceptIncoming(std::uint64_t now_ms)
{
	for (;;)
	{
		const int fd = ::accept4(
			listen_fd_,
			nullptr,
			nullptr,
			SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (fd < 0)
		{
			if (errno == EINTR)
			{
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK)
			{
				return;
			}
			return;
		}
		std::size_t slot = connections_.size();
		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			if (connections_[i].state == ConnectionState::free_slot)
			{
				slot = i;
				break;
			}
		}
		if (slot == connections_.size())
		{
			::close(fd);
			continue;
		}
		Connection& connection = connections_[slot];
		connection.state = ConnectionState::connected;
		connection.outgoing = false;
		connection.expected_peer = kInvalidValidatorId;
		connection.peer_id = kInvalidValidatorId;
		connection.hello_received = false;
		connection.blocked = false;
		connection.fd = fd;
		connection.host.clear();
		connection.port = 0;
		connection.decoder.clear();
		connection.outbox = encodePeerHelloFrame(network_config_.validator_id);
		connection.outbox_offset = 0;
		connection.next_connect_ms = 0;
		connection.last_activity_ms = now_ms;
		flushConnectionSend(slot);
	}
}

void PropagateThread::handlePollEvents(
	const std::vector<::pollfd>& poll_fds,
	const std::vector<std::size_t>& connection_indices,
	std::uint64_t now_ms)
{
	for (std::size_t entry_index = 0; entry_index < poll_fds.size(); ++entry_index)
	{
		const ::pollfd& entry = poll_fds[entry_index];
		if (entry.revents == 0)
		{
			continue;
		}
		const std::size_t connection_index = connection_indices[entry_index];
		if (connection_index == connections_.size())
		{
			if (listen_fd_ >= 0 && (entry.revents & POLLIN) != 0)
			{
				acceptIncoming(now_ms);
			}
			continue;
		}
		Connection& connection = connections_[connection_index];
		if ((entry.revents & (POLLERR | POLLNVAL)) != 0)
		{
			closeConnection(connection_index, now_ms);
			continue;
		}
		if (connection.state == ConnectionState::connecting)
		{
			if ((entry.revents & (POLLOUT | POLLHUP)) != 0)
			{
				int socket_error = 0;
				socklen_t error_length = sizeof(socket_error);
				const int queried = ::getsockopt(
					connection.fd,
					SOL_SOCKET,
					SO_ERROR,
					&socket_error,
					&error_length);
				if (queried == 0 && socket_error == 0)
				{
					connection.state = ConnectionState::connected;
					connection.last_activity_ms = now_ms;
					flushConnectionSend(connection_index);
				}
				else
				{
					closeConnection(connection_index, now_ms);
				}
			}
			continue;
		}
		if (connection.state != ConnectionState::connected)
		{
			continue;
		}
		if ((entry.revents & POLLIN) != 0 && !connection.blocked)
		{
			receiveOnConnection(connection_index, now_ms);
		}
		if (connections_[connection_index].state != ConnectionState::connected)
		{
			continue;
		}
		if ((entry.revents & POLLOUT) != 0)
		{
			flushConnectionSend(connection_index);
		}
		if (connections_[connection_index].state == ConnectionState::connected
			&& (entry.revents & POLLHUP) != 0)
		{
			closeConnection(connection_index, now_ms);
		}
	}
}

void PropagateThread::receiveOnConnection(std::size_t index, std::uint64_t now_ms)
{
	std::array<std::byte, 16384> buffer{};
	for (;;)
	{
		if (connections_[index].state != ConnectionState::connected)
		{
			return;
		}
		const int fd = connections_[index].fd;
		const ssize_t received = ::recv(
			fd,
			buffer.data(),
			buffer.size(),
			0);
		if (received > 0)
		{
			const auto appended = connections_[index].decoder.append(
				std::span<const std::byte>(
					buffer.data(),
					static_cast<std::size_t>(received)));
			if (!appended.ok())
			{
				closeConnection(index, now_ms);
				return;
			}
			connections_[index].last_activity_ms = now_ms;
			processPeerFrames(index, now_ms);
			if (connections_[index].state != ConnectionState::connected
				|| connections_[index].blocked)
			{
				return;
			}
			continue;
		}
		if (received == 0)
		{
			closeConnection(index, now_ms);
			return;
		}
		if (errno == EINTR)
		{
			continue;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK)
		{
			return;
		}
		closeConnection(index, now_ms);
		return;
	}
}

void PropagateThread::processPeerFrames(std::size_t index, std::uint64_t now_ms)
{
	for (;;)
	{
		if (connections_[index].state != ConnectionState::connected)
		{
			return;
		}
		Connection& connection = connections_[index];
		if (connection.blocked)
		{
			connection.blocked = false;
		}
		auto peeked = connection.decoder.peek();
		if (!peeked)
		{
			closeConnection(index, now_ms);
			return;
		}
		if (!peeked->has_value())
		{
			return;
		}
		const std::span<const std::byte> frame = **peeked;
		if (frame.empty())
		{
			closeConnection(index, now_ms);
			return;
		}
		const auto message_type = peerMessageType(frame);
		if (!message_type)
		{
			closeConnection(index, now_ms);
			return;
		}

		bool keep_connection = true;
		switch (*message_type)
		{
		case PeerMessageType::hello:
			keep_connection = handleHello(index, frame);
			break;
		case PeerMessageType::ack:
			keep_connection = handleAck(index, frame);
			break;
		case PeerMessageType::batch:
			keep_connection = handleIncomingBatch(index, frame);
			break;
		default:
			keep_connection = false;
			break;
		}
		if (!keep_connection)
		{
			closeConnection(index, now_ms);
			return;
		}
		if (connections_[index].blocked)
		{
			return;
		}
		connections_[index].last_activity_ms = now_ms;
		connections_[index].decoder.consume();
	}
}

bool PropagateThread::handleHello(std::size_t index, std::span<const std::byte> frame)
{
	auto hello = decodePeerHello(frame);
	if (!hello || hello->version != kPeerProtocolVersion)
	{
		return false;
	}
	Connection& connection = connections_[index];
	if (connection.hello_received)
	{
		return false;
	}
	const auto peer_id = hello->validator_id;
	if (peer_id == network_config_.validator_id
		|| !isPeerConfigured(network_config_, peer_id))
	{
		return false;
	}
	if (connection.outgoing && peer_id != connection.expected_peer)
	{
		return false;
	}
	if (peer_conn_.find(peer_id) != peer_conn_.end())
	{
		return false;
	}
	connection.peer_id = peer_id;
	connection.hello_received = true;
	peer_conn_[peer_id] = index;
	++stats_.connected_peers;
	return true;
}

bool PropagateThread::handleAck(std::size_t index, std::span<const std::byte> frame)
{
	Connection& connection = connections_[index];
	if (!connection.hello_received)
	{
		return false;
	}
	auto ack = decodePeerAck(frame);
	if (!ack || ack->version != kPeerProtocolVersion)
	{
		return false;
	}
	std::uint32_t acknowledged_peers = 0;
	const auto outcome = tracker_.recordAck(
		ack->batch_hash,
		connection.peer_id,
		ack->status == kPeerAckSuccess,
		acknowledged_peers);
	if (outcome == AckOutcome::threshold_reached)
	{
		const auto* entry = tracker_.find(ack->batch_hash);
		if (entry != nullptr)
		{
			OutboundBatch batch = entry->batch;
			batch_pool_.release(batch.buffer_slot);
			tracker_.remove(ack->batch_hash);
			emitCompletion(batch, acknowledged_peers);
		}
	}
	return true;
}

bool PropagateThread::handleIncomingBatch(
	std::size_t index,
	std::span<const std::byte> frame)
{
	Connection& connection = connections_[index];
	if (!connection.hello_received)
	{
		return false;
	}
	const auto encoded_batch = frame.subspan(1);
	auto decoded = decodeBatch(encoded_batch);
	if (!decoded)
	{
		return false;
	}
	const auto validation = validateBatch(*decoded, worker_config_.max_batch_size);
	if (!validation.ok())
	{
		return false;
	}

	const auto slot = batch_pool_.acquire();
	if (slot == kInvalidBufferSlot)
	{
		connection.blocked = true;
		return true;
	}
	const auto storage = batch_pool_.buffer(slot);
	if (encoded_batch.size() > storage.size())
	{
		batch_pool_.release(slot);
		return false;
	}
	std::memcpy(storage.data(), encoded_batch.data(), encoded_batch.size());

	IncomingBatch incoming{};
	incoming.batch = decoded->descriptor;
	incoming.buffer_slot = slot;
	incoming.payload_length = static_cast<std::uint32_t>(encoded_batch.size());
	if (!queues_.batch_inbound.push(incoming))
	{
		batch_pool_.release(slot);
		connection.blocked = true;
		return true;
	}

	auto& waiters = pending_incoming_[decoded->descriptor.hash].waiters;
	if (std::find(waiters.begin(), waiters.end(), connection.peer_id) == waiters.end())
	{
		waiters.push_back(connection.peer_id);
	}
	++stats_.peer_batches_received;
	return true;
}

bool PropagateThread::enqueueFrame(Connection& connection, std::span<const std::byte> frame)
{
	if (connection.outbox_offset == connection.outbox.size())
	{
		connection.outbox.clear();
		connection.outbox_offset = 0;
	}
	const std::size_t pending = connection.outbox.size() - connection.outbox_offset;
	if (pending + frame.size() > outbox_limit_)
	{
		return false;
	}
	connection.outbox.insert(
		connection.outbox.end(),
		frame.begin(),
		frame.end());
	return true;
}

void PropagateThread::flushConnectionSend(std::size_t index)
{
	if (index >= connections_.size())
	{
		return;
	}
	Connection& connection = connections_[index];
	if (connection.state != ConnectionState::connected || connection.fd < 0)
	{
		return;
	}
	while (connection.outbox_offset < connection.outbox.size())
	{
		const ssize_t sent = ::send(
			connection.fd,
			connection.outbox.data() + connection.outbox_offset,
			connection.outbox.size() - connection.outbox_offset,
			MSG_NOSIGNAL);
		if (sent > 0)
		{
			connection.outbox_offset += static_cast<std::size_t>(sent);
			continue;
		}
		if (sent < 0 && errno == EINTR)
		{
			continue;
		}
		if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		{
			return;
		}
		closeConnection(index, monotonicNowMs());
		return;
	}
	connection.outbox.clear();
	connection.outbox_offset = 0;
}

bool PropagateThread::sendBatchFrameToPeer(
	ValidatorId peer_id,
	std::span<const std::byte> frame)
{
	auto it = peer_conn_.find(peer_id);
	if (it == peer_conn_.end())
	{
		return false;
	}
	const std::size_t index = it->second;
	Connection& connection = connections_[index];
	if (connection.state != ConnectionState::connected
		|| !connection.hello_received)
	{
		return false;
	}
	if (!enqueueFrame(connection, frame))
	{
		return false;
	}
	flushConnectionSend(index);
	++stats_.peer_batches_sent;
	return true;
}

void PropagateThread::closeConnection(std::size_t index, std::uint64_t now_ms)
{
	if (index >= connections_.size())
	{
		return;
	}
	Connection& connection = connections_[index];
	if (connection.fd >= 0)
	{
		::close(connection.fd);
		connection.fd = -1;
	}
	if (connection.hello_received && connection.peer_id != kInvalidValidatorId)
	{
		auto it = peer_conn_.find(connection.peer_id);
		if (it != peer_conn_.end() && it->second == index)
		{
			peer_conn_.erase(it);
		}
		if (stats_.connected_peers.load(std::memory_order_relaxed) > 0)
		{
			--stats_.connected_peers;
		}
	}
	const bool was_outgoing = connection.outgoing;
	const ValidatorId expected = connection.expected_peer;
	const std::string host = connection.host;
	const std::uint16_t port = connection.port;

	connection.state = was_outgoing
		? ConnectionState::disconnected
		: ConnectionState::free_slot;
	connection.outgoing = was_outgoing;
	connection.expected_peer = was_outgoing ? expected : kInvalidValidatorId;
	connection.peer_id = kInvalidValidatorId;
	connection.hello_received = false;
	connection.blocked = false;
	connection.decoder.clear();
	connection.outbox.clear();
	connection.outbox_offset = 0;
	connection.last_activity_ms = 0;
	if (was_outgoing)
	{
		connection.host = host;
		connection.port = port;
		connection.next_connect_ms =
			now_ms + worker_config_.propagation_retry_interval_ms;
	}
	else
	{
		connection.host.clear();
		connection.port = 0;
		connection.next_connect_ms = 0;
	}
}

void PropagateThread::processPersistenceCompletions()
{
	while (pending_acks_.size() < max_pending_acks_)
	{
		PersistenceCompletionEvent event{};
		if (!queues_.persistence_completion.pop(event))
		{
			break;
		}
		auto it = pending_incoming_.find(event.batch.hash);
		if (it == pending_incoming_.end())
		{
			continue;
		}
		PeerAck ack{};
		ack.version = kPeerProtocolVersion;
		ack.status = (event.outcome == PersistenceOutcome::persisted
						 || event.outcome == PersistenceOutcome::already_persisted)
			? kPeerAckSuccess
			: kPeerAckFailure;
		ack.batch_id = event.batch.id;
		ack.batch_hash = event.batch.hash;
		for (const auto peer : it->second.waiters)
		{
			PendingAck pending{};
			pending.peer = peer;
			pending.ack = ack;
			pending_acks_.push_back(pending);
		}
		pending_incoming_.erase(it);
	}
}

void PropagateThread::flushPendingAcks()
{
	std::size_t index = 0;
	while (index < pending_acks_.size())
	{
		const PendingAck& pending = pending_acks_[index];
		auto it = peer_conn_.find(pending.peer);
		if (it == peer_conn_.end())
		{
			pending_acks_.erase(pending_acks_.begin() + static_cast<std::ptrdiff_t>(index));
			continue;
		}
		const std::size_t connection_index = it->second;
		Connection& connection = connections_[connection_index];
		if (connection.state != ConnectionState::connected
			|| !connection.hello_received)
		{
			pending_acks_.erase(pending_acks_.begin() + static_cast<std::ptrdiff_t>(index));
			continue;
		}
		const auto frame = encodePeerAckFrame(pending.ack);
		if (!enqueueFrame(connection, frame))
		{
			++index;
			continue;
		}
		flushConnectionSend(connection_index);
		pending_acks_.erase(pending_acks_.begin() + static_cast<std::ptrdiff_t>(index));
	}
}

void PropagateThread::processOutboundBatches(std::uint64_t now_ms)
{
	for (std::size_t processed = 0; processed < 64; ++processed)
	{
		OutboundBatch outbound{};
		if (!queues_.batch_outbound.pop(outbound))
		{
			return;
		}
		if (outbound.buffer_slot == kInvalidBufferSlot
			|| outbound.payload_length == 0
			|| outbound.payload_length > batch_pool_.slotSize())
		{
			if (outbound.buffer_slot != kInvalidBufferSlot)
			{
				batch_pool_.release(outbound.buffer_slot);
			}
			continue;
		}
		bool completion_due = false;
		if (!tracker_.add(outbound, now_ms, completion_due))
		{
			batch_pool_.release(outbound.buffer_slot);
			continue;
		}
		const auto storage = batch_pool_.buffer(outbound.buffer_slot);
		const auto payload = storage.first(outbound.payload_length);
		const auto frame = encodePeerBatchFrame(payload);
		for (const auto& peer : network_config_.peers)
		{
			if (peer.id == network_config_.validator_id)
			{
				continue;
			}
			if (tracker_.isAcked(outbound.batch.hash, peer.id))
			{
				continue;
			}
			(void)sendBatchFrameToPeer(peer.id, frame);
		}
		if (completion_due)
		{
			const auto hash = outbound.batch.hash;
			batch_pool_.release(outbound.buffer_slot);
			tracker_.remove(hash);
			emitCompletion(outbound, 0);
		}
	}
}

void PropagateThread::processRetries(std::uint64_t now_ms)
{
	const auto candidates = tracker_.collectRetryCandidates(
		now_ms,
		worker_config_.propagation_retry_interval_ms);
	for (const auto* candidate : candidates)
	{
		if (candidate == nullptr)
		{
			continue;
		}
		const OutboundBatch batch = candidate->batch;
		const auto hash = batch.batch.hash;
		if (!tracker_.contains(hash))
		{
			continue;
		}
		if (batch.buffer_slot == kInvalidBufferSlot
			|| batch.payload_length == 0
			|| batch.payload_length > batch_pool_.slotSize())
		{
			batch_pool_.release(batch.buffer_slot);
			tracker_.remove(hash);
			continue;
		}
		const std::uint32_t retries = tracker_.markRetried(hash, now_ms);
		if (retries > worker_config_.propagation_retry_limit)
		{
			batch_pool_.release(batch.buffer_slot);
			tracker_.remove(hash);
			++stats_.retries_exhausted;
			continue;
		}
		const auto storage = batch_pool_.buffer(batch.buffer_slot);
		const auto payload = storage.first(batch.payload_length);
		const auto frame = encodePeerBatchFrame(payload);
		for (const auto& peer : network_config_.peers)
		{
			if (peer.id == network_config_.validator_id)
			{
				continue;
			}
			if (tracker_.isAcked(hash, peer.id))
			{
				continue;
			}
			(void)sendBatchFrameToPeer(peer.id, frame);
		}
	}
}

void PropagateThread::flushPendingCompletions()
{
	while (!pending_completions_.empty())
	{
		if (!queues_.dissemination_completion.push(pending_completions_.front()))
		{
			return;
		}
		pending_completions_.erase(pending_completions_.begin());
	}
}

void PropagateThread::emitCompletion(
	const OutboundBatch& batch,
	std::uint32_t acknowledged_peers)
{
	DisseminationCompletionEvent event{};
	event.batch = batch.batch;
	event.acknowledged_peers = acknowledged_peers;
	event.timestamp = batch.timestamp;
	pending_completions_.push_back(event);
}

void PropagateThread::flushAllSends()
{
	for (std::size_t i = 0; i < connections_.size(); ++i)
	{
		if (connections_[i].state == ConnectionState::connected)
		{
			flushConnectionSend(i);
		}
	}
}

} // namespace catena::validator
