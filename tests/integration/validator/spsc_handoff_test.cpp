#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <thread>

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/types.hpp"

using namespace catena::validator;

TEST(SpscHandoff, BatchDescriptorsCrossThreadsInOrder) {
	constexpr std::size_t kCapacity = 32;
	constexpr std::uint64_t kBatchCount = 50000;

	SPSCRing<BatchDescriptor, kCapacity> queue;
	std::atomic<bool> mismatch{false};

	std::thread worker_main([&] {
		for (BatchId id = 1; id <= kBatchCount; ++id) {
			BatchDescriptor descriptor{};
			descriptor.id = id;
			descriptor.hash.bytes[0] = static_cast<std::uint8_t>(id & 0xFFU);
			descriptor.author = 1U;
			descriptor.transaction_count = static_cast<std::uint32_t>(id % 128U);
			descriptor.byte_size = id * 64U;

			while (!queue.push(descriptor)) {
				std::this_thread::yield();
			}
		}
	});

	std::thread primary([&] {
		for (BatchId expected = 1; expected <= kBatchCount; ++expected) {
			BatchDescriptor descriptor{};
			while (!queue.pop(descriptor)) {
				std::this_thread::yield();
			}

			if (descriptor.id != expected
				|| descriptor.hash.bytes[0] != static_cast<std::uint8_t>(expected & 0xFFU)
				|| descriptor.author != 1U
				|| descriptor.transaction_count != static_cast<std::uint32_t>(expected % 128U)
				|| descriptor.byte_size != expected * 64U) {
				mismatch.store(true, std::memory_order_relaxed);
			}
		}
	});

	worker_main.join();
	primary.join();

	EXPECT_FALSE(mismatch.load(std::memory_order_relaxed));
	EXPECT_TRUE(queue.empty());
}
