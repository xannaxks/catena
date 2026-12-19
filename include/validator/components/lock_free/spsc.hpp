/*
 * @file spsc.hpp
 * @brief Lock-free single-producer single-consumer ring buffer.
 * 
 *  
*/

#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <utility>
#include <type_traits>
#include <iostream>

template <typename T, std::size_t Capacity>
class SPSCRing {
	static_assert(Capacity >= 2);
	static_assert(((Capacity & (Capacity - 1)) == 0), "Capacity must be a power of 2");
	static_assert(std::is_trivially_copyable_v<T>);
	
	static constexpr std::size_t Mask = Capacity - 1; ///< Mask for wrapping indices. Same as % Capacity, but uses binary AND.

	alignas(64) std::atomic<std::size_t> head{ 0 }; ///< Head pointer.
	alignas(64) std::atomic<std::size_t> tail{ 0 }; ///< Tail pointer.

	std::array<std::optional<T>, Capacity> buffer; ///< Ring buffer storage.

public:

	/// @brief Push an item into the ring buffer. Called exclusively by the producer.
	bool push(T value)
	{
		const auto h = head.load(std::memory_order_relaxed);
		const auto next = (h + 1) & Mask;

		if (next == tail.load(std::memory_order_relaxed))
		{
			std::cout << "next is equal to tail" << std::endl; ///< @todo Once logger implemented, replace with it.
			return false;
		}

		buffer[h].emplace(std::move(value)); ///< std::optional::emplace can throw only if the constructor of T throws, which is not the case for trivially copyable types.
		head.store(next, std::memory_order_release);
		return true;
	}

	bool pop(T& result)
	{
		const auto t = tail.load(std::memory_order_relaxed);

		if (t == head.load(std::memory_order_acquire))
		{
			std::cout << "tail is equal to head" << std::endl; ///< @todo Once logger implemented, replace with it.
			return false;
		}
		result = std::move(*buffer[t]); 
		buffer[t].reset(); ///< noexcept.

		tail.store((t + 1) & Mask, std::memory_order_release);

		return true;
	}
};