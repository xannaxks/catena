#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <thread>

#include "validator/components/lock_free/spsc.hpp"

TEST(SpscRing, PushThenPopSingleItem) {
    SPSCRing<int, 8> ring;
    EXPECT_TRUE(ring.push(42));

    int value = 0;
    EXPECT_TRUE(ring.pop(value));
    EXPECT_EQ(value, 42);
}

TEST(SpscRing, PopOnEmptyReturnsFalse) {
    SPSCRing<int, 8> ring;
    int value = 0;
    EXPECT_FALSE(ring.pop(value));
    EXPECT_TRUE(ring.empty());
    EXPECT_FALSE(ring.full());
}

TEST(SpscRing, HoldsConfiguredCapacity) {
    SPSCRing<int, 8> ring;
    EXPECT_EQ(ring.capacity(), 8U);

    for (int i = 0; i < 8; ++i) {
        EXPECT_TRUE(ring.push(i));
    }

    EXPECT_TRUE(ring.full());
    EXPECT_FALSE(ring.empty());
    EXPECT_FALSE(ring.push(8));

    int value = -1;
    EXPECT_TRUE(ring.pop(value));
    EXPECT_EQ(value, 0);
    EXPECT_FALSE(ring.full());
    EXPECT_TRUE(ring.push(8));
}

TEST(SpscRing, CapacityTwo) {
    SPSCRing<int, 2> ring;
    EXPECT_TRUE(ring.push(1));
    EXPECT_TRUE(ring.push(2));
    EXPECT_FALSE(ring.push(3));

    int value = 0;
    EXPECT_TRUE(ring.pop(value));
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(ring.push(3));
    EXPECT_TRUE(ring.pop(value));
    EXPECT_EQ(value, 2);
    EXPECT_TRUE(ring.pop(value));
    EXPECT_EQ(value, 3);
    EXPECT_TRUE(ring.empty());
}

TEST(SpscRing, PreservesFifoOrderAcrossWraparound) {
    SPSCRing<int, 8> ring;
    int next_push = 0;
    int next_pop = 0;

    for (int round = 0; round < 100; ++round) {
        for (int i = 0; i < 8; ++i) {
            ASSERT_TRUE(ring.push(next_push));
            ++next_push;
        }

        EXPECT_FALSE(ring.push(-1));

        for (int i = 0; i < 8; ++i) {
            int value = -1;
            ASSERT_TRUE(ring.pop(value));
            EXPECT_EQ(value, next_pop);
            ++next_pop;
        }

        int value = -1;
        EXPECT_FALSE(ring.pop(value));
    }
}

TEST(SpscRing, ConcurrentProducerConsumerPreservesOrder) {
    constexpr std::size_t kCapacity = 64;
    constexpr std::uint64_t kItemCount = 100000;

    SPSCRing<std::uint64_t, kCapacity> ring;
    std::atomic<bool> mismatch{false};

    std::thread producer([&] {
        for (std::uint64_t value = 0; value < kItemCount; ++value) {
            while (!ring.push(value)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        std::uint64_t expected = 0;
        while (expected < kItemCount) {
            std::uint64_t value = 0;
            if (ring.pop(value)) {
                if (value != expected) {
                    mismatch.store(true, std::memory_order_relaxed);
                }
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();

    EXPECT_FALSE(mismatch.load(std::memory_order_relaxed));
    EXPECT_TRUE(ring.empty());
}
