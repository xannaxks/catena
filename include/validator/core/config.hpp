/*
 * @file config.hpp
 * @brief Simple key-value configuration for the Catena validator.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Returns true when @p value is a valid SPSC ring capacity.
[[nodiscard]] constexpr bool isValidQueueCapacity(std::size_t value) noexcept
{
	return value >= 2 && (value & (value - 1)) == 0;
}

/// @brief Required local durability guarantee for batch persistence.
enum class PersistencePolicy : std::uint8_t {
	durable_sync, ///< RocksDB WriteOptions::sync = true before acknowledging persistence.
};

/// @brief Maximum encoded Batch envelope overhead in bytes.
///
/// The batch buffer pool holds encoded Batch payloads, so max_batch_size plus
/// this overhead must fit inside batch_buffer_size.
inline constexpr std::size_t kBatchWireOverhead = 69;

/// @brief Worker subsystem configuration.
///
/// Queue capacities must be powers of two of at least 2 because they map
/// directly to SPSC ring Capacity.
struct WorkerConfig {
	std::int32_t accept_cpu{-1};
	std::int32_t main_cpu{-1};
	std::int32_t propagate_cpu{-1};

	std::size_t max_connections{1024};
	std::size_t max_peer_connections{64};
	std::uint32_t connection_idle_timeout_ms{30000};

	std::size_t transaction_buffer_size{4096};
	std::size_t batch_buffer_size{262144};

	std::size_t max_batch_transactions{1024};
	std::size_t max_batch_size{262144 - kBatchWireOverhead};
	std::uint32_t max_batch_delay_ms{10};

	std::size_t ingress_queue_capacity{4096};
	std::size_t outbound_queue_capacity{1024};
	std::size_t inbound_queue_capacity{1024};
	std::size_t persistence_completion_queue_capacity{1024};
	std::size_t dissemination_completion_queue_capacity{1024};

	std::size_t dissemination_ack_threshold{0};
	bool busy_polling{true};
	std::size_t io_uring_entries{256};
	bool use_provided_buffer_ring{true};
	PersistencePolicy persistence_policy{PersistencePolicy::durable_sync};
	std::size_t propagation_retry_limit{3};
	std::uint32_t propagation_retry_interval_ms{100};

	std::size_t transaction_buffer_pool_capacity{4096};
	std::size_t batch_buffer_pool_capacity{64};

	/// @brief Validate all Worker settings.
	[[nodiscard]] constexpr bool isValid() const noexcept
	{
		return isValidQueueCapacity(ingress_queue_capacity)
			&& isValidQueueCapacity(outbound_queue_capacity)
			&& isValidQueueCapacity(inbound_queue_capacity)
			&& isValidQueueCapacity(persistence_completion_queue_capacity)
			&& isValidQueueCapacity(dissemination_completion_queue_capacity)
			&& isValidQueueCapacity(transaction_buffer_pool_capacity)
			&& isValidQueueCapacity(batch_buffer_pool_capacity)
			&& isValidQueueCapacity(io_uring_entries)
			&& max_connections > 0
			&& max_peer_connections > 0
			&& connection_idle_timeout_ms > 0
			&& transaction_buffer_size > 0
			&& batch_buffer_size > 0
			&& max_batch_transactions > 0
			&& max_batch_size > 0
			&& max_batch_size + kBatchWireOverhead <= batch_buffer_size
			&& max_batch_delay_ms > 0
			&& propagation_retry_interval_ms > 0
			&& persistence_policy == PersistencePolicy::durable_sync;
	}
};

/// @brief Primary subsystem configuration.
struct PrimaryConfig {
	std::int32_t primary_cpu{-1};
	std::size_t committee_size{1};
	std::size_t max_faults{0};

	std::size_t header_batch_limit{1024};
	std::size_t header_size_limit{1048576};
	std::size_t dag_retention_rounds{128};
	std::size_t dag_queue_capacity{1024};

	std::size_t available_batch_queue_capacity{1024};
	std::size_t ordered_batch_queue_capacity{1024};
	std::size_t execution_completion_queue_capacity{1024};

	std::size_t header_retry_limit{3};
	bool busy_polling{true};

	/// @brief Returns the BFT quorum size (2f + 1).
	[[nodiscard]] constexpr std::size_t quorumSize() const noexcept
	{
		return 2 * max_faults + 1;
	}

	/// @brief Validate all Primary settings.
	[[nodiscard]] constexpr bool isValid() const noexcept
	{
		return committee_size > 0
			&& max_faults < committee_size
			&& committee_size >= 3 * max_faults + 1
			&& isValidQueueCapacity(dag_queue_capacity)
			&& isValidQueueCapacity(available_batch_queue_capacity)
			&& isValidQueueCapacity(ordered_batch_queue_capacity)
			&& isValidQueueCapacity(execution_completion_queue_capacity)
			&& header_batch_limit > 0
			&& header_size_limit > 0
			&& dag_retention_rounds > 0;
	}
};

/// @brief Execution subsystem configuration.
struct ExecutionConfig {
	std::int32_t execution_cpu{-1};
	bool busy_polling{true};
};

/// @brief Network endpoint of a peer validator.
struct PeerEndpoint {
	ValidatorId id{};
	std::string host{"127.0.0.1"};
	std::uint16_t worker_port{0};
	std::uint16_t primary_port{0};
};

/// @brief Network and identity settings for a validator node.
struct NetworkConfig {
	ValidatorId validator_id{0};
	std::string listen_host{"127.0.0.1"};
	std::uint16_t client_port{7000};
	std::uint16_t worker_peer_port{7001};
	std::uint16_t primary_port{7002};
	std::vector<PeerEndpoint> peers{};

	/// @brief Validate network settings against the configured committee.
	[[nodiscard]] bool isValid(std::size_t committee_size) const
	{
		if (validator_id >= committee_size)
		{
			return false;
		}
		if (client_port == 0 || worker_peer_port == 0 || primary_port == 0)
		{
			return false;
		}
		for (std::size_t i = 0; i < peers.size(); ++i)
		{
			const auto& peer = peers[i];
			if (peer.id == validator_id || peer.id >= committee_size)
			{
				return false;
			}
			if (peer.worker_port == 0 || peer.primary_port == 0)
			{
				return false;
			}
			for (std::size_t j = i + 1; j < peers.size(); ++j)
			{
				if (peers[j].id == peer.id)
				{
					return false;
				}
			}
		}
		return true;
	}
};

/// @brief Top-level validator configuration.
struct ValidatorConfig {
	WorkerConfig worker{};
	PrimaryConfig primary{};
	ExecutionConfig execution{};
	NetworkConfig network{};

	/// @brief Validate all validator settings.
	[[nodiscard]] bool isValid() const
	{
		if (!worker.isValid() || !primary.isValid() || !network.isValid(primary.committee_size))
		{
			return false;
		}
		return worker.dissemination_ack_threshold <= network.peers.size();
	}
};

/// @brief Default validator configuration.
inline constexpr ValidatorConfig kDefaultConfig{};

} // namespace catena::validator
