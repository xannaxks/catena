#include <gtest/gtest.h>

#include "validator/components/lock_free/spsc.hpp"

TEST(SpscRing, PushThenPopSingleItem) {
    SPSCRing<int, 8> ring;
    EXPECT_TRUE(ring.push(42));

    int value = 0;
    EXPECT_TRUE(ring.pop(value));
    EXPECT_EQ(value, 42);
}
