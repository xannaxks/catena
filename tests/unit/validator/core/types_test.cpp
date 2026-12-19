#include <gtest/gtest.h>

#include "validator/core/types.hpp"

using namespace catena::validator;

TEST(Hash, DefaultIsZero) {
	Hash hash{};
	EXPECT_TRUE(hash.isZero());
	EXPECT_EQ(hash, Hash{});
}

TEST(Hash, DetectsNonZeroByte) {
	Hash hash{};
	hash.bytes[17] = 0xAB;
	EXPECT_FALSE(hash.isZero());
	EXPECT_NE(hash, Hash{});
}

TEST(Hash, SupportsOrdering) {
	Hash first{};
	Hash second{};
	second.bytes[31] = 1;
	EXPECT_LT(first, second);
}

TEST(BatchDescriptor, DefaultsToUnsetValues) {
	BatchDescriptor descriptor{};
	EXPECT_EQ(descriptor.id, 0U);
	EXPECT_TRUE(descriptor.hash.isZero());
	EXPECT_EQ(descriptor.author, 0U);
	EXPECT_EQ(descriptor.transaction_count, 0U);
	EXPECT_EQ(descriptor.byte_size, 0U);
}

TEST(PersistenceCompletionEvent, DefaultsToFailure) {
	PersistenceCompletionEvent event{};
	EXPECT_EQ(event.outcome, PersistenceOutcome::failed);
	EXPECT_TRUE(event.batch.hash.isZero());
}

TEST(DisseminationCompletionEvent, DefaultsToZeroAcknowledgedPeers) {
	DisseminationCompletionEvent event{};
	EXPECT_EQ(event.acknowledged_peers, 0U);
	EXPECT_EQ(event.batch.id, 0U);
}
