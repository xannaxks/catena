/*
 * @file spsc.hpp
 * @brief Lock-free single-producer single-consumer ring buffer.
 *
 * Ownership and lifetime rules:
 * - The producer owns each value until push() returns true.
 * - After a successful push(), the consumer owns the value until pop() returns true.
 * - The producer must not reuse a slot until the consumer has popped the previous
 *   value from that slot; the bounded ring capacity enforces this.
 * - Exactly one thread may call push(), and exactly one thread may call pop().
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <type_traits>
#include <utility>

/// @brief Preallocated lock-free SPSC ring buffer.
/// @tparam T Element type. Must be trivially copyable so descriptors transfer
///         across threads without hidden allocation.
/// @tparam Capacity Number of elements the ring holds. Must be a power of two
///         and at least 2.
template <typename T, std::size_t Capacity>
class SPSCRing {
	static_assert(Capacity >= 2);
	static_assert(((Capacity & (Capacity - 1)) == 0), "Capacity must be a power of 2");
	static_assert(std::is_trivially_copyable_v<T>);

	static constexpr std::size_t Mask = Capacity - 1; ///< Mask for wrapping indices. Same as % Capacity, but uses binary AND.

	alignas(64) std::atomic<std::size_t> write_index{ 0 }; ///< Next position to write (producer-owned).
	alignas(64) std::atomic<std::size_t> read_index{ 0 };  ///< Next position to read (consumer-owned).

	std::array<std::optional<T>, Capacity> buffer{}; ///< Preallocated storage.

public:

	/// @brief Number of elements the ring can hold.
	[[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

	/// @brief Push an item into the ring buffer. Called exclusively by the producer.
	/// @return true if the item was stored; false if the ring is full.
	[[nodiscard]] bool push(T value)
	{
		const auto w = write_index.load(std::memory_order_relaxed);
		const auto r = read_index.load(std::memory_order_acquire);

		if (w - r == Capacity)
		{
			return false;
		}

		buffer[w & Mask].emplace(std::move(value));
		write_index.store(w + 1, std::memory_order_release);
		return true;
	}

	/// @brief Pop an item from the ring buffer. Called exclusively by the consumer.
	/// @return true if an item was moved into @p result; false if the ring is empty.
	[[nodiscard]] bool pop(T& result)
	{
		const auto r = read_index.load(std::memory_order_relaxed);
		const auto w = write_index.load(std::memory_order_acquire);

		if (r == w)
		{
			return false;
		}

		result = std::move(*buffer[r & Mask]);
		buffer[r & Mask].reset();
		read_index.store(r + 1, std::memory_order_release);
		return true;
	}

	/// @brief Approximate empty check; exact when no concurrent operations are in flight.
	[[nodiscard]] bool empty() const noexcept
	{
		return read_index.load(std::memory_order_acquire) == write_index.load(std::memory_order_acquire);
	}

	/// @brief Approximate full check; exact when no concurrent operations are in flight.
	[[nodiscard]] bool full() const noexcept
	{
		const auto w = write_index.load(std::memory_order_acquire);
		const auto r = read_index.load(std::memory_order_acquire);
		return (w - r) == Capacity;
	}
};