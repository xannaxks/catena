#include <gtest/gtest.h>

#include "validator/core/config.hpp"

using namespace catena::validator;

TEST(QueueCapacity, AcceptsPowersOfTwoAtLeastTwo) {
	EXPECT_TRUE(isValidQueueCapacity(2));
	EXPECT_TRUE(isValidQueueCapacity(4));
	EXPECT_TRUE(isValidQueueCapacity(4096));

	EXPECT_FALSE(isValidQueueCapacity(0));
	EXPECT_FALSE(isValidQueueCapacity(1));
	EXPECT_FALSE(isValidQueueCapacity(3));
	EXPECT_FALSE(isValidQueueCapacity(1000));
}

TEST(WorkerConfig, DefaultsAreValid) {
	EXPECT_TRUE(WorkerConfig{}.isValid());
	EXPECT_TRUE(kDefaultConfig.isValid());
}

TEST(WorkerConfig, RejectsInvalidQueueCapacities) {
	WorkerConfig config{};
	config.ingress_queue_capacity = 0;
	EXPECT_FALSE(config.isValid());

	config = WorkerConfig{};
	config.outbound_queue_capacity = 3;
	EXPECT_FALSE(config.isValid());

	config = WorkerConfig{};
	config.inbound_queue_capacity = 1;
	EXPECT_FALSE(config.isValid());

	config = WorkerConfig{};
	config.persistence_completion_queue_capacity = 1000;
	EXPECT_FALSE(config.isValid());

	config = WorkerConfig{};
	config.dissemination_completion_queue_capacity = 6;
	EXPECT_FALSE(config.isValid());
}
