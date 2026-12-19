/*
 * @file buffer_pool.hpp
 * @brief Fixed-size preallocated buffer pool with explicit slot ownership.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Thread-safe pool of fixed-size preallocated buffer slots.
///
/// A slot is owned by whoever successfully acquires it. Ownership transfers
/// across threads through queue descriptors; the final owner releases the slot
/// back to the pool.
class BufferPool {
public:
	BufferPool(std::size_t slot_size, std::size_t capacity);

	BufferPool(const BufferPool&) = delete;
	BufferPool& operator=(const BufferPool&) = delete;

	/// @brief Acquires a free slot, or kInvalidBufferSlot when exhausted.
	[[nodiscard]] BufferSlot acquire();

	/// @brief Returns @p slot to the pool. Invalid or already-free slots are ignored.
	void release(BufferSlot slot);

	/// @brief Returns the storage for @p slot, or an empty span when invalid.
	[[nodiscard]] std::span<std::byte> buffer(BufferSlot slot);
	[[nodiscard]] std::span<const std::byte> buffer(BufferSlot slot) const;

	[[nodiscard]] std::size_t slotSize() const noexcept { return slot_size_; }
	[[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
	[[nodiscard]] std::size_t available() const;

private:
	std::size_t slot_size_{};
	std::size_t capacity_{};
	std::vector<std::byte> storage_;
	std::vector<BufferSlot> free_slots_;
	std::vector<std::uint8_t> in_use_;
	mutable std::mutex mutex_;
};

} // namespace catena::validator
