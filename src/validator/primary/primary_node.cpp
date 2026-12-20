#include "validator/primary/primary_node.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <set>
#include <span>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "validator/primary/bullshark.hpp"
#include "validator/primary/consensus.hpp"
#include "validator/primary/dag.hpp"
#include "validator/primary/framing.hpp"
#include "validator/storage/block_store.hpp"
#include "validator/storage/certificate_store.hpp"
#include "validator/storage/database.hpp"
#include "validator/storage/serialization/codec.hpp"
#include "validator/worker/framing.hpp"
#include "validator/worker/thread_util.hpp"

namespace catena::validator {

namespace {

constexpr std::uint64_t kHeaderRetryIntervalMs = 50;
constexpr std::uint64_t kReconnectIntervalMs = 50;
constexpr std::size_t kCanonicalHeaderFixedBytes = 1 + 4 + 8 + 8 + 4 + 4;
constexpr std::size_t kCanonicalDescriptorBytes = 56;
constexpr std::size_t kCanonicalParentBytes = kHashSize;

enum class ConnectionState : std::uint8_t {
	free_slot = 0,
	disconnected,
	connecting,
	connected,
};

enum class ParentStatus : std::uint8_t {
	ready,
	missing,
	invalid,
};

std::uint64_t monotonicNowMs()
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

std::uint64_t wallClockNowMs()
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch())
			.count());
}

std::span<const std::byte> stringBytes(const std::string& text)
{
	return std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(text.data()),
		text.size());
}

} // namespace

struct PrimaryNode::Impl {
	struct Connection {
		ConnectionState state{ConnectionState::free_slot};
		bool outgoing{false};
		bool hello_sent{false};
		bool hello_received{false};
		ValidatorId expected_peer{kInvalidValidatorId};
		ValidatorId peer_id{kInvalidValidatorId};
		int fd{-1};
		std::string host;
		std::uint16_t port{0};
		std::uint64_t next_connect_ms{0};
		FrameDecoder decoder;
		std::vector<std::byte> outbox;
		std::size_t outbox_offset{0};

		Connection(std::size_t max_frame_size, std::size_t max_buffered_bytes)
			: decoder(max_frame_size, max_buffered_bytes)
		{
		}

		Connection(Connection&&) = default;
		Connection& operator=(Connection&&) = default;
		Connection(const Connection&) = delete;
		Connection& operator=(const Connection&) = delete;
	};

	struct OwnHeaderState {
		bool active{false};
		Header header{};
		std::map<ValidatorId, Signature> signatures;
		std::uint64_t last_sent_ms{0};
	};

	ValidatorConfig config_;
	Database& database_;
	BoundedSPSCRing<AvailableBatch>& available_batch_ingress_;
	SigningKey signing_key_;
	std::map<ValidatorId, PublicKey> committee_keys_;
	ValidatorId self_id_{kInvalidValidatorId};
	std::size_t committee_size_{0};
	std::size_t quorum_{0};
	std::set<ValidatorId> configured_peers_;

	PrimaryQueues queues_;
	PrimaryStats stats_;
	CertificateStore certificate_store_;
	BlockStore block_store_;
	Dag dag_;
	BullsharkOrderer orderer_;

	std::uint64_t next_own_round_{1};
	std::uint64_t next_block_height_{1};
	std::uint64_t last_executed_height_{0};
	std::deque<BatchDescriptor> pending_local_batches_;
	std::unordered_set<Hash, HashHash> seen_available_batches_;
	std::unordered_set<Hash, HashHash> outstanding_certified_batches_;
	std::unordered_set<Hash, HashHash> emitted_batches_;
	std::unordered_map<Hash, Vote, HashHash> votes_sent_;
	std::unordered_set<Hash, HashHash> pending_header_digests_;
	std::deque<Header> pending_headers_;
	std::unordered_set<Hash, HashHash> pending_certificate_hashes_;
	std::deque<Certificate> pending_certificates_;
	OwnHeaderState own_header_;
	std::deque<OrderedBatchOutput> pending_ordered_outputs_;

	std::size_t max_frame_size_{0};
	std::size_t max_buffered_bytes_{0};
	std::size_t outbox_limit_{0};
	std::size_t max_pending_bytes_{0};
	std::size_t pending_bytes_{0};
	std::vector<Connection> connections_;
	std::map<ValidatorId, std::size_t> peer_conn_;
	std::map<ValidatorId, std::deque<std::vector<std::byte>>> pending_by_peer_;
	std::array<std::byte, 65536> read_buffer_{};

	int listen_fd_{-1};
	std::atomic<std::uint16_t> bound_port_{0};
	std::atomic<bool> running_{false};
	std::atomic<bool> stop_requested_{false};
	bool started_{false};
	std::thread thread_;

	Impl(
		const ValidatorConfig& config,
		Database& database,
		BoundedSPSCRing<AvailableBatch>& available_batch_ingress,
		const SigningKey& signing_key,
		std::map<ValidatorId, PublicKey> committee_keys)
		: config_(config)
		, database_(database)
		, available_batch_ingress_(available_batch_ingress)
		, signing_key_(signing_key)
		, committee_keys_(std::move(committee_keys))
		, self_id_(config.network.validator_id)
		, committee_size_(config.primary.committee_size)
		, quorum_(config.primary.quorumSize())
		, queues_(config.primary)
		, certificate_store_(database, true)
		, block_store_(database, true)
		, orderer_(config.primary.committee_size, config.primary.max_faults)
	{
		for (const auto& peer : config_.network.peers)
		{
			configured_peers_.insert(peer.id);
		}
		max_frame_size_ = config_.primary.header_size_limit
			+ config_.primary.committee_size * (4 + kSignatureSize)
			+ 4096;
		max_buffered_bytes_ = max_frame_size_ + 65536;
		outbox_limit_ = max_frame_size_ * 4;
		if (outbox_limit_ < 4 * 1024 * 1024)
		{
			outbox_limit_ = 4 * 1024 * 1024;
		}
		max_pending_bytes_ = max_frame_size_ * 16;
		if (max_pending_bytes_ < 16 * 1024 * 1024)
		{
			max_pending_bytes_ = 16 * 1024 * 1024;
		}
	}

	Status setupListener()
	{
		addrinfo hints{};
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_protocol = IPPROTO_TCP;
		hints.ai_flags = AI_PASSIVE;

		addrinfo* results = nullptr;
		const std::string port_text = std::to_string(config_.network.primary_port);
		const int lookup = getaddrinfo(
			config_.network.listen_host.c_str(),
			port_text.c_str(),
			&hints,
			&results);
		if (lookup != 0 || results == nullptr)
		{
			return Status::error(
				ErrorCode::connection_error,
				"failed to resolve Primary listen address");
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
			const int backlog = static_cast<int>(
				std::max<std::size_t>(8, committee_size_ * 2));
			if (::listen(fd, backlog) != 0)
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
				"failed to bind Primary listen socket");
		}

		sockaddr_storage address{};
		socklen_t address_length = sizeof(address);
		if (::getsockname(
				listener,
				reinterpret_cast<sockaddr*>(&address),
				&address_length)
			!= 0)
		{
			::close(listener);
			return Status::error(
				ErrorCode::connection_error,
				"failed to query Primary listen port");
		}
		std::uint16_t port = config_.network.primary_port;
		if (address.ss_family == AF_INET)
		{
			const auto* v4 = reinterpret_cast<const sockaddr_in*>(&address);
			port = ntohs(v4->sin_port);
		}
		else if (address.ss_family == AF_INET6)
		{
			const auto* v6 = reinterpret_cast<const sockaddr_in6*>(&address);
			port = ntohs(v6->sin6_port);
		}
		bound_port_.store(port, std::memory_order_release);
		listen_fd_ = listener;
		return Status::success();
	}

	void setupConnections()
	{
		const std::size_t max_slots = committee_size_ * 2 + 4;
		connections_.reserve(max_slots);
		for (std::size_t i = 0; i < max_slots; ++i)
		{
			connections_.emplace_back(max_frame_size_, max_buffered_bytes_);
		}

		std::size_t slot = 0;
		for (const auto& peer : config_.network.peers)
		{
			if (peer.id == self_id_ || peer.id < self_id_)
			{
				continue;
			}
			if (slot >= connections_.size())
			{
				break;
			}
			Connection& connection = connections_[slot];
			connection.state = ConnectionState::disconnected;
			connection.outgoing = true;
			connection.expected_peer = peer.id;
			connection.host = peer.host;
			connection.port = peer.primary_port;
			connection.next_connect_ms = 0;
			++slot;
		}
	}

	void cleanup()
	{
		if (listen_fd_ >= 0)
		{
			::close(listen_fd_);
			listen_fd_ = -1;
		}
		for (auto& connection : connections_)
		{
			if (connection.fd >= 0)
			{
				::close(connection.fd);
				connection.fd = -1;
			}
			connection.state = ConnectionState::free_slot;
			connection.outgoing = false;
			connection.hello_sent = false;
			connection.hello_received = false;
			connection.expected_peer = kInvalidValidatorId;
			connection.peer_id = kInvalidValidatorId;
			connection.decoder.clear();
			connection.outbox.clear();
			connection.outbox_offset = 0;
		}
		peer_conn_.clear();
		pending_by_peer_.clear();
		pending_bytes_ = 0;
		stats_.connected_peers.store(0, std::memory_order_relaxed);
	}

	ParentStatus checkParents(const Header& header) const
	{
		if (header.round == 1)
		{
			return header.parents.empty() ? ParentStatus::ready : ParentStatus::invalid;
		}
		std::set<ValidatorId> authors;
		for (const auto& parent_hash : header.parents)
		{
			const Certificate* parent = dag_.get(parent_hash);
			if (parent == nullptr)
			{
				return ParentStatus::missing;
			}
			if (parent->header.round + 1 != header.round)
			{
				return ParentStatus::invalid;
			}
			if (!authors.insert(parent->header.author).second)
			{
				return ParentStatus::invalid;
			}
		}
		return ParentStatus::ready;
	}

	void closeConnection(std::size_t index)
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
		if (connection.peer_id != kInvalidValidatorId)
		{
			const auto it = peer_conn_.find(connection.peer_id);
			if (it != peer_conn_.end() && it->second == index)
			{
				peer_conn_.erase(it);
			}
		}
		connection.hello_sent = false;
		connection.hello_received = false;
		connection.peer_id = kInvalidValidatorId;
		connection.decoder.clear();
		connection.outbox.clear();
		connection.outbox_offset = 0;
		if (connection.outgoing)
		{
			connection.state = ConnectionState::disconnected;
			connection.next_connect_ms = monotonicNowMs() + kReconnectIntervalMs;
		}
		else
		{
			connection.state = ConnectionState::free_slot;
			connection.expected_peer = kInvalidValidatorId;
			connection.host.clear();
			connection.port = 0;
		}
		stats_.connected_peers.store(peer_conn_.size(), std::memory_order_relaxed);
	}

	bool enqueueFrameToConnection(std::size_t index, const std::vector<std::byte>& frame)
	{
		if (index >= connections_.size())
		{
			return false;
		}
		Connection& connection = connections_[index];
		if (connection.state != ConnectionState::connected)
		{
			return false;
		}
		const std::size_t queued = connection.outbox.size() - connection.outbox_offset;
		if (queued + frame.size() > outbox_limit_)
		{
			return false;
		}
		connection.outbox.insert(
			connection.outbox.end(),
			frame.begin(),
			frame.end());
		return true;
	}

	bool queuePending(ValidatorId peer, const std::vector<std::byte>& frame)
	{
		if (!configured_peers_.contains(peer))
		{
			return false;
		}
		if (pending_bytes_ + frame.size() > max_pending_bytes_)
		{
			stats_.frames_dropped.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		pending_by_peer_[peer].push_back(frame);
		pending_bytes_ += frame.size();
		return true;
	}

	bool sendFrameToPeer(ValidatorId peer, const std::vector<std::byte>& frame)
	{
		if (peer == self_id_)
		{
			return true;
		}
		if (!configured_peers_.contains(peer))
		{
			return false;
		}
		const auto it = peer_conn_.find(peer);
		if (it != peer_conn_.end())
		{
			const std::size_t index = it->second;
			if (index < connections_.size()
				&& connections_[index].state == ConnectionState::connected
				&& connections_[index].hello_received)
			{
				if (enqueueFrameToConnection(index, frame))
				{
					return true;
				}
			}
		}
		return queuePending(peer, frame);
	}

	void broadcastFrame(const std::vector<std::byte>& frame)
	{
		for (const auto peer : configured_peers_)
		{
			if (peer != self_id_)
			{
				(void)sendFrameToPeer(peer, frame);
			}
		}
	}

	void flushPendingByPeer()
	{
		for (auto it = pending_by_peer_.begin(); it != pending_by_peer_.end();)
		{
			const ValidatorId peer = it->first;
			const auto conn_it = peer_conn_.find(peer);
			if (conn_it == peer_conn_.end())
			{
				++it;
				continue;
			}
			const std::size_t index = conn_it->second;
			if (index >= connections_.size()
				|| connections_[index].state != ConnectionState::connected
				|| !connections_[index].hello_received)
			{
				++it;
				continue;
			}
			auto& frames = it->second;
			while (!frames.empty())
			{
				if (!enqueueFrameToConnection(index, frames.front()))
				{
					break;
				}
				pending_bytes_ -= frames.front().size();
				frames.pop_front();
			}
			if (frames.empty())
			{
				it = pending_by_peer_.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void flushConnectionSend(std::size_t index)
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
			const std::size_t remaining =
				connection.outbox.size() - connection.outbox_offset;
			const ssize_t sent = ::send(
				connection.fd,
				connection.outbox.data() + connection.outbox_offset,
				remaining,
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
			closeConnection(index);
			return;
		}
		connection.outbox.clear();
		connection.outbox_offset = 0;
	}

	void flushAllOutboxes()
	{
		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			if (connections_[i].state == ConnectionState::connected
				&& connections_[i].outbox_offset < connections_[i].outbox.size())
			{
				flushConnectionSend(i);
			}
		}
	}

	void resendVote(ValidatorId author, const Vote& vote)
	{
		const auto encoded = encodeVote(vote);
		if (!encoded)
		{
			return;
		}
		const auto frame = encodePrimaryVoteFrame(*encoded);
		(void)sendFrameToPeer(author, frame);
	}

	void sendCertificateSnapshot(ValidatorId peer)
	{
		for (const auto* certificate : dag_.allCertificates())
		{
			const auto encoded = encodeCertificate(*certificate);
			if (!encoded)
			{
				continue;
			}
			const auto frame = encodePrimaryCertificateFrame(*encoded);
			(void)sendFrameToPeer(peer, frame);
		}
	}

	void onPeerReady(std::size_t index, ValidatorId peer)
	{
		(void)index;
		flushPendingByPeer();
		if (own_header_.active)
		{
			const auto encoded = encodeHeader(own_header_.header);
			if (encoded)
			{
				const auto frame = encodePrimaryHeaderFrame(*encoded);
				(void)sendFrameToPeer(peer, frame);
			}
		}
		sendCertificateSnapshot(peer);
	}

	void voteOnHeader(const Header& header)
	{
		const auto vote = createVote(header, self_id_, signing_key_);
		if (!vote)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		votes_sent_[header.digest] = *vote;
		resendVote(header.author, *vote);
		stats_.votes_sent.fetch_add(1, std::memory_order_relaxed);
	}

	void handleHeaderFrame(std::span<const std::byte> body)
	{
		const auto decoded = decodeHeader(body);
		if (!decoded)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		Header header = *decoded;
		if (header.author == self_id_)
		{
			return;
		}
		const auto key_it = committee_keys_.find(header.author);
		if (key_it == committee_keys_.end())
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		const Status verified = verifyHeader(
			header,
			key_it->second,
			committee_size_,
			quorum_,
			config_.primary.header_batch_limit);
		if (!verified)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		const auto canonical = encodeHeaderCanonical(header);
		if (!canonical || canonical->size() > config_.primary.header_size_limit)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		const auto sent_it = votes_sent_.find(header.digest);
		if (sent_it != votes_sent_.end())
		{
			resendVote(header.author, sent_it->second);
			return;
		}
		if (pending_header_digests_.contains(header.digest))
		{
			return;
		}
		stats_.headers_received.fetch_add(1, std::memory_order_relaxed);
		const ParentStatus parents = checkParents(header);
		if (parents == ParentStatus::invalid)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		if (parents == ParentStatus::missing)
		{
			pending_header_digests_.insert(header.digest);
			pending_headers_.push_back(std::move(header));
			return;
		}
		voteOnHeader(header);
	}

	void handleVoteFrame(std::span<const std::byte> body)
	{
		const auto decoded = decodeVote(body);
		if (!decoded)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		const Vote& vote = *decoded;
		const auto key_it = committee_keys_.find(vote.voter);
		if (key_it == committee_keys_.end())
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		const Status verified = verifyVote(vote, key_it->second, committee_size_);
		if (!verified)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		stats_.votes_received.fetch_add(1, std::memory_order_relaxed);
		if (!own_header_.active)
		{
			return;
		}
		if (vote.header_author != self_id_
			|| vote.round != own_header_.header.round
			|| !(vote.header_digest == own_header_.header.digest))
		{
			return;
		}
		if (vote.voter == self_id_
			|| own_header_.signatures.contains(vote.voter))
		{
			return;
		}
		own_header_.signatures.emplace(vote.voter, vote.signature);
		if (own_header_.signatures.size() >= quorum_)
		{
			completeOwnCertificate();
		}
	}

	void handleCertificateFrame(std::span<const std::byte> body)
	{
		const auto decoded = decodeCertificate(body);
		if (!decoded)
		{
			stats_.certificate_validation_failures.fetch_add(
				1,
				std::memory_order_relaxed);
			return;
		}
		const Certificate& certificate = *decoded;
		const Status validated = validateCertificate(
			certificate,
			committee_keys_,
			quorum_,
			config_.primary.header_batch_limit);
		if (!validated)
		{
			stats_.certificate_validation_failures.fetch_add(
				1,
				std::memory_order_relaxed);
			return;
		}
		const auto canonical = encodeHeaderCanonical(certificate.header);
		if (!canonical || canonical->size() > config_.primary.header_size_limit)
		{
			stats_.certificate_validation_failures.fetch_add(
				1,
				std::memory_order_relaxed);
			return;
		}
		if (dag_.contains(certificate.hash)
			|| pending_certificate_hashes_.contains(certificate.hash))
		{
			return;
		}
		const ParentStatus parents = checkParents(certificate.header);
		if (parents == ParentStatus::invalid)
		{
			stats_.certificate_validation_failures.fetch_add(
				1,
				std::memory_order_relaxed);
			return;
		}
		if (parents == ParentStatus::missing)
		{
			pending_certificate_hashes_.insert(certificate.hash);
			pending_certificates_.push_back(certificate);
			return;
		}
		(void)insertCertificate(certificate, false);
	}

	DagInsertResult insertCertificate(const Certificate& certificate, bool own)
	{
		const DagInsertResult result = dag_.insert(certificate);
		if (result != DagInsertResult::added)
		{
			return result;
		}
		const auto encoded = encodeCertificate(certificate);
		if (encoded)
		{
			const Status stored =
				certificate_store_.put(certificate.hash, *encoded);
			if (!stored)
			{
				stats_.certificate_store_failures.fetch_add(
					1,
					std::memory_order_relaxed);
			}
		}
		if (own)
		{
			stats_.certificates_formed.fetch_add(1, std::memory_order_relaxed);
		}
		else
		{
			stats_.certificates_received.fetch_add(1, std::memory_order_relaxed);
		}
		for (const auto& batch : certificate.header.batches)
		{
			if (!emitted_batches_.contains(batch.hash))
			{
				outstanding_certified_batches_.insert(batch.hash);
			}
		}
		return result;
	}

	void completeOwnCertificate()
	{
		if (!own_header_.active)
		{
			return;
		}
		Certificate certificate{};
		certificate.header = own_header_.header;
		certificate.signatures.reserve(own_header_.signatures.size());
		for (const auto& [validator, signature] : own_header_.signatures)
		{
			certificate.signatures.push_back(SignatureEntry{validator, signature});
		}
		const auto finalized = finalizeCertificate(certificate);
		if (!finalized)
		{
			own_header_ = OwnHeaderState{};
			stats_.certificate_validation_failures.fetch_add(
				1,
				std::memory_order_relaxed);
			return;
		}
		const Status validated = validateCertificate(
			certificate,
			committee_keys_,
			quorum_,
			config_.primary.header_batch_limit);
		if (!validated)
		{
			own_header_ = OwnHeaderState{};
			stats_.certificate_validation_failures.fetch_add(
				1,
				std::memory_order_relaxed);
			return;
		}
		const DagInsertResult inserted = insertCertificate(certificate, true);
		own_header_ = OwnHeaderState{};
		if (inserted == DagInsertResult::added)
		{
			const auto encoded = encodeCertificate(certificate);
			if (encoded)
			{
				const auto frame = encodePrimaryCertificateFrame(*encoded);
				broadcastFrame(frame);
			}
			next_own_round_ = std::max(
				next_own_round_,
				certificate.header.round + 1);
			return;
		}
		if (inserted == DagInsertResult::duplicate)
		{
			next_own_round_ = std::max(
				next_own_round_,
				certificate.header.round + 1);
			return;
		}
		stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
	}

	bool processFrame(std::size_t index, std::span<const std::byte> payload)
	{
		const auto type_result = primaryMessageType(payload);
		if (!type_result)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		const PrimaryMessageType type = *type_result;
		Connection& connection = connections_[index];
		if (type == PrimaryMessageType::hello)
		{
			if (connection.hello_received)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			const auto peer_result = decodePrimaryHello(payload);
			if (!peer_result)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			const ValidatorId peer = *peer_result;
			if (peer == self_id_
				|| peer >= committee_size_
				|| !committee_keys_.contains(peer)
				|| !configured_peers_.contains(peer))
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			if (connection.outgoing && peer != connection.expected_peer)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			const auto existing = peer_conn_.find(peer);
			if (existing != peer_conn_.end() && existing->second != index)
			{
				closeConnection(existing->second);
			}
			connection.peer_id = peer;
			connection.hello_received = true;
			peer_conn_[peer] = index;
			stats_.connected_peers.store(
				peer_conn_.size(),
				std::memory_order_relaxed);
			onPeerReady(index, peer);
			return true;
		}

		if (!connection.hello_received
			|| connection.peer_id == kInvalidValidatorId)
		{
			stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
			return false;
		}

		switch (type)
		{
		case PrimaryMessageType::hello:
			return false;
		case PrimaryMessageType::header:
		{
			const auto body = primaryPayloadBody(payload, type);
			if (!body)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			handleHeaderFrame(*body);
			return true;
		}
		case PrimaryMessageType::vote:
		{
			const auto body = primaryPayloadBody(payload, type);
			if (!body)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			handleVoteFrame(*body);
			return true;
		}
		case PrimaryMessageType::certificate:
		{
			const auto body = primaryPayloadBody(payload, type);
			if (!body)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			handleCertificateFrame(*body);
			return true;
		}
		}
		return false;
	}

	void processConnectionFrames(std::size_t index)
	{
		while (index < connections_.size()
			&& connections_[index].state == ConnectionState::connected)
		{
			auto peeked = connections_[index].decoder.peek();
			if (!peeked)
			{
				stats_.frames_dropped.fetch_add(1, std::memory_order_relaxed);
				closeConnection(index);
				return;
			}
			if (!peeked->has_value())
			{
				return;
			}
			const std::span<const std::byte> payload = **peeked;
			// processFrame may close this connection on error; only consume after a
			// successful frame so the payload span stays valid during dispatch.
			const bool ok = processFrame(index, payload);
			if (!ok)
			{
				stats_.frames_dropped.fetch_add(1, std::memory_order_relaxed);
				closeConnection(index);
				return;
			}
			if (index >= connections_.size()
				|| connections_[index].state != ConnectionState::connected)
			{
				return;
			}
			connections_[index].decoder.consume();
		}
	}

	void readConnection(std::size_t index)
	{
		if (index >= connections_.size() || connections_[index].fd < 0)
		{
			return;
		}
		for (;;)
		{
			const int fd = connections_[index].fd;
			if (fd < 0)
			{
				return;
			}
			const ssize_t received = ::recv(
				fd,
				read_buffer_.data(),
				read_buffer_.size(),
				0);
			if (received > 0)
			{
				const Status appended = connections_[index].decoder.append(
					std::span<const std::byte>(
						read_buffer_.data(),
						static_cast<std::size_t>(received)));
				if (!appended)
				{
					stats_.frames_dropped.fetch_add(1, std::memory_order_relaxed);
					closeConnection(index);
					return;
				}
				processConnectionFrames(index);
				if (connections_[index].state != ConnectionState::connected)
				{
					return;
				}
				continue;
			}
			if (received == 0)
			{
				closeConnection(index);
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
			closeConnection(index);
			return;
		}
	}

	void attemptConnect(std::size_t index, std::uint64_t now_ms)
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
		connection.outbox = encodePrimaryHelloFrame(self_id_);
		connection.outbox_offset = 0;
		connection.hello_sent = true;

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
			connection.next_connect_ms = now_ms + kReconnectIntervalMs;
			return;
		}

		int connected_fd = -1;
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
				break;
			}
			::close(fd);
		}
		freeaddrinfo(results);

		if (connected_fd < 0)
		{
			connection.outbox.clear();
			connection.outbox_offset = 0;
			connection.hello_sent = false;
			connection.next_connect_ms = now_ms + kReconnectIntervalMs;
			return;
		}
		connection.fd = connected_fd;
		connection.state = connected_now
			? ConnectionState::connected
			: ConnectionState::connecting;
		if (connected_now)
		{
			flushConnectionSend(index);
		}
	}

	void acceptIncoming(std::uint64_t now_ms)
	{
		if (listen_fd_ < 0)
		{
			return;
		}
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
			connection.fd = fd;
			connection.expected_peer = kInvalidValidatorId;
			connection.peer_id = kInvalidValidatorId;
			connection.hello_received = false;
			connection.hello_sent = true;
			connection.host.clear();
			connection.port = 0;
			connection.decoder.clear();
			connection.outbox = encodePrimaryHelloFrame(self_id_);
			connection.outbox_offset = 0;
			connection.next_connect_ms = now_ms;
			flushConnectionSend(slot);
		}
	}

	void attemptConnections(std::uint64_t now_ms)
	{
		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			Connection& connection = connections_[i];
			if (connection.state == ConnectionState::disconnected
				&& connection.outgoing
				&& now_ms >= connection.next_connect_ms)
			{
				attemptConnect(i, now_ms);
			}
		}
	}

	void pollAndProcess(std::uint64_t now_ms)
	{
		std::vector<pollfd> fds;
		std::vector<std::size_t> indices;
		fds.reserve(connections_.size() + 1);
		indices.reserve(connections_.size());
		if (listen_fd_ >= 0)
		{
			pollfd descriptor{};
			descriptor.fd = listen_fd_;
			descriptor.events = POLLIN;
			fds.push_back(descriptor);
		}
		for (std::size_t i = 0; i < connections_.size(); ++i)
		{
			Connection& connection = connections_[i];
			if (connection.state == ConnectionState::connecting
				&& connection.fd >= 0)
			{
				pollfd descriptor{};
				descriptor.fd = connection.fd;
				descriptor.events = POLLOUT;
				fds.push_back(descriptor);
				indices.push_back(i);
			}
			else if (connection.state == ConnectionState::connected
				&& connection.fd >= 0)
			{
				pollfd descriptor{};
				descriptor.fd = connection.fd;
				descriptor.events = POLLIN;
				if (connection.outbox_offset < connection.outbox.size())
				{
					descriptor.events |= POLLOUT;
				}
				fds.push_back(descriptor);
				indices.push_back(i);
			}
		}

		const int timeout = config_.primary.busy_polling ? 0 : 5;
		const int ready = ::poll(
			fds.data(),
			static_cast<nfds_t>(fds.size()),
			timeout);
		if (ready <= 0)
		{
			return;
		}

		std::size_t offset = 0;
		if (listen_fd_ >= 0)
		{
			if ((fds[0].revents & POLLIN) != 0)
			{
				acceptIncoming(now_ms);
			}
			offset = 1;
		}
		for (std::size_t k = offset; k < fds.size(); ++k)
		{
			const std::size_t index = indices[k - offset];
			if (index >= connections_.size())
			{
				continue;
			}
			const short revents = fds[k].revents;
			Connection& connection = connections_[index];
			if (connection.state == ConnectionState::connecting)
			{
				if ((revents & (POLLOUT | POLLERR | POLLHUP)) != 0)
				{
					int error = 0;
					socklen_t error_length = sizeof(error);
					const int queried = ::getsockopt(
						connection.fd,
						SOL_SOCKET,
						SO_ERROR,
						&error,
						&error_length);
					if (queried == 0 && error == 0)
					{
						connection.state = ConnectionState::connected;
						flushConnectionSend(index);
					}
					else
					{
						closeConnection(index);
					}
				}
				continue;
			}
			if (connection.state != ConnectionState::connected)
			{
				continue;
			}
			if ((revents & (POLLIN | POLLHUP)) != 0)
			{
				readConnection(index);
			}
			if (index < connections_.size()
				&& connections_[index].state == ConnectionState::connected
				&& (revents & POLLOUT) != 0)
			{
				flushConnectionSend(index);
			}
			if (index < connections_.size()
				&& connections_[index].state == ConnectionState::connected
				&& (revents & (POLLERR | POLLNVAL)) != 0)
			{
				closeConnection(index);
			}
			if (index < connections_.size()
				&& connections_[index].state == ConnectionState::connected
				&& (revents & POLLHUP) != 0
				&& (revents & POLLIN) == 0)
			{
				closeConnection(index);
			}
		}
	}

	void drainAvailableBatches()
	{
		AvailableBatch batch{};
		while (available_batch_ingress_.pop(batch))
		{
			stats_.available_batches_received.fetch_add(
				1,
				std::memory_order_relaxed);
			if (batch.batch.id == kInvalidBatchId
				|| batch.batch.hash.isZero())
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			if (!seen_available_batches_.insert(batch.batch.hash).second)
			{
				continue;
			}
			pending_local_batches_.push_back(batch.batch);
		}
	}

	void tryCreateOwnHeader(std::uint64_t now_ms)
	{
		if (own_header_.active)
		{
			return;
		}
		// Empty headers are still required for liveness while remote certified
		// batches remain uncommitted: consensus must keep advancing rounds so the
		// DAG can order them, even when this validator has no local batches.
		const bool has_work =
			!pending_local_batches_.empty()
			|| !outstanding_certified_batches_.empty();
		if (!has_work)
		{
			return;
		}
		if (next_own_round_ > 1)
		{
			if (dag_.roundCount(next_own_round_ - 1) < quorum_)
			{
				return;
			}
		}

		Header header{};
		header.version = kConsensusProtocolVersion;
		header.author = self_id_;
		header.round = next_own_round_;
		header.timestamp = wallClockNowMs();
		if (header.round > 1)
		{
			header.parents = dag_.certificatesInRound(header.round - 1);
			if (header.parents.size() < quorum_)
			{
				return;
			}
		}
		const std::size_t fixed_bytes = kCanonicalHeaderFixedBytes
			+ header.parents.size() * kCanonicalParentBytes;
		if (fixed_bytes > config_.primary.header_size_limit)
		{
			return;
		}
		while (!pending_local_batches_.empty()
			&& header.batches.size() < config_.primary.header_batch_limit)
		{
			const std::size_t next_bytes = fixed_bytes
				+ (header.batches.size() + 1) * kCanonicalDescriptorBytes;
			if (next_bytes > config_.primary.header_size_limit)
			{
				break;
			}
			header.batches.push_back(pending_local_batches_.front());
			pending_local_batches_.pop_front();
		}
		if (header.batches.empty() && outstanding_certified_batches_.empty())
		{
			return;
		}
		const Status signed_status = signHeader(header, signing_key_);
		if (!signed_status)
		{
			return;
		}
		const auto own_vote = createVote(header, self_id_, signing_key_);
		if (!own_vote)
		{
			return;
		}
		OwnHeaderState state{};
		state.active = true;
		state.header = header;
		state.signatures.emplace(self_id_, own_vote->signature);
		state.last_sent_ms = now_ms;
		own_header_ = std::move(state);
		votes_sent_[header.digest] = *own_vote;
		stats_.headers_created.fetch_add(1, std::memory_order_relaxed);
		const auto encoded = encodeHeader(header);
		if (encoded)
		{
			const auto frame = encodePrimaryHeaderFrame(*encoded);
			broadcastFrame(frame);
		}
		if (own_header_.signatures.size() >= quorum_)
		{
			completeOwnCertificate();
		}
	}

	void maybeRetryOwnHeader(std::uint64_t now_ms)
	{
		if (!own_header_.active)
		{
			return;
		}
		if (now_ms - own_header_.last_sent_ms < kHeaderRetryIntervalMs)
		{
			return;
		}
		const auto encoded = encodeHeader(own_header_.header);
		if (!encoded)
		{
			return;
		}
		const auto frame = encodePrimaryHeaderFrame(*encoded);
		broadcastFrame(frame);
		own_header_.last_sent_ms = now_ms;
	}

	void processPendingCertificates()
	{
		if (pending_certificates_.empty())
		{
			return;
		}
		std::deque<Certificate> remaining;
		for (auto& certificate : pending_certificates_)
		{
			const ParentStatus parents = checkParents(certificate.header);
			if (parents == ParentStatus::missing)
			{
				remaining.push_back(std::move(certificate));
				continue;
			}
			pending_certificate_hashes_.erase(certificate.hash);
			if (parents == ParentStatus::invalid)
			{
				stats_.certificate_validation_failures.fetch_add(
					1,
					std::memory_order_relaxed);
				continue;
			}
			(void)insertCertificate(certificate, false);
		}
		pending_certificates_.swap(remaining);
	}

	void processPendingHeaders()
	{
		if (pending_headers_.empty())
		{
			return;
		}
		std::deque<Header> remaining;
		for (auto& header : pending_headers_)
		{
			const ParentStatus parents = checkParents(header);
			if (parents == ParentStatus::missing)
			{
				remaining.push_back(std::move(header));
				continue;
			}
			pending_header_digests_.erase(header.digest);
			if (parents == ParentStatus::invalid)
			{
				stats_.invalid_messages.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			const auto sent_it = votes_sent_.find(header.digest);
			if (sent_it != votes_sent_.end())
			{
				resendVote(header.author, sent_it->second);
				continue;
			}
			voteOnHeader(header);
		}
		pending_headers_.swap(remaining);
	}

	void processOrdering()
	{
		const auto commits = orderer_.advance(dag_);
		for (const auto& commit : commits)
		{
			stats_.leaders_committed.fetch_add(1, std::memory_order_relaxed);
			const auto* leader = dag_.get(commit.leader_certificate);
			std::vector<BatchDescriptor> fresh;
			for (const auto& certificate_hash : commit.ordered_certificates)
			{
				const auto* certificate = dag_.get(certificate_hash);
				if (certificate == nullptr)
				{
					continue;
				}
				for (const auto& batch : certificate->header.batches)
				{
					if (emitted_batches_.insert(batch.hash).second)
					{
						outstanding_certified_batches_.erase(batch.hash);
						fresh.push_back(batch);
					}
				}
			}
			if (fresh.empty())
			{
				continue;
			}
			const std::uint64_t height = next_block_height_++;
			const std::uint64_t timestamp =
				leader == nullptr ? 0 : leader->header.timestamp;
			stats_.blocks_emitted.fetch_add(1, std::memory_order_relaxed);
			for (std::size_t i = 0; i < fresh.size(); ++i)
			{
				OrderedBatchOutput output{};
				output.block_height = height;
				output.consensus_round = commit.round;
				output.timestamp = timestamp;
				output.batch = fresh[i];
				output.flags = static_cast<std::uint8_t>(
					(i + 1 == fresh.size())
						? OrderedOutputFlags::last_in_block
						: OrderedOutputFlags::none);
				pending_ordered_outputs_.push_back(output);
				stats_.batches_ordered.fetch_add(1, std::memory_order_relaxed);
			}
		}
	}

	void processPendingOrderedOutputs()
	{
		while (!pending_ordered_outputs_.empty())
		{
			if (!queues_.ordered_batch_output.push(pending_ordered_outputs_.front()))
			{
				break;
			}
			pending_ordered_outputs_.pop_front();
		}
	}

	void drainExecutionCompletions()
	{
		ExecutionCompletionEvent event{};
		while (queues_.execution_completion.pop(event))
		{
			stats_.execution_completions_received.fetch_add(
				1,
				std::memory_order_relaxed);
			if (event.status != ErrorCode::ok)
			{
				stats_.execution_failures.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			last_executed_height_ = std::max(
				last_executed_height_,
				event.block_height);
		}
	}

	void trimDag()
	{
		const std::size_t retention = config_.primary.dag_retention_rounds;
		const std::uint64_t decision_round = orderer_.nextDecisionRound();
		const std::uint64_t safe_front =
			std::min(decision_round, next_own_round_);
		if (safe_front <= retention + 1)
		{
			return;
		}
		const std::uint64_t min_round =
			safe_front - static_cast<std::uint64_t>(retention);
		if (min_round > 1)
		{
			(void)dag_.trimBeforeRound(min_round);
		}
	}

	void threadMain()
	{
		applyThreadCpuAffinity(config_.primary.primary_cpu);
		while (!stop_requested_.load(std::memory_order_acquire))
		{
			const std::uint64_t now = monotonicNowMs();
			drainAvailableBatches();
			tryCreateOwnHeader(now);
			processPendingCertificates();
			processPendingHeaders();
			processOrdering();
			processPendingOrderedOutputs();
			drainExecutionCompletions();
			attemptConnections(now);
			acceptIncoming(now);
			pollAndProcess(now);
			flushPendingByPeer();
			flushAllOutboxes();
			maybeRetryOwnHeader(monotonicNowMs());
			trimDag();
			if (!config_.primary.busy_polling)
			{
				std::this_thread::yield();
			}
		}
	}

	Status recover()
	{
		if (started_ || running_.load(std::memory_order_acquire))
		{
			return Status::error(
				ErrorCode::invalid_state,
				"cannot recover while Primary is running");
		}

		auto latest_result = block_store_.getLatestHeight();
		std::uint64_t latest_height = 0;
		if (latest_result)
		{
			latest_height = *latest_result;
		}
		else if (latest_result.error().code() != ErrorCode::not_found)
		{
			return latest_result.error();
		}

		const auto block_rows = database_.scan(ColumnFamilyId::blocks);
		if (!block_rows)
		{
			return block_rows.error();
		}
		std::vector<Block> stored_blocks;
		stored_blocks.reserve(block_rows->size());
		for (const auto& [key, value] : *block_rows)
		{
			(void)key;
			const auto decoded = decodeBlock(stringBytes(value));
			if (!decoded)
			{
				return Status::error(
					ErrorCode::corruption,
					"failed to decode persisted block during recovery");
			}
			stored_blocks.push_back(*decoded);
		}
		std::sort(
			stored_blocks.begin(),
			stored_blocks.end(),
			[](const Block& lhs, const Block& rhs) {
				return lhs.height < rhs.height;
			});
		Hash expected_previous{};
		for (std::size_t i = 0; i < stored_blocks.size(); ++i)
		{
			const Block& block = stored_blocks[i];
			if (block.height != static_cast<std::uint64_t>(i + 1))
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted block heights are not contiguous");
			}
			if (!(block.previous_hash == expected_previous))
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted block chain hash mismatch");
			}
			expected_previous = block.hash;
		}
		if (stored_blocks.size() != latest_height)
		{
			return Status::error(
				ErrorCode::corruption,
				"persisted block count does not match metadata");
		}
		if (latest_height > 0)
		{
			const auto latest_hash = block_store_.getLatestHash();
			if (!latest_hash)
			{
				return latest_hash.error();
			}
			if (!(*latest_hash == stored_blocks.back().hash))
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted latest block hash mismatch");
			}
		}

		const auto certificate_rows =
			database_.scan(ColumnFamilyId::certificates);
		if (!certificate_rows)
		{
			return certificate_rows.error();
		}
		std::vector<Certificate> certificates;
		certificates.reserve(certificate_rows->size());
		for (const auto& [key, value] : *certificate_rows)
		{
			(void)key;
			const auto decoded = decodeCertificate(stringBytes(value));
			if (!decoded)
			{
				return Status::error(
					ErrorCode::corruption,
					"failed to decode persisted certificate during recovery");
			}
			const Status validated = validateCertificate(
				*decoded,
				committee_keys_,
				quorum_,
				config_.primary.header_batch_limit);
			if (!validated)
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted certificate failed validation during recovery");
			}
			certificates.push_back(*decoded);
		}
		std::sort(
			certificates.begin(),
			certificates.end(),
			[](const Certificate& lhs, const Certificate& rhs) {
				if (lhs.header.round != rhs.header.round)
				{
					return lhs.header.round < rhs.header.round;
				}
				return lhs.header.author < rhs.header.author;
			});

		dag_ = Dag{};
		orderer_ = BullsharkOrderer(
			config_.primary.committee_size,
			config_.primary.max_faults);
		next_own_round_ = 1;
		next_block_height_ = latest_height + 1;
		last_executed_height_ = latest_height;
		pending_local_batches_.clear();
		seen_available_batches_.clear();
		outstanding_certified_batches_.clear();
		emitted_batches_.clear();
		votes_sent_.clear();
		pending_header_digests_.clear();
		pending_headers_.clear();
		pending_certificate_hashes_.clear();
		pending_certificates_.clear();
		own_header_ = OwnHeaderState{};
		pending_ordered_outputs_.clear();

		for (const auto& certificate : certificates)
		{
			const DagInsertResult inserted = dag_.insert(certificate);
			if (inserted != DagInsertResult::added)
			{
				return Status::error(
					ErrorCode::corruption,
					"persisted certificate DAG is incomplete or inconsistent");
			}
		}

		// A persisted height-1 block with no batches is a genesis allocation block.
		// It is not produced by consensus certificates and is verified by Execution.
		std::size_t persisted_index = 0;
		if (!stored_blocks.empty()
			&& stored_blocks[0].height == 1
			&& stored_blocks[0].batches.empty())
		{
			persisted_index = 1;
		}
		const auto commits = orderer_.advance(dag_);
		for (const auto& commit : commits)
		{
			const auto* leader = dag_.get(commit.leader_certificate);
			std::vector<BatchDescriptor> fresh;
			for (const auto& certificate_hash : commit.ordered_certificates)
			{
				const auto* certificate = dag_.get(certificate_hash);
				if (certificate == nullptr)
				{
					continue;
				}
				for (const auto& batch : certificate->header.batches)
				{
					if (emitted_batches_.insert(batch.hash).second)
					{
						fresh.push_back(batch);
					}
				}
			}
			if (fresh.empty())
			{
				continue;
			}
			if (persisted_index < stored_blocks.size())
			{
				const Block& block = stored_blocks[persisted_index];
				if (block.batches.size() != fresh.size())
				{
					return Status::error(
						ErrorCode::corruption,
						"persisted block batch count does not match ordered output");
				}
				for (std::size_t i = 0; i < fresh.size(); ++i)
				{
					if (block.batches[i].id != fresh[i].id
						|| !(block.batches[i].hash == fresh[i].hash))
					{
						return Status::error(
							ErrorCode::corruption,
							"persisted block batches do not match ordered output");
					}
				}
				++persisted_index;
				continue;
			}
			const std::uint64_t height = next_block_height_++;
			const std::uint64_t timestamp =
				leader == nullptr ? 0 : leader->header.timestamp;
			stats_.blocks_emitted.fetch_add(1, std::memory_order_relaxed);
			for (std::size_t i = 0; i < fresh.size(); ++i)
			{
				OrderedBatchOutput output{};
				output.block_height = height;
				output.consensus_round = commit.round;
				output.timestamp = timestamp;
				output.batch = fresh[i];
				output.flags = static_cast<std::uint8_t>(
					(i + 1 == fresh.size())
						? OrderedOutputFlags::last_in_block
						: OrderedOutputFlags::none);
				pending_ordered_outputs_.push_back(output);
				stats_.batches_ordered.fetch_add(1, std::memory_order_relaxed);
			}
		}
		if (persisted_index != stored_blocks.size())
		{
			return Status::error(
				ErrorCode::corruption,
				"persisted blocks are not reproducible from persisted certificates");
		}
		for (const auto* certificate : dag_.allCertificates())
		{
			for (const auto& batch : certificate->header.batches)
			{
				if (!emitted_batches_.contains(batch.hash))
				{
					outstanding_certified_batches_.insert(batch.hash);
				}
			}
		}
		next_own_round_ = dag_.maxRound() + 1;
		return Status::success();
	}

	Status start()
	{
		if (started_)
		{
			return Status::error(
				ErrorCode::invalid_state,
				"Primary already started");
		}
		const Status listen_status = setupListener();
		if (!listen_status)
		{
			return listen_status;
		}
		setupConnections();
		stop_requested_.store(false, std::memory_order_release);
		started_ = true;
		running_.store(true, std::memory_order_release);
		try
		{
			thread_ = std::thread(&Impl::threadMain, this);
		}
		catch (const std::exception& error)
		{
			running_.store(false, std::memory_order_release);
			started_ = false;
			cleanup();
			return Status::error(
				ErrorCode::invalid_state,
				std::string("failed to start Primary thread: ") + error.what());
		}
		return Status::success();
	}

	void stop()
	{
		if (!started_)
		{
			return;
		}
		stop_requested_.store(true, std::memory_order_release);
		if (thread_.joinable())
		{
			thread_.join();
		}
		cleanup();
		started_ = false;
		running_.store(false, std::memory_order_release);
	}
};

PrimaryNode::PrimaryNode(
	const ValidatorConfig& config,
	Database& database,
	BoundedSPSCRing<AvailableBatch>& available_batch_ingress,
	const SigningKey& signing_key,
	std::map<ValidatorId, PublicKey> committee_keys)
	: impl_(std::make_unique<Impl>(
		  config,
		  database,
		  available_batch_ingress,
		  signing_key,
		  std::move(committee_keys)))
{
}

PrimaryNode::~PrimaryNode()
{
	if (impl_)
	{
		impl_->stop();
	}
}

Result<std::unique_ptr<PrimaryNode>> PrimaryNode::create(
	const ValidatorConfig& config,
	Database& database,
	BoundedSPSCRing<AvailableBatch>& available_batch_ingress,
	const SigningKey& signing_key,
	std::map<ValidatorId, PublicKey> committee_keys)
{
	if (!config.isValid())
	{
		return makeError(
			ErrorCode::invalid_argument,
			"invalid validator configuration for Primary");
	}
	if (committee_keys.size() != config.primary.committee_size)
	{
		return makeError(
			ErrorCode::invalid_argument,
			"committee key count does not match committee size");
	}
	const ValidatorId self_id = config.network.validator_id;
	const auto self_key = committee_keys.find(self_id);
	if (self_key == committee_keys.end())
	{
		return makeError(
			ErrorCode::invalid_argument,
			"committee keys are missing this validator");
	}
	if (!(self_key->second == signing_key.publicKey()))
	{
		return makeError(
			ErrorCode::invalid_argument,
			"signing key does not match committee public key");
	}
	for (const auto& [validator, key] : committee_keys)
	{
		if (validator >= config.primary.committee_size || key.isZero())
		{
			return makeError(
				ErrorCode::invalid_argument,
				"invalid committee key entry");
		}
	}
	for (const auto& peer : config.network.peers)
	{
		if (!committee_keys.contains(peer.id))
		{
			return makeError(
				ErrorCode::invalid_argument,
				"network peer is missing from committee keys");
		}
	}
	try
	{
		return std::unique_ptr<PrimaryNode>(new PrimaryNode(
			config,
			database,
			available_batch_ingress,
			signing_key,
			std::move(committee_keys)));
	}
	catch (const std::exception& error)
	{
		return makeError(
			ErrorCode::invalid_argument,
			std::string("failed to construct Primary: ") + error.what());
	}
}

Status PrimaryNode::recover()
{
	return impl_->recover();
}

Status PrimaryNode::start()
{
	return impl_->start();
}

void PrimaryNode::stop()
{
	impl_->stop();
}

bool PrimaryNode::running() const noexcept
{
	return impl_->running_.load(std::memory_order_acquire);
}

PrimaryQueues& PrimaryNode::queues() noexcept
{
	return impl_->queues_;
}

const PrimaryQueues& PrimaryNode::queues() const noexcept
{
	return impl_->queues_;
}

PrimaryStats& PrimaryNode::stats() noexcept
{
	return impl_->stats_;
}

const PrimaryStats& PrimaryNode::stats() const noexcept
{
	return impl_->stats_;
}

std::uint16_t PrimaryNode::boundPort() const noexcept
{
	return impl_->bound_port_.load(std::memory_order_acquire);
}

} // namespace catena::validator
