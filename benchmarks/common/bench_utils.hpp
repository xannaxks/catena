#pragma once

#include <benchmark/benchmark.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "validator/core/config.hpp"
#include "validator/core/crypto.hpp"
#include "validator/core/transaction.hpp"

namespace catena::benchmarks {

using namespace catena::validator;

using Clock = std::chrono::steady_clock;

inline std::uint64_t elapsedNs(Clock::time_point start, Clock::time_point end)
{
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
}

inline void reportLatency(
	benchmark::State& state,
	std::vector<std::uint64_t> samples,
	double units_per_iteration = 1.0)
{
	if (samples.empty())
	{
		return;
	}
	std::sort(samples.begin(), samples.end());
	const auto count = samples.size();
	auto percentile = [&](std::size_t p) -> double {
		const auto rank = (p * count + 99U) / 100U;
		const auto index = std::min<std::size_t>(count - 1U, rank == 0 ? 0U : rank - 1U);
		return static_cast<double>(samples[index]);
	};
	double sum = 0.0;
	for (const auto sample : samples)
	{
		sum += static_cast<double>(sample);
	}
	state.counters["p50_ns"] = benchmark::Counter(percentile(50));
	state.counters["p95_ns"] = benchmark::Counter(percentile(95));
	state.counters["p99_ns"] = benchmark::Counter(percentile(99));
	state.counters["mean_ns"] = benchmark::Counter(sum / static_cast<double>(count));
	state.counters["samples"] = benchmark::Counter(static_cast<double>(count));
	state.counters["ops_per_sec"] = benchmark::Counter(
		static_cast<double>(count) * units_per_iteration,
		benchmark::Counter::kIsRate);
	state.SetItemsProcessed(static_cast<std::int64_t>(count));
}

class TempDirectory {
public:
	TempDirectory()
	{
		const auto base = std::filesystem::temp_directory_path();
		path_ = base
			/ ("catena_bench_" + std::to_string(::getpid()) + "_"
			   + std::to_string(counter_++));
		std::error_code error;
		std::filesystem::remove_all(path_, error);
		std::filesystem::create_directories(path_, error);
	}

	~TempDirectory()
	{
		std::error_code error;
		std::filesystem::remove_all(path_, error);
	}

	[[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
	[[nodiscard]] std::string string() const { return path_.string(); }

private:
	static inline std::uint64_t counter_{0};
	std::filesystem::path path_;
};

inline std::vector<std::uint16_t> allocateDistinctFreePorts(std::size_t count)
{
	std::vector<int> sockets;
	sockets.reserve(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0)
		{
			continue;
		}
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = 0;
		if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
		{
			::close(fd);
			continue;
		}
		sockets.push_back(fd);
	}
	std::vector<std::uint16_t> ports;
	ports.reserve(sockets.size());
	for (const int fd : sockets)
	{
		sockaddr_in address{};
		socklen_t length = sizeof(address);
		if (::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0)
		{
			ports.push_back(ntohs(address.sin_port));
		}
	}
	for (const int fd : sockets)
	{
		::close(fd);
	}
	return ports;
}

inline int connectToPort(std::uint16_t port)
{
	const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
	{
		return -1;
	}
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(port);
	if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		::close(fd);
		return -1;
	}
	return fd;
}

inline bool sendAll(int fd, std::span<const std::byte> bytes)
{
	std::size_t offset = 0;
	while (offset < bytes.size())
	{
		const ssize_t sent = ::send(
			fd,
			bytes.data() + offset,
			bytes.size() - offset,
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

inline bool readExactWithTimeout(
	int fd,
	std::span<std::byte> destination,
	int timeout_ms)
{
	std::size_t offset = 0;
	const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
	while (offset < destination.size())
	{
		const auto now = Clock::now();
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

inline std::unordered_map<PublicKey, SigningKey, PublicKeyHash>& benchmarkKeyRegistry()
{
	static std::unordered_map<PublicKey, SigningKey, PublicKeyHash> registry;
	return registry;
}

inline PublicKey makeAccountKey(std::uint8_t seed_byte)
{
	std::array<std::uint8_t, 32> seed{};
	seed.fill(seed_byte);
	auto key = SigningKey::fromSeed(seed);
	if (!key)
	{
		return PublicKey{};
	}
	const PublicKey public_key = key->publicKey();
	benchmarkKeyRegistry().emplace(public_key, std::move(*key));
	return public_key;
}

inline Transaction makeSelfTransfer(
	const PublicKey& key,
	std::uint64_t nonce,
	std::uint64_t amount = 0)
{
	Transaction transaction{};
	transaction.sender = key;
	transaction.recipient = key;
	transaction.amount = amount;
	transaction.nonce = nonce;
	const auto signing_key = benchmarkKeyRegistry().find(key);
	if (signing_key != benchmarkKeyRegistry().end())
	{
		(void)signTransaction(signing_key->second, transaction);
	}
	return transaction;
}

inline std::vector<std::byte> makeSerializedTransaction(std::uint64_t nonce)
{
	Transaction transaction{};
	transaction.sender = makeAccountKey(0x11);
	transaction.recipient = makeAccountKey(0x22);
	transaction.amount = 100 + nonce;
	transaction.nonce = nonce;
	const auto signing_key = benchmarkKeyRegistry().find(transaction.sender);
	if (signing_key != benchmarkKeyRegistry().end())
	{
		(void)signTransaction(signing_key->second, transaction);
	}
	auto serialized = serializeTransaction(transaction);
	if (!serialized)
	{
		return {};
	}
	return std::move(*serialized);
}

inline ValidatorConfig makeSingleValidatorConfig(
	const std::vector<std::uint16_t>& ports,
	std::size_t max_batch_transactions = 1024,
	std::uint32_t max_batch_delay_ms = 5,
	bool busy_polling = false)
{
	ValidatorConfig config{};
	config.primary.committee_size = 1;
	config.primary.max_faults = 0;
	config.primary.busy_polling = busy_polling;
	config.execution.busy_polling = busy_polling;
	config.worker.busy_polling = busy_polling;
	config.worker.max_connections = 32;
	config.worker.max_peer_connections = 16;
	config.worker.max_batch_transactions = max_batch_transactions;
	config.worker.max_batch_delay_ms = max_batch_delay_ms;
	config.worker.transaction_buffer_pool_capacity = 4096;
	config.worker.batch_buffer_pool_capacity = 64;
	config.worker.io_uring_entries = 64;
	config.worker.dissemination_ack_threshold = 0;
	config.network.validator_id = 0;
	config.network.listen_host = "127.0.0.1";
	config.network.client_port = ports[0];
	config.network.worker_peer_port = ports[1];
	config.network.primary_port = ports[2];
	return config;
}

inline std::map<ValidatorId, PublicKey> makeCommitteeKeys(
	const std::vector<SigningKey>& keys)
{
	std::map<ValidatorId, PublicKey> committee;
	for (std::size_t i = 0; i < keys.size(); ++i)
	{
		committee.emplace(static_cast<ValidatorId>(i), keys[i].publicKey());
	}
	return committee;
}

} // namespace catena::benchmarks
