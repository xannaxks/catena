/*
 * @file config.hpp
 * @brief Simple key-value configuration for the Catena validator.
 */

#pragma once

#include <cstddef>

namespace catena::validator {

/// @brief Returns true when @p value is a valid SPSC ring capacity.
[[nodiscard]] constexpr bool isValidQueueCapacity(std::size_t value) noexcept
{
	return value >= 2 && (value & (value - 1)) == 0;
}

/// @brief Worker subsystem configuration.
///
/// Queue capacities must be powers of two of at least 2 because they map
/// directly to SPSCRing Capacity.
struct WorkerConfig {
	std::size_t ingress_queue_capacity{4096};
	std::size_t outbound_queue_capacity{1024};
	std::size_t inbound_queue_capacity{1024};
	std::size_t persistence_completion_queue_capacity{1024};
	std::size_t dissemination_completion_queue_capacity{1024};

	/// @brief Validate all Worker settings.
	[[nodiscard]] constexpr bool isValid() const noexcept
	{
		return isValidQueueCapacity(ingress_queue_capacity)
			&& isValidQueueCapacity(outbound_queue_capacity)
			&& isValidQueueCapacity(inbound_queue_capacity)
			&& isValidQueueCapacity(persistence_completion_queue_capacity)
			&& isValidQueueCapacity(dissemination_completion_queue_capacity);
	}
};

/// @brief Top-level validator configuration.
struct ValidatorConfig {
	WorkerConfig worker{};

	/// @brief Validate all validator settings.
	[[nodiscard]] constexpr bool isValid() const noexcept
	{
		return worker.isValid();
	}
};

/// @brief Default validator configuration.
inline constexpr ValidatorConfig kDefaultConfig{};

} // namespace catena::validator
