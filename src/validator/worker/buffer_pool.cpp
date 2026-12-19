#include "validator/worker/buffer_pool.hpp"

#include <limits>
#include <stdexcept>

namespace catena::validator {

BufferPool::BufferPool(std::size_t slot_size, std::size_t capacity)
	: slot_size_(slot_size)
	, capacity_(capacity)
	, in_use_(capacity, 0)
{
	if (slot_size == 0 || capacity == 0)
	{
		throw std::invalid_argument("BufferPool requires non-zero slot size and capacity");
	}
	if (capacity > std::numeric_limits<BufferSlot>::max())
	{
		throw std::invalid_argument("BufferPool capacity exceeds slot identifier range");
	}
	if (slot_size > std::numeric_limits<std::size_t>::max() / capacity)
	{
		throw std::invalid_argument("BufferPool allocation size overflows");
	}
	storage_.resize(slot_size * capacity);
	free_slots_.reserve(capacity);
	for (std::size_t i = capacity; i > 0; --i)
	{
		free_slots_.push_back(static_cast<BufferSlot>(i - 1));
	}
}

BufferSlot BufferPool::acquire()
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (free_slots_.empty())
	{
		return kInvalidBufferSlot;
	}
	const auto slot = free_slots_.back();
	free_slots_.pop_back();
	in_use_[slot] = 1;
	return slot;
}

void BufferPool::release(BufferSlot slot)
{
	if (slot >= capacity_)
	{
		return;
	}
	std::lock_guard<std::mutex> lock(mutex_);
	if (in_use_[slot] == 0)
	{
		return;
	}
	in_use_[slot] = 0;
	free_slots_.push_back(slot);
}

std::span<std::byte> BufferPool::buffer(BufferSlot slot)
{
	if (slot >= capacity_)
	{
		return {};
	}
	return std::span<std::byte>(storage_.data() + static_cast<std::size_t>(slot) * slot_size_, slot_size_);
}

std::span<const std::byte> BufferPool::buffer(BufferSlot slot) const
{
	if (slot >= capacity_)
	{
		return {};
	}
	return std::span<const std::byte>(storage_.data() + static_cast<std::size_t>(slot) * slot_size_, slot_size_);
}

std::size_t BufferPool::available() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return free_slots_.size();
}

} // namespace catena::validator
